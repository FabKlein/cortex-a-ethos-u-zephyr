#!/usr/bin/env python3
"""Play reference frames or capture live E8 camera panels over native USB."""
from contextlib import nullcontext
from dataclasses import dataclass
import argparse
import hashlib
from itertools import count
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import time
import zlib

HEADER = struct.Struct("<4sHHIHHIIII")
HELLO, CAPS, FRAME, RESULT, EOS, ACK, ERROR, ECHO, ECHO_REPLY, CAPTURE = range(1, 11)
CAP_CAMERA = 1
ROOT = Path(__file__).resolve().parents[1]
CHUNK = 4096
INPUT_BYTES, OUTPUT_BYTES = 640 * 480 * 2, 480 * 800 * 2
VIEWER = "E8 mpipe: processed USB output"


class ProtocolError(RuntimeError):
    pass


@dataclass
class Header:
    kind: int
    sequence: int = 0
    width: int = 0
    height: int = 0
    stride: int = 0
    length: int = 0
    crc: int = 0
    flags: int = 0

    def encode(self):
        return HEADER.pack(b"E8VP", 1, self.kind, self.sequence, self.width, self.height,
                           self.stride, self.length, self.crc, self.flags)

    @classmethod
    def decode(cls, data):
        if len(data) != HEADER.size:
            raise ProtocolError("Incomplete header")
        magic, version, *fields = HEADER.unpack(data)
        if magic != b"E8VP" or version != 1:
            raise ProtocolError("Unsupported protocol magic/version")
        result = cls(*fields)
        limits = {CAPS: 16, RESULT: OUTPUT_BYTES, ACK: 0, ERROR: 0, ECHO_REPLY: 16384}
        if result.kind not in limits or result.length > limits[result.kind]:
            raise ProtocolError("Invalid response type/length")
        return result


def write_exact(device, endpoint, data, deadline):
    offset = 0
    while offset < len(data):
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("USB write deadline expired")
        count = device.write(endpoint, data[offset:offset + CHUNK], timeout=max(1, int(remaining * 1000)))
        if not 0 < count <= min(CHUNK, len(data) - offset):
            raise ProtocolError("USB write made invalid progress")
        offset += count


def read_exact(device, endpoint, count, deadline):
    result = bytearray()
    while len(result) < count:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("USB read deadline expired")
        chunk = bytes(device.read(endpoint, min(CHUNK, count - len(result)),
                                  timeout=max(1, int(remaining * 1000))))
        if len(chunk) > min(CHUNK, count - len(result)):
            raise ProtocolError("Oversized USB read")
        result.extend(chunk)
    return bytes(result)


class Bridge:
    def __init__(self, device, ep_out=0x01, ep_in=0x81, timeout=120):
        self.device, self.ep_out, self.ep_in, self.timeout = device, ep_out, ep_in, timeout

    def exchange(self, header, payload=b"", expected=None):
        if len(payload) != header.length:
            raise ProtocolError("Request length mismatch")
        header.crc = zlib.crc32(payload)
        deadline = time.monotonic() + self.timeout
        write_exact(self.device, self.ep_out, header.encode(), deadline)
        write_exact(self.device, self.ep_out, payload, deadline)
        reply = Header.decode(read_exact(self.device, self.ep_in, HEADER.size, deadline))
        body = read_exact(self.device, self.ep_in, reply.length, deadline)
        if zlib.crc32(body) != reply.crc:
            raise ProtocolError("Response CRC mismatch")
        if reply.kind == ERROR:
            raise ProtocolError(f"Device rejected request: errno={reply.flags}, sequence={reply.sequence}")
        if expected is not None and reply.kind != expected:
            raise ProtocolError(f"Expected response {expected}, received {reply.kind}")
        if header.kind != HELLO and reply.sequence != header.sequence:
            raise ProtocolError("Input/output frame sequence mismatch")
        return reply, body

    def hello(self):
        h, data = self.exchange(Header(HELLO), expected=CAPS)
        if (h.width, h.height, h.stride, len(data)) != (640, 480, 1280, 16):
            raise ProtocolError("Unsupported input dimensions")
        if struct.unpack("<4I", data) != (480, 800, 1, CHUNK):
            raise ProtocolError("Unsupported output geometry/pixel format/chunk size")
        return h.flags

    def panel(self, request, payload=b""):
        h, panel = self.exchange(request, payload, RESULT)
        if (h.width, h.height, h.stride, h.length) != (480, 800, 960, OUTPUT_BYTES):
            raise ProtocolError("Invalid rendered panel geometry")
        return h, panel


