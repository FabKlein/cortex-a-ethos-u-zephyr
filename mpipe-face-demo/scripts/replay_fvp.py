#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Replay three NASA reference frames on either Corstone Ethernet FVP and capture an MP4."""

import argparse
from contextlib import contextmanager, suppress
from itertools import islice
import os
from pathlib import Path
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import time

BLOCK = struct.Struct("<II")
METRICS = struct.Struct("<III")


def records(path):
    with path.open("rb") as stream:
        while header := stream.read(BLOCK.size):
            slot, length = BLOCK.unpack(header)
            payload = stream.read(length)
            if len(payload) != length:
                raise ValueError(f"Truncated record in {path}")
            yield slot, payload


def validate(reference, output, *, expected_slots=range(0, 10000, 200), expected_faces=None):
    slots = [slot for slot, _ in records(reference)]
    if slots != list(expected_slots):
        raise ValueError("Reference has unexpected timeslots")

    def stream(name):
        return records(output / f"{name}.reference.0.p.sds")

    observed = []
    for index, (panel, detections, metrics) in enumerate(
        zip(stream("Panel"), stream("Detections"), stream("Metrics"), strict=True), 1
    ):
        panel_slot, pixels = panel
        detection_slot, boxes = detections
        metrics_slot, payload = metrics
        sequence, count, detector_us = METRICS.unpack(payload)
        if panel_slot != detection_slot or panel_slot != metrics_slot:
            raise ValueError(f"Streams disagree on timeslot for frame {index}")
        if len(pixels) != 768000 or len(boxes) != count * 20 or sequence != index:
            raise ValueError(f"Invalid panel, detections, or metrics for frame {index}")
        if not count or not detector_us:
            raise ValueError(f"Missing face detection or detector timing for frame {index}")
        if expected_faces is not None and count != expected_faces:
            raise ValueError(f"Frame {index} reported {count} faces, expected {expected_faces}")
        observed.append(panel_slot)
    if observed != slots:
        raise ValueError(f"Replay returned {len(observed)} aligned frames, expected {len(slots)}")
    print(f"Verified {len(observed)} aligned Panel, Detections, and Metrics records")

SLOTS = (0, 200, 400)
STREAMS = ("Panel", "Detections", "Metrics")
READY = "mpipe READY: SDSIO Ethernet replay"
METRICS_CLOSED = re.compile(r"^Closed:\s+Metrics\b", re.MULTILINE)
SCRIPTS = Path(__file__).resolve().parent


def prepare_recording(reference, output, port):
    input_file = output / "Input.reference.0.sds"
    frames = list(islice(records(reference), len(SLOTS)))
    if tuple(slot for slot, _ in frames) != SLOTS or any(
        len(payload) != 614400 for _, payload in frames
    ):
        raise ValueError("Expected three 640x480 RGB565 NASA input frames at 0, 200 and 400 ms")
    with input_file.open("wb") as recording:
        for slot, payload in frames:
            recording.write(BLOCK.pack(slot, len(payload)))
            recording.write(payload)
    for stream in ("Input", *STREAMS):
        name = f"{stream}.sds.yml"
        shutil.copyfile(SCRIPTS.parent / "app/config/sds" / name, output / name)

    config = output / "fvp-ethernet.sdsio.yml"
    config.write_text(f"""sdsio:
  interface:
    socket:
      ipaddr: 127.0.0.1
      port: {port}
      connect: null
  workdir: .
  metadir: .
  streams:
    - name: Input
      view: image
    - name: Panel
      view: image
    - name: Detections
      view: csv
    - name: Metrics
      view: signal
  play:
    - step: NASA reference (3 frames)
      labels: [reference.0]
""", encoding="utf-8")
    return input_file, config


@contextmanager
def logged_process(command, path):
    with path.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(
            command, stdin=subprocess.DEVNULL, stdout=log,
            stderr=subprocess.STDOUT, start_new_session=True,
        )
        try:
            yield process
        finally:
            if process.poll() is None:
                with suppress(ProcessLookupError):
                    os.killpg(process.pid, signal.SIGINT)
                try:
                    process.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    with suppress(ProcessLookupError):
                        os.killpg(process.pid, signal.SIGKILL)
                    process.wait()


