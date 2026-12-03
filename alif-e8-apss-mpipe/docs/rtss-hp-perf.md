# Profile the RTSS-HP demo

Build a separate image with Zephyr's Cortex-M perf sampler. Flash it with the
[RTSS-HP procedure](rtss-hp.md#package-and-switch-the-board-to-rtss-hp) and
`BUILD_DIR="$PWD/build-rtss-hp-perf"`. Keep the normal RTSS-HP package for
restoring the board after profiling.

```sh
sh scripts/build_rtss_hp_perf.sh
```

Boot in LCD mode and leave the target running. The profiling build starts one
eight-second capture once the pipeline is processing live frames. Its requested
sample rate is 149 Hz. Wait for `Perf done!`. To repeat, run `perf clear` and
`perf record 8000 149` in the UART shell. The shell only needs to carry these
short commands and status messages.

Attach with the [RTSS-HP debug launch](rtss-hp.md#debug), using the profiling
ELF in both `program` and `-file-exec-and-symbols`. Pause after the capture ends.
Enter these commands in the VS Code Debug Console. Use an absolute host path
for the output file.

```text
-exec p perf_data.idx
-exec p perf_data.buf_full
-exec p perf_data.stats.samples[0]
-exec set $perf_begin = &perf_data.buf[0]
-exec set $perf_end = $perf_begin + perf_data.idx
-exec dump binary memory /absolute/path/perf.bin $perf_begin $perf_end
```

The byte count should be four times `perf_data.idx`. Use the exact ELF that was
flashed. The decoder checks record lengths and resolves Thumb addresses. Its
sample count should match `perf_data.stats.samples[0]`. Resume the target
after the dump.

```sh
python3 scripts/collapse_rtss_hp_perf.py perf.bin build-rtss-hp-perf/zephyr/zephyr.elf \
  --addr2line /absolute/path/to/arm-zephyr-eabi-addr2line > perf.folded
perl /path/to/FlameGraph/flamegraph.pl perf.folded > perf.svg
```

The horizontal widths show sampled time across the run. Use the leaf
percentages printed by the decoder to identify where the CPU was executing.
Idle and wait stacks help distinguish unavailable frames from CPU work. The
demo's detector timer includes quantization, inference, and box decoding. It
excludes the preceding camera crop and the separate render branch.
