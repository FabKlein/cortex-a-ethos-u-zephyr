#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
platform=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
exec sh "$platform/../fvp-common/build.sh" "$platform" fvp_corstone1000/a320 yes "$@"
