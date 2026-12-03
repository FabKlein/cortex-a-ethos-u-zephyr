/* SPDX-License-Identifier: Apache-2.0 */
#include "image.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check_packed_crop(uint16_t *raw, uint16_t *panel, uint8_t *rgb)
{
    uint16_t *crop = malloc(FACE_CROP_SIDE * FACE_CROP_SIDE * sizeof(*crop));
    uint16_t *resized = malloc(FACE_SIDE * FACE_SIDE * sizeof(*resized));
    uint16_t *expected_panel = calloc(PANEL_WIDTH * PANEL_HEIGHT, sizeof(*expected_panel));
    uint8_t *expected_rgb = malloc(FACE_SIDE * FACE_SIDE * 3);
    assert(crop && resized && expected_panel && expected_rgb);

    /* Exercise independent channel carries and the first and last crop rows. */
    uint32_t state = 1;
    for (int i = 0; i < FACE_CAMERA_WIDTH * FACE_CROP_SIDE; ++i)
    {
        state = state * 1664525U + 1013904223U;
        raw[i] = state >> 16;
    }
    for (int y = 0; y < FACE_CROP_SIDE; ++y)
    {
        memcpy(crop + y * FACE_CROP_SIDE, raw + y * FACE_CAMERA_WIDTH + FACE_CROP_X, FACE_CROP_SIDE * sizeof(*crop));
    }
    face_camera_to_panel(raw, expected_panel);
    face_camera_to_rgb(raw, expected_rgb);
    memset(panel, 0, PANEL_WIDTH * PANEL_HEIGHT * sizeof(*panel));
    face_resize_packed_crop(crop, resized);
    face_resized_to_rgb(resized, rgb);
    face_resized_to_panel(resized, panel);
    assert(!memcmp(panel, expected_panel, PANEL_WIDTH * PANEL_HEIGHT * sizeof(*panel)));
    assert(!memcmp(rgb, expected_rgb, FACE_SIDE * FACE_SIDE * 3));

    /* APSS samples directly from the strided camera frame. */
    face_resize_camera_crop(raw, resized);
    face_resized_to_rgb(resized, rgb);
    face_resized_to_panel(resized, panel);
    assert(!memcmp(panel, expected_panel, PANEL_WIDTH * PANEL_HEIGHT * sizeof(*panel)));
    assert(!memcmp(rgb, expected_rgb, FACE_SIDE * FACE_SIDE * 3));

    free(crop);
    free(resized);
    free(expected_panel);
    free(expected_rgb);
}

