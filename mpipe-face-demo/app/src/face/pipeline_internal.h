/* Copyright 2026 Arm Limited and/or its affiliates.
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once

#ifdef CONFIG_FACE_FVP_MEMORY
#define FACE_MEDIA_BUFFER __aligned(64)
#else
#define FACE_MEDIA_BUFFER __attribute__((section(".alif_media"), aligned(64)))
#endif

#include "face.h"
#include <zephyr/mpipe/mpipe.h>

#if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
    #include "client.h"
#endif

/* A token pins the pixels owned by its slot. Once a worker drops it, the
 * saved sequence and session identify any result still being computed.
 */
struct frame_context
{
    uint32_t sequence, session;
#if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
    uint32_t timeslot;
#endif
    const uint16_t *raw;
#if defined(CONFIG_FACE_PREPARED_LCD)
    const uint16_t *resized;
    const uint8_t *prepared_rgb;
#endif
    bool valid;
    struct face_result result;
    struct k_sem ready;
};

#if defined(CONFIG_FACE_DMA_CROP)
int face_dma_crop_init(void);
int face_dma_crop(const uint16_t *raw);
void face_dma_resize(uint16_t *resized);
int face_dma_copy_to_panel(const uint16_t *resized, uint16_t *panel);
#endif

int face_graph_init(void);
struct mpipe_element *face_graph(void);
int face_hardware_init(void);
bool face_lcd_mode(void);
bool face_frame_result(struct frame_context *context, struct face_result *result);
int face_blur_frame(struct mpipe_pad *pad, struct net_buf *in, struct net_buf **out);
int face_overlay_frame(struct mpipe_pad *pad, struct net_buf *in, struct net_buf **out);
int face_display_frame(struct mpipe_pad *pad, struct net_buf *in, struct net_buf **out);

#if !defined(CONFIG_FACE_USB)
int face_camera_init(void);
#endif
#if defined(CONFIG_FACE_CAMERA) || defined(CONFIG_FACE_DYNAMIC)
int face_lcd_init(void);
#endif

#if !defined(CONFIG_FACE_CAMERA)
extern atomic_t pipeline_running;
extern struct k_sem input_free;
#endif
#if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
/* The controller sets admission/mode, and the source reports terminal status. */
extern atomic_t sds_admitting, active_sds_mode, sds_source_status;
void face_input_reset(void);
bool face_sds_frame_current(const struct frame_context *context);
#endif
#ifdef CONFIG_FACE_DYNAMIC
enum run_mode
{
    MODE_OFF,
    MODE_LCD,
    MODE_USB_CAMERA,
    MODE_SDS
};
extern atomic_t current_mode;
bool face_usb_camera_mode(void);
void face_graph_set_leaky(bool leaky);
bool face_lcd_usable(void);
int face_lcd_set_blanking(bool blank);
#endif

extern struct face_pipeline_status face_status;
extern struct k_spinlock face_status_lock;
struct face_pipeline_status face_status_snapshot(void);

/* Keep updates short. Never call a blocking function with this lock held. */
#define FACE_STATUS_UPDATE(update)                                                                                     \
    do                                                                                                                 \
    {                                                                                                                  \
        k_spinlock_key_t key = k_spin_lock(&face_status_lock);                                                         \
        update;                                                                                                        \
        k_spin_unlock(&face_status_lock, key);                                                                         \
    } while (0)
