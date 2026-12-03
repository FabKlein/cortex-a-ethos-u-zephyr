# Alif E8 APSS mpipe demo

The Alif DK-E8 Cortex-A32 runs Zephyr mpipe and uses the Ethos-U85 to detect
faces. The pipeline pixelates detected faces and adds boxes and confidence
labels. Build the runtime image once to use all three demo routes.

Zephyr 4.5 introduced the experimental multimedia pipeline subsystem and
showcased it with a smart camera demo that branches video for detection,
pixelation, and overlays. See the [Zephyr 4.5 mpipe demo](https://www.zephyrproject.org/zephyr-rtos-4-5-now-available-two-new-architectures-multimedia-pipelines-sboms-and-more/#zp45-mpipe).

## Quickstart

1. Set up your [Zephyr workspace and model exporter](docs/setup.md). The tested
   configuration uses Zephyr v4.5.0, the E8 APSS patch, and a matching
   ExecuTorch exporter and runtime. The board target is
   `ensemble_e8_dk/ae822fa0e5597ls0/apss`.
2. From this application directory, export the face model and build:

   ```sh
   sh scripts/export_face.sh
   sh scripts/build_dynamic.sh
   ```

3. Set `BUILD_DIR="$PWD/build-dynamic"` and follow the [boot and flash steps](docs/hardware.md)
   with your Alif Security Toolkit, BL32, and board boot JSON. On reset, look
   for `face fixture: ... PASS` on UART and a moving preview on the LCD.
4. Connect the PRG/J-Link cable for the UART shell at **115200 8N1**. Connect
   the board's native USB device port for either host route. Type one command
   at a time and wait for `mpipe mode ... result=0`.

| UART command | What to do next |
| --- | --- |
| `face mode lcd` | View the processed live camera feed on the LCD. This is the boot default. |
| `face mode usb-camera` | Run the [Python live viewer or recorder](docs/runtime-modes.md#view-and-record-the-live-camera) over native USB. |
| `face mode sds` | Open `config/sds/e8.sdsio.yml` in the [Arm SDS extension](docs/sds.md) and use Record or Play. |
| `face mode off` | Stop the graph and disconnect the native USB data interface. |
| `face status` | Check the active route, streaming state, and last error. |

Close the Python viewer or stop SDS and disconnect its monitor before changing
routes. The USB device re-enumerates when the protocol changes.

## Select the operating mode

| Firmware | Build command | ELF |
| --- | --- | --- |
| [Runtime routes](docs/runtime-modes.md) | `sh scripts/build_dynamic.sh` | `build-dynamic/zephyr/zephyr.elf` |
| [Camera and LCD](docs/mpipe.md) | `sh scripts/build.sh` | `build/zephyr/zephyr.elf` |
| [Python USB reference playback](docs/usb-video.md) | `sh scripts/build_usb.sh` | `build-usb/zephyr/zephyr.elf` |
| [Standalone SDS](docs/sds.md) | `sh scripts/build_sds.sh` | `build-sds/zephyr/zephyr.elf` |

The APSS VS Code launch uses the runtime build's ELF for all its routes.
See [debug setup](docs/hardware.md#attach-the-matching-elf) for standalone builds
and the [firmware-to-host SDS diagrams](docs/sds.md#firmware-and-host-data-flow).

The same runtime demo can also be built for the DK-E8's
[Cortex-M55 RTSS-HP core](docs/rtss-hp.md). The optional
[A32](docs/runtime-modes.md#build-and-connect) and
[M55](docs/rtss-hp.md#20-fps-lcd-configuration) LCD builds reached about
20 FPS on the board. The [data path diagram](docs/images/lcd-data-path.svg)
shows the buffer ownership and memory layout on both cores.

## Licensing

- **Application source.** Files marked `Apache-2.0` use the [Apache License,
  Version 2.0](LICENSE). Retain the applicable copyright, attribution and
  upstream NOTICE text when redistributing those files. Mark modifications to
  upstream files.
- **Alif camera sensor content.** The MT9M114 tables and sensor patch payloads
  in [mt9m114_pack.h](drivers/alif_media/mt9m114_pack.h) use the
  [Alif Semiconductor Software License Agreement](drivers/alif_media/licenses/Alif-Semiconductor.txt).
  [mt9m114.c](drivers/alif_media/mt9m114.c) is marked
  `Apache-2.0 AND LicenseRef-Alif-Semiconductor`. The Alif agreement restricts
  use to Alif devices and sets conditions for redistribution. See the
  [media driver notes](drivers/alif_media/README.md) and
  [USB driver notes](drivers/alif_usb/README.md) for source provenance.
- **Face model and exporter dependencies.** The YOLO-Face source repository
  declares GPL-3.0, and Ultralytics publishes AGPL-3.0 and Enterprise terms.
  See the [model provenance and pinned inputs](models/face/README.md),
  [YOLO-Face license](https://github.com/akanametov/yolo-face/blob/main/LICENSE),
  and [Ultralytics licensing terms](https://www.ultralytics.com/license).
  This repository provides the exporter and generates the PTE and fixture
  locally. Check the applicable terms before redistributing model weights,
  generated PTEs, or firmware that embeds the model.

## External inputs

Supply Zephyr and its modules, the SDK, and Alif boot assets separately.
Their respective licenses apply. Generated firmware, model files, and
captures are ignored.
