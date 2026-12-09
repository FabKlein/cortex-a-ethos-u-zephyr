#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
app_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
export BUILD_DIR=${BUILD_DIR:-"$app_root/build-rtss-hp-dma-crop"}
exec sh "$app_root/scripts/build_rtss_hp.sh" \
    "-DEXTRA_CONF_FILE=$app_root/../platforms/alif-common/dynamic.conf;$app_root/../platforms/alif-e8-rtss-hp/rtss_hp.conf;$app_root/../platforms/alif-e8-rtss-hp/rtss_hp_dma_crop.conf" \
    "$@"
