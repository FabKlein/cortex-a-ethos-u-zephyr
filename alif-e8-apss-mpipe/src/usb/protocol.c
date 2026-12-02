/* SPDX-License-Identifier: Apache-2.0 */
#include "protocol.h"
#include <errno.h>
#include <string.h>
static uint16_t get16(const uint8_t *p) { return p[0] | ((uint16_t)p[1] << 8); }
static uint32_t get32(const uint8_t *p) { return get16(p) | ((uint32_t)get16(p + 2) << 16); }
static void put16(uint8_t *p, uint16_t v)
{
    p[0] = v;
    p[1] = v >> 8;
}
static void put32(uint8_t *p, uint32_t v)
{
    put16(p, v);
    put16(p + 2, v >> 16);
}
int uv_decode(const uint8_t p[UV_HEADER_BYTES], struct uv_header *h)
{
    if (memcmp(p, "E8VP", 4) || get16(p + 4) != 1)
        return -EPROTO;
    *h = (struct uv_header){.type = get16(p + 6),
                            .sequence = get32(p + 8),
                            .width = get16(p + 12),
                            .height = get16(p + 14),
                            .stride = get32(p + 16),
                            .length = get32(p + 20),
                            .crc = get32(p + 24),
                            .flags = get32(p + 28)};
    return 0;
}
void uv_encode(uint8_t p[UV_HEADER_BYTES], const struct uv_header *h)
{
    memcpy(p, "E8VP", 4);
    put16(p + 4, 1);
    put16(p + 6, h->type);
    put32(p + 8, h->sequence);
    put16(p + 12, h->width);
    put16(p + 14, h->height);
    put32(p + 16, h->stride);
    put32(p + 20, h->length);
    put32(p + 24, h->crc);
    put32(p + 28, h->flags);
}
int uv_validate_request(const struct uv_header *h)
{
    if (h->flags)
        return -EINVAL;
    if (h->type == UV_FRAME)
    {
        return h->width == 640 && h->height == 480 && h->stride == 1280 && h->length == UV_INPUT_BYTES ? 0 : -EMSGSIZE;
    }
    if (h->width || h->height || h->stride)
        return -EINVAL;
    if (h->type == UV_ECHO)
        return h->length && h->length <= UV_ECHO_MAX ? 0 : -EMSGSIZE;
    if (h->type != UV_HELLO && h->type != UV_EOS && h->type != UV_CAPTURE)
        return -EPROTO;
    return !h->length && !h->crc ? 0 : -EMSGSIZE;
}
