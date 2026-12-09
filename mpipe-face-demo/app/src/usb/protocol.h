/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#define UV_HEADER_BYTES 32U
#define UV_CHUNK 4096U
#define UV_INPUT_BYTES (640U * 480U * 2U)
#define UV_OUTPUT_BYTES (480U * 800U * 2U)
#define UV_ECHO_MAX 16384U
#define UV_CAP_CAMERA 1U
enum uv_type
{
    UV_HELLO = 1,
    UV_CAPS,
    UV_FRAME,
    UV_RESULT,
    UV_EOS,
    UV_ACK,
    UV_ERROR,
    UV_ECHO,
    UV_ECHO_REPLY,
    UV_CAPTURE
};
struct uv_header
{
    uint16_t type, width, height;
    uint32_t sequence, stride, length, crc, flags;
};
/* Wire bytes are always little endian, independent of host struct padding. */
int uv_decode(const uint8_t wire[UV_HEADER_BYTES], struct uv_header *out);
void uv_encode(uint8_t wire[UV_HEADER_BYTES], const struct uv_header *header);
int uv_validate_request(const struct uv_header *header);
