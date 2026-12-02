# Copyright 2026 Arm Limited and/or its affiliates.
# SPDX-License-Identifier: Apache-2.0
"""Reproducible face-oriented calibration; not an accuracy evaluation set."""
from dataclasses import dataclass
from pathlib import Path
import hashlib
import ssl
import urllib.request
import certifi
import cv2
import numpy as np
import torch
from PIL import Image
from face_model import YoloFaces
from yolo import anchors, coco128_images, letterbox, load_detection_model, to_input

ROOT = Path(__file__).resolve().parents[2]

@dataclass
class Method:
    module: torch.nn.Module
    samples: list
    @property
    def example(self):
        return self.samples[0]

def decode(box, score, threshold, size):
    centre, stride = anchors(size)
    confidence = score[:, 0]
    keep = np.flatnonzero(confidence >= threshold)
    xyxy = np.concatenate([centre[keep]-box[keep, :2], centre[keep]+box[keep, 2:]], 1)*stride[keep, None]
    return np.concatenate([xyxy, confidence[keep, None], np.zeros((len(keep), 1), dtype=np.float32)], 1)

def get_method(weights):
    torch.manual_seed(0)
    p = ROOT/'.cache/face-calibration/astronaut.png'
    p.parent.mkdir(parents=True, exist_ok=True)
    if not p.exists():
        url = 'https://raw.githubusercontent.com/scikit-image/scikit-image/v0.22.0/skimage/data/astronaut.png'
        with urllib.request.urlopen(url, context=ssl.create_default_context(cafile=certifi.where())) as r:
            p.write_bytes(r.read())
    # Verify the pinned source before using it for calibration.
    expected = '88431cd9653ccd539741b555fb0a46b61558b301d4110412b5bc28b5e3ea6cb5'
    if hashlib.sha256(p.read_bytes()).hexdigest() != expected:
        raise ValueError('Calibration image hash mismatch')
    image = np.array(Image.open(p).convert('RGB'))
    samples = []
    for i in range(32):
        crop = image if i < 16 else image[20:350, 100:430]
        if i & 1:
            crop = crop[:, ::-1]
        gain = 0.65 + (i % 8)*0.08
        rgb = cv2.resize(crop, (416, 416), interpolation=cv2.INTER_AREA)
        samples.append((to_input(np.clip(rgb*gain, 0, 255).astype(np.uint8)),))
    expected_coco = dict(line.split()[::-1] for line in
                         Path(__file__).with_name('coco128.sha256').read_text().splitlines())
    images = coco128_images()[:32]
    if [p.name for p in images] != list(expected_coco):
        raise ValueError('COCO128 calibration selection mismatch')
    for p in images:
        if hashlib.sha256(p.read_bytes()).hexdigest() != expected_coco[p.name]:
            raise ValueError(f'COCO128 calibration hash mismatch: {p.name}')
        samples.append((to_input(letterbox(cv2.imread(str(p)), 416)[0]),))
    model = load_detection_model(weights)
    if model.names != {0: 'face'}:
        raise ValueError(f'Expected a one-class face model, got {model.names}')
    return Method(YoloFaces(model, [0]).eval(), samples)
