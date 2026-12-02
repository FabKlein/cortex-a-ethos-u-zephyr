/* Copyright 2026 Arm Limited and/or its affiliates.
 * SPDX-License-Identifier: Apache-2.0 */
#include "image.h"
#include "pipeline_internal.h"
#include <zephyr/drivers/video.h>
#include <zephyr/kernel.h>
#if defined(CONFIG_FACE_USB) || defined(CONFIG_FACE_DYNAMIC)
    #include "bridge.h"
#endif
#if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
    #include "client.h"
#endif
#include <string.h>
#include <zephyr/mpipe/base/mpipe_queue.h>
#include <zephyr/mpipe/base/mpipe_tee.h>
#include <zephyr/mpipe/mpipe.h>
#include <zephyr/sys/printk.h>

/* Each tee branch holds a reference to the same raw capture.
 *
 * source --> tee --> inference queue --> U85 --> per-capture result + signal
 *             |                                           |
 *             +----> preview queue -----------------------+--> render --> sink
 *
 * Inference drops its raw reference after copying the crop. The final token
 * release returns the capture to the camera or lets the host submit again.
 */
#define FRAME_BYTES (640 * 480 * 2)
#define E(x) ((struct mpipe_element *)&(x))
#if !defined(CONFIG_FACE_USB)
static const struct device *const cam = DEVICE_DT_GET(DT_CHOSEN(zephyr_camera));
    #define CAPTURE_COUNT 2
#else
    #define CAPTURE_COUNT 1
#endif
#if !defined(CONFIG_FACE_CAMERA)
atomic_t pipeline_running;
K_SEM_DEFINE(input_free, 1, 1);
#endif
#if defined(CONFIG_FACE_USB) || defined(CONFIG_FACE_DYNAMIC)
bool face_usb_playing(void) { return atomic_get(&pipeline_running); }
#endif

#ifdef CONFIG_FACE_DYNAMIC
bool face_usb_camera_mode(void) { return atomic_get(&current_mode) == MODE_USB_CAMERA; }
#endif

bool face_lcd_mode(void)
{
#ifdef CONFIG_FACE_DYNAMIC
    return atomic_get(&current_mode) == MODE_LCD;
#else
    return IS_ENABLED(CONFIG_FACE_CAMERA);
#endif
}

#if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
atomic_t sds_admitting, sds_source_status, active_sds_mode;
static uint32_t sds_epoch, sds_sequence, first_camera_ms, prior_camera_slot;

static bool accepts_host_input(void)
{
    #ifdef CONFIG_FACE_DYNAMIC
    if (face_usb_camera_mode())
    {
        return atomic_get(&pipeline_running);
    }
    #endif
    return atomic_get(&sds_admitting) && sds_requested_mode() == atomic_get(&active_sds_mode);
}
#endif
static uint8_t capture[CAPTURE_COUNT][FRAME_BYTES] __attribute__((section(".alif_media"), aligned(64)));
/* CPU-only staging and result metadata stay in cacheable SRAM0. */
static uint8_t rgb[FACE_SIDE * FACE_SIDE * 3] __aligned(64);
#if !defined(CONFIG_FACE_USB)
static struct video_buffer *vbuf[CAPTURE_COUNT];
#endif
static struct frame_context frame_info[CAPTURE_COUNT];
static struct mpipe graph;
static struct mpipe_src source;
static struct mpipe_tee tee;
static struct mpipe_queue inference_queue, preview_queue;
static struct mpipe_sink detector, display;
static struct mpipe_transform blur, overlay;
static struct mpipe_structure raw_caps;
static struct mpipe_buffer_pool camera_pool;
static struct k_spinlock result_lock;
static atomic_t streaming;
K_MUTEX_DEFINE(camera_lock);
NET_BUF_POOL_FIXED_DEFINE(wrappers, 2, 1, sizeof(struct mpipe_buffer_meta), mpipe_buffer_destroy);

