#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
app_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
export BUILD_DIR=${BUILD_DIR:-"$app_root/build-rtss-hp-dma-crop"}
exec sh "$app_root/scripts/build_rtss_hp.sh" \
    "-DEXTRA_CONF_FILE=$app_root/config/dynamic.conf;$app_root/config/rtss_hp.conf;$app_root/config/rtss_hp_dma_crop.conf" \
    "$@"
