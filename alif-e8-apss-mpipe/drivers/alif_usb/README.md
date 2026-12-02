# Alif E8 APSS DWC3 adapter

The three DWC3 source/header files and Kconfig originate from Alif's Apache-2.0
driver at [`60fc9bbef64c4705da4ba30de29b0db56ef4d872`](https://github.com/alifsemi/zephyr_alif/commit/60fc9bbef64c4705da4ba30de29b0db56ef4d872).
`provenance.json` records the original paths and SHA256 hashes, including the
original binding now installed under the application's `dts/bindings/usb/`.
The repository contains the source; an Alif fork or installed Cortex-M pack is
not a build dependency.
The adapted C sources and headers use the application's `.clang-format`;
the hashes in `provenance.json` continue to identify the original vendor files.

APSS adaptations:

- Zephyr 4.5's UDC setup/data/status request API, endpoint configuration API,
  and cancellation helpers replace the vendor fork's earlier private API.
- DEVICE_MMIO maps USB registers, PER_MST and VBAT PHY power controls.
- All hardware addresses point to identity-mapped, non-cacheable SRAM1;
  Cortex-M local/TCM alias translation is removed. EP0/EP1 have separate
  bounded DMA bounce buffers; cacheable UDC allocations never reach hardware.
- The driver enables the CGU 20 MHz clock and USB peripheral gate using
  upstream clock IDs. It removes USB PHY power masking/isolation and releases
  PHY POR, preserving the MIPI and auxiliary supply bits. The power bit names
  follow the E8 SVD shipped in Ensemble 2.0.4 (`UPHY_PWR_MASK`, `UPHY_ISO`).
- USB routes to APSS GIC SPI26 (INTID58), as recorded in Alif's
  [Linux device tree](https://github.com/alifsemi/linux_alif/blob/82828cedda88d4a698abe5bd7ea8dffe9e73eb5b/arch/arm/boot/dts/alif/ensemble/common/ensemble-ex.dtsi#L668).
  The Cortex-M USB IRQ101 does not follow the UART/common peripheral offset.
- Only EP0 plus bulk EP1 in each direction are exposed. Isochronous USB,
  suspend/power management, host mode and additional endpoints are outside
  this adapter's supported configuration.

USB DMA structures use a NOLOAD SRAM1 section and are explicitly initialized
before MMIO mapping. Most application metadata, protocol staging and inference
RGB/int8 staging remain cacheable SRAM0. The vendor driver bookkeeping shares
its small SRAM1 structure with the embedded DMA descriptors.

See [USB operation and validation](../../docs/usb-video.md).
