# Alif Vela configuration

`ensemble_vela.ini` is copied unchanged from Alif's sdk-alif:

- Repository: https://github.com/alifsemi/sdk-alif
- Revision: `ae36368fa32911d9f29a8a974b9a87206d7a046b`
- Source: `samples/modules/executorch/ensemble_vela.ini`
- SHA256: `18ade4f3797bc99d30e269315853376bb0539fa220a8f3d7dc755d8afbea61ea`

The adjacent upstream ExecuTorch sample license is retained in `LICENSE`.
Vendoring the configuration avoids requiring sdk-alif as a build module.

`scripts/export_face.sh` explicitly selects `Ethos_U85_SRAM_MRAM` and
`Shared_Sram` for the E8 U85-256 at the configuration's 400 MHz clock.
The template's model/constant data are embedded in MRAM; NPU scratch and
planned allocations use SRAM1. `Shared_Sram` places constants on AXI1 and
arena/cache on AXI0, without a dedicated region-2 cache allocation.

The previous generic `Arm/vela.ini` / `Ethos_U85_SYS_DRAM_Mid` / `Sram_Only`
export is retained only in dated baseline evidence and rollback artifacts.
