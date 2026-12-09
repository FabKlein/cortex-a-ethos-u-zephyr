/* Copyright 2026 Arm Limited and/or its affiliates.
 * SPDX-License-Identifier: Apache-2.0 */
#include "bridge.h"
#include "protocol.h"
#include <string.h>
#include <zephyr/drivers/usb/udc.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>
#include <zephyr/usb/usbd.h>

/* An idle OUT endpoint can wait for a host indefinitely. Once a message
 * starts, use one deadline for its header and payload.
 */
#define MESSAGE_TIMEOUT_MS 10000

static bool connected(uint32_t epoch);
static bool stream_active(uint32_t epoch);

#ifdef CONFIG_FACE_DYNAMIC
    #include "usb.h"

static atomic_t streaming;
static bool session_open;
static uint32_t last_sequence, session_generation;
static uint8_t echo_buffer[UV_ECHO_MAX];

static int transfer(bool in, void *data, size_t count, uint32_t epoch, int64_t deadline)
{
    ARG_UNUSED(deadline);
    if (in)
    {
        int ret = sds_transport_send(data, count, epoch);
        return ret ? ret : (int)count;
    }
    int ret = sds_transport_receive(data, count, epoch, 100);
    return ret == -EAGAIN ? 0 : ret;
}

#else
USBD_DEVICE_DEFINE(video_usb, DEVICE_DT_GET(DT_NODELABEL(zephyr_udc0)), CONFIG_FACE_USB_VID, CONFIG_FACE_USB_PID);
USBD_DESC_LANG_DEFINE(video_lang);
USBD_DESC_MANUFACTURER_DEFINE(video_mfr, "Zephyr development");
USBD_DESC_PRODUCT_DEFINE(video_product, "E8 mpipe video bridge");
USBD_DESC_CONFIG_DEFINE(video_fs_desc, "Video bridge FS");
USBD_DESC_CONFIG_DEFINE(video_hs_desc, "Video bridge HS");
USBD_CONFIGURATION_DEFINE(video_fs, USB_SCD_SELF_POWERED, 0, &video_fs_desc);
USBD_CONFIGURATION_DEFINE(video_hs, USB_SCD_SELF_POWERED, 0, &video_hs_desc);

static struct usb_if_descriptor iface = {
    .bLength = sizeof(iface),
    .bDescriptorType = USB_DESC_INTERFACE,
    .bNumEndpoints = 2,
    .bInterfaceClass = USB_BCC_VENDOR,
};
    #define ENDPOINT(name, address, packet)                                                                            \
        static struct usb_ep_descriptor name = {.bLength = sizeof(struct usb_ep_descriptor),                           \
                                                .bDescriptorType = USB_DESC_ENDPOINT,                                  \
                                                .bEndpointAddress = address,                                           \
                                                .bmAttributes = USB_EP_TYPE_BULK,                                      \
                                                .wMaxPacketSize = sys_cpu_to_le16(packet)}
ENDPOINT(fs_out, 0x01, 64);
ENDPOINT(fs_in, 0x81, 64);
ENDPOINT(hs_out, 0x01, 512);
ENDPOINT(hs_in, 0x81, 512);
static struct usb_desc_header terminator;
static const struct usb_desc_header *const fs_desc[] = {
    (void *)&iface,
    (void *)&fs_out,
    (void *)&fs_in,
    &terminator,
};
static const struct usb_desc_header *const hs_desc[] = {
    (void *)&iface,
    (void *)&hs_out,
    (void *)&hs_in,
    &terminator,
};
static struct usbd_class_data *video_class;
static atomic_t enabled, streaming, generation;
static struct transfer
{
    struct k_sem done;
    bool pending; /* Retired only by the caller for this endpoint. */
    int error;
    size_t length;
    uint8_t data[UV_CHUNK];
} transfers[2];
static bool session_open;
static uint32_t last_sequence, session_generation;

