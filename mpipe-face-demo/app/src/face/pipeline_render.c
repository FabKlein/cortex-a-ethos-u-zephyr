/* Copyright 2026 Arm Limited and/or its affiliates.
 * SPDX-License-Identifier: Apache-2.0 */
#include "image.h"
#include "pipeline_internal.h"

#include <stdio.h>
#include <string.h>
#if defined(CONFIG_FACE_USB) || defined(CONFIG_FACE_DYNAMIC)
    #include "bridge.h"
#endif
#if defined(CONFIG_FACE_CAMERA) || defined(CONFIG_FACE_DYNAMIC)
    #include <zephyr/drivers/display.h>
    #include <zephyr/drivers/display/cdc200.h>
    #include <zephyr/drivers/mipi_dsi/dsi_dw.h>
    #include <zephyr/sys/barrier.h>
#endif

/* The preview worker carries the input token through all three stages:
 *
 * pixels + matching result --> pixelate into back buffer --> overlay --> present
 *                                                                      |
 *                                                      release input token
 *
 * The LCD path waits for the reload interrupt before reusing the front buffer.
 * USB and SDS finish reading the back buffer before the next render begins.
 */
#if defined(CONFIG_FACE_CAMERA) || defined(CONFIG_FACE_DYNAMIC)
static const struct device *const lcd = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
#endif
static uint16_t panel_back[PANEL_WIDTH * PANEL_HEIGHT] FACE_MEDIA_BUFFER;
#if !defined(CONFIG_FACE_CAMERA) && !defined(CONFIG_FACE_DYNAMIC)
static struct
{
    uint8_t *fb_addr;
    size_t fb_size;
}
#else
static struct cdc200_fb_desc
#endif
back = {.fb_addr = (uint8_t *)panel_back, .fb_size = sizeof(panel_back)};
/* Owned only by the preview worker, shared by its adjacent transform stages. */
static struct face_result rendered_result;
static bool rendered_valid;
static bool display_valid = true;

enum
{
    DETECTOR_STATUS_Y = 662,
    PIPELINE_STATUS_Y = 692,
    STATUS_TEXT_HEIGHT = 14
};

static int wait_for_detections(struct frame_context *context)
{
    if (face_lcd_mode())
    {
        /* A dropped inference produces a waiting frame after this deadline. */
        k_sem_take(&context->ready, K_MSEC(250));
        return 0;
    }
#if !defined(CONFIG_FACE_CAMERA)
    /* Host routes keep one frame in flight and wait for its own result. */
    while (k_sem_take(&context->ready, K_MSEC(100)))
    {
        if (!atomic_get(&pipeline_running))
        {
            return -EPIPE;
        }
    }
#endif
    return 0;
}

int face_blur_frame(struct mpipe_pad *pad, struct net_buf *in, struct net_buf **out)
{
    ARG_UNUSED(pad);
    *out = NULL;
    if (!display_valid)
    {
        net_buf_unref(in);
        return -EIO;
    }
    struct frame_context *context = mpipe_buffer_get_meta(in)->priv;
    int ret = wait_for_detections(context);
    if (ret)
    {
        net_buf_unref(in);
        return ret;
    }
    struct face_result result;
    bool valid = face_frame_result(context, &result);
    uint32_t age = k_uptime_get_32() - result.timestamp;
    FACE_STATUS_UPDATE(face_status.result_age_ms = age);
    rendered_result = result;
    rendered_valid = valid && (!face_lcd_mode() || age <= 500);
    uint16_t *panel = (uint16_t *)back.fb_addr;
    if (rendered_valid)
    {
#if defined(CONFIG_FACE_PREPARED_LCD)
        const bool lcd_mode = face_lcd_mode();
        if (!lcd_mode)
        {
            memset(panel, 0, back.fb_size);
        }
    #if defined(CONFIG_FACE_DMA_LCD)
        if (lcd_mode)
        {
            ret = face_dma_copy_to_panel(context->resized, panel);
            if (ret)
            {
                net_buf_unref(in);
                return ret;
            }
        }
        else
    #endif
        {
            face_resized_to_panel(context->resized, panel);
        }
#else
        memset(panel, 0, back.fb_size);
        face_camera_to_panel(context->raw, panel);
#endif
        for (unsigned i = 0; i < result.count; ++i)
        {
            face_pixelate(panel, &result.boxes[i]);
        }
        FACE_STATUS_UPDATE(face_status.blurred += result.count);
    }
    else
    {
        memset(panel, 0, back.fb_size);
        FACE_STATUS_UPDATE(++face_status.stale);
        face_text(panel, 42, 390, "WAITING FOR DETECTOR");
    }
    /* Preserve the immutable input token; subsequent stages run on this same
     * worker and render/commit the private back buffer. */
    *out = in;
    return 0;
}

