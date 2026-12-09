#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Wrap the prepared 50-frame RGB565 reference clip in an SDS input stream."""
import argparse
from pathlib import Path
import struct
from tempfile import NamedTemporaryFile

ROOT = Path(__file__).resolve().parents[1]
FRAME_BYTES = 640 * 480 * 2
FRAME_COUNT = 50
FRAME_PERIOD_MS = 200
BLOCK = struct.Struct("<II")


def convert(source: Path, output: Path) -> None:
    if source.resolve() == output.resolve():
        raise ValueError("Input and output must be different files")
    output.parent.mkdir(parents=True, exist_ok=True)
    with source.open("rb") as raw, NamedTemporaryFile(dir=output.parent, delete=False) as stream:
        temporary = Path(stream.name)
        try:
            for index in range(FRAME_COUNT):
                frame = raw.read(FRAME_BYTES)
                if len(frame) != FRAME_BYTES:
                    raise ValueError(f"Expected {FRAME_COUNT} complete RGB565LE frames")
                stream.write(BLOCK.pack(index * FRAME_PERIOD_MS, len(frame)))
                stream.write(frame)
            if raw.read(1):
                raise ValueError(f"Expected exactly {FRAME_COUNT} RGB565LE frames")
            stream.close()
            temporary.replace(output)
        finally:
            temporary.unlink(missing_ok=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, default=ROOT / ".cache/usb-video/faces-10s.rgb565")
    parser.add_argument("--output", type=Path, default=ROOT / ".cache/sds/Input.reference.0.sds")
    args = parser.parse_args()
    try:
        convert(args.input, args.output)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    print(f"Wrote {FRAME_COUNT} SDS blocks to {args.output}")


if __name__ == "__main__":
    main()