static uint8_t endpoint(bool in)
{
    bool hs = usbd_bus_speed(&video_usb) == USBD_SPEED_HS;
    return in ? (hs ? hs_in.bEndpointAddress : fs_in.bEndpointAddress)
              : (hs ? hs_out.bEndpointAddress : fs_out.bEndpointAddress);
}
static int request(struct usbd_class_data *c, struct net_buf *buf, int err)
{
    struct udc_buf_info *bi = net_buf_user_data(buf);
    bool in = USB_EP_DIR_IS_IN(bi->ep);
    struct transfer *t = &transfers[in];
    t->error = err;
    t->length = buf->len;
    if (!in && !err)
    {
        if (buf->len > sizeof(t->data))
            t->error = -EMSGSIZE;
        else
            memcpy(t->data, buf->data, buf->len);
    }
    net_buf_unref(buf);
    k_sem_give(&t->done);
    return 0;
}
static const void *descriptors(struct usbd_class_data *c, enum usbd_speed speed)
{
    ARG_UNUSED(c);
    return speed == USBD_SPEED_HS ? hs_desc : fs_desc;
}
static void enable(struct usbd_class_data *c)
{
    video_class = c;
    atomic_inc(&generation);
    atomic_set(&enabled, 1);
}
static void disable(struct usbd_class_data *c)
{
    ARG_UNUSED(c);
    atomic_clear(&enabled);
    atomic_inc(&generation);
}
static int class_init(struct usbd_class_data *c)
{
    ARG_UNUSED(c);
    return 0;
}
static const struct usbd_class_api api = {
    .init = class_init,
    .request = request,
    .get_desc = descriptors,
    .enable = enable,
    .disable = disable,
};
USBD_DEFINE_CLASS(video_bridge, &api, NULL, NULL);

/* One synchronous request per endpoint; callbacks exclusively own/free buffers.
 * A canceled request is drained before another can reuse its completion slot. */
static int transfer(bool in, void *bytes, size_t count, uint32_t epoch, int64_t deadline)
{
    if (!connected(epoch))
        return -ECONNRESET;
    struct transfer *t = &transfers[in];
    if (t->pending)
    {
        /* A timed-out cancellation may still complete. Only its callback
         * can release the buffer and make this endpoint slot reusable.
         */
        if (k_sem_take(&t->done, K_NO_WAIT))
            return -EBUSY;
        t->pending = false;
    }

    uint8_t ep = endpoint(in);
    struct net_buf *buf = usbd_ep_buf_alloc(video_class, ep, count);
    if (!buf)
        return -ENOMEM;
    if (in)
        net_buf_add_mem(buf, bytes, count);
    int ret = usbd_ep_enqueue(video_class, buf);
    if (ret)
    {
        net_buf_unref(buf);
        return ret;
    }
    t->pending = true;
    while (k_sem_take(&t->done, K_MSEC(100)))
    {
        bool active = stream_active(epoch);
        if (!active || (deadline && k_uptime_get() >= deadline))
        {
            /* On stop, bound the wait for the cancel callback. The slot
             * stays pending on timeout, so a late callback cannot satisfy
             * a later transfer.
             */
            ret = usbd_ep_dequeue(&video_usb, ep);
            if (k_sem_take(&t->done, K_SECONDS(1)))
                return ret ? ret : -ETIMEDOUT;
            t->pending = false;
            return active ? -ETIMEDOUT : -ECONNRESET;
        }
    }
    t->pending = false;
    if (!stream_active(epoch))
        return -ECONNRESET;
    if (t->error)
        return t->error;
    if (!in)
        memcpy(bytes, t->data, t->length);
    return in ? count : t->length;
}

#endif

static bool connected(uint32_t epoch)
{
#ifdef CONFIG_FACE_DYNAMIC
    return sds_transport_connected(epoch);
#else
    return atomic_get(&enabled) && epoch == atomic_get(&generation);
#endif
}

