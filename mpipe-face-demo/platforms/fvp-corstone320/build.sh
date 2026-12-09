#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
platform=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
exec sh "$platform/../fvp-common/build.sh" "$platform" mps4/corstone320/fvp no "$@"
