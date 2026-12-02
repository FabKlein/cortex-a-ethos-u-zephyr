#!/bin/sh
set -eu
app_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
export BUILD_DIR=${BUILD_DIR:-"$app_root/build-dynamic"}
exec sh "$app_root/scripts/build.sh" "-DEXTRA_CONF_FILE=$app_root/config/dynamic.conf" "-DDTC_OVERLAY_FILE=$app_root/boards/dynamic.overlay" "$@"
