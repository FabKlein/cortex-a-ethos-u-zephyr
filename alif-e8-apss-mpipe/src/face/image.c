/* Copyright 2026 Arm Limited and/or its affiliates.
 * SPDX-License-Identifier: Apache-2.0
 * RGB565 crop and 2x2 averaging follow the pinned traffic-counter adapter.
 * See models/face/README.md for provenance. */
#include "image.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#if defined(__ARM_FEATURE_MVE) && (__ARM_FEATURE_MVE & 1)
    #include <arm_mve.h>
#elif defined(__arm__) && defined(__ARM_NEON)
    #include <arm_neon.h>
    #define FACE_USE_NEON 1
#endif

#if (defined(__ARM_FEATURE_MVE) && (__ARM_FEATURE_MVE & 1)) || defined(FACE_USE_NEON)
static inline __attribute__((always_inline)) uint16x8_t red_blue_lanes(uint16x8_t pixels)
{
    /* Shift red down two bits to leave room for the four-pixel sum. */
    return vorrq_u16(vandq_u16(vshrq_n_u16(pixels, 2), vdupq_n_u16(0x3e00)), vandq_u16(pixels, vdupq_n_u16(0x001f)));
}

static inline __attribute__((always_inline)) uint16x8_t average_2x2_lanes(uint16x8_t a,
                                                                          uint16x8_t b,
                                                                          uint16x8_t c,
                                                                          uint16x8_t d)
{
    const uint16x8_t green_mask = vdupq_n_u16(0x07e0);
    const uint16x8_t green_sum = vaddq_u16(vaddq_u16(vandq_u16(a, green_mask), vandq_u16(b, green_mask)),
                                           vaddq_u16(vandq_u16(c, green_mask), vandq_u16(d, green_mask)));
    const uint16x8_t red_blue_sum =
        vaddq_u16(vaddq_u16(red_blue_lanes(a), red_blue_lanes(b)), vaddq_u16(red_blue_lanes(c), red_blue_lanes(d)));
    /* Masking red in place divides its sum by four and restores its bit position. */
    const uint16x8_t red = vandq_u16(red_blue_sum, vdupq_n_u16(0xf800));
    const uint16x8_t green = vandq_u16(vshrq_n_u16(green_sum, 2), green_mask);
    const uint16x8_t blue = vandq_u16(vshrq_n_u16(red_blue_sum, 2), vdupq_n_u16(0x001f));
    return vorrq_u16(vorrq_u16(red, green), blue);
}
#endif
#if !defined(__ARM_FEATURE_MVE) || !(__ARM_FEATURE_MVE & 1)
static inline uint16_t average_2x2(const uint16_t *top, const uint16_t *bottom)
{
    const uint16_t a = top[0], b = top[1], c = bottom[0], d = bottom[1];
    /* Sum RGB565 channels in separated fields with room for two carry bits. */
    const uint32_t mask = 0x07e0f81fU;
    const uint32_t sum = ((a | (uint32_t)a << 16) & mask) + ((b | (uint32_t)b << 16) & mask) +
        ((c | (uint32_t)c << 16) & mask) + ((d | (uint32_t)d << 16) & mask);
    const uint32_t average = (sum >> 2) & mask;
    return (uint16_t)(average | (average >> 16));
}
#endif

/* Both inference and preview sample the same square crop. Keep one pixel
 * available to the right and below each sample for the 2x2 average.
 */
static uint16_t sample_camera(const uint16_t *raw, int x, int y)
{
    int sx = x * 478 / FACE_SIDE + 80, sy = y * 478 / FACE_SIDE;
    unsigned r = 0, g = 0, b = 0;
    for (int dy = 0; dy < 2; ++dy)
    {
        for (int dx = 0; dx < 2; ++dx)
        {
            uint16_t p = raw[(sy + dy) * 640 + sx + dx];
            r += (p >> 11) & 31;
            g += (p >> 5) & 63;
            b += p & 31;
        }
    }
    return ((r / 4) << 11) | ((g / 4) << 5) | (b / 4);
}

