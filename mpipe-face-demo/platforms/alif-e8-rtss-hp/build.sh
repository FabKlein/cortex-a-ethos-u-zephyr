#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
platform=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
app=$(CDPATH= cd -- "$platform/../../app" && pwd -P)
export BUILD_DIR=${BUILD_DIR:-"$app/build-rtss-hp"}
export ALIF_BOARD=${ALIF_BOARD:-ensemble_e8_dk/ae822fa0e5597ls0/rtss_hp}
board_overlay="$platform/devkit.overlay"
if [ "$ALIF_BOARD" = ensemble_e8_ak/ae822fa0e5597bs0/rtss_hp ]; then
    board_overlay="$platform/appkit.overlay"
fi
exec sh "$app/scripts/build.sh" \
    "-DEXTRA_CONF_FILE=$platform/../alif-common/dynamic.conf;$platform/rtss_hp.conf" \
    "-DDTC_OVERLAY_FILE=$board_overlay;$platform/app.overlay" "$@"
