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
trying USB camera or SDS. For debugging, use an M55_HP launch with the
RTSS-HP ELF. The APSS launch configures an A32 register description.