static void resize_rgb565(const uint16_t *crop, unsigned stride, uint16_t *resized)
{
#if (defined(__ARM_FEATURE_MVE) && (__ARM_FEATURE_MVE & 1)) || defined(FACE_USE_NEON)
    enum
    {
        LANES = 8
    };
    _Static_assert(FACE_SIDE % LANES == 0, "Resize requires whole vectors");
    /* Every output row shares the same horizontal sampling coordinates. */
    _Alignas(16) uint16_t columns[FACE_SIDE];
    for (int x = 0; x < FACE_SIDE; ++x)
    {
        columns[x] = x * (FACE_CROP_SIDE - 2) / FACE_SIDE;
    }
#endif
    for (int y = 0; y < FACE_SIDE; ++y)
    {
        const uint16_t *top = crop + (y * (FACE_CROP_SIDE - 2) / FACE_SIDE) * stride;
        const uint16_t *bottom = top + stride;
#if defined(__ARM_FEATURE_MVE) && (__ARM_FEATURE_MVE & 1)
        for (int x = 0; x < FACE_SIDE; x += LANES)
        {
            const uint16x8_t offsets = vld1q_u16(columns + x);
            const uint16x8_t a = vldrhq_gather_shifted_offset_u16(top, offsets);
            const uint16x8_t b = vldrhq_gather_shifted_offset_u16(top + 1, offsets);
            const uint16x8_t c = vldrhq_gather_shifted_offset_u16(bottom, offsets);
            const uint16x8_t d = vldrhq_gather_shifted_offset_u16(bottom + 1, offsets);
            vst1q_u16(resized, average_2x2_lanes(a, b, c, d));
            resized += LANES;
        }
#elif defined(FACE_USE_NEON)
        /* A32 Neon averages contiguous pixels first, then the horizontal
         * sampling map selects the output columns from that cacheable row.
         */
        uint16_t averaged[FACE_CROP_SIDE - 1];
        unsigned x = 0;
        for (; x + LANES < FACE_CROP_SIDE; x += LANES)
        {
            const uint16x8_t a = vld1q_u16(top + x), b = vld1q_u16(top + x + 1);
            const uint16x8_t c = vld1q_u16(bottom + x), d = vld1q_u16(bottom + x + 1);
            vst1q_u16(averaged + x, average_2x2_lanes(a, b, c, d));
        }
        for (; x + 1 < FACE_CROP_SIDE; ++x)
            averaged[x] = average_2x2(top + x, bottom + x);
        for (x = 0; x < FACE_SIDE; ++x)
            *resized++ = averaged[columns[x]];
#else
        for (int x = 0; x < FACE_SIDE; ++x)
        {
            int sx = x * (FACE_CROP_SIDE - 2) / FACE_SIDE;
            *resized++ = average_2x2(top + sx, bottom + sx);
        }
#endif
    }
}

void face_resize_packed_crop(const uint16_t *crop, uint16_t *resized) { resize_rgb565(crop, FACE_CROP_SIDE, resized); }

void face_resize_camera_crop(const uint16_t *raw, uint16_t *resized)
{
    resize_rgb565(raw + FACE_CROP_X, FACE_CAMERA_WIDTH, resized);
}

static inline void rgb565_to_rgb(uint16_t p, uint8_t *rgb)
{
    rgb[0] = ((p >> 11) & 31) * 255 / 31;
    rgb[1] = ((p >> 5) & 63) * 255 / 63;
    rgb[2] = (p & 31) * 255 / 31;
}

void face_resized_to_rgb(const uint16_t *resized, uint8_t *rgb)
{
#if defined(FACE_USE_NEON)
    _Static_assert((FACE_SIDE * FACE_SIDE) % 8 == 0, "RGB conversion requires whole vectors");
    for (unsigned int i = 0; i < FACE_SIDE * FACE_SIDE; i += 8)
    {
        const uint16x8_t pixels = vld1q_u16(resized + i);
        const uint16x8_t r = vshrq_n_u16(pixels, 11);
        const uint16x8_t g = vandq_u16(vshrq_n_u16(pixels, 5), vdupq_n_u16(63));
        const uint16x8_t b = vandq_u16(pixels, vdupq_n_u16(31));
        /* These fixed-point products reproduce floor(v * 255 / 31 or 63)
         * for all values of a five- or six-bit channel.
         */
        uint8x8x3_t channels = {{vshrn_n_u16(vmulq_n_u16(r, 1053), 7),
                                 vshrn_n_u16(vmlaq_n_u16(vdupq_n_u16(6), g, 518), 7),
                                 vshrn_n_u16(vmulq_n_u16(b, 1053), 7)}};
        vst3_u8(rgb + 3 * i, channels);
    }
#else
    for (unsigned int i = 0; i < FACE_SIDE * FACE_SIDE; ++i)
    {
        rgb565_to_rgb(resized[i], rgb + 3 * i);
    }
#endif
}

