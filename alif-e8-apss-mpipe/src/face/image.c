/* Copyright 2026 Arm Limited and/or its affiliates.
 * SPDX-License-Identifier: Apache-2.0
 * RGB565 crop and 2x2 averaging follow the pinned traffic-counter adapter.
 * See models/face/README.md for provenance. */
#include "image.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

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
            int xe = x + 16 < x2 ? x + 16 : x2, ye = y + 16 < y2 ? y + 16 : y2;
            unsigned r = 0, g = 0, b = 0, n = (xe - x) * (ye - y);
            for (int yy = y; yy < ye; ++yy)
            {
                for (int xx = x; xx < xe; ++xx)
                {
                    uint16_t p = panel[(yy + VIEW_Y) * PANEL_WIDTH + xx + VIEW_X];
                    r += (p >> 11) & 31;
                    g += (p >> 5) & 63;
                    b += p & 31;
                }
            }
            uint16_t p = ((r / n) << 11) | ((g / n) << 5) | (b / n);
            for (int yy = y; yy < ye; ++yy)
            {
                for (int xx = x; xx < xe; ++xx)
                {
                    panel[(yy + VIEW_Y) * PANEL_WIDTH + xx + VIEW_X] = p;
                }
            }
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