def replay(args, config, port):
    fvp_log = args.output / "fvp.log"
    sdsio_log = args.output / "sdsio.log"
    runner = SCRIPTS.parent / "platforms" / args.platform / "run.py"
    launcher = [sys.executable, runner, args.build, "--port", str(port)]
    with logged_process(launcher, fvp_log) as fvp:
        deadline = time.monotonic() + args.boot_timeout
        while READY not in fvp_log.read_text(errors="replace"):
            if fvp.poll() is not None:
                raise RuntimeError(f"FVP exited before startup completed ({fvp.returncode})")
            if time.monotonic() >= deadline:
                raise TimeoutError("FVP startup timed out")
            time.sleep(0.2)

        start = time.monotonic()
        command = [args.sdsio_server, "-c", config, "-p", "0", "-x", "-n"]
        with logged_process(command, sdsio_log) as server:
            while time.monotonic() < start + args.replay_timeout:
                board = fvp_log.read_text(errors="replace")
                if "ZEPHYR FATAL ERROR" in board:
                    raise RuntimeError("Zephyr faulted during Ethernet replay")
                events = sdsio_log.read_text(errors="replace")
                if "Session closed (0)" in board and METRICS_CLOSED.search(events):
                    if server.poll() not in (None, 0):
                        raise RuntimeError(f"SDSIO server failed ({server.returncode})")
                    return time.monotonic() - start
                if server.poll() is not None or fvp.poll() is not None:
                    raise RuntimeError("Replay exited before all streams closed successfully")
                time.sleep(0.2)
            raise TimeoutError("Replay did not close successfully before the timeout")


def capture(args, input_file):
    validate(input_file, args.output, expected_slots=SLOTS, expected_faces=1)
    with (args.output / "sds-check.log").open("w", encoding="utf-8") as report:
        for stream in STREAMS:
            recording = args.output / f"{stream}.reference.0.p.sds"
            subprocess.run([args.sds_check, "-i", recording], stdout=report,
                           stderr=subprocess.STDOUT, check=True, timeout=30)
    panel = args.output / "Panel.reference.0.p.sds"
    video = args.output / "panel.mp4"
    subprocess.run(
        [args.ffmpeg, "-v", "error", "-n", "-f", "rawvideo", "-pixel_format", "rgb565le",
         "-video_size", "480x800", "-framerate", "5", "-i", "pipe:0",
         "-c:v", "libx264", "-pix_fmt", "yuv420p", "-movflags", "+faststart", video],
        input=b"".join(pixels for _, pixels in records(panel)), check=True, timeout=30,
    )
    return video


def on_termination(signum, _frame):
    raise SystemExit(128 + signum)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--platform", required=True,
                        choices=("fvp-corstone1000-a320", "fvp-corstone320"))
    parser.add_argument("--build", required=True, type=Path, help="Platform build directory")
    parser.add_argument("--reference", required=True, type=Path, help="NASA Input.reference.0.sds")
    parser.add_argument("--output", required=True, type=Path, help="New artifact directory")
    parser.add_argument("--sdsio-server", default="sdsio-server")
    parser.add_argument("--sds-check", default="sds-check")
    parser.add_argument("--ffmpeg", default="ffmpeg", help="FFmpeg executable with libx264")
    parser.add_argument("--port", type=int, help="Host loopback port, selected automatically by default")
    parser.add_argument("--boot-timeout", type=int, default=180, help="Boot timeout in wall seconds")
    parser.add_argument("--replay-timeout", type=int, default=120, help="Replay timeout in wall seconds")
    args = parser.parse_args()
    if args.port is not None and not 1024 <= args.port <= 65535:
        parser.error("port must be between 1024 and 65535")
    if min(args.boot_timeout, args.replay_timeout) <= 0:
        parser.error("timeouts must be positive")
    for tool in (args.sdsio_server, args.sds_check, args.ffmpeg):
        if shutil.which(tool) is None:
            parser.error(f"executable not found: {tool}")

    signal.signal(signal.SIGTERM, on_termination)
    try:
        if args.port is None:
            with socket.socket() as reservation:
                reservation.bind(("127.0.0.1", 0))
                args.port = reservation.getsockname()[1]
        args.output = args.output.resolve()
        args.output.mkdir(parents=True)
        input_file, config = prepare_recording(args.reference, args.output, args.port)
        elapsed = replay(args, config, args.port)
        video = capture(args, input_file)
    except (OSError, ValueError, RuntimeError, struct.error, subprocess.SubprocessError) as error:
        print(f"FVP SDS replay failed: {error}\nArtifacts: {args.output}", file=sys.stderr)
        return 1
    print(f"Replay completed in {elapsed:.2f} wall seconds. MP4: {video}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