static int
enum_caps(struct mpipe_pad *pad, uint32_t index, const struct mpipe_structure *filter, struct mpipe_structure *out)
{
    ARG_UNUSED(pad);
    return index ? -ENOENT : mpipe_pad_enum_filter(&raw_caps, filter, out);
}

static int pool_configure(struct mpipe_buffer_pool *pool, const struct mpipe_structure *caps)
{
    ARG_UNUSED(pool);
    struct mpipe_structure accepted;
    return mpipe_pad_enum_filter(&raw_caps, caps, &accepted);
}

static int pool_set_config(struct mpipe_buffer_pool *pool, const struct mpipe_buffer_pool_config *cfg)
{
    if (cfg->size > FRAME_BYTES || cfg->min_buffers > CAPTURE_COUNT || cfg->max_buffers < CAPTURE_COUNT ||
        !cfg->align || 64 % cfg->align)
    {
        return -ENOSPC;
    }
    pool->config = *cfg;
    pool->config.size = FRAME_BYTES;
    pool->config.min_buffers = pool->config.max_buffers = CAPTURE_COUNT;
    return 0;
}

static int pool_start(struct mpipe_buffer_pool *pool)
{
    ARG_UNUSED(pool);
#if defined(CONFIG_FACE_USB)
    k_sem_reset(&input_free);
    k_sem_give(&input_free);
    atomic_set(&streaming, 1);
    usb_bridge_streaming(true);
    return 0;
#else
    #if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
    if (atomic_get(&active_sds_mode) == SDS_PLAY)
    {
        atomic_set(&streaming, 1);
        return 0;
    }
    #endif
    k_mutex_lock(&camera_lock, K_FOREVER);
    int ret = 0;
    for (unsigned i = 0; i < ARRAY_SIZE(vbuf); ++i)
    {
        if (!vbuf[i])
        {
            vbuf[i] = video_import_buffer(capture[i], FRAME_BYTES);
        }
        if (!vbuf[i])
        {
            ret = -ENOMEM;
            break;
        }
        vbuf[i]->type = VIDEO_BUF_TYPE_OUTPUT;
        ret = video_enqueue(cam, vbuf[i]);
        if (ret)
        {
            break;
        }
    }
    if (!ret)
    {
        ret = video_stream_start(cam, VIDEO_BUF_TYPE_OUTPUT);
    }
    if (!ret)
    {
        atomic_set(&streaming, 1);
    }
    else
    {
        /* Failed negotiation/start must not leave half an input queue around. */
        video_stream_stop(cam, VIDEO_BUF_TYPE_OUTPUT);
        video_driver_flush(cam, true);
        struct video_buffer *unused;
        while (!video_dequeue(cam, &unused, K_NO_WAIT))
        {
        }
    }
    k_mutex_unlock(&camera_lock);
    return ret;
#endif
}

static int pool_stop(struct mpipe_buffer_pool *pool)
{
    ARG_UNUSED(pool);
#if defined(CONFIG_FACE_USB)
    atomic_clear(&streaming);
    usb_bridge_streaming(false);
    return 0;
#else
    #if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
    if (atomic_get(&active_sds_mode) == SDS_PLAY)
    {
        atomic_clear(&streaming);
        return 0;
    }
    #endif
    /* Serialize stop against the last reference returning a DMA buffer. */
    k_mutex_lock(&camera_lock, K_FOREVER);
    atomic_clear(&streaming);
    int ret = video_stream_stop(cam, VIDEO_BUF_TYPE_OUTPUT);
    if (!ret)
    {
        ret = video_driver_flush(cam, true);
    }
    struct video_buffer *unused;
    while (!video_dequeue(cam, &unused, K_NO_WAIT))
    {
    }
    k_mutex_unlock(&camera_lock);
    return ret;
#endif
}

