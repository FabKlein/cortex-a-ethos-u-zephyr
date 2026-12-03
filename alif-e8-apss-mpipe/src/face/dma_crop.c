/* SPDX-License-Identifier: Apache-2.0 */
#include "image.h"
#include "pipeline_internal.h"

#include <errno.h>
#include <string.h>
#include <zephyr/cache.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/sys_io.h>

/* RTSS-HP secure PL330 DMA1 and clock/reset control, from the Ensemble E8
 * device definitions. This experiment owns channel 0 and polls event 0.
 */
#define DMA1_BASE 0x400c0000U
#define HP_DMA_CTRL 0x400f0000U
#define HP_CLK_ENA 0x400f0010U
#define HP_DMA_CLOCK BIT(4)
#define HP_DMA_RESET BIT(16)
#define HP_DMA_NONSECURE BIT(0)
#define HP_DTCM_GLOBAL_BASE 0x50800000U
#define HP_DTCM_LOCAL_BASE DT_REG_ADDR(DT_NODELABEL(dtcm))

#define DMA_INTEN 0x020
#define DMA_RAW_EVENTS 0x024
#define DMA_INTCLR 0x02c
#define DMA_MANAGER_FAULT 0x030
#define DMA_CHANNEL_FAULT 0x034
#define DMA_CHANNEL_STATE 0x100
#define DMA_DBG_STATUS 0xd00
#define DMA_DBG_CMD 0xd04
#define DMA_DBG_INST0 0xd08
#define DMA_DBG_INST1 0xd0c

#define DMA_STATE_MASK 0x0f
#define DMA_EVENT BIT(0)
#define OP_MOV 0xbc
#define OP_GO 0xa0
#define REG_SAR 0
#define REG_CCR 1
#define REG_DAR 2
#define OP_ADDH_SAR 0x54
#define OP_ADDH_DAR 0x56
#define OP_LP_ROWS 0x22
#define OP_LP_BURSTS 0x20
#define OP_LD 0x04
#define OP_ST 0x08
#define OP_LPEND_BURSTS 0x38
#define OP_LPEND_ROWS 0x3c
#define OP_WMB 0x13
#define OP_SEV 0x34
#define OP_END 0x00
#define BURST_BYTES 64U
#define CROP_ROW_BYTES (FACE_CROP_SIDE * sizeof(uint16_t))
#define CROP_ROW_SKIP ((FACE_CAMERA_WIDTH - FACE_CROP_SIDE) * sizeof(uint16_t))
#define LCD_ROW_BYTES (FACE_SIDE * sizeof(uint16_t))
#define LCD_ROW_SKIP ((PANEL_WIDTH - FACE_SIDE) * sizeof(uint16_t))
/* Increment both ends, with sixteen beats of four bytes per burst. */
#define COPY_CCR (BIT(0) | (2U << 1) | (15U << 4) | BIT(14) | (2U << 15) | (15U << 18))

BUILD_ASSERT(FACE_CROP_SIDE % 2 == 0 && FACE_CROP_SIDE / 2 <= 256);
BUILD_ASSERT(FACE_SIDE % 2 == 0 && FACE_SIDE / 2 <= 256);
BUILD_ASSERT(CROP_ROW_BYTES % BURST_BYTES == 0 && CROP_ROW_BYTES / BURST_BYTES <= 256);
BUILD_ASSERT(LCD_ROW_BYTES % BURST_BYTES == 0 && LCD_ROW_BYTES / BURST_BYTES <= 256);
BUILD_ASSERT(CROP_ROW_SKIP <= UINT16_MAX && LCD_ROW_SKIP <= UINT16_MAX);

static uint16_t packed_crop[FACE_CROP_SIDE][FACE_CROP_SIDE] __attribute__((section(".face_dtcm"), aligned(64)));
static uint8_t program[64] __attribute__((section(".alif_media"), aligned(64)));
K_MUTEX_DEFINE(dma_lock);

/* Debugger-visible counters for comparing this build with the baseline. */
static volatile uint32_t dma_crop_frames, dma_crop_us, dma_crop_resize_us;
static volatile uint32_t lcd_dma_frames, lcd_dma_us;

static uint32_t dma_read(unsigned int reg) { return sys_read32(DMA1_BASE + reg); }

static void dma_write(unsigned int reg, uint32_t value) { sys_write32(value, DMA1_BASE + reg); }

static void dma_reset(void)
{
    sys_set_bits(HP_DMA_CTRL, HP_DMA_RESET);
    barrier_dmem_fence_full();
    dma_write(DMA_INTCLR, DMA_EVENT);
    dma_write(DMA_INTEN, DMA_EVENT);
}

int face_dma_crop_init(void)
{
    sys_set_bits(HP_CLK_ENA, HP_DMA_CLOCK);
    sys_clear_bits(HP_DMA_CTRL, HP_DMA_NONSECURE);
    dma_reset();
    return dma_read(DMA_CHANNEL_STATE) & DMA_STATE_MASK ? -EBUSY : 0;
}

static void move_register(uint8_t *p, uint8_t reg, uint32_t value)
{
    p[0] = OP_MOV;
    p[1] = reg;
    sys_put_le32(value, p + 2);
}

