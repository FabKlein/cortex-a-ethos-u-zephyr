"""Protocol tests run on a host, without USB hardware or OpenCV."""
import errno
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import usb_video as uv


class FakeUSB:
    def __init__(self, reply, read_chunk=7, write_chunk=11):
        self.reply = bytearray(reply)
        self.sent = bytearray()
        self.read_chunk, self.write_chunk = read_chunk, write_chunk

    def read(self, endpoint, count, timeout):
        count = min(count, self.read_chunk, len(self.reply))
        if not count:
            raise TimeoutError("Disconnected")
        data = self.reply[:count]
        del self.reply[:count]
        return data

    def write(self, endpoint, data, timeout):
        count = min(len(data), self.write_chunk)
        self.sent.extend(data[:count])
        return count


def response(kind, data=b"", **kwargs):
    return uv.Header(kind, length=len(data), crc=zlib.crc32(data), **kwargs).encode() + data


class TransportTests(unittest.TestCase):
    def test_fragmented_full_panel_and_frame_sequence(self):
        panel = bytes(range(256)) * (uv.OUTPUT_BYTES // 256)
        fake = FakeUSB(response(uv.RESULT, panel, sequence=7, width=480, height=800, stride=960), 311, 137)
        header, output = uv.Bridge(fake).exchange(uv.Header(uv.FRAME, 7, 640, 480, 1280, uv.INPUT_BYTES),
                                                  b"\x42" * uv.INPUT_BYTES, uv.RESULT)
        self.assertEqual(output, panel)
        self.assertEqual(header.sequence, 7)
        self.assertEqual(len(fake.sent), uv.HEADER.size + uv.INPUT_BYTES)

    def test_camera_capture_requests_panel_without_input_payload(self):
        panel = b"\x55" * uv.OUTPUT_BYTES
        caps = response(uv.CAPS, struct.pack("<4I", 480, 800, 1, uv.CHUNK),
                        width=640, height=480, stride=1280, flags=uv.CAP_CAMERA)
        result = response(uv.RESULT, panel, sequence=1, width=480, height=800, stride=960, flags=1)
        fake = FakeUSB(caps + result, read_chunk=311)
        bridge = uv.Bridge(fake)
        self.assertEqual(bridge.hello(), uv.CAP_CAMERA)
        header, rendered = bridge.exchange(uv.Header(uv.CAPTURE, 1), expected=uv.RESULT)
        self.assertEqual((header.flags, rendered), (1, panel))
        self.assertEqual(fake.sent, uv.Header(uv.HELLO).encode() + uv.Header(uv.CAPTURE, 1).encode())

    def test_live_preview_closes_session_after_viewer_quit(self):
        capabilities = struct.pack("<4I", 480, 800, 1, uv.CHUNK)
        caps = response(uv.CAPS, capabilities, width=640, height=480, stride=1280, flags=uv.CAP_CAMERA)
        panel = bytes(uv.OUTPUT_BYTES)
        results = b"".join(response(uv.RESULT, panel, sequence=sequence, width=480, height=800, stride=960)
                           for sequence in (1, 2))
        fake = FakeUSB(caps + results + response(uv.ACK, sequence=2), read_chunk=1024)
        cv2 = Mock()
        cv2.getWindowProperty.return_value = 1
        with patch.dict(sys.modules, {"cv2": cv2, "numpy": Mock()}), \
                patch.object(uv, "show_panel", side_effect=[0, ord("q")]):
            uv.run(SimpleNamespace(command="preview"), uv.Bridge(fake))
        expected = [uv.Header(uv.HELLO), uv.Header(uv.CAPTURE, 1),
                    uv.Header(uv.CAPTURE, 2), uv.Header(uv.EOS, 2)]
        self.assertEqual(fake.sent, b"".join(header.encode() for header in expected))
        cv2.destroyAllWindows.assert_called_once()

    def test_bad_crc_and_wrong_sequence_rejected(self):
        for reply in [uv.Header(uv.RESULT, sequence=1, length=3, crc=123).encode() + b"bad",
                      response(uv.RESULT, b"abc", sequence=2)]:
            with self.assertRaises(uv.ProtocolError):
                uv.Bridge(FakeUSB(reply)).exchange(uv.Header(uv.FRAME, sequence=1), expected=uv.RESULT)

    def test_oversize_rejected_before_reading_body(self):
        fake = FakeUSB(uv.Header(uv.RESULT, length=0xffffffff).encode())
        with self.assertRaises(uv.ProtocolError):
            uv.Bridge(fake).exchange(uv.Header(uv.HELLO))

    def test_disconnect_and_truncated_header(self):
        with self.assertRaises(TimeoutError):
            uv.Bridge(FakeUSB(b"E8VP")).hello()
        with self.assertRaises(uv.ProtocolError):
            uv.Header.decode(b"E8VP")

    def test_caps_echo_eos_and_device_error(self):
        data = struct.pack("<4I", 480, 800, 1, uv.CHUNK)
        fake = FakeUSB(response(uv.CAPS, data, width=640, height=480, stride=1280) +
                       response(uv.ECHO_REPLY, b"hello", sequence=9) + response(uv.ACK, sequence=9))
        bridge = uv.Bridge(fake)
        bridge.hello()
        self.assertEqual(bridge.exchange(uv.Header(uv.ECHO, 9, length=5), b"hello", uv.ECHO_REPLY)[1], b"hello")
        bridge.exchange(uv.Header(uv.EOS, 9), expected=uv.ACK)
        with self.assertRaisesRegex(uv.ProtocolError, "errno=74"):
            uv.Bridge(FakeUSB(response(uv.ERROR, flags=74))).hello()

    def test_c_decoder_matches_host_and_rejects_invalid_requests(self):
        root = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as temp:
            program = Path(temp) / "protocol"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-fsanitize=address,undefined", "-I", str(root / "src/usb"),
                            str(root / "src/usb/protocol.c"), str(root / "tests/usb_protocol.c"),
                            "-o", str(program)], check=True)
            good = uv.Header(uv.FRAME, 1, 640, 480, 1280, uv.INPUT_BYTES).encode()
            subprocess.run([str(program)], input=good, check=True)
            subprocess.run([str(program)], input=uv.Header(uv.CAPTURE, 1).encode(), check=True)
            for malformed in [uv.Header(uv.CAPTURE, 1, length=1).encode(),
                              uv.Header(uv.FRAME, 1, 640, 480, 1280, 0xffffffff).encode(),
                              uv.Header(uv.ECHO, length=16385).encode(),
                              uv.Header(uv.HELLO, length=1).encode(),
                              uv.Header(uv.HELLO, flags=1).encode(),
                              b"BAD!" + good[4:]]:
                result = subprocess.run([str(program)], input=malformed)
                self.assertEqual(result.returncode, 2)


if __name__ == "__main__":
    unittest.main()
