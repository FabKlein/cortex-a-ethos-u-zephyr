# Setup and build

Use Git, Python 3.12 or 3.13, a C/C++ host toolchain, CMake, Ninja, west and
Zephyr SDK 1.0.1 with its `arm-zephyr-eabi` toolchain. Install your platform's
Zephyr and ExecuTorch host prerequisites, including the devicetree compiler
(`dtc`), `gperf` and a host compiler (Xcode Command Line Tools on macOS or
GCC/G++ on Linux). Use `python3.12` in the commands if that is your available
supported Python.

## Use your own Zephyr workspace

Choose a Zephyr tree with E8 APSS and the mpipe, video, and USB device APIs
used by this app. The tested baseline is upstream v4.5.0 at `41d10b59`.
Compare your tree against [the A32 patch](../patches/README.md) and carry the
changes that are missing. The patch helper below checks the exact pinned
revisions before applying anything.

Activate your Zephyr build environment and set `ALIF_WORKSPACE` to its west
root. The build wrappers expect `zephyr/`, `modules/hal/cmsis`,
`modules/hal/cmsis_6`, and `modules/hal/ethos_u` under that root. They default
to `modules/lib/executorch` for ExecuTorch. Set `EXECUTORCH_SOURCE` when your
runtime lives elsewhere. Keep the ExecuTorch Zephyr integration patch or
equivalent changes in that checkout, and use the same source for the exporter.

## Reproduce the pinned workspace

If you want to compare with the tested tree, start from this application
directory and create a separate workspace. Run the commands below in a
shell with `python3.13` available.

```sh
demo_source="$(cd .. && pwd -P)"
mkdir "$HOME/e8-mpipe-workspace"
cd "$HOME/e8-mpipe-workspace"
cp -R "$demo_source" mpipe-face-demo
python3.13 -m venv .venv-zephyr
. .venv-zephyr/bin/activate
python -m pip install west==1.5.0 cmake==3.31.10 ninja pyelftools pyyaml
west init -l mpipe-face-demo
west update
python mpipe-face-demo/app/scripts/apply_patches.py .
python -m pip install -r zephyr/scripts/requirements-base.txt
west sdk install --version 1.0.1 --install-dir "$PWD/zephyr-sdk-1.0.1" \
  --gnu-toolchains arm-zephyr-eabi
export ALIF_WORKSPACE="$PWD"
export ZEPHYR_SDK_INSTALL_DIR="$PWD/zephyr-sdk-1.0.1"
```

If the SDK installer reuses an installation, set `ZEPHYR_SDK_INSTALL_DIR` to
the path it reports. The app copy is the west manifest. You can also build
directly from the original handoff checkout by setting `ALIF_WORKSPACE` to
the workspace you just created. Run the remaining steps from the app you
intend to build, for example `cd "$ALIF_WORKSPACE/mpipe-face-demo/app"`.

`west.yml` pins public source commits and ExecuTorch submodules. The patch
helper checks both source repositories are clean and at their expected bases
before modifying either. It is a one-time operation on a new workspace; later
updates require deliberately restoring/rebasing patches. See [patch scope](../patches/README.md).

## Matching exporter environment

Install the host package **from the same ExecuTorch checkout** that builds the
firmware. This source identifies as 1.5.0; an unrelated v1.4 wheel is incompatible.
Use a separate environment to keep host ML packages out of Zephyr's tooling.
Run the following from the application directory with the Zephyr environment active.

```sh
app_source="$PWD"
zephyr_env="$VIRTUAL_ENV"
et_source="${EXECUTORCH_SOURCE:-$ALIF_WORKSPACE/modules/lib/executorch}"
python3.13 -m venv "$ALIF_WORKSPACE/.venv-et"
. "$ALIF_WORKSPACE/.venv-et/bin/activate"
cd "$et_source"
./install_executorch.sh --editable --optional-dependency ethos_u
python -m executorch.backends.arm.scripts.aot_arm_compiler --help
export ET_PYTHON="$ALIF_WORKSPACE/.venv-et/bin/python"
. "$zephyr_env/bin/activate"
cd "$app_source"
```