void face_resized_to_panel(const uint16_t *resized, uint16_t *panel)
{
    for (int y = 0; y < FACE_SIDE; ++y)
    {
        memcpy(panel + (y + VIEW_Y) * PANEL_WIDTH + VIEW_X, resized + y * FACE_SIDE, FACE_SIDE * sizeof(uint16_t));
    }
}

void face_camera_to_rgb(const uint16_t *raw, uint8_t *rgb)
{
    for (int y = 0; y < FACE_SIDE; ++y)
    {
        for (int x = 0; x < FACE_SIDE; ++x)
        {
            uint16_t p = sample_camera(raw, x, y);
            *rgb++ = ((p >> 11) & 31) * 255 / 31;
            *rgb++ = ((p >> 5) & 63) * 255 / 63;
            *rgb++ = (p & 31) * 255 / 31;
        }
    }
}

void face_camera_to_panel(const uint16_t *raw, uint16_t *panel)
{
    for (int y = 0; y < FACE_SIDE; ++y)
    {
        for (int x = 0; x < FACE_SIDE; ++x)
        {
            panel[(y + VIEW_Y) * PANEL_WIDTH + x + VIEW_X] = sample_camera(raw, x, y);
        }
    }
}

static int clip(float x) { return x < 0 ? 0 : x > FACE_SIDE ? FACE_SIDE : (int)x; }

static bool face_region(const struct face_box *box, int *x1, int *y1, int *x2, int *y2)
{
    if (!isfinite(box->x1) || !isfinite(box->x2) || !isfinite(box->y1) || !isfinite(box->y2) || box->x2 <= box->x1 ||
        box->y2 <= box->y1)
    {
        return false;
    }
    /* Expand the face region to cover the detector's box uncertainty. */
    float px = (box->x2 - box->x1) * 0.2f, py = (box->y2 - box->y1) * 0.2f;
    *x1 = clip(floorf(box->x1 - px));
    *x2 = clip(ceilf(box->x2 + px));
    *y1 = clip(floorf(box->y1 - py));
    *y2 = clip(ceilf(box->y2 + py));
    return *x1 < *x2 && *y1 < *y2;
}

#if defined(FACE_USE_NEON)
static inline __attribute__((always_inline)) unsigned sum_lanes_u16(uint16x8_t lanes)
{
    const uint32x4_t pairs = vpaddlq_u16(lanes);
    const uint32x2_t halves = vadd_u32(vget_low_u32(pairs), vget_high_u32(pairs));
    return vget_lane_u32(halves, 0) + vget_lane_u32(halves, 1);
}
#endif

