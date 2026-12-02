#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Check that token-major attention preserves the pretrained arithmetic."""
from pathlib import Path
import sys
import torch

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root/'models/face'))
from face_model import TokenMajorAttention
from ultralytics.nn.modules.block import PSABlock
from yolo import load_detection_model

torch.manual_seed(7)
torch.set_num_threads(4)
model = load_detection_model(root/'models/face/yolo26n-face.pt')
count = 0
for name, block in model.named_modules():
    if not isinstance(block, PSABlock):
        continue
    for side in (13, 26):
        attn = block.attn.eval()
        x = torch.randn(1, attn.num_heads*attn.head_dim, side, side)
        with torch.no_grad():
            reference = attn(x)
            actual = TokenMajorAttention(attn).eval()(x)
        torch.testing.assert_close(reference, actual, rtol=1e-4, atol=1e-4)
        print(f'PASS {name} {side}x{side}: max error {(reference-actual).abs().max():.8g}')
    count += 1
assert count == 2, f'Unexpected attention topology: {count}'