static int pool_release(struct mpipe_buffer_pool *pool, struct net_buf *buf)
{
    ARG_UNUSED(pool);
#if defined(CONFIG_FACE_USB)
    ARG_UNUSED(buf);
    k_sem_give(&input_free);
    FACE_STATUS_UPDATE(++face_status.released);
    return 0;
#else
    struct mpipe_buffer_meta *meta = mpipe_buffer_get_meta(buf);
    #if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
    if (!meta->driver_buf)
    {
        FACE_STATUS_UPDATE(++face_status.released);
        k_sem_give(&input_free);
        return 0;
    }
    #endif
    k_mutex_lock(&camera_lock, K_FOREVER);
    int ret = atomic_get(&streaming) ? video_enqueue(cam, meta->driver_buf) : 0;
    k_mutex_unlock(&camera_lock);
    FACE_STATUS_UPDATE(++face_status.released);
    if (ret)
    {
        FACE_STATUS_UPDATE(face_status.error = ret);
    }
    #if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
    if (ret)
    {
        atomic_set(&sds_source_status, ret);
    }
    if (!face_lcd_mode())
    {
        k_sem_give(&input_free);
    }
    #endif
    return ret;
#endif
}

#if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
static int host_acquire(struct mpipe_buffer_pool *pool, struct net_buf **out)
{
    do
    {
        if (!accepts_host_input())
        {
            return -EPIPE;
        }
    } while (k_sem_take(&input_free, K_MSEC(40)));

    if (!accepts_host_input())
    {
        k_sem_give(&input_free);
        return -EPIPE;
    }
    struct video_buffer *vb = NULL;
    uint32_t timestamp = 0, timeslot = 0;
    void *pixels = capture[0];
    unsigned index = 0;
    int ret = 0;
    #ifdef CONFIG_FACE_DYNAMIC
    uint32_t usb_sequence = 0, usb_generation = 0;
    if (face_usb_camera_mode())
    {
        ret = usb_bridge_receive(NULL, &usb_sequence, &usb_generation);
    }
    #endif
    if (!ret && atomic_get(&active_sds_mode) == SDS_PLAY)
    {
        ret = sds_read_frame(capture[0], &timeslot);
        timestamp = k_uptime_get_32();
    }
    else if (!ret)
    {
        int64_t deadline = k_uptime_get() + 2000;
        do
        {
            ret = video_dequeue(cam, &vb, K_MSEC(40));
        } while (ret == -EAGAIN && accepts_host_input() && k_uptime_get() < deadline);
        if (!ret)
        {
            index = vb == vbuf[0] ? 0 : 1;
            pixels = vb->buffer;
            timestamp = vb->timestamp;
            if (!sds_sequence)
            {
                first_camera_ms = timestamp;
            }
            timeslot = timestamp - first_camera_ms;
            if (vb->bytesused != FRAME_BYTES || (sds_sequence && timeslot <= prior_camera_slot))
            {
                ret = -EBADMSG;
            }
        }
    }
    if (!ret && !accepts_host_input())
    {
        ret = -EPIPE;
    }
    if (!ret)
    {
        *out = net_buf_alloc_with_data(&wrappers, pixels, 0, K_NO_WAIT);
        if (!*out)
        {
            ret = -ENOBUFS;
        }
    }
    if (ret)
    {
        if (vb)
        {
            k_mutex_lock(&camera_lock, K_FOREVER);
            if (atomic_get(&streaming))
            {
                int enqueue_ret = video_enqueue(cam, vb);
                if (enqueue_ret)
                {
                    ret = enqueue_ret;
                }
            }
            k_mutex_unlock(&camera_lock);
        }
        k_sem_give(&input_free);
        if (ret == -EAGAIN)
        {
            ret = accepts_host_input() ? -ETIMEDOUT : -EPIPE;
        }
        if (ret != -EPIPE)
        {
            atomic_set(&sds_source_status, ret);
        }
        return ret;
    }

    struct frame_context *context = &frame_info[index];
    context->sequence = ++sds_sequence;
    context->session = sds_epoch;
    #ifdef CONFIG_FACE_DYNAMIC
    if (face_usb_camera_mode())
    {
        context->sequence = usb_sequence;
        context->session = usb_generation;
    }
    #endif
    context->timeslot = timeslot;
    context->raw = pixels;
    context->valid = false;
    k_sem_reset(&context->ready);
    prior_camera_slot = timeslot;
    *mpipe_buffer_get_meta(*out) = (struct mpipe_buffer_meta){
        .pool = pool,
        .bytes_used = FRAME_BYTES,
        .timestamp = timestamp,
        .driver_buf = vb,
        .priv = context,
    };
    FACE_STATUS_UPDATE(++face_status.captured);
    return 0;
}
#endif

