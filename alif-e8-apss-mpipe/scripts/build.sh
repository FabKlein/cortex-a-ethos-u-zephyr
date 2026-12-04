#!/bin/sh
set -eu
template_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
. "$template_root/scripts/common.sh"
# Normalize an explicit build-directory override before invoking west.
mkdir -p "$build_dir"
build_dir=$(CDPATH= cd -- "$build_dir" && pwd -P)
export ZEPHYR_BASE="$workspace/zephyr"
export ZEPHYR_TOOLCHAIN_VARIANT=zephyr
export PYTHONPATH="$et_root/src${PYTHONPATH:+:$PYTHONPATH}"
build_python=${BUILD_PYTHON:-$(command -v python3)}
ninja_path=$(command -v ninja)
cd "$workspace"
# Configure hal_ethos_u first so ExecuTorch can reuse its driver target.
west build -p auto -d "$build_dir" -b "${ALIF_BOARD:-ensemble_e8_dk/ae822fa0e5597ls0/apss}" "$template_root" -- \
    -DZEPHYR_MODULES="$workspace/modules/hal/cmsis;$workspace/modules/hal/cmsis_6;$workspace/modules/hal/ethos_u;$et_root" \
    -DPython3_EXECUTABLE="$build_python" \
    -DEXECUTORCH_CODEGEN_PYTHON="$et_python" \
    -DCMAKE_MAKE_PROGRAM="$ninja_path" \
    -DFACE_MODEL_DIR="${FACE_MODEL_DIR:-$template_root/models/face/generated}" "$@"
