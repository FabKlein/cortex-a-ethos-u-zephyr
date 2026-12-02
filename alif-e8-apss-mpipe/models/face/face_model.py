# Copyright 2026 Arm Limited and/or its affiliates.
# SPDX-License-Identifier: Apache-2.0
"""Face adapter derived from the pinned traffic wrapper; see README.md.

Preserves learned attention, box and class weights; omits unused landmarks.
"""
import copy
import torch
from torch import nn
from ultralytics.nn.modules.block import PSABlock

class TokenMajorAttention(nn.Module):
    """The attention of a YOLO26 PSABlock, the same arithmetic on the channels-last token view.

    Ultralytics views the qkv map as (B, heads, 2 * key_dim + head_dim, N) and
    splits q, k, v along the dims axis: on the NPU's NHWC tensors that view is
    a transpose. Here q, k and v of each head are column slices of the
    (B, N, channels) view of the NHWC map, which is free."""

    def __init__(self, attn: nn.Module) -> None:
        super().__init__()
        self.qkv, self.proj, self.pe = attn.qkv, attn.proj, attn.pe
        self.heads, self.key_dim, self.head_dim, self.scale = attn.num_heads, attn.key_dim, attn.head_dim, attn.scale

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        B, C, H, W = x.shape
        kd = self.key_dim
        tokens = self.qkv(x).permute(0, 2, 3, 1).reshape(B, H * W, self.heads, 2 * kd + self.head_dim)
        out, values = [], []
        for h in range(self.heads):
            q = tokens[:, :, h, :kd] * self.scale
            k = tokens[:, :, h, kd : 2 * kd]
            v = tokens[:, :, h, 2 * kd :]
            out.append((q @ k.transpose(1, 2)).softmax(-1) @ v)
            values.append(v)
        o = torch.cat(out, -1).reshape(B, H, W, C).permute(0, 3, 1, 2)
        v = torch.cat(values, -1).reshape(B, H, W, C).permute(0, 3, 1, 2)
        return self.proj(o + self.pe(v))

class YoloFaces(nn.Module):
    """YOLO26n up to the raw one-to-one head outputs, the face class only; see the module docstring."""

    def __init__(self, detection_model: nn.Module, classes: list[int] | None = None) -> None:
        super().__init__()
        classes = classes or [0]
        self.layers = detection_model.model[:-1]
        self.save = set(detection_model.save)
        head = detection_model.model[-1]
        self.from_ = list(head.f)
        self.box_head = head.one2one_cv2
        cls_head = copy.deepcopy(head.one2one_cv3)
        for branch in cls_head:
            full = branch[-1]
            few = nn.Conv2d(full.in_channels, len(classes), kernel_size=1, bias=True)
            few.weight.data = full.weight.data[classes].clone()
            few.bias.data = full.bias.data[classes].clone()
            branch[-1] = few
        self.cls_head = cls_head
        for block in self.layers.modules():
            if isinstance(block, PSABlock):
                block.attn = TokenMajorAttention(block.attn)

    def forward(self, image: torch.Tensor) -> tuple[torch.Tensor, torch.Tensor]:
        x = image.permute(0, 3, 1, 2)  # NHWC -> NCHW
        saved: list[torch.Tensor | None] = []
        for m in self.layers:
            if m.f != -1:
                x = saved[m.f] if isinstance(m.f, int) else [x if j == -1 else saved[j] for j in m.f]
            x = m(x)
            saved.append(x if m.i in self.save else None)
        feats = [saved[j] for j in self.from_]
        # Anchor-major: each map's NHWC order flattened, (1, N, 4) and (1, N, C).
        box = torch.cat([b(f).permute(0, 2, 3, 1).flatten(1, 2) for b, f in zip(self.box_head, feats)], dim=1)
        cls = torch.cat([c(f).permute(0, 2, 3, 1).flatten(1, 2) for c, f in zip(self.cls_head, feats)], dim=1)
        return box, torch.sigmoid(cls)