static int pool_acquire(struct mpipe_buffer_pool *pool, struct net_buf **out)
{
#if defined(CONFIG_FACE_USB)
    while (atomic_get(&streaming))
    {
        if (!face_usb_playing())
            return -EPIPE;
        if (k_sem_take(&input_free, K_MSEC(100)))
            continue;
        uint32_t sequence, session;
        int ret = usb_bridge_receive(capture[0], &sequence, &session);
        if (ret)
        {
            k_sem_give(&input_free);
            return ret;
        }
        struct net_buf *buf = net_buf_alloc_with_data(&wrappers, capture[0], 0, K_NO_WAIT);
        if (!buf)
        {
            k_sem_give(&input_free);
            return -ENOBUFS;
        }
        frame_info[0].sequence = sequence;
        frame_info[0].session = session;
        frame_info[0].raw = (uint16_t *)capture[0];
        frame_info[0].valid = false;
        k_sem_reset(&frame_info[0].ready);
        *mpipe_buffer_get_meta(buf) = (struct mpipe_buffer_meta){
            .pool = pool, .bytes_used = FRAME_BYTES, .timestamp = k_uptime_get_32(), .priv = &frame_info[0]};
        FACE_STATUS_UPDATE(++face_status.captured);
        *out = buf;
        return 0;
    }
    return -EPIPE;
#else
    #if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
    if (!face_lcd_mode())
    {
        return host_acquire(pool, out);
    }
    #endif
    #if defined(CONFIG_FACE_CAMERA) || defined(CONFIG_FACE_DYNAMIC)
    struct video_buffer *vb;
    int ret;
    unsigned empty_waits = 0;
    while (atomic_get(&streaming))
    {
        if (graph.bin.element.current_state != MPIPE_STATE_PLAYING)
        {
            return -EPIPE;
        }
        ret = video_dequeue(cam, &vb, K_MSEC(100));
        if (ret == -EAGAIN)
        {
            /* The architectural timer keeps ticking while a debugger halts
             * the CPU. Count completed waits, not elapsed halted wall time. */
            if (++empty_waits >= 30)
            {
                return -ETIMEDOUT;
            }
            continue;
        }
        if (ret)
        {
            return ret;
        }
        /* Only a small ownership token is allocated. The 614400-byte payload
         * is external: net_buf's 16-bit len cannot describe a video frame. */
        struct net_buf *buf = net_buf_alloc_with_data(&wrappers, vb->buffer, 0, K_NO_WAIT);
        if (!buf)
        {
            return -ENOBUFS;
        }
        unsigned i = vb == vbuf[0] ? 0 : 1;
        k_spinlock_key_t key = k_spin_lock(&result_lock);
        FACE_STATUS_UPDATE(frame_info[i].sequence = ++face_status.captured);
        frame_info[i].raw = (const uint16_t *)vb->buffer;
        frame_info[i].valid = false;
        k_sem_reset(&frame_info[i].ready);
        k_spin_unlock(&result_lock, key);
        struct mpipe_buffer_meta *meta = mpipe_buffer_get_meta(buf);
        *meta = (struct mpipe_buffer_meta){.pool = pool,
                                           .bytes_used = vb->bytesused,
                                           .timestamp = k_uptime_get_32(),
                                           .driver_buf = vb,
                                           .priv = &frame_info[i]};
        if (vb->bytesused < FRAME_BYTES)
        {
            net_buf_unref(buf);
            return -EIO;
        }
        *out = buf;
        return 0;
    }
    return -EPIPE;
    #else
    return -EPIPE;
    #endif
#endif
}

