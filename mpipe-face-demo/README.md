# Zephyr mpipe face pixelation demo

The shared [application](app/README.md) uses ExecuTorch and Ethos-U85 to
detect faces and combine the resulting boxes with the source frames in mpipe.

| Platform | Build entry point |
| --- | --- |
| Alif Ensemble E8 APSS | `sh platforms/alif-e8-apss/build.sh` |
| Alif Ensemble E8 RTSS-HP | `sh platforms/alif-e8-rtss-hp/build.sh` |
| Corstone-1000-A320 FVP | `sh platforms/fvp-corstone1000-a320/build.sh` |
| Corstone-320 FVP | `sh platforms/fvp-corstone320/build.sh` |

Run these entry points from the demo directory after following the
[pinned workspace setup](app/docs/setup.md). The Alif builds select the
existing runtime LCD, USB camera and SDS modes. See the [app guide](app/README.md)
for the fixed-mode builds, model export and hardware instructions.

## Corstone FVP Ethernet replay

Follow the [workspace setup](app/docs/setup.md) and use the matching
ExecuTorch exporter. Export the shared FVP model once for both FVP targets.

```sh
sh app/scripts/export_face.sh --profile fvp
```

Set `ARMFVP_BIN_PATH` to the directory containing the selected simulator.
Use `ALIF_WORKSPACE` to select a west workspace when building from another
checkout, and `BUILD_DIR` to override the platform's build directory.

- **Corstone-1000-A320** uses `platforms/fvp-corstone1000-a320/build.sh`.
  Apply [the Ethos-U MMU backport](platforms/fvp-corstone1000-a320/zephyr-fvp-ethos-u-mmu.patch)
  to the pinned Zephyr checkout if needed. Install the Arm and AArch64 Zephyr
  SDK toolchains, `sgdisk`, and the TF-M/MCUboot Python dependencies
  (`cryptography intelhex cbor2 click jinja2 libclang pyhsslms`). Sysbuild
  packages TF-M, TF-A and Zephyr into the FVP boot image.
- **Corstone-320** uses `platforms/fvp-corstone320/build.sh`. The launcher
  loads the Zephyr ELF directly and selects the modeled LAN91C111 controller.
  This FVP configuration uses a long PHY polling interval and periodic
  SysTick for the simulated fixed link.

Both FVPs use longer SDS guest-time deadlines to accommodate the difference
between simulated time and host TCP transfer time. The replay script enforces
a host wall-time deadline.

Run the same three-frame check on either build. The script uses
`sdsio-server`, `sds-check` and FFmpeg on PATH. It selects a host loopback
port automatically and writes the aligned SDS streams, logs and panel MP4.

```sh
platform=fvp-corstone320
sh "platforms/$platform/build.sh"
python3 scripts/replay_fvp.py --platform "$platform" \
  --build "$ALIF_WORKSPACE/build-$platform" \
  --reference /path/to/Input.reference.0.sds --output /path/to/new-output
```

## GitHub Actions

The Alif build uploads `zephyr.elf` and `zephyr.bin` in two archives,
`alif-e8-apss-firmware` and `alif-e8-rtss-hp-firmware`.

The firmware workflow builds Alif APSS and RTSS-HP and both Corstone FVP
variants. Both FVP jobs use stock SDS 3.1.0 to play three NASA frames and
record Panel, Detections, and Metrics over Ethernet.

- Corstone-320 downloads the built Zephyr ELF and runs the simulator from
  Zephyr's published CI container.
- Corstone-1000-A320 downloads the sysbuild boot images and generated launch
  configuration. It verifies the SHA-256 of Arm's public 11.31 A320 simulator
  archive and boots the copied images on the replay runner.

A replay passes when the target and server close the session cleanly, all
three streams pass SDS Check, and records align at 0, 200, and 400 ms. Each
frame must contain one face, a positive detector time, and a finite box inside
the 416 × 416 input. Confidence must be at least 0.65 and intersection over
union must be at least 0.75 against the [reference boxes](scripts/fixtures/nasa-face-boxes.json)
from the validated NASA replay. The host logs each frame's confidence and
overlap, and CI uploads the recordings, panel MP4, and logs.

Add `--expected-detections scripts/fixtures/nasa-face-boxes.json` to the local
replay command above to apply the same position check.
