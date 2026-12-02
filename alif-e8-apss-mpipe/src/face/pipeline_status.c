/* Copyright 2026 Arm Limited and/or its affiliates.
 * SPDX-License-Identifier: Apache-2.0 */
#include "pipeline_internal.h"

#include <zephyr/sys/cpu_load.h>
#include <zephyr/sys/printk.h>

/* Keep the named status struct available to a halted debugger. Live readers
 * take a snapshot under the same lock as the controller and graph workers.
 */
struct face_pipeline_status face_status;
struct k_spinlock face_status_lock;

struct face_pipeline_status face_status_snapshot(void)
{
    k_spinlock_key_t key = k_spin_lock(&face_status_lock);
    struct face_pipeline_status status = face_status;
    k_spin_unlock(&face_status_lock, key);
    return status;
}

void face_load_sample(void)
{
    static uint32_t last_ms, last_displayed, last_inferred;
    uint32_t now = k_uptime_get_32(), dt = now - last_ms;
    uint32_t completions = app_npu_completed();
    int32_t cpu = dt ? cpu_load_get(true) : 0;

    k_spinlock_key_t key = k_spin_lock(&face_status_lock);
    if (dt)
    {
        face_status.cpu_permille = cpu;
        face_status.display_fps_milli = (uint64_t)(face_status.displayed - last_displayed) * 1000000U / dt;
        face_status.inference_fps_milli = (uint64_t)(face_status.inferred - last_inferred) * 1000000U / dt;
    }
    last_ms = now;
    last_displayed = face_status.displayed;
    last_inferred = face_status.inferred;
    face_status.npu_completions = completions;
    struct face_pipeline_status status = face_status;
    k_spin_unlock(&face_status_lock, key);

    printk("mpipe: cap=%u infer=%u lcd=%u faces=%u blur=%u overlay=%u stale=%u released=%u "
           "det=%uus age=%ums cpu=%d/1000 U85 completions=%u err=%d\n",
           status.captured,
           status.inferred,
           status.displayed,
           status.faces,
           status.blurred,
           status.overlaid,
           status.stale,
           status.released,
           status.detector_us,
           status.result_age_ms,
           status.cpu_permille,
           status.npu_completions,
           status.error);
}
