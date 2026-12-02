#!/bin/sh
# Build the host-only PTE inspection binding from the pinned runtime source.
set -eu
template_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
. "$template_root/scripts/common.sh"
host_build=${ET_CODEGEN_BUILD_DIR:-"$template_root/.cache/host-codegen"}
cmake -S "$et_root" -B "$host_build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DEXECUTORCH_BUILD_PYBIND=ON -DEXECUTORCH_BUILD_XNNPACK=OFF \
    -DEXECUTORCH_BUILD_EXTENSION_MODULE=ON -DEXECUTORCH_BUILD_EXTENSION_TENSOR=ON \
    -DEXECUTORCH_BUILD_EXTENSION_NAMED_DATA_MAP=ON \
    -DEXECUTORCH_BUILD_EXTENSION_FLAT_TENSOR=ON \
    -DEXECUTORCH_BUILD_EXTENSION_DATA_LOADER=ON -DPYTHON_EXECUTABLE="$et_python"
cmake --build "$host_build" --target selective_build --parallel
"$et_python" - "$host_build" "$et_root" <<'PY'
from pathlib import Path
import shutil
import sys
import sysconfig
build, source = map(Path, sys.argv[1:])
extension = 'selective_build' + sysconfig.get_config_var('EXT_SUFFIX')
shutil.copy2(build/'codegen/tools'/extension, source/'codegen/tools'/extension)
print(f'Installed matching host codegen binding into {source}/codegen/tools')
PY
