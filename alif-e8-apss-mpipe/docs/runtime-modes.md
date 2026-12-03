# Switch camera output at runtime

The optional runtime build includes the camera, LCD, and native USB. It boots
into live LCD preview. The UART shell selects one route at a time. The
standalone camera/LCD, reference-video USB, and SDS builds are also available.

## Build and connect

1. From the app directory, run `sh scripts/build_dynamic.sh` in your Zephyr
   build environment. Use `BUILD_DIR="$PWD/build-dynamic"` for packaging.
   Follow the [hardware deployment steps](hardware.md) and preserve the
   working package before flashing. The matching debugger launch is
   **Alif E8 APSS with Runtime modes mpipe gdb attach** for `build-dynamic/`.
2. Connect the camera and LCD, the PRG/J-Link cable for the UART shell, and
   the native USB cable for host video or SDS. Open the J-Link serial port
   at 115200 baud, 8N1.

For the Cortex-A32 LCD performance configuration, build with:

```sh
sh scripts/build_dynamic.sh -DCONFIG_FACE_APSS_FAST_LCD=y -DCONFIG_FACE_CAMERA_20FPS=y
```

The source uses Neon to resize the strided camera image into a private SRAM0
slot, returns the raw buffer to the camera, then prepares the RGB model
input. The detector and preview share the prepared slot. Neon also handles
face pixelation. On the DK-E8 this configuration delivered about 20 LCD FPS
with the same U85 model. Set both options to `n` to rebuild the original
runtime configuration in an existing build directory.

[![LCD data path on A32 and M55, showing DMA transfers, SRAM buffers, and M55 DTCM](images/lcd-data-path.svg)](images/lcd-data-path.svg)

## Choose a route

Type one of these commands in the Zephyr shell:

| Command | Route |
| --- | --- |
| `face mode lcd` | Live camera to the physical LCD |
| `face mode usb-camera` | Live camera to the Python viewer and MP4 recorder |
| `face mode sds` | Arm SDS Record or Play over native USB |
| `face mode off` | Stop the graph and disconnect native USB |
| `face status` | Show the active mode, streaming state, and last error |

Wait for `mpipe mode ... result=0` and check `face status` before opening a
host app. SDS mode waits for the host's Record or Play request. A change
drains the old route before starting the next. Close the Python viewer or
stop SDS and disconnect its monitor before changing modes. Switching USB
protocols disconnects and re-enumerates the device. The LCD backlight is off
while a USB mode is active. Send `face mode lcd` to restore the LCD preview.

## View and record the live camera

In `usb-camera` mode the USB product is **E8 mpipe video bridge**, using the
same VID/PID as the standalone E8VP build. On the host, install FFmpeg, libusb
and the [Python USB dependencies](usb-video.md#prepare-and-build). Activate that
environment and run from the application directory:

```sh
python scripts/usb_video.py loopback
python scripts/usb_video.py preview
```

Preview continuously displays the returned panel. Press **Q**, close the
viewer, or use **Ctrl+C** in the terminal to stop. To save a recording instead:

```sh
python scripts/usb_video.py capture --frames 50
```

The board processes a camera frame for each request and returns the composed
panel. Press **Q** in the viewer to finish early and save completed frames.
The default output is a fresh `.cache/usb-video/camera-<timestamp>/` directory
with `processed.mp4`, raw rendered panels, and a frame journal. Add
`--headless` for recording without the viewer. By default the MP4 uses the
measured average rate. Use `--fps` to override the MP4 playback rate.

In `sds` mode the product is **SDSIO-Client**. Connect the Arm SDS monitor and
follow the [SDS runbook](sds.md). After returning to this mode, reconnect the
monitor before starting another run. The runtime build uses a separate SDS
product ID (`0x000a` by default) so USB hosts can distinguish the protocols.

## Validation

The combined image reuses two camera buffers, the LCD's two panels, and the
same USB DMA buffers for either host protocol. In a USB mode it renders into
the panel that the LCD controller released at its last completed swap.

On the board, verify the LCD preview at boot. Switch to `usb-camera`, check
CRC loopback and a 50-frame live capture, then switch back and confirm that
LCD preview resumes. Switch to `sds` and run the 50-frame reference playback
and a live Record/Stop session. Repeat a switch during a capture and check
that both routes recover after USB cable removal. Check that the UART status
and frame release counts advance and benchmark processing rate separately
from the MP4 playback rate.
