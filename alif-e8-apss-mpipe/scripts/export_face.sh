#!/bin/sh
set -eu
template_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
. "$template_root/scripts/common.sh"
export EXECUTORCH_SOURCE="$et_root"
"$et_python" "$template_root/scripts/export_face.py" "$@"
