# YOLO26n face model

Weights: [akanametov/yolo-face release 1.0.0](https://github.com/akanametov/yolo-face/releases/tag/1.0.0),
[`yolo26n-face.pt`](https://github.com/akanametov/yolo-face/releases/download/1.0.0/yolo26n-face.pt).
The publisher describes this variant as trained on WIDERFace. SHA256:
`c6a5405127a2e351292315a6a8084ea3e790dbec25b9d16a8e80d1e3f866efe1`.
The checkpoint reports `{0: 'face'}` and a Pose26 head. Only the one-to-one
box/face-score branches are exported; landmarks are unused. Both learned
PSA attention blocks remain, expressed in a token-major layout supported by
U85. A host comparison of the original and rewritten attention produced
maximum absolute differences below 0.000002 for seeded test tensors.

`face_model.py`, `yolo.py`, the initial exporter structure and box decoder derive
from Apache-2.0 code in
[cmsis-executorch-traffic-counter](https://github.com/MatthiasHertelArm/cmsis-executorch-traffic-counter/tree/debd94b49ace70fc5ed7f50ec3a38802cd6a7a22),
via this repository's `yolo26` branch at `bb56e55`. Original copyright notices
are retained. The face-weight publisher's repository declares GPL-3.0;
Ultralytics has its own AGPL-3.0/enterprise terms. The adapter's Apache-2.0
notice does not relicense weights or their dependencies. Weights and generated
models are downloaded locally, not redistributed in this repository.

Input: RGB NHWC int8 `[1,416,416,3]`, normalized from bytes with the generated
input scale and zero point. Outputs: anchor-major int8 box distances
`[1,3549,4]` and face probabilities `[1,3549,1]` (strides 8/16/32).
The firmware uses confidence 0.35, top-32 candidates, IoU suppression 0.70 and
at most 16 faces. These are demo settings, not an accuracy qualification.

Calibration uses 32 deterministic full/cropped/flipped/brightness variants of
the public NASA astronaut image from
[scikit-image 0.22.0](https://github.com/scikit-image/scikit-image/blob/v0.22.0/skimage/data/_fetchers.py)
plus the first 32 sorted COCO128 images (each pinned in `coco128.sha256`). Astronaut PNG SHA256:
`88431cd9653ccd539741b555fb0a46b61558b301d4110412b5bc28b5e3ea6cb5`.
This small calibration collection is not an independent validation set.
The exporter chooses a confident calibration fixture and embeds its RGB bytes
and reference box for the startup U85 integration check. Passing that check
establishes model/runtime/decode agreement, not face-detection accuracy.

Run `sh scripts/export_face.sh` using the matching ExecuTorch checkout and
`config/face-export-requirements.txt`. Output is ignored `generated/`, including
PTE, quantization/allocation headers, fixture, and metadata hashes. Export
requires one complete U85 delegate, int8 I/O and no remaining CPU operators.
Build checks PTE/Alif INI hashes, target and runtime source revision. Keep the
full generated directory together. Re-export after changing compiler/runtime,
weights, calibration, memory placement or Alif configuration.