def open_device(args):
    import usb.core
    import usb.util
    import usb.backend.libusb1
    backend = None
    if args.libusb:
        backend = usb.backend.libusb1.get_backend(find_library=lambda _: args.libusb)
    devices = list(usb.core.find(find_all=True, idVendor=args.vid, idProduct=args.pid, backend=backend))
    if args.serial:
        devices = [dev for dev in devices if dev.serial_number == args.serial]
    if len(devices) != 1:
        raise RuntimeError(f"Expected one E8 USB device, found {len(devices)}. Use native USB, not PRG USB.")
    dev = devices[0]
    configured = False
    try:
        if dev.product != "E8 mpipe video bridge":
            raise RuntimeError(f"Refusing unrelated device using development VID/PID: {dev.product!r}")
        dev.set_configuration(1)
        configured = True
        interface = dev.get_active_configuration()[(0, 0)]
        usb.util.claim_interface(dev, interface.bInterfaceNumber)
        eps = {usb.util.endpoint_direction(ep.bEndpointAddress): ep for ep in interface
               if usb.util.endpoint_type(ep.bmAttributes) == usb.util.ENDPOINT_TYPE_BULK}
        if set(eps) != {usb.util.ENDPOINT_IN, usb.util.ENDPOINT_OUT}:
            raise RuntimeError("Expected one bulk endpoint in each direction")
        print(f"USB device speed={dev.speed}, bulk packet={eps[usb.util.ENDPOINT_IN].wMaxPacketSize} bytes")
        return dev, Bridge(dev, eps[usb.util.ENDPOINT_OUT].bEndpointAddress,
                           eps[usb.util.ENDPOINT_IN].bEndpointAddress, args.timeout)
    except BaseException:
        close_device(dev, deconfigure=configured)
        raise


def close_device(dev, deconfigure=True):
    import usb.core
    import usb.util
    try:
        if deconfigure:
            # Release the IOKit interface before changing its configuration;
            # otherwise a fast reopen can retain an invalid interface handle.
            usb.util.release_interface(dev, 0)
            dev.set_configuration(0)
    except usb.core.USBError as error:
        print(f"USB cleanup: {error}", file=sys.stderr)
    finally:
        usb.util.dispose_resources(dev)


def show_panel(cv2, np, panel):
    rgb565 = np.frombuffer(panel, dtype=np.uint8).reshape((800, 480, 2))
    view = cv2.cvtColor(rgb565, cv2.COLOR_BGR5652BGR)
    cv2.imshow(VIEWER, view)
    return cv2.waitKey(1) & 0xff


def preview(bridge):
    import cv2
    import numpy as np

    print("Live camera preview. Press Q in the viewer or Ctrl+C in the terminal to exit.")
    check_visible = False
    try:
        for sequence in count(1):
            _, panel = bridge.panel(Header(CAPTURE, sequence))
            if show_panel(cv2, np, panel) == ord("q"):
                break
            try:
                visible = cv2.getWindowProperty(VIEWER, cv2.WND_PROP_VISIBLE)
            except cv2.error:
                visible = -1
            if check_visible and visible < 1:
                break
            check_visible = visible >= 1
        bridge.exchange(Header(EOS, sequence), expected=ACK)
    except KeyboardInterrupt:
        # An interrupt may occur mid-message. The caller deconfigures USB.
        pass
    finally:
        cv2.destroyAllWindows()


