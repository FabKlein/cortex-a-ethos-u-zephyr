#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
mkdir -p "$root/.cache/tests"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -g -O1 \
    -fsanitize=address,undefined -fno-omit-frame-pointer -I"$root/src/face" \
    "$root/src/face/image.c" "$root/tests/face_image.c" -lm -o "$root/.cache/tests/face_image"
"$root/.cache/tests/face_image"
