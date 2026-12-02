# Native USB reference-video bridge

The optional USB build replaces camera input and physical LCD scanout. The Mac
sends RGB565 frames to the real mpipe source; the existing tee, U85 face
detector, pixelation and overlay process each frame. The USB sink sends the
complete 480x800 composed panel back to the Mac, including the status text.
Camera/LCD remains the default build.

This is a custom bidirectional USB bulk interface using Zephyr's new USB device
stack and a Python/PyUSB host application. It does not enumerate as a UVC
webcam. This fixed host-to-host route uses `FACE_USB`. For a live camera
feed to the host, use the [runtime build's usb-camera route](runtime-modes.md).
See the [mode table](../README.md#select-the-operating-mode).

```text
Mac / FFmpeg -> USB bulk OUT -> mpipe source -> tee
                                                +-> queue -> ExecuTorch/U85
                                                +-> queue -> pixelation -> overlay
                                                                       |
Mac viewer / MP4 <- USB bulk IN <-------------------------------- USB sink
```

The [SVG software-block diagram](images/usb-mpipe-face-pipeline.svg) identifies
the host tools, USB stack/driver, mpipe elements and inference/rendering split.

## Prepare and build

Install FFmpeg (including ffprobe), libusb and the Python dependencies. Use the
normal Zephyr/exporter environments from [setup](setup.md). On macOS:

```sh
brew install ffmpeg libusb
python -m pip install -r config/usb-host-requirements.txt
python scripts/prepare_usb_video.py
sh scripts/build_usb.sh
```

The preparation script downloads [NASA's Kelsey Young interview](https://svs.gsfc.nasa.gov/14934/)
and extracts 00:20–00:30: one upright speaker, 50 frames at 5 FPS, no audio.
The 16:9 picture is scaled to 640x360 and padded to 640x480, preserving aspect
ratio. Credit: NASA's Goddard Space Flight Center. See the
[NASA media usage guidelines](https://www.nasa.gov/nasa-brand-center/images-and-media/).
Source, MP4, raw RGB565 and provenance/hash manifest are under `.cache/usb-video/`.
None of the media is checked into Git.

`scripts/build_usb.sh` selects `config/usb.conf`, `boards/usb.overlay` and
`build-usb/`. It uses the existing model exports, INI and runtime pairing;
no export or upstream source update is required. The vendored
[APSS USB driver](../drivers/alif_usb/README.md) supplies DWC3 support missing
from the pinned upstream baseline. The USB build omits camera and display
drivers and their additional framebuffers.

Preserve the current matching ELF, model and boot package **before** rebuilding
or deploying. Package with `BUILD_DIR="$PWD/build-usb"` and the explicit vendor
inputs in [hardware](hardware.md). Review the resulting manifest and require
three successful MRAM readbacks before running the physical reset command.
Programming and reset must run sequentially. Use **Alif E8 APSS with USB
mpipe gdb attach** with this image's `build-usb/zephyr/zephyr.elf`.

## Run

For debugging, open this `app` directory as the VS Code workspace and select
**Alif E8 APSS with USB mpipe gdb attach**. Opening a source file from this directory
inside the older `yolo26` workspace does not change its launch configuration.
The USB launch loads `build-usb/zephyr/zephyr.elf` and pauses initially by design;
press Continue to run. A different ELF can label normal idle code as a fault:
see [Check for an ELF mismatch](hardware.md#check-for-an-elf-mismatch).

Connect the board's **native USB device connector** to the Mac with a data cable.
The PRG USB / J-Link virtual COM port does not carry video. Retain the usual
board power/debug cable as needed. The laboratory descriptors default to
Zephyr's sample VID/PID `2fe3:0009`; set `CONFIG_FACE_USB_VID/PID` and matching
host options when using assigned product identifiers.

```sh
python scripts/usb_video.py loopback
python scripts/usb_video.py play
# Without a GUI:
python scripts/usb_video.py play --headless
```

The viewer shows only returned, processed frames. Press Q to stop early.
`--input`, `--output`, `--fps`, `--timeout`, `--vid`, `--pid`, `--serial` and
`--libusb` are configurable (`--help` shows placement). The default input is the
prepared `.cache/usb-video/faces-10s.rgb565`. Results go under
`.cache/usb-video/result/`: `processed.rgb565`, `processed.mp4`, `frames.jsonl`
and `summary.json`. The output MP4 has 50 frames at 5 FPS and lasts ten seconds;
processing all frames may take longer than ten seconds.

The host sends one frame and waits for its result before sending another.
Inference and pixelation use the same frame ID. USB mode disables the camera's
500 ms age cutoff and waits cancelably for that frame's inference; debugger
halts do not turn otherwise valid frames into blank waiting screens. The host
allows 120 seconds per frame by default. On a transport/protocol error it
deconfigures the USB interface; reconnect/relaunch starts with a fresh HELLO.

The firmware allows an idle connection to wait for the next request. Once a
request starts, its header and payload share a ten-second deadline. Replies
have their own ten-second deadline. If a transfer times out on the standalone
USB build, reset the board and restart the host command.
READY/PAUSED cancels an incomplete transfer; restart host playback afterward.

## Manual restart and replay

These steps use an already deployed USB image and prepared reference video.
For first-time setup, follow [Prepare and build](#prepare-and-build) and
[hardware deployment](hardware.md). Rebuilding or changing an attach launch
alone does not change the image in flash.

1. Connect the PRG/J-Link cable and a data cable from the native USB device
   connector to the host. Stop a previous playback script and any active
   debugger session before resetting.
2. Open a terminal in this repository's `app` folder. Activate the host
   environment containing PyUSB, NumPy and OpenCV. Set `HOST_VENV` to its
   explicit installation path:

   ```sh
   . "$HOST_VENV/bin/activate"
   ```

3. If a clean board restart is needed, set `JLINK_EXE` and `JLINK_SERIAL` as
   described in [hardware](hardware.md#deploy-only-when-requested), then pulse
   the physical reset pin with the checked-in script:

   ```sh
   "$JLINK_EXE" -device AE822FA0E5597LS0_A32_0 -if SWD -speed 1000 \
     -SelectEmuBySN "$JLINK_SERIAL" -ExitOnError 1 \
     -CommandFile debug/reset-pin.jlink
   ```

   Allow about two seconds for startup. This command restarts the existing
   firmware; it does not reflash it. Ordinary replay can skip this step.
4. Check communication:

   ```sh
   python scripts/usb_video.py loopback
   ```

   Expect `PASS: 100 CRC-checked loops` with a 512-byte bulk packet size for
   the validated high-speed connection.
5. Process and record the reference into a new directory:

   ```sh
   usb_run_dir=".cache/usb-video/run-$(date +%Y%m%d-%H%M%S)"
   python scripts/usb_video.py play --output "$usb_run_dir"
   ```

   The Mac viewer shows returned pixelated faces and yellow confidence boxes.
   Expect progress through `frame 50/50`. The validated run took about 23
   seconds; the resulting file plays for ten seconds. Add `--headless` to
   skip the live window. `--fps` sets the saved movie's playback rate; it does
   not pace USB input or guarantee real-time processing.
6. Open the saved recording on macOS:

   ```sh
   open "$usb_run_dir/processed.mp4"
   ```

   Repeat step 5 to replay. Each new output directory preserves earlier results.

If the host finds zero devices, check the native USB data cable and which
firmware is flashed. If the interface is busy, close the other playback
application. After an interrupted session, rerun loopback/playback; use step 3
if the board needs recovery. For debugger inspection, use this `app` workspace
and **Alif E8 APSS with USB mpipe gdb attach**, then Continue after the initial halt.
See [Check for an ELF mismatch](hardware.md#check-for-an-elf-mismatch) if source
locations unexpectedly point to a fault handler.

## Protocol v1

Each message has a 32-byte little-endian header (`<4sHHIHHIIII`): magic `E8VP`,
version 1, type, sequence, width, height, stride, payload byte count, CRC32 and
flags. CRC32 is IEEE/zlib over the payload. Each transfer chunk is at most
4096 bytes; complete frames use external buffers and 32-bit lengths, never
`net_buf.len`. There is one frame in flight, no leaky queue or dropped frames.

| Type | Direction and meaning |
| --- | --- |
| HELLO=1 / CAPS=2 | Start a session. CAPS describes 640x480/stride1280 and a 16-byte payload of four uint32 values: output width480, height800, RGB565LE format1, chunk4096. |
| FRAME=3 / RESULT=4 | Input is exactly 614400 bytes. Result is exactly 768000 bytes, 480x800/stride960, matching sequence; result flags contain the detected face count. Frame sequences start at 1 and increase by 1. |
| EOS=5 / ACK=6 | Finish after the final result; no payload. |
| ERROR=7 | No payload; flags contain positive errno. |
| ECHO=8 / ECHO_REPLY=9 | CRC-checked transport test, 1–16384 bytes, identical sequence and payload. |

Requests other than FRAME have zero geometry; request flags are zero. HELLO
and EOS have no payload/CRC. CAPS, RESULT and ECHO_REPLY payload CRCs are
checked by the host. An invalid header/length stops reception until USB is
deconfigured/reconnected: blindly draining an untrusted oversized length would
lose framing. A complete bad-CRC frame is rejected before inference and closes
the logical session; a new HELLO can restart it. A framebuffer stays owned by
the sink until USB transfer completion, then its raw frame reference is released.

## Validation

Run host protocol tests without board access:

```sh
python -m unittest discover -s tests -p test_usb_video.py -v
# Explicit hardware test, only with the USB image already deployed:
python tests/usb_hardware.py
```

They cover partial reads/writes of full frames, CRC and sequence errors,
oversized lengths, truncated/disconnected transfers, handshake/EOS and device
errors. The firmware's C header parser is cross-checked against Python with
address/undefined-behavior sanitizers. In the original standalone USB hardware
test, CRC loopback and all 50 reference frame results passed in sequence.
The run took about 23 seconds. For a new deployment, verify loopback, all 50
results, and the rendered panel. Record the firmware and model hashes with the
results.

At 5 FPS, input plus full-panel output requires 6.912 MB/s payload aggregate;
USB IN/OUT share the bus. Report measured processing FPS, transfer throughput,
roundtrip latency and CPU load separately from the existing detector wall time.
The reference test guarantees ordered processing, not a real-time frame rate.