static void
make_program(uintptr_t src, uintptr_t dst, unsigned rows, unsigned row_bytes, uint8_t skip_op, uint16_t skip)
{
    move_register(program, REG_SAR, src);
    move_register(program + 6, REG_DAR, dst);
    move_register(program + 12, REG_CCR, COPY_CCR);

    /* Two row loops fit the PL330's 8-bit counters. ADDH advances the
     * strided address by the gap after each row.
     */
    const uint8_t row_loop[] = {
        OP_LP_ROWS,
        rows / 2 - 1,
        OP_LP_BURSTS,
        row_bytes / BURST_BYTES - 1,
        OP_LD,
        OP_ST,
        OP_LPEND_BURSTS,
        2, /* LPEND LC0 -> LD */
        skip_op,
        skip & 255,
        skip >> 8, /* ADDH SAR or DAR, row gap */
        OP_LPEND_ROWS,
        9, /* LPEND LC1 -> inner LP */
    };
    uint8_t *p = program + 18;
    memcpy(p, row_loop, sizeof(row_loop));
    p += sizeof(row_loop);
    memcpy(p, row_loop, sizeof(row_loop));
    p += sizeof(row_loop);
    *p++ = OP_WMB;
    *p++ = OP_SEV;
    *p++ = 0; /* Event 0 */
    *p = OP_END;
}

/* The source and preview workers share channel 0 and its microcode buffer.
 * The caller holds dma_lock until the channel has stopped.
 */
static int run_program(void)
{
    barrier_dmem_fence_full();
    dma_write(DMA_INTCLR, DMA_EVENT);
    dma_write(DMA_DBG_INST0, OP_GO << 16);
    dma_write(DMA_DBG_INST1, (uintptr_t)program);
    dma_write(DMA_DBG_CMD, 0);

    const int64_t deadline = k_uptime_get() + 100;
    while (!(dma_read(DMA_RAW_EVENTS) & DMA_EVENT) || (dma_read(DMA_CHANNEL_STATE) & DMA_STATE_MASK))
    {
        if (dma_read(DMA_MANAGER_FAULT) || dma_read(DMA_CHANNEL_FAULT) || k_uptime_get() >= deadline)
        {
            /* Stop the DMA master before releasing the source frame. */
            dma_reset();
            return -EIO;
        }
        k_busy_wait(10);
    }
    barrier_dmem_fence_full();
    return 0;
}

static int copy_rows(uintptr_t src, uintptr_t dst, unsigned rows, unsigned row_bytes, uint8_t skip_op, uint16_t skip)
{
    k_mutex_lock(&dma_lock, K_FOREVER);
    int ret = -EBUSY;
    if (!(dma_read(DMA_DBG_STATUS) & 1) && !(dma_read(DMA_CHANNEL_STATE) & DMA_STATE_MASK))
    {
        make_program(src, dst, rows, row_bytes, skip_op, skip);
        ret = run_program();
    }
    k_mutex_unlock(&dma_lock);
    return ret;
}

int face_dma_crop(const uint16_t *raw)
{
    const uint64_t start = k_cycle_get_64();
    uintptr_t target = (uintptr_t)packed_crop - HP_DTCM_LOCAL_BASE + HP_DTCM_GLOBAL_BASE;
    int ret =
        copy_rows((uintptr_t)(raw + FACE_CROP_X), target, FACE_CROP_SIDE, CROP_ROW_BYTES, OP_ADDH_SAR, CROP_ROW_SKIP);
    if (ret)
        return ret;
    const uint64_t copied = k_cycle_get_64();

    if (!dma_crop_frames)
    {
        /* Validate the first physical DMA transfer against all 480 source rows. */
        for (unsigned int y = 0; y < FACE_CROP_SIDE; ++y)
        {
            if (memcmp(packed_crop[y], raw + y * FACE_CAMERA_WIDTH + FACE_CROP_X, CROP_ROW_BYTES))
                return -EBADMSG;
        }
    }
    dma_crop_us = (uint32_t)k_cyc_to_us_floor64(copied - start);
    ++dma_crop_frames;
    return 0;
}

void face_dma_resize(uint16_t *resized)
{
    const uint64_t start = k_cycle_get_64();
    face_resize_packed_crop(&packed_crop[0][0], resized);
    dma_crop_resize_us = (uint32_t)k_cyc_to_us_floor64(k_cycle_get_64() - start);
}

int face_dma_copy_to_panel(const uint16_t *resized, uint16_t *panel)
{
    const uint64_t start = k_cycle_get_64();
    uint16_t *view = panel + VIEW_Y * PANEL_WIDTH + VIEW_X;
    /* The crop lives in cacheable SRAM0 and the scanout buffer in SRAM1. */
    int ret = sys_cache_data_flush_range((void *)resized, FACE_SIDE * LCD_ROW_BYTES);
    if (ret)
        return ret;

    ret = copy_rows((uintptr_t)resized, (uintptr_t)view, FACE_SIDE, LCD_ROW_BYTES, OP_ADDH_DAR, LCD_ROW_SKIP);
    if (ret)
        return ret;
    const uint64_t copied = k_cycle_get_64();

    if (!lcd_dma_frames)
    {
        /* Check every row of the first physical transfer before scanout. */
        for (unsigned y = 0; y < FACE_SIDE; ++y)
        {
            if (memcmp(view + y * PANEL_WIDTH, resized + y * FACE_SIDE, LCD_ROW_BYTES))
                return -EBADMSG;
        }
    }
    lcd_dma_us = (uint32_t)k_cyc_to_us_floor64(copied - start);
    ++lcd_dma_frames;
    return 0;
}