int main(void)
{
    uint16_t *raw = malloc(640 * 480 * sizeof(*raw));
    uint16_t *panel = malloc(PANEL_WIDTH * PANEL_HEIGHT * sizeof(*panel));
    uint8_t *rgb = malloc(FACE_SIDE * FACE_SIDE * 3);
    assert(raw && panel && rgb);
    for (int y = 0; y < 480; ++y)
        for (int x = 0; x < 640; ++x)
            raw[y * 640 + x] = ((x & 31) << 11) | ((y & 63) << 5) | ((x + y) & 31);
    memset(panel, 0, PANEL_WIDTH * PANEL_HEIGHT * 2);
    face_camera_to_panel(raw, panel);
    face_camera_to_rgb(raw, rgb);
    /* Inference and display must use exactly the same crop/scale and colours. */
    for (int y = 0; y < FACE_SIDE; ++y)
        for (int x = 0; x < FACE_SIDE; ++x)
        {
            uint16_t p = panel[(y + VIEW_Y) * PANEL_WIDTH + x + VIEW_X];
            int i = (y * FACE_SIDE + x) * 3;
            assert(rgb[i] == ((p >> 11) & 31) * 255 / 31);
            assert(rgb[i + 1] == ((p >> 5) & 63) * 255 / 63);
            assert(rgb[i + 2] == (p & 31) * 255 / 31);
        }
    struct face_box invalid[] = {
        {NAN, 0, 100, 100, 1}, {0, 0, INFINITY, 100, 1}, {200, 200, 100, 100, 1}, {-200, -200, -100, -100, 1}};
    uint16_t before = panel[VIEW_Y * PANEL_WIDTH + VIEW_X];
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
        face_pixelate(panel, &invalid[i]);
    assert(panel[VIEW_Y * PANEL_WIDTH + VIEW_X] == before);
    struct face_box full = {-20, -20, 450, 450, 1};
    face_pixelate(panel, &full);
    for (int y = 0; y < PANEL_HEIGHT; ++y)
        for (int x = 0; x < PANEL_WIDTH; ++x)
        {
            if (x < VIEW_X || x >= VIEW_X + FACE_SIDE || y < VIEW_Y || y >= VIEW_Y + FACE_SIDE)
                assert(panel[y * PANEL_WIDTH + x] == 0);
            else
            {
                int bx = (x - VIEW_X) / 16 * 16 + VIEW_X;
                int by = (y - VIEW_Y) / 16 * 16 + VIEW_Y;
                assert(panel[y * PANEL_WIDTH + x] == panel[by * PANEL_WIDTH + bx]);
            }
        }
    /* Text clipping also stays within the allocated panel, including edges. */
    face_text(panel, -10, -8, "FACE");
    face_text(panel, PANEL_WIDTH - 1, PANEL_HEIGHT - 1, "FACE");
    memset(panel, 0, PANEL_WIDTH * PANEL_HEIGHT * 2);
    for (int y = 0; y < FACE_SIDE; ++y)
        for (int x = 0; x < FACE_SIDE; ++x)
            panel[(y + VIEW_Y) * PANEL_WIDTH + x + VIEW_X] = 0x7bef;
    struct face_box face = {100, 100, 200, 200, 0.84f};
    assert(face_overlay(panel, &face));
    /* Outline agrees with pixelation's 20% padding; centre is untouched. */
    assert(panel[(80 + VIEW_Y) * PANEL_WIDTH + 80 + VIEW_X] == 0xffe0);
    assert(panel[(219 + VIEW_Y) * PANEL_WIDTH + 219 + VIEW_X] == 0xffe0);
    assert(panel[(150 + VIEW_Y) * PANEL_WIDTH + 150 + VIEW_X] == 0x7bef);
    /* Black F on a yellow label; the '8' in FACE 84% has a blank middle-left. */
    assert(panel[(62 + VIEW_Y) * PANEL_WIDTH + 80 + VIEW_X] == 0xffe0);
    assert(panel[(64 + VIEW_Y) * PANEL_WIDTH + 82 + VIEW_X] == 0);
    assert(panel[(70 + VIEW_Y) * PANEL_WIDTH + 142 + VIEW_X] == 0xffe0);
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
        assert(!face_overlay(panel, &invalid[i]));
    face.score = NAN;
    assert(!face_overlay(panel, &face));
    /* Near every edge, including a one-pixel sliver, labels stay in the view. */
    struct face_box edges[] = {
        full, {410, 410, 420, 420, 1.5f}, {-2, -2, 1, 1, -1}, {415.9f, 415.9f, 416.1f, 416.1f, 1}};
    for (unsigned i = 0; i < sizeof(edges) / sizeof(edges[0]); ++i)
        assert(face_overlay(panel, &edges[i]));
    for (int y = 0; y < PANEL_HEIGHT; ++y)
        for (int x = 0; x < PANEL_WIDTH; ++x)
            if (x < VIEW_X || x >= VIEW_X + FACE_SIDE || y < VIEW_Y || y >= VIEW_Y + FACE_SIDE)
                assert(panel[y * PANEL_WIDTH + x] == 0);
    check_packed_crop(raw, panel, rgb);
    free(raw);
    free(panel);
    free(rgb);
    puts("PASS: packed-crop equivalence, crop/RGB alignment, pixelation, overlay bounds/colour/confidence, black "
         "borders");
}
