#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
platform=$1
board=$2
sysbuild=$3
shift 3
common=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
app=$(CDPATH= cd -- "$common/../../app" && pwd -P)
template_root=$app
. "$app/scripts/common.sh"
build_dir=${BUILD_DIR:-"$workspace/build-$(basename "$platform")"}
model_dir=${FACE_MODEL_DIR:-"$app/models/face/generated-fvp"}
: "${ARMFVP_BIN_PATH:?Set ARMFVP_BIN_PATH to the installed FVP binary directory}"
export EXECUTORCH_CODEGEN_PYTHON="$et_python"
export PYTHONPATH="$et_root/src${PYTHONPATH:+:$PYTHONPATH}"
cd "$workspace"
config="$common/replay.conf;$platform/replay.conf"
if [ "$sysbuild" = yes ]; then
    west build --sysbuild -p auto -b "$board" -d "$build_dir" "$app" -- \
        "-DEXTRA_ZEPHYR_MODULES=$et_root" "-Dapp_CONF_FILE=$config" \
        "-Dapp_DTC_OVERLAY_FILE=$platform/app.overlay" "-Dapp_FACE_MODEL_DIR=$model_dir" \
        "-Dapp_EXECUTORCH_CODEGEN_PYTHON=$et_python" "$@"
else
    west build -p auto -b "$board" -d "$build_dir" "$app" -- \
        "-DEXTRA_ZEPHYR_MODULES=$et_root" "-DCONF_FILE=$config" \
        "-DDTC_OVERLAY_FILE=$platform/app.overlay" "-DFACE_MODEL_DIR=$model_dir" \
        "-DEXECUTORCH_CODEGEN_PYTHON=$et_python" "$@"
fi