static bool stream_active(uint32_t epoch) { return atomic_get(&streaming) && face_usb_playing() && connected(epoch); }

static int bytes(bool in, void *data, size_t count, uint32_t epoch, int64_t *deadline)
{
    uint8_t *p = data;
    while (count)
    {
        if (!stream_active(epoch))
            return -ECONNRESET;
        if (*deadline && k_uptime_get() >= *deadline)
            return -ETIMEDOUT;

        int ret = transfer(in, p, MIN(count, UV_CHUNK), epoch, *deadline);
        if (ret == -ENOTCONN)
            return -ECONNRESET;
        if (ret < 0)
            return ret;
        if (*deadline && k_uptime_get() >= *deadline)
            return -ETIMEDOUT;
        if (!ret)
            continue; /* No bytes arrived during this poll. */

        if (!*deadline)
            *deadline = k_uptime_get() + MESSAGE_TIMEOUT_MS;
        p += ret;
        count -= ret;
    }
    return 0;
}

static uint32_t current_epoch(void)
{
#ifdef CONFIG_FACE_DYNAMIC
    return sds_transport_epoch();
#else
    return atomic_get(&generation);
#endif
}
static int message(const struct uv_header *h, const void *payload, uint32_t epoch)
{
    uint8_t wire[UV_HEADER_BYTES];
    uv_encode(wire, h);
    int64_t deadline = k_uptime_get() + MESSAGE_TIMEOUT_MS;
    int ret = bytes(true, wire, sizeof(wire), epoch, &deadline);
    return ret || !h->length ? ret : bytes(true, (void *)payload, h->length, epoch, &deadline);
}
static int error_message(uint32_t sequence, int error, uint32_t epoch)
{
    struct uv_header h = {.type = UV_ERROR, .sequence = sequence, .flags = -error};
    return message(&h, NULL, epoch);
}
void usb_bridge_streaming(bool active) { atomic_set(&streaming, active); }

