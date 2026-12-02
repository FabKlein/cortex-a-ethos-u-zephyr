/* SPDX-License-Identifier: Apache-2.0 */
#include "protocol.h"
#include <stdio.h>
#include <string.h>
int main(void)
{
    uint8_t input[UV_HEADER_BYTES], output[UV_HEADER_BYTES];
    struct uv_header header;
    if (fread(input, 1, sizeof(input), stdin) != sizeof(input))
        return 3;
    if (uv_decode(input, &header) || uv_validate_request(&header))
        return 2;
    uv_encode(output, &header);
    if (memcmp(input, output, sizeof(input)))
        return 4;
    return 0;
}