int face_overlay_frame(struct mpipe_pad *pad, struct net_buf *in, struct net_buf **out)
{
    ARG_UNUSED(pad);
    *out = NULL;
    if (!display_valid)
    {
        net_buf_unref(in);
        return -EIO;
    }
    uint16_t *panel = (uint16_t *)back.fb_addr;
    if (rendered_valid)
    {
        for (unsigned i = 0; i < rendered_result.count; ++i)
        {
            if (face_overlay(panel, &rendered_result.boxes[i]))
            {
                FACE_STATUS_UPDATE(++face_status.overlaid);
            }
        }
    }
    char text[40];
    face_text(panel, 36, 46, "MPIPE FACE PRIVACY");
    face_text(panel, 36, 76, "YOLO26N EXECUTORCH U85");
#if defined(CONFIG_FACE_PREPARED_LCD)
    if (face_lcd_mode() && rendered_valid)
    {
        /* The preview copy replaces old face marks. Clear the changing
         * status text separately so shorter numbers leave no stale glyphs.
         */
        memset(panel + DETECTOR_STATUS_Y * PANEL_WIDTH,
               0,
               (PIPELINE_STATUS_Y + STATUS_TEXT_HEIGHT - DETECTOR_STATUS_Y) * PANEL_WIDTH * sizeof(*panel));
    }
#endif
    snprintf(text,
             sizeof(text),
             "FACES %u  DETECT %u MS",
             rendered_valid ? rendered_result.count : 0,
             rendered_valid ? rendered_result.elapsed_us / 1000 : 0);
    face_text(panel, 36, DETECTOR_STATUS_Y, text);
    struct face_pipeline_status status = face_status_snapshot();
    const char *transport = IS_ENABLED(CONFIG_FACE_SDS_TCP) ? "SDS" : (face_lcd_mode() ? "LCD" : "USB");
    snprintf(text,
             sizeof(text),
             "%s %u FPS  CPU %d%%",
             transport,
             status.display_fps_milli / 1000,
             status.cpu_permille / 10);
    face_text(panel, 36, PIPELINE_STATUS_Y, text);
    /* The input token remains immutable across the tee. This transform renders
     * into a private back buffer; the following sink only commits that render.
     * Pad caps describe the pixels owned by the input token. */
    *out = in;
    return 0;
}

#if defined(CONFIG_FACE_CAMERA) || defined(CONFIG_FACE_DYNAMIC)
static int lcd_present(void)
{
    uint8_t *old_front = display_get_framebuffer(lcd);
    barrier_dmem_fence_full();
    cdc200_swap_fb(lcd, 0, &back);
    int ret = -ETIMEDOUT;
    for (unsigned i = 0; i < 3; ++i)
    {
        ret = cdc200_wait_vsync(lcd, K_MSEC(100));
        /* A halt can expire the kernel wait before a pending reload IRQ is
         * serviced. The IRQ-updated front pointer proves the swap completed. */
        if (display_get_framebuffer(lcd) == back.fb_addr)
        {
            ret = 0;
            break;
        }
    }
    if (!ret && display_get_framebuffer(lcd) == back.fb_addr)
    {
        back.fb_addr = old_front;
        FACE_STATUS_UPDATE(++face_status.displayed);
    }
    else
    {
        /* A late swap can still complete. Neither framebuffer may be reused. */
        display_valid = false;
        if (!ret)
        {
            ret = -EIO;
        }
    }
    return ret;
}
#endif

