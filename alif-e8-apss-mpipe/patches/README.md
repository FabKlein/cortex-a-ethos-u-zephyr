# Required source extensions

`west.yml` pins upstream Zephyr v4.5.0 and public module commits. Run
`scripts/apply_patches.py` once in a fresh, clean workspace.

- `zephyr-4.5-apss.patch`: park secondary APSS cores before shared startup in
  uniprocessor builds; choose `neon-fp-armv8` for Cortex-A32; map Ethos-U MMIO
  and shared non-cacheable SRAM1 when the NPU is enabled. Kernel SRAM0 keeps
  the upstream cacheable mapping.
- `executorch-zephyr.patch`: select the matching codegen Python, allow A32
  XNNPACK to remain disabled, build only application-linked runtime targets,
  and reuse the Ethos-U driver target and headers provided by Zephyr.

Upstream 4.5 already masks IRQs before GIC EOI and implements a 64-bit generic
architecture timer. The old `ARM_ARCH_TIMER_64BIT_CYCLE_DIFF` option is gone.
The app declares A32 FP/NEON capabilities and enables FPU_SHARING so all
32 D registers are preserved. It uses the current Zephyr Ethos-U array-based
cache callbacks rather than overriding the previous HAL's cache API.

The ExecuTorch patch touches `zephyr/CMakeLists.txt` and
`backends/arm/CMakeLists.txt`, relative to public base
`660e854b37c83fe2841d74425358d8dc95d670d9`. Transformer, display, OSPI and
west-flash extensions are unnecessary. Keep attribution in source patches.
`git apply` leaves each source HEAD at its public base with local modifications;
record both base and patch hashes. Do not update an established working tree
in place. The prior Alif 4.1 patches remain on branch `zephyr-4.1`.