The upstream installer chooses the PyTorch/torchao pins and installs example
requirements needed by its compiler imports. This may download substantial host
dependencies; it does not enable those libraries in firmware. The checked-in
source requests Vela 5.1.0 and TOSA tools 2026.5.0. If old pinned wheels are no
longer available for a host, resolve that source/toolchain compatibility before
export; do not substitute an arbitrary ExecuTorch wheel or dummy Python module.
The complete clean host installation has not been independently validated; the
hardware build used an existing matching exporter.

## Export and build

```sh
"$ET_PYTHON" -m pip install -r config/face-export-requirements.txt
sh scripts/export_face.sh
sh scripts/test_host.sh
sh scripts/build_dynamic.sh  # LCD, live USB and SDS
```

For another transport, replace the last command with its build script in the
[mode table](../README.md#select-the-operating-mode). Reuse a matching export
when switching transports. Configure verifies the model PTE, generated
headers, fixture and Vela INI against the export metadata. The build also
checks the ExecuTorch commit and a fingerprint of its tracked changes, including
the locally applied Zephyr patch. Re-export after changing either, or when using
an older export without these fingerprints.

If firmware configuration reports a missing `selective_build` Python binding,
run `sh scripts/build_face_codegen.sh` in the Zephyr environment and retry
the same build. This builds the binding from the matching ExecuTorch source.

Export explicitly selects the vendored Alif INI, `Ethos_U85_SRAM_MRAM` and
`Shared_Sram`. Confirm those strings and the 400 MHz configuration clock in
Vela's summary. Compiler timing estimates are not board benchmarks.

Outputs include `models/face/generated/` and `build-dynamic/zephyr/zephyr.{elf,bin}`. See [mpipe](mpipe.md) for the face graph.
No SDK-Alif module, FVP, Docker or parent-project checkout is used. The build
loads Zephyr's pinned `hal_ethos_u` module before ExecuTorch so the delegate
uses the same driver headers and library as Zephyr. This also removes the
Arm GitLab SDK download from the firmware build.

| Variable | Default / purpose |
| --- | --- |
| `ALIF_WORKSPACE` | `west topdir`; workspace created above |
| `ET_PYTHON` | Workspace `.venv-et/bin/python`; matching host package |
| `EXECUTORCH_SOURCE` | Workspace `modules/lib/executorch` |
| `BUILD_PYTHON` | Active `python3`; Zephyr and boot-tool Python |
| `BUILD_DIR` | The selected script's default build directory. Use an absolute path for overrides. |
| `FACE_MODEL_DIR` | Application `models/face/generated/`. Overrides need the entire matching export. |
| `ZEPHYR_SDK_INSTALL_DIR` | Explicit installed SDK path or Zephyr SDK discovery |

Activate the Zephyr environment so `west`, `ninja` and `cmake` are on PATH.
Use absolute paths for path overrides. Use a separate build directory for each
transport. A reused CMake cache can retain the previous configuration and
devicetree overlay. Build flags after `sh scripts/build.sh`
are forwarded to CMake. Keep the four explicit modules and the A32 IRQ/timer,
MMU, secondary-core and FP-state protections when changing the application.

Record each exported PTE, ELF and Vela INI hash with `python`/`shasum` or an
available SHA256 utility. Follow [hardware.md](hardware.md) only when deployment
is intended.

## GitHub Actions builds

The [Alif E8 Zephyr firmware workflow](../../.github/workflows/alif-e8-zephyr.yml)
runs on pull requests and pushes to `main` that touch this app or the workflow.
You can also start it from the Actions tab. One Ubuntu runner sets up the pinned
west workspace and exports the U85 model once. It then builds the default
Cortex-A32 APSS and Cortex-M55 RTSS HP configurations using the same wrappers as
local builds. CI installs TorchAO from the submodule pinned by ExecuTorch
because the upstream installer's nightly wheel is no longer available.

Both builds verify that `zephyr.elf` and `zephyr.bin` are present and nonempty.
The images stay on the runner. Use the local build and
[hardware guide](hardware.md) to prepare images for deployment.

## Optional USB reference video

After the normal model exports and host setup, `sh scripts/build_usb.sh` builds
the separate `build-usb` transport. Install FFmpeg/libusb and
`config/usb-host-requirements.txt` for preparation, playback and recording on
the host. Follow [USB operation](usb-video.md) for the pinned ten-second NASA
reference, native USB connection and full rendered-panel return path. The
default `scripts/build.sh` continues to select camera/LCD.
