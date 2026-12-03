#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
app_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
export BUILD_DIR=${BUILD_DIR:-"$app_root/build-rtss-hp"}
export ALIF_BOARD=ensemble_e8_dk/ae822fa0e5597ls0/rtss_hp
exec sh "$app_root/scripts/build.sh" \
    "-DEXTRA_CONF_FILE=$app_root/config/dynamic.conf;$app_root/config/rtss_hp.conf" \
    "-DDTC_OVERLAY_FILE=$app_root/boards/rtss_hp.overlay" "$@"
