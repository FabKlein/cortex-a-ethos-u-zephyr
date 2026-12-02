#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Join an SDS Detections file to its corresponding Metrics file by timeslot."""
import argparse
from pathlib import Path
import struct
from tempfile import NamedTemporaryFile

BLOCK = struct.Struct("<II")
METRICS = struct.Struct("<III")
FRAME = struct.Struct("<I")
BOX_BYTES = struct.calcsize("<5f")
MAX_BOXES = 16


def read_blocks(path: Path, max_size: int):
    with path.open("rb") as stream:
        previous_slot = -1
        while header := stream.read(BLOCK.size):
            if len(header) != BLOCK.size:
                raise ValueError(f"{path}: truncated block header")
            slot, size = BLOCK.unpack(header)
            if slot <= previous_slot or size > max_size:
                raise ValueError(f"{path}: invalid timeslot or payload size at {slot} ms")
            payload = stream.read(size)
            if len(payload) != size:
                raise ValueError(f"{path}: truncated payload at {slot} ms")
            previous_slot = slot
            yield slot, payload


def index_detections(detections: Path) -> Path:
    prefix, separator, suffix = detections.name.partition(".")
    if prefix != "Detections" or not separator or not suffix.endswith(".sds"):
        raise ValueError("Expected Detections.<label>.sds or Detections.<label>.p.sds")
    metrics = detections.with_name(f"Metrics.{suffix}")
    output = detections.with_name(f"DetectionsIndexed.{suffix}")
    pairs = zip(
        read_blocks(detections, MAX_BOXES * BOX_BYTES),
        read_blocks(metrics, METRICS.size),
        strict=True,
    )

    with NamedTemporaryFile(dir=output.parent, delete=False) as stream:
        temporary = Path(stream.name)
        try:
            for (slot, boxes), (metric_slot, values) in pairs:
                if metric_slot != slot or len(values) != METRICS.size:
                    raise ValueError(f"Missing or invalid Metrics block for {slot} ms")
                frame, count, _ = METRICS.unpack(values)
                if len(boxes) != count * BOX_BYTES:
                    raise ValueError(f"Face count differs between streams at {slot} ms")
                stream.write(BLOCK.pack(slot, count * (FRAME.size + BOX_BYTES)))
                frame_bytes = FRAME.pack(frame)
                for offset in range(0, len(boxes), BOX_BYTES):
                    stream.write(frame_bytes)
                    stream.write(boxes[offset : offset + BOX_BYTES])
            stream.close()
            temporary.replace(output)
        finally:
            temporary.unlink(missing_ok=True)
    return output


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("detections", type=Path, help="Original Detections SDS file")
    args = parser.parse_args()
    try:
        output = index_detections(args.detections)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    print(f"Wrote {output}")


if __name__ == "__main__":
    main()
