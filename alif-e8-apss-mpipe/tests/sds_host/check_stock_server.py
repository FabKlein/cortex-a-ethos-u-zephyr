#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Drive the pinned upstream SDSIO manager with the firmware client over pipes."""
import argparse
import runpy
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

WIRE = struct.Struct("<IIII")
BLOCK = struct.Struct("<II")


def read_blocks(path):
    with path.open("rb") as stream:
        while header := stream.read(BLOCK.size):
            timeslot, size = BLOCK.unpack(header)
            data = stream.read(size)
            assert len(data) == size, f"Truncated payload in {path}"
            yield timeslot, data


def run(server, client, reference, workdir):
    shutil.copyfile(reference, workdir / "Input.reference.0.sds")
    upstream = runpy.run_path(str(server))
    assert upstream["SDSIO_SERVER_VERSION"] == "3.1.0"
    manager = upstream["sdsio_manager"](
        workdir, no_progress_info=True, play_list=[{"labels": ["reference.0"]}]
    )
    manager._flags.apply(
        upstream["SDS_FLAG_MASK_START"] | upstream["SDS_FLAG_MASK_PLAYBACK_MODE"], 0
    )
    with subprocess.Popen([client, "--stdio"], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as peer:
        try:
            peer.stdin.write(manager._get_async_flags())
            peer.stdin.flush()
            while header := peer.stdout.read(WIRE.size):
                command, _, _, size = WIRE.unpack(header)
                assert size <= 4096
                payload = peer.stdout.read(size)
                assert len(payload) == size
                response = manager.execute_request(header + payload)
                # Insert host flags before complete replies, just as the USB server can.
                update = manager.get_async_response()
                if update:
                    peer.stdin.write(update)
                if response:
                    peer.stdin.write(response)
                if update or response:
                    peer.stdin.flush()
                assert command in (1, 2, 3, 4, 5, 7)
        except BaseException:
            peer.kill()
            raise
        assert peer.wait(timeout=5) == 0
    assert not manager.opened_streams
    panel = list(read_blocks(workdir / "Panel.reference.0.p.sds"))
    detections = list(read_blocks(workdir / "Detections.reference.0.p.sds"))
    metrics = list(read_blocks(workdir / "Metrics.reference.0.p.sds"))
    slots = list(range(0, 10000, 200))
    for stream, size in ((panel, 768000), (detections, 20), (metrics, 12)):
        assert [slot for slot, _ in stream] == slots
        assert all(len(data) == size for _, data in stream)
    for index, ((_, input_data), (_, panel_data), (_, metric_data)) in enumerate(
        zip(read_blocks(reference), panel, metrics, strict=True), 1
    ):
        assert panel_data[: len(input_data)] == input_data
        assert struct.unpack("<III", metric_data) == (index, 1, 1234)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server", type=Path)
    parser.add_argument("client", type=Path)
    parser.add_argument("reference", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        run(args.server, args.client.resolve(), args.reference, Path(directory))
    print("Stock SDSIO-Server manager: all 50 replay blocks and outputs matched")


if __name__ == "__main__":
    main()