static int detect_frame(struct mpipe_pad *pad, struct net_buf *in, struct net_buf **out)
{
    ARG_UNUSED(pad);
    *out = NULL;
    const struct mpipe_buffer_meta *meta = mpipe_buffer_get_meta(in);
    struct frame_context *context = meta->priv;
    struct face_result result = {.timestamp = meta->timestamp, .sequence = context->sequence};
    const uint32_t session = context->session;
    face_camera_to_rgb(context->raw, rgb);
    /* Release DMA ownership before waiting for U85: otherwise two capture
     * buffers could both be held behind this queue and stop the preview. */
    net_buf_unref(in);
    int ret = face_detector_run(rgb, &result);
    if (ret)
    {
        return ret;
    }
    k_spinlock_key_t key = k_spin_lock(&result_lock);
    /* A leaky preview queue may already have released this capture. Publish
     * only if the context still refers to the frame we actually inferred. */
    if (context->sequence == result.sequence && context->session == session)
    {
        context->result = result;
        context->valid = true;
        k_sem_give(&context->ready);
    }
    k_spin_unlock(&result_lock, key);
    key = k_spin_lock(&face_status_lock);
    ++face_status.inferred;
    face_status.faces = result.count;
    face_status.detector_us = result.elapsed_us;
    k_spin_unlock(&face_status_lock, key);
    return 0;
}

int face_graph_init(void)
{
    int ret;
#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        ret = (expr);                                                                                                  \
        if (ret)                                                                                                       \
        {                                                                                                              \
            return ret;                                                                                                \
        }                                                                                                              \
    } while (0)
    CHECK(mpipe_structure_init_fields(&raw_caps,
                                      MPIPE_MEDIA_VIDEO,
                                      MPIPE_CAPS_PIXEL_FORMAT,
                                      MPIPE_TYPE_UINT,
                                      VIDEO_PIX_FMT_RGB565,
                                      MPIPE_CAPS_IMAGE_WIDTH,
                                      MPIPE_TYPE_UINT,
                                      640,
                                      MPIPE_CAPS_IMAGE_HEIGHT,
                                      MPIPE_TYPE_UINT,
                                      480,
                                      MPIPE_CAPS_END));
    for (unsigned i = 0; i < ARRAY_SIZE(frame_info); ++i)
    {
        k_sem_init(&frame_info[i].ready, 0, 1);
    }
    CHECK(mpipe_pipeline_init(&graph, 0));
    CHECK(mpipe_src_init(&source, 1));
    CHECK(mpipe_tee_init(&tee, 2));
    CHECK(mpipe_queue_init(&inference_queue, 3));
    CHECK(mpipe_sink_init(&detector, 4));
    CHECK(mpipe_queue_init(&preview_queue, 5));
    CHECK(mpipe_transform_init(&blur, 6));
    CHECK(mpipe_transform_init(&overlay, 7));
    CHECK(mpipe_sink_init(&display, 8));
    mpipe_buffer_pool_init(&camera_pool);
    camera_pool.nb_pool = &wrappers;
    camera_pool.configure = pool_configure;
    camera_pool.set_config = pool_set_config;
    camera_pool.start = pool_start;
    camera_pool.stop = pool_stop;
    camera_pool.acquire_buffer = pool_acquire;
    camera_pool.release_buffer = pool_release;
    struct mpipe_buffer_pool_config cfg = {FRAME_BYTES, 64, CAPTURE_COUNT, CAPTURE_COUNT};
    CHECK(mpipe_buffer_pool_set_req_config(&camera_pool, &cfg));
    source.pool = &camera_pool;
    source.src_pad.enum_caps_fn = enum_caps;
    detector.sink_pad.enum_caps_fn = enum_caps;
    display.sink_pad.enum_caps_fn = enum_caps;
    detector.sink_pad.process_fn = detect_frame;
    blur.sink_pad.process_fn = face_blur_frame;
    overlay.sink_pad.process_fn = face_overlay_frame;
    display.sink_pad.process_fn = face_display_frame;
    inference_queue.size = preview_queue.size = 1;
    inference_queue.leak = preview_queue.leak =
        IS_ENABLED(CONFIG_FACE_CAMERA) ? MPIPE_BASE_QUEUE_LEAK_OLDEST : MPIPE_BASE_QUEUE_LEAK_NONE;
    inference_queue.thread.priority = 9;
    preview_queue.thread.priority = 8;
    CHECK(mpipe_bin_add((struct mpipe_bin *)&graph,
                        E(source),
                        E(tee),
                        E(inference_queue),
                        E(detector),
                        E(preview_queue),
                        E(blur),
                        E(overlay),
                        E(display),
                        NULL));
    CHECK(mpipe_element_link(E(source), E(tee), NULL));
    CHECK(mpipe_element_link(E(tee), E(inference_queue), E(detector), NULL));
    CHECK(mpipe_element_link(E(tee), E(preview_queue), E(blur), E(overlay), E(display), NULL));
    struct mpipe_element *elements[] = {
        E(source), E(tee), E(inference_queue), E(detector), E(preview_queue), E(blur), E(overlay), E(display)};
