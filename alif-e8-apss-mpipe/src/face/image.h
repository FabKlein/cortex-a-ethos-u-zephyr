/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "face.h"
#include <stdbool.h>
#include <stdint.h>
#define FACE_SIDE 416
#define FACE_CAMERA_WIDTH 640
#define FACE_CROP_SIDE 480
#define FACE_CROP_X ((FACE_CAMERA_WIDTH - FACE_CROP_SIDE) / 2)
#define PANEL_WIDTH 480
#define PANEL_HEIGHT 800
#define VIEW_X 32
#define VIEW_Y 192
void face_camera_to_rgb(const uint16_t *raw, uint8_t *rgb);
void face_camera_to_panel(const uint16_t *raw, uint16_t *panel);
void face_resize_packed_crop(const uint16_t *crop, uint16_t *resized);
void face_resize_camera_crop(const uint16_t *raw, uint16_t *resized);
void face_resized_to_rgb(const uint16_t *resized, uint8_t *rgb);
void face_resized_to_panel(const uint16_t *resized, uint16_t *panel);
void face_pixelate(uint16_t *panel, const struct face_box *box);
/* Outline the padded pixelated region and label it FACE <confidence>%. */
bool face_overlay(uint16_t *panel, const struct face_box *box);
void face_text(uint16_t *panel, int x, int y, const char *text);
