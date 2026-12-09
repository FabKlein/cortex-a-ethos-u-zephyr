#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
app=$(CDPATH= cd -- "$(dirname -- "$0")/../../app" && pwd -P)
exec sh "$app/scripts/build_dynamic.sh" "$@"
