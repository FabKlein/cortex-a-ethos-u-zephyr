#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
cd "$root"

sh scripts/test_face_image.sh
"${PYTHON:-python3}" -m unittest discover -s tests -p 'test_*.py'
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Itests/sds_host -Isrc/face -Isrc/sds tests/sds_host/protocol.c \
    -o .cache/tests/sds-protocol
.cache/tests/sds-protocol