def run(args, bridge):
    caps = bridge.hello()
    if args.command == "loopback":
        start = time.monotonic()
        for sequence in range(1, args.iterations + 1):
            data = os.urandom(16384)
            _, reply = bridge.exchange(Header(ECHO, sequence, length=len(data)), data, ECHO_REPLY)
            if reply != data:
                raise ProtocolError("Loopback data mismatch")
        elapsed = time.monotonic() - start
        print(f"PASS: {args.iterations} CRC-checked loops; {args.iterations * 32768 / elapsed / 1e6:.3f} MB/s aggregate")
        bridge.exchange(Header(EOS, args.iterations), expected=ACK)
        return

    live = args.command in ("preview", "capture")
    if live and not caps & CAP_CAMERA:
        raise ProtocolError("Live camera requires the runtime image in usb-camera mode")
    if not live and caps & CAP_CAMERA:
        raise ProtocolError("This route supplies live frames. Use preview or capture")
    if args.command == "preview":
        preview(bridge)
        return

    capture = args.command == "capture"
    import cv2
    import numpy as np
    if capture:
        total = args.frames
        source_file = nullcontext()
        output = args.output or ROOT / ".cache/usb-video" / time.strftime("camera-%Y%m%d-%H%M%S")
        output.mkdir(parents=True)
    else:
        size = args.input.stat().st_size
        if size % INPUT_BYTES:
            raise ValueError("Input contains a partial 640x480 RGB565 frame")
        total = size // INPUT_BYTES
        if not total:
            raise ValueError("Empty input")
        source_file = args.input.open("rb")
        output = args.output
        output.mkdir(parents=True, exist_ok=True)

    raw_path = output / "processed.rgb565"
    journal_path = output / "frames.jsonl"
    start = time.monotonic()
    digest = hashlib.sha256()
    frames = 0
    try:
        with source_file as source, raw_path.open("wb") as target, journal_path.open("w") as journal:
            for sequence in range(1, total + 1):
                frame = b"" if capture else source.read(INPUT_BYTES)
                request = (Header(CAPTURE, sequence) if capture else
                           Header(FRAME, sequence, 640, 480, 1280, len(frame)))
                tick = time.monotonic()
                h, panel = bridge.panel(request, frame)
                target.write(panel)
                digest.update(panel)
                completed = time.monotonic()
                record = dict(sequence=sequence, faces=h.flags, roundtrip_ms=(completed-tick)*1000,
                              output_crc32=f"{h.crc:08x}")
                if capture:
                    record["host_elapsed_ms"] = (completed-start)*1000
                else:
                    record["input_crc32"] = f"{zlib.crc32(frame):08x}"
                journal.write(json.dumps(record) + "\n")
                journal.flush()
                frames = sequence
                print(f"frame {sequence}/{total}: faces={h.flags}, roundtrip={record['roundtrip_ms']:.1f} ms", flush=True)
                if not args.headless:
                    if show_panel(cv2, np, panel) == ord("q"):
                        if capture:
                            break
                        raise KeyboardInterrupt("Viewer closed")
        bridge.exchange(Header(EOS, frames), expected=ACK)
        elapsed = time.monotonic() - start
    finally:
        if not args.headless:
            cv2.destroyAllWindows()

    processing_fps = frames / elapsed
    fps = args.fps if args.fps is not None else processing_fps
    subprocess.run(["ffmpeg", "-nostdin", "-y", "-f", "rawvideo", "-pixel_format", "rgb565le",
                    "-video_size", "480x800", "-framerate", str(fps), "-i", str(raw_path),
                    "-c:v", "libx264", "-pix_fmt", "yuv420p", "-movflags", "+faststart",
                    str(output / "processed.mp4")], check=True)
    frame_bytes = OUTPUT_BYTES if capture else INPUT_BYTES + OUTPUT_BYTES
    report = dict(frames=frames, elapsed_seconds=elapsed, processing_fps=processing_fps,
                  aggregate_payload_MB_per_second=frames*frame_bytes/elapsed/1e6,
                  output_sha256=digest.hexdigest(),
                  input="camera" if capture else str(args.input.resolve()), playback_fps=fps)
    (output / "summary.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vid", type=lambda value: int(value, 0), default=0x2fe3)
    parser.add_argument("--pid", type=lambda value: int(value, 0), default=0x0009)
    parser.add_argument("--serial")
    parser.add_argument("--libusb", help="Optional absolute path to the libusb library")
    parser.add_argument("--timeout", type=float, help="USB request deadline in seconds (preview: 5, otherwise: 120)")
    commands = parser.add_subparsers(dest="command", required=True)
    loop = commands.add_parser("loopback")
    loop.add_argument("--iterations", type=int, default=100)
    play = commands.add_parser("play")
    play.add_argument("--input", type=Path, default=Path(__file__).resolve().parents[1]/".cache/usb-video/faces-10s.rgb565")
    play.add_argument("--output", type=Path, default=Path(__file__).resolve().parents[1]/".cache/usb-video/result")
    play.add_argument("--fps", type=float, default=5)
    play.add_argument("--headless", action="store_true")
    commands.add_parser("preview", help="Continuously view the E8 live camera")
    capture = commands.add_parser("capture", help="View and record the E8 live camera")
    capture.add_argument("--frames", type=int, default=50)
    capture.add_argument("--output", type=Path, help="New recording directory")
    capture.add_argument("--fps", type=float, help="Override the measured average rate in the MP4")
    capture.add_argument("--headless", action="store_true")
    args = parser.parse_args()
    if args.timeout is None:
        args.timeout = 5 if args.command == "preview" else 120
    if not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("timeout must be positive")
    if args.command == "loopback" and args.iterations <= 0:
        parser.error("iterations must be positive")
    if args.command == "capture" and args.frames <= 0:
        parser.error("frames must be positive")
    fps = getattr(args, "fps", None)
    if fps is not None and (not math.isfinite(fps) or fps <= 0):
        parser.error("fps must be positive")
    dev, bridge = open_device(args)
    try:
        run(args, bridge)
    finally:
        # Deconfigure to cancel queued transfers even after a host exception.
        close_device(dev)


if __name__ == "__main__":
    main()