#if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
    const char *names[] = {"sds-source",
                           "tee",
                           "detect-queue",
                           "executorch-u85",
                           "preview-queue",
                           "face-pixelate",
                           "face-overlay",
                           "sds-sink"};
#else
    const char *names[] = {IS_ENABLED(CONFIG_FACE_USB) ? "usb-source" : "camera",
                           "tee",
                           "detect-queue",
                           "executorch-u85",
                           "preview-queue",
                           "face-pixelate",
                           "face-overlay",
                           IS_ENABLED(CONFIG_FACE_USB) ? "usb-sink" : "lcd"};
#endif
    for (unsigned i = 0; i < ARRAY_SIZE(elements); ++i)
    {
        mpipe_element_set_name(elements[i], names[i]);
    }
    return 0;
#undef CHECK
}

#if !defined(CONFIG_FACE_USB)
int face_camera_init(void)
{
    const struct device *sensor = DEVICE_DT_GET(DT_NODELABEL(mt9m114));
    if (!device_is_ready(cam))
    {
        return -ENODEV;
    }
    if (!device_is_ready(sensor))
    {
        int ret = device_init(sensor);
        if (ret || !device_is_ready(sensor))
        {
            return ret ? ret : -ENODEV;
        }
    }
    struct video_format fmt = {.type = VIDEO_BUF_TYPE_OUTPUT,
                               .pixelformat = VIDEO_PIX_FMT_RGB565,
                               .width = 640,
                               .height = 480,
                               .pitch = 1280,
                               .size = FRAME_BYTES};
    return video_set_format(cam, &fmt);
}
#endif

int face_hardware_init(void)
{
#if defined(CONFIG_FACE_USB)
    return usb_bridge_init();
#elif defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
    return sds_client_init();
#else
    int ret = face_lcd_init();
    return ret ? ret : face_camera_init();
#endif
}

struct mpipe_element *face_graph(void) { return E(graph); }

#if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
void face_input_reset(void)
{
    /* Previous source has stopped before its sequence can be reused. */
    sds_sequence = 0;
    ++sds_epoch;
}
#endif

#ifdef CONFIG_FACE_DYNAMIC
void face_graph_set_leaky(bool leaky)
{
    inference_queue.leak = preview_queue.leak = leaky ? MPIPE_BASE_QUEUE_LEAK_OLDEST : MPIPE_BASE_QUEUE_LEAK_NONE;
}

#endif

bool face_frame_result(struct frame_context *context, struct face_result *result)
{
    k_spinlock_key_t key = k_spin_lock(&result_lock);
    bool valid = context->valid && context->result.sequence == context->sequence;
    *result = context->result;
    k_spin_unlock(&result_lock, key);
    return valid;
}

#if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
bool face_sds_frame_current(const struct frame_context *context) { return context->session == sds_epoch; }
#endif
