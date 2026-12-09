#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
app=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
exec sh "$app/../platforms/alif-e8-rtss-hp/build.sh" "$@"
