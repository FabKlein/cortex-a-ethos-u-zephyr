# Cortex-M55 RTSS-HP

The DK-E8 RTSS-HP build uses the same face model, mpipe graph, and runtime
commands as the [APSS runtime build](runtime-modes.md). It runs on the 400 MHz
Cortex-M55 and uses the shared Ethos-U85 (NPU_HG). The CPU uses
SRAM0 for its working data. Display, capture, USB DMA, and the NPU arena
share non-cacheable SRAM1. The console stays on UART2 at 115200 8N1 so the same
PRG cable and SW4 UART2 setting work for either demo.

## Build

Use the workspace and model export from [setup](setup.md).

```sh
sh scripts/build_rtss_hp.sh
```

The board target is `ensemble_e8_dk/ae822fa0e5597ls0/rtss_hp` and the outputs are
`build-rtss-hp/zephyr/zephyr.elf` and `build-rtss-hp/zephyr/zephyr.bin`.

## AppKit-E8 RTSS-HP CI artifact

The AppKit uses the `ensemble_e8_ak/ae822fa0e5597bs0/rtss_hp` board target
and UART4 for the console. The `alif-e8-appkit-rtss-hp-firmware` artifact
contains `zephyr.elf`, `zephyr.bin`, and the Kconfig snapshot `zephyr.config`.
Extract these files into the `zephyr/` subdirectory of the build directory
passed to `prepare_boot.sh`. Use a known-good AppKit boot configuration and
the matching Alif Security Toolkit device inputs when packaging for boot.

## Package and switch the board to RTSS-HP

The two demos use the same MRAM application slot and share camera, LCD, and
USB peripherals. Install one boot package at a time. Save the deployed APSS
package, ELF, and model export before switching.

```sh
export ALIF_SECURITY_TOOLKIT=/absolute/path/to/alif-security-toolkit
export ALIF_BOOT_CONFIG=/absolute/path/to/known-good/apss-package/boot-config.json
export BUILD_DIR="$PWD/build-rtss-hp"
sh scripts/prepare_boot.sh --target rtss-hp
```

The tool copies the device configuration and HP signing policy from the
supplied boot JSON. It generates a package that boots M55_HP directly from
MRAM at `0x80100000`. Review the generated manifest, boot configuration, and
J-Link script. Follow the [programming command in the hardware guide](hardware.md#deploy-only-when-requested)
with this build directory and require two successful readbacks, one for Zephyr
and one for the ATOC. For reset, use the same reset-pin script with the
`AE822FA0E5597LS0_M55_HP` device. Restore the saved APSS package to switch back.

The UART banner identifies `RTSS-HP`. Check for `face fixture: ... PASS`,
`mpipe mode lcd result=0`, and advancing LCD and U85 frame counters before
trying USB camera or SDS.

## Debug

With RTSS-HP firmware flashed, select **Alif E8 RTSS-HP mpipe GDB attach** in
VS Code. It loads symbols from `build-rtss-hp/zephyr/zephyr.elf` and uses
the Cortex-M55 register description supplied by J-Link. It attaches to the
existing firmware and initially pauses execution. Press Continue to resume
the demo. The debugger paths and probe serial use the same
[workspace settings](hardware.md#attach-the-matching-elf) as APSS.

For CPU profiling, see [recording and extracting a Zephyr perf capture](rtss-hp-perf.md).

## DMA crop experiment

```sh
sh scripts/build_rtss_hp_dma_crop.sh
```

For packaging and programming, use `build-rtss-hp-dma-crop` as the build
directory with the RTSS-HP procedure above. Select **Alif E8 RTSS-HP DMA crop
GDB attach** in VS Code to load the matching ELF.

[![LCD data path on A32 and M55, showing DMA transfers, SRAM buffers, and M55 DTCM](images/lcd-data-path.svg)](images/lcd-data-path.svg)

DMA1 channel 0 skips the unused columns when it copies each camera row. It
writes through the HP DTCM global alias at `0x50800000`. The M55 reads the
crop through its local DTCM mapping. The firmware checks the first packed
crop against all 480 source rows. In LCD mode the source returns the raw
buffer immediately after this copy and prepares the resized image and its
RGB model input in one of three SRAM0 slots. The LCD
and detector share ownership of that prepared frame. The LCD graph negotiates
416 × 416 RGB565 on its pads. The M55 resize uses eight RGB565 pixels per
vector when the compiler advertises integer MVE through `__ARM_FEATURE_MVE`.
The [A32 performance build](runtime-modes.md#build-and-connect) uses Neon to
resize directly from the strided camera buffer in SRAM1.

The source runs below the inference and preview workers. It can resize and
convert frame N+1 while the detector waits for U85 to finish frame N. The
detector still quantizes and submits one input per invocation. This build
reserves 450 KiB of DTCM for the packed crop. The debugger counters
`lcd_raw_returned` and `lcd_prepared_during_inference` track early buffer
returns and frames prepared while the detector is in flight.

In LCD mode the camera driver keeps the same capture buffer and immediately
rearms it when a snapshot completes less than 60 ms after the last delivered
frame. The sensor's roughly 40 ms period gives the preview one frame every
80 ms. USB and SDS use their existing frame admission paths.

Before arming a paced RGB565 capture, the driver marks 13 rows in the raw
buffer. If a marker remains after CPI signals completion, the driver retries
with the same buffer. This samples the camera's writes and can hold the
previous frame for an extra sensor period.

Normal LCD frames clear just the changing status area. A waiting frame
clears the full buffer. In the LCD copy comparison, CPU and DMA row copies
took about 0.53 ms and 0.46 ms respectively, including the DMA cache clean.
The full framebuffer clear took about 1.08 ms on the M55.

Face pixelation uses Helium to sum and fill RGB565 blocks when integer MVE
is available. Predicated loads and stores handle clipped blocks at the
right edge. The DK-E8 measured a median of 0.32 ms per face region with
Helium and 1.47 ms with the scalar kernel over 32 paired samples.

The default LCD path uses CPU row copies. Pass `-DCONFIG_FACE_DMA_LCD=y` to
the build script to compare it with DMA1 channel 0. The preview worker cleans the
resized RGB565 buffer in SRAM0, then DMA1 copies it into the panel viewport
in SRAM1. The firmware checks all rows of the first DMA copy before scanout.

### 20 FPS LCD configuration

```sh
sh scripts/build_rtss_hp_dma_crop.sh -DCONFIG_FACE_CAMERA_20FPS=y
```

This sets a 50 ms MT9M114 sensor period and lets the LCD accept every
complete snapshot. Inspect `sensor_vsync_period_us`, `incomplete_snapshots`
and `face_status.display_fps_milli` to compare sensor sync with delivered
preview. On the DK-E8 this configuration delivered about 20 LCD FPS once
the source could return the raw buffer before resize and prepare the next
frame during inference. Use
`-DCONFIG_FACE_CAMERA_20FPS=n` to rebuild with the original pacing.
