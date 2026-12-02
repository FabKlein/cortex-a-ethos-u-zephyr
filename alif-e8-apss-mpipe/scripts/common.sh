#!/bin/sh
# Shared paths; source from the entry-point scripts after setting template_root.
workspace=${ALIF_WORKSPACE:-}
if [ -z "$workspace" ]; then
    workspace=$(west topdir 2>/dev/null) || {
        echo "Run inside the west workspace or set ALIF_WORKSPACE to its root." >&2
        exit 1
    }
fi
workspace=$(CDPATH= cd -- "$workspace" && pwd -P)
et_root=${EXECUTORCH_SOURCE:-"$workspace/modules/lib/executorch"}
et_python=${ET_PYTHON:-"$workspace/.venv-et/bin/python"}
build_dir=${BUILD_DIR:-"$template_root/build"}
for required in "$workspace/zephyr" "$et_root"; do
    [ -d "$required" ] || { echo "Missing source directory: $required (run west update)." >&2; exit 1; }
done
[ -x "$et_python" ] || { echo "Set ET_PYTHON to the matching exporter Python (see docs/setup.md)." >&2; exit 1; }
