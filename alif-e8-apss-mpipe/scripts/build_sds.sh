#!/bin/sh
set -eu
app_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
export BUILD_DIR=${BUILD_DIR:-"$app_root/build-sds"}
exec sh "$app_root/scripts/build.sh" "-DEXTRA_CONF_FILE=$app_root/config/sds.conf" "-DDTC_OVERLAY_FILE=$app_root/boards/sds.overlay" "$@"