int usb_bridge_receive(uint8_t *frame, uint32_t *sequence, uint32_t *session)
{
    for (;;)
    {
        if (!atomic_get(&streaming) || !face_usb_playing())
            return -EPIPE;
        while (!connected(current_epoch()))
        {
            if (!atomic_get(&streaming) || !face_usb_playing())
                return -EPIPE;
            k_sleep(K_MSEC(50));
        }
        uint32_t epoch = current_epoch();
        if (session_generation != epoch)
        {
            session_open = false;
#ifdef CONFIG_FACE_DYNAMIC
            int ret = sds_transport_retire();
            if (ret)
                return ret;
#endif
            session_generation = epoch;
        }
        uint8_t wire[UV_HEADER_BYTES];
        struct uv_header h;
        int64_t deadline = 0;
        int ret = bytes(false, wire, sizeof(wire), epoch, &deadline);
        if (ret == -ECONNRESET)
            continue;
        if (ret)
            return ret;
        ret = uv_decode(wire, &h);
        if (!ret)
            ret = uv_validate_request(&h);
        if (ret)
        {
            ret = error_message(0, ret, epoch);
            if (ret && ret != -ECONNRESET)
                return ret;
            /* Unknown lengths cannot be drained safely. Require reconnect. */
            while (connected(epoch))
            {
                if (!atomic_get(&streaming) || !face_usb_playing())
                    return -EPIPE;
                k_sleep(K_MSEC(50));
            }
            session_open = false;
            continue;
        }
        if (h.type == UV_HELLO)
        {
            uint8_t caps[16];
            sys_put_le32(480, caps);
            sys_put_le32(800, caps + 4);
            sys_put_le32(1, caps + 8);
            sys_put_le32(UV_CHUNK, caps + 12);
            struct uv_header reply = {.type = UV_CAPS,
                                      .width = 640,
                                      .height = 480,
                                      .stride = 1280,
                                      .length = sizeof(caps),
#ifdef CONFIG_FACE_DYNAMIC
                                      .flags = UV_CAP_CAMERA,
#endif
                                      .crc = crc32_ieee(caps, sizeof(caps))};
            ret = message(&reply, caps, epoch);
            session_open = !ret;
            last_sequence = 0;
        }
        else if (h.type == UV_EOS)
        {
            struct uv_header reply = {.type = UV_ACK, .sequence = h.sequence};
            ret = session_open ? message(&reply, NULL, epoch) : error_message(h.sequence, -EPROTO, epoch);
            session_open = false;
        }
        else if (h.type == UV_CAPTURE)
        {
#ifdef CONFIG_FACE_DYNAMIC
            if (session_open && h.sequence == last_sequence + 1)
            {
                last_sequence = h.sequence;
                *sequence = h.sequence;
                *session = epoch;
                return 0;
            }
            ret = error_message(h.sequence, -EBADMSG, epoch);
            session_open = false;
#else
            ret = error_message(h.sequence, -ENOTSUP, epoch);
#endif
        }
        else
        {
#ifdef CONFIG_FACE_DYNAMIC
            if (h.type == UV_FRAME)
            {
                /* There is no host-frame input in this route. Reconnect after
                 * a FRAME request since the host may still have data to send. */
                return -ENOTSUP;
            }
            frame = echo_buffer;
#endif
            ret = bytes(false, frame, h.length, epoch, &deadline);
            if (ret == -ECONNRESET)
                continue;
            if (ret)
                return ret;
            if (!session_open || crc32_ieee(frame, h.length) != h.crc ||
                (h.type == UV_FRAME && h.sequence != last_sequence + 1))
            {
                ret = error_message(h.sequence, -EBADMSG, epoch);
                session_open = false;
            }
            else if (h.type == UV_ECHO)
            {
                h.type = UV_ECHO_REPLY;
                ret = message(&h, frame, epoch);
            }
            else
            {
                last_sequence = h.sequence;
                *sequence = h.sequence;
                *session = epoch;
                return 0;
            }
        }
        if (ret && ret != -ECONNRESET)
            return ret;
    }
}
int usb_bridge_present(const void *panel, uint32_t sequence, uint32_t session, uint32_t faces)
{
    struct uv_header h = {.type = UV_RESULT,
                          .sequence = sequence,
                          .width = 480,
                          .height = 800,
                          .stride = 960,
                          .length = UV_OUTPUT_BYTES,
                          .crc = crc32_ieee(panel, UV_OUTPUT_BYTES),
                          .flags = faces};
    return message(&h, panel, session);
}
#ifndef CONFIG_FACE_DYNAMIC
int usb_bridge_init(void)
{
    for (unsigned i = 0; i < ARRAY_SIZE(transfers); ++i)
        k_sem_init(&transfers[i].done, 0, 1);
    #define TRY(expr)                                                                                                  \
        do                                                                                                             \
        {                                                                                                              \
            int ret = (expr);                                                                                          \
            if (ret)                                                                                                   \
                return ret;                                                                                            \
        } while (0)
    TRY(usbd_add_descriptor(&video_usb, &video_lang));
    TRY(usbd_add_descriptor(&video_usb, &video_mfr));
    TRY(usbd_add_descriptor(&video_usb, &video_product));
    TRY(usbd_add_configuration(&video_usb, USBD_SPEED_FS, &video_fs));
    TRY(usbd_add_configuration(&video_usb, USBD_SPEED_HS, &video_hs));
    TRY(usbd_register_class(&video_usb, "video_bridge", USBD_SPEED_FS, 1));
    TRY(usbd_register_class(&video_usb, "video_bridge", USBD_SPEED_HS, 1));
    usbd_self_powered(&video_usb, true);
    TRY(usbd_init(&video_usb));
    return usbd_enable(&video_usb);
    #undef TRY
}
#endif
