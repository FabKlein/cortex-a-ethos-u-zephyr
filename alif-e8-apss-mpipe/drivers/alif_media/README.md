# Alif media drivers for APSS / Zephyr 4.5

The original Apache-2.0 Zephyr driver inputs come from `alifsemi/zephyr_alif` commit
`97fddffd316f63f9325545ec5c3dfc9a5034d831`. `provenance.json` records original
paths and SHA256 hashes; these hashes describe input files before port changes.
No installed Cortex-M pack or local vendor worktree is required to build.

The port replaces the old video endpoint API with Zephyr 4.5 buffer types and
native driver helpers. It omits the old gain/exposure/private camera-switch
controls until they are implemented using the new control framework. Capture
uses MT9M114 MIPI RGB565 at 640x480 over one lane, with a separate compatible
to avoid duplicate upstream bindings/device registration. Upstream includes
an MT9M114 driver, but not the complete Alif capture/CSI/PHY pipeline.
Register writes are contiguous address/payload messages and never mutate
constant tables. Sensor command polling has bounded waits.
Register reads use the pack's STOP-separated pointer write and data read.
Hardware/software reset timing and the complete VGA initialization follow
Ensemble 2.2.1. `mt9m114_pack.h` contains the VGA tables and both sensor patch
payloads under **Alif's software license**, retained in
`licenses/Alif-Semiconductor.txt`; these inputs are not Apache-2.0.
`provenance.json` records the pack file and license hashes. Only 640x480 RGB565
is advertised, with the pack's 320 MHz CSI frequency parameter.
Bayer8 names follow the upstream S-prefixed formats; obsolete RAW6/7 modes are
removed. APSS uses global SRAM addresses instead of M55 TCM translation.

`media_clock.c` delegates clock gates and source selection to the upstream Alif
clock driver and supplements its missing CDC/CSI pixel-divider operations.
The sensor XVCLK is 20 MHz. CDC framebuffers use the non-cacheable SRAM1 section,
and all MMIO is mapped through Zephyr's DEVICE_MMIO APIs.
CDC initialization clears every enabled layer's entire framebuffer before
controller setup. These buffers are NOLOAD and are not zeroed by C startup;
partial preview writes otherwise expose retained SRAM in the unused borders.
Framebuffer swaps now request the CDC hardware's vertical-blank shadow reload.
The register-reload interrupt updates the software front pointer and releases
the old buffer only after the VBR request has completed. `cdc200_wait_vsync`
waits for that completion; it does not acknowledge the request early at a line
interrupt. See the [mpipe graph and framebuffer ownership](../../docs/mpipe.md#graph-and-ownership).
The clock adapter also maps VBAT PWR_CTRL (0x1a609008): enable supply override
bits 12/13, wait 10 us, clear MIPI power/isolation bits 0/1/4/5/8/9, wait 10 us,
and check readback. Preserve all unrelated bits. The public Alif APSS Linux
PHY source is a register reference, recorded in provenance.json; no Linux code
is imported and the reference checkout is not a build dependency.

E8 requires VIDEO_ALIF_CAM_EXTENDED so CPI's AXI memory-output enable is set.
Program the current DMA address after each snapshot reset. When input buffers
run out, retain the requested sensor stream and rearm CPI when a buffer returns;
the queue/current-buffer handoff uses a spinlock, without sleeping under it.

The board wiring and timing facts are checked against Alif Ensemble pack 2.2.1,
DevKit-e8 board_defs.h and its M55_HP RTE_Device.h, plus SCHEM00010 sheets 9–10.
The pack includes ARX3A0 among several enabled sensor drivers and selects
ILI9806E variant E43GB-MW405. The user identified AP-Vision MT9M114-105 on J16; ARX3A0 was the initial
incorrect assumption and its unused driver was removed.
Bottom J16 / RX PHY0 is required for simultaneous LCD output; top J22 shares
the display's TX PHY.

The initial 6 November test confirmed chip ID 0x2481 and successful sensor initialization with both patches
after holding unused GT911 touch in reset on P6.5 to resolve its 0x5d collision.
A later test resolved RX stop-state and TX PLL timeouts. Sensor-generated colour bars reach capture
memory. The user confirmed the normal camera image on the LCD after lighting
the previously dark scene. Full power-off/on startup remains unvalidated.
