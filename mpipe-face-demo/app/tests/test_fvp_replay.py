# SPDX-License-Identifier: Apache-2.0
import json
from pathlib import Path
import runpy
from tempfile import TemporaryDirectory
import unittest


SCRIPTS = Path(__file__).resolve().parents[2] / "scripts"
REPLAY = runpy.run_path(str(SCRIPTS / "replay_fvp.py"))
BOXES = json.loads((SCRIPTS / "fixtures/nasa-face-boxes.json").read_text())


class FacePositionTest(unittest.TestCase):
    def capture(self, *, first_box=None, first_confidence=0.87):
        with TemporaryDirectory() as directory:
            output = Path(directory)
            slots = REPLAY["SLOTS"]
            header = REPLAY["BLOCK"]

            def write(name, payloads):
                path = output / name
                with path.open("wb") as recording:
                    for slot, payload in zip(slots, payloads, strict=True):
                        recording.write(header.pack(slot, len(payload)))
                        recording.write(payload)
                return path

            reference = write("Input.sds", [b""] * 3)
            write("Panel.reference.0.p.sds", [bytes(768000)] * 3)
            write("Metrics.reference.0.p.sds",
                  [REPLAY["METRICS"].pack(index, 1, 1000) for index in range(1, 4)])
            boxes = [BOXES[str(slot)] for slot in slots]
            if first_box is not None:
                boxes[0] = first_box
            confidence = [first_confidence, 0.87, 0.87]
            write("Detections.reference.0.p.sds", [
                REPLAY["DETECTION"].pack(*box, score)
                for box, score in zip(boxes, confidence, strict=True)
            ])
            REPLAY["validate"](reference, output, expected_detections=BOXES)

    def test_expected_faces_pass(self):
        self.capture()

    def test_plausible_face_in_wrong_location_fails(self):
        with self.assertRaisesRegex(ValueError, "face-box IoU"):
            self.capture(first_box=[30, 99, 102, 204])

    def test_low_confidence_fails(self):
        with self.assertRaisesRegex(ValueError, "confidence >="):
            self.capture(first_confidence=0.50)

    def test_non_finite_box_fails(self):
        with self.assertRaisesRegex(ValueError, "invalid face box"):
            self.capture(first_box=[float("nan"), 99, 238, 204])
