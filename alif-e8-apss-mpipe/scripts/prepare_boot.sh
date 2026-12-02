#!/bin/sh
set -eu
template_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
# Required vendor inputs are explicit; this wrapper never accesses a probe.
: "${ALIF_SECURITY_TOOLKIT:?Set ALIF_SECURITY_TOOLKIT to the installed Alif toolkit}"
: "${ALIF_BL32:?Set ALIF_BL32 to the board-compatible BL32 image}"
: "${ALIF_BOOT_CONFIG:?Set ALIF_BOOT_CONFIG to the board-compatible boot JSON}"
"${BUILD_PYTHON:-python3}" "$template_root/scripts/prepare_boot.py" \
    --build "${BUILD_DIR:-$template_root/build}" \
    --toolkit "$ALIF_SECURITY_TOOLKIT" --bl32 "$ALIF_BL32" \
    --boot-config "$ALIF_BOOT_CONFIG" "$@"