static void pixelate_block(uint16_t *block, unsigned width, unsigned height)
{
    const unsigned count = width * height;
#if defined(__ARM_FEATURE_MVE) && (__ARM_FEATURE_MVE & 1)
    uint16x8_t red = vdupq_n_u16(0), green = vdupq_n_u16(0), blue = vdupq_n_u16(0);
    const uint16x8_t green_mask = vdupq_n_u16(63);
    const uint16x8_t blue_mask = vdupq_n_u16(31);
    /* A lane sums at most two pixels per row across 16 rows. Predicated
     * loads zero the lanes beyond a clipped block's right edge.
     */
    for (unsigned x = 0; x < width; x += 8)
    {
        const mve_pred16_t valid = vctp16q(width - x);
        const uint16_t *row = block + x;
        for (unsigned y = 0; y < height; ++y, row += PANEL_WIDTH)
        {
            const uint16x8_t pixels = vldrhq_z_u16(row, valid);
            red = vaddq_u16(red, vshrq_n_u16(pixels, 11));
            green = vaddq_u16(green, vandq_u16(vshrq_n_u16(pixels, 5), green_mask));
            blue = vaddq_u16(blue, vandq_u16(pixels, blue_mask));
        }
    }
    const unsigned r = vaddvq_u16(red), g = vaddvq_u16(green), b = vaddvq_u16(blue);
    const uint16x8_t average = vdupq_n_u16(((r / count) << 11) | ((g / count) << 5) | (b / count));
    for (unsigned x = 0; x < width; x += 8)
    {
        const mve_pred16_t valid = vctp16q(width - x);
        uint16_t *row = block + x;
        for (unsigned y = 0; y < height; ++y, row += PANEL_WIDTH)
        {
            vstrhq_p_u16(row, average, valid);
        }
    }
#else
    unsigned r = 0, g = 0, b = 0;
    #if defined(FACE_USE_NEON)
    uint16x8_t red = vdupq_n_u16(0), green = vdupq_n_u16(0), blue = vdupq_n_u16(0);
    #endif
    for (unsigned y = 0; y < height; ++y)
    {
        const uint16_t *row = block + y * PANEL_WIDTH;
        unsigned x = 0;
    #if defined(FACE_USE_NEON)
        for (; x + 8 <= width; x += 8)
        {
            const uint16x8_t pixels = vld1q_u16(row + x);
            red = vaddq_u16(red, vshrq_n_u16(pixels, 11));
            green = vaddq_u16(green, vandq_u16(vshrq_n_u16(pixels, 5), vdupq_n_u16(63)));
            blue = vaddq_u16(blue, vandq_u16(pixels, vdupq_n_u16(31)));
        }
    #endif
        for (; x < width; ++x)
        {
            uint16_t p = row[x];
            r += (p >> 11) & 31;
            g += (p >> 5) & 63;
            b += p & 31;
        }
    }
    #if defined(FACE_USE_NEON)
    r += sum_lanes_u16(red);
    g += sum_lanes_u16(green);
    b += sum_lanes_u16(blue);
    #endif
    const uint16_t average = ((r / count) << 11) | ((g / count) << 5) | (b / count);
    for (unsigned y = 0; y < height; ++y)
    {
        uint16_t *row = block + y * PANEL_WIDTH;
        unsigned x = 0;
    #if defined(FACE_USE_NEON)
        const uint16x8_t pixels = vdupq_n_u16(average);
        for (; x + 8 <= width; x += 8)
            vst1q_u16(row + x, pixels);
    #endif
        for (; x < width; ++x)
            row[x] = average;
    }
#endif
}

void face_pixelate(uint16_t *panel, const struct face_box *box)
{
    int x1, y1, x2, y2;
    if (!face_region(box, &x1, &y1, &x2, &y2))
    {
        return;
    }
    for (int y = y1; y < y2; y += 16)
    {
        for (int x = x1; x < x2; x += 16)
        {
            unsigned width = x2 - x < 16 ? x2 - x : 16;
            unsigned height = y2 - y < 16 ? y2 - y : 16;
            pixelate_block(panel + (y + VIEW_Y) * PANEL_WIDTH + x + VIEW_X, width, height);
        }
    }
}

static const uint8_t font5x7[][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x5F, 0x00, 0x00}, {0x00, 0x07, 0x00, 0x07, 0x00},
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, {0x24, 0x2A, 0x7F, 0x2A, 0x12}, {0x23, 0x13, 0x08, 0x64, 0x62},
    {0x36, 0x49, 0x55, 0x22, 0x50}, {0x00, 0x05, 0x03, 0x00, 0x00}, {0x00, 0x1C, 0x22, 0x41, 0x00},
    {0x00, 0x41, 0x22, 0x1C, 0x00}, {0x08, 0x2A, 0x1C, 0x2A, 0x08}, {0x08, 0x08, 0x3E, 0x08, 0x08},
    {0x00, 0x50, 0x30, 0x00, 0x00}, {0x08, 0x08, 0x08, 0x08, 0x08}, {0x00, 0x60, 0x60, 0x00, 0x00},
    {0x20, 0x10, 0x08, 0x04, 0x02}, {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00},
    {0x42, 0x61, 0x51, 0x49, 0x46}, {0x21, 0x41, 0x45, 0x4B, 0x31}, {0x18, 0x14, 0x12, 0x7F, 0x10},
    {0x27, 0x45, 0x45, 0x45, 0x39}, {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03},
    {0x36, 0x49, 0x49, 0x49, 0x36}, {0x06, 0x49, 0x49, 0x29, 0x1E}, {0x00, 0x36, 0x36, 0x00, 0x00},
    {0x00, 0x56, 0x36, 0x00, 0x00}, {0x00, 0x08, 0x14, 0x22, 0x41}, {0x14, 0x14, 0x14, 0x14, 0x14},
    {0x41, 0x22, 0x14, 0x08, 0x00}, {0x02, 0x01, 0x51, 0x09, 0x06}, {0x32, 0x49, 0x79, 0x41, 0x3E},
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36}, {0x3E, 0x41, 0x41, 0x41, 0x22},
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x01, 0x01},
    {0x3E, 0x41, 0x41, 0x51, 0x32}, {0x7F, 0x08, 0x08, 0x08, 0x7F}, {0x00, 0x41, 0x7F, 0x41, 0x00},
    {0x20, 0x40, 0x41, 0x3F, 0x01}, {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
    {0x7F, 0x02, 0x04, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F}, {0x3E, 0x41, 0x41, 0x41, 0x3E},
    {0x7F, 0x09, 0x09, 0x09, 0x06}, {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46},
    {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01}, {0x3F, 0x40, 0x40, 0x40, 0x3F},
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, {0x7F, 0x20, 0x18, 0x20, 0x7F}, {0x63, 0x14, 0x08, 0x14, 0x63},
    {0x03, 0x04, 0x78, 0x04, 0x03}, {0x61, 0x51, 0x49, 0x45, 0x43},
};

