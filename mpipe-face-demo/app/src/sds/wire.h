/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdint.h>

enum sds_command
{
    SDS_OPEN = 1,
    SDS_CLOSE,
    SDS_WRITE,
    SDS_READ,
    SDS_PING,
    SDS_FLAGS,
    SDS_INFO,
};

#define SDS_HEADER_SIZE 16u
#define SDS_BLOCK_HEADER_SIZE 8u
#define SDS_IO_CHUNK 4096u
#define SDS_START (UINT32_C(1) << 31)
#define SDS_TERMINATE (UINT32_C(1) << 30)
#define SDS_PLAYBACK (UINT32_C(1) << 29)
#define SDS_ALIVE (UINT32_C(1) << 28)
#define SDS_RESET (UINT32_C(1) << 27)

struct sds_header
{
    uint32_t command, id, arg, size;
};

static inline uint32_t sds_get32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void sds_put32(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        p[i] = (uint8_t)(value >> (8 * i));
}

static inline void sds_encode(uint8_t *p, struct sds_header h)
{
    sds_put32(p, h.command);
    sds_put32(p + 4, h.id);
    sds_put32(p + 8, h.arg);
    sds_put32(p + 12, h.size);
}

static inline struct sds_header sds_decode(const uint8_t *p)
{
    return (struct sds_header){sds_get32(p), sds_get32(p + 4), sds_get32(p + 8), sds_get32(p + 12)};
}
