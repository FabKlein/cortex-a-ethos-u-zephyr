/* Copyright 2026 Arm Limited and/or its affiliates.
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define FACE_MAX 16
struct face_box
{
    float x1, y1, x2, y2, score;
};
struct face_result
{
    uint32_t sequence, timestamp, count, elapsed_us;
    struct face_box boxes[FACE_MAX];
};
struct face_pipeline_status
{
    uint32_t captured, inferred, displayed, faces, blurred, overlaid, stale, released;
    uint32_t detector_us, result_age_ms, npu_completions;
    int32_t error, cpu_permille;
    uint32_t display_fps_milli, inference_fps_milli;
};
/* Test/control globals: request READY/PAUSED/PLAYING through the controller,
 * not from a streaming callback. A negative value means no request. */
extern volatile int32_t face_requested_state;
uint32_t app_npu_completed(void);
void face_load_sample(void);
int face_detector_init(void);
int face_detector_run(const uint8_t *rgb, struct face_result *out);
int face_detector_selftest(void);
#ifdef __cplusplus
}
#endif