static void text_colour(uint16_t *panel, int x, int y, const char *text, uint16_t colour)
{
    for (; *text; ++text, x += 12)
    {
        unsigned c = (unsigned char)*text;
        if (c < ' ' || c > 'Z')
        {
            c = '?';
        }
        for (int col = 0; col < 5; ++col)
        {
            for (int row = 0; row < 7; ++row)
            {
                if (!(font5x7[c - ' '][col] & (1U << row)))
                {
                    continue;
                }
                for (int dy = 0; dy < 2; ++dy)
                {
                    for (int dx = 0; dx < 2; ++dx)
                    {
                        int xx = x + 2 * col + dx, yy = y + 2 * row + dy;
                        if (xx >= 0 && xx < PANEL_WIDTH && yy >= 0 && yy < PANEL_HEIGHT)
                        {
                            panel[yy * PANEL_WIDTH + xx] = colour;
                        }
                    }
                }
            }
        }
    }
}

void face_text(uint16_t *panel, int x, int y, const char *text) { text_colour(panel, x, y, text, 0xffff); }

static void fill_preview(uint16_t *panel, int x1, int y1, int x2, int y2, uint16_t colour)
{
    for (int y = y1; y < y2; ++y)
    {
        for (int x = x1; x < x2; ++x)
        {
            panel[(y + VIEW_Y) * PANEL_WIDTH + x + VIEW_X] = colour;
        }
    }
}

bool face_overlay(uint16_t *panel, const struct face_box *box)
{
    int x1, y1, x2, y2;
    if (!isfinite(box->score) || !face_region(box, &x1, &y1, &x2, &y2))
    {
        return false;
    }
    const uint16_t yellow = 0xffe0;
    /* Two-pixel outline, inside exactly the region that was pixelated. */
    int w = x2 - x1 < 2 ? x2 - x1 : 2, h = y2 - y1 < 2 ? y2 - y1 : 2;
    fill_preview(panel, x1, y1, x2, y1 + h, yellow);
    fill_preview(panel, x1, y2 - h, x2, y2, yellow);
    fill_preview(panel, x1, y1, x1 + w, y2, yellow);
    fill_preview(panel, x2 - w, y1, x2, y2, yellow);
    float confidence = box->score < 0 ? 0 : box->score > 1 ? 1 : box->score;
    char label[16];
    snprintf(label, sizeof(label), "FACE %u%%", (unsigned)lroundf(confidence * 100));
    int width = (int)strlen(label) * 12 + 4, height = 18;
    /* Keep the complete label inside the preview, including clipped faces. */
    int lx = x1 + width > FACE_SIDE ? FACE_SIDE - width : x1;
    int ly = y1 >= height ? y1 - height : 0;
    fill_preview(panel, lx, ly, lx + width, ly + height, yellow);
    text_colour(panel, lx + VIEW_X + 2, ly + VIEW_Y + 2, label, 0);
    return true;
}