int face_display_frame(struct mpipe_pad *pad, struct net_buf *in, struct net_buf **out)
{
    ARG_UNUSED(pad);
    *out = NULL;
    int ret;
#if defined(CONFIG_FACE_USB) || defined(CONFIG_FACE_DYNAMIC)
    #ifdef CONFIG_FACE_DYNAMIC
    if (face_usb_camera_mode())
    {
    #else
    {
    #endif
        const struct frame_context *context = mpipe_buffer_get_meta(in)->priv;
        ret = usb_bridge_present(
            back.fb_addr, context->sequence, context->session, rendered_valid ? rendered_result.count : 0);
        if (!ret)
        {
            FACE_STATUS_UPDATE(++face_status.displayed);
        }
        /* The next source acquisition waits for a new handshake after detach. */
        if (ret == -ECONNRESET)
        {
            ret = 0;
        }
        net_buf_unref(in);
        return ret;
    }
#endif
#if defined(CONFIG_FACE_CAMERA) || defined(CONFIG_FACE_DYNAMIC)
    if (face_lcd_mode())
    {
        ret = lcd_present();
        net_buf_unref(in);
        return ret;
    }
#endif
#if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
    const struct frame_context *context = mpipe_buffer_get_meta(in)->priv;
    ret = -EPIPE;
    if (rendered_valid && face_sds_frame_current(context))
    {
        ret = sds_write_frame(context->raw, back.fb_addr, context->timeslot, &rendered_result);
        if (!ret)
        {
            FACE_STATUS_UPDATE(++face_status.displayed);
        }
    }
    if (ret == -ENOTCONN || ret == -ECANCELED)
    {
        ret = -EPIPE;
    }
#else
    ret = -EPIPE;
#endif
    net_buf_unref(in);
    return ret;
}

#if defined(CONFIG_FACE_CAMERA) || defined(CONFIG_FACE_DYNAMIC)
int face_lcd_init(void)
{
    const struct device *panel = DEVICE_DT_GET(DT_NODELABEL(mw405));
    if (!device_is_ready(lcd) || !device_is_ready(panel) || !device_is_ready(DEVICE_DT_GET(DT_CHOSEN(zephyr_camera))))
        return -ENODEV;
    memset(panel_back, 0, sizeof(panel_back));
    for (int y = 0; y < FACE_SIDE; ++y)
        for (int x = 0; x < FACE_SIDE; ++x)
            panel_back[y * FACE_SIDE + x] = x < FACE_SIDE / 3 ? 0xf800 : x < 2 * FACE_SIDE / 3 ? 0x07e0 : 0x001f;
    struct display_buffer_descriptor desc = {
        .buf_size = FACE_SIDE * FACE_SIDE * 2, .width = FACE_SIDE, .height = FACE_SIDE, .pitch = FACE_SIDE};
    int ret = display_write(lcd, VIEW_X, VIEW_Y, &desc, panel_back);
    #if defined(CONFIG_FACE_PREPARED_LCD)
    /* The startup bars used panel_back as packed scratch. Establish black
     * margins on that buffer before using it as the first render target.
     */
    memset(panel_back, 0, sizeof(panel_back));
    #endif
    if (!ret)
        ret = dsi_dw_set_mode(DEVICE_DT_GET(DT_NODELABEL(mipi_dsi)), DSI_DW_VIDEO_MODE);
    if (!ret)
    {
        cdc200_set_enable(lcd, true);
        ret = display_blanking_off(panel);
        if (ret)
            cdc200_set_enable(lcd, false);
    }
    if (ret)
        return ret;
    k_sleep(K_SECONDS(3));
    return 0;
}
#endif

#ifdef CONFIG_FACE_DYNAMIC
bool face_lcd_usable(void) { return display_valid; }

int face_lcd_set_blanking(bool blank)
{
    const struct device *panel = DEVICE_DT_GET(DT_NODELABEL(mw405));
    return blank ? display_blanking_on(panel) : display_blanking_off(panel);
}
#endif
