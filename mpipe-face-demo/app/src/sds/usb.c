/* SPDX-License-Identifier: Apache-2.0 */
#include "usb.h"

#include <string.h>
#include <zephyr/drivers/usb/udc.h>
#include <zephyr/kernel.h>
#include <zephyr/usb/usbd.h>

#define RX_MAX 512
#define TX_MAX 4095

USBD_DEVICE_DEFINE(sds_device, DEVICE_DT_GET(DT_NODELABEL(zephyr_udc0)), CONFIG_FACE_USB_VID, CONFIG_FACE_USB_PID);
USBD_DESC_LANG_DEFINE(sds_lang);
#ifdef CONFIG_FACE_DYNAMIC
static uint8_t product[sizeof("E8 mpipe video bridge")];
static struct usbd_desc_node sds_product = {
    .str = {.utype = USBD_DUT_STRING_PRODUCT, .ascii7 = true},
    .ptr = product,
    .bLength = 2,
    .bDescriptorType = USB_DESC_STRING,
};
static enum face_usb_route usb_route;
#else
USBD_DESC_PRODUCT_DEFINE(sds_product, "SDSIO-Client");
#endif
USBD_DESC_CONFIG_DEFINE(sds_fs_string, "SDSIO FS");
USBD_DESC_CONFIG_DEFINE(sds_hs_string, "SDSIO HS");
USBD_CONFIGURATION_DEFINE(sds_fs, USB_SCD_SELF_POWERED, 0, &sds_fs_string);
USBD_CONFIGURATION_DEFINE(sds_hs, USB_SCD_SELF_POWERED, 0, &sds_hs_string);

#define INTERFACE(name)                                                                                                \
    static struct usb_if_descriptor name = {.bLength = sizeof(name),                                                   \
                                            .bDescriptorType = USB_DESC_INTERFACE,                                     \
                                            .bNumEndpoints = 2,                                                        \
                                            .bInterfaceClass = USB_BCC_VENDOR}
#define EP(name, address, packet)                                                                                      \
    static struct usb_ep_descriptor name = {.bLength = sizeof(name),                                                   \
                                            .bDescriptorType = USB_DESC_ENDPOINT,                                      \
                                            .bEndpointAddress = address,                                               \
                                            .bmAttributes = USB_EP_TYPE_BULK,                                          \
                                            .wMaxPacketSize = sys_cpu_to_le16(packet)}
INTERFACE(fs_if);
INTERFACE(hs_if);
EP(fs_out, 0x01, 64);
EP(fs_in, 0x81, 64);
EP(hs_out, 0x01, RX_MAX);
EP(hs_in, 0x81, RX_MAX);
static struct usb_desc_header end;
static const struct usb_desc_header *const fs_desc[] = {
    (void *)&fs_if,
    (void *)&fs_out,
    (void *)&fs_in,
    &end,
};
static const struct usb_desc_header *const hs_desc[] = {
    (void *)&hs_if,
    (void *)&hs_out,
    (void *)&hs_in,
    &end,
};

static struct usbd_class_data *usb_class;
static atomic_t enabled, epoch;
static bool initialized;
static struct transfer
{
    struct k_sem done;
    bool pending; /* Set and retired only by the SDS worker. */
    uint8_t ep;
    int result; /* Published by the completion callback through done. */
} in, out;
static uint8_t rx_packet[RX_MAX];
static size_t rx_size, rx_offset;

static const void *descriptors(struct usbd_class_data *c, enum usbd_speed speed)
{
    ARG_UNUSED(c);
    return speed == USBD_SPEED_HS ? hs_desc : fs_desc;
}

static void enable(struct usbd_class_data *c)
{
    usb_class = c;
    atomic_inc(&epoch);
    atomic_set(&enabled, 1);
}

static void disable(struct usbd_class_data *c)
{
    ARG_UNUSED(c);
    atomic_clear(&enabled);
    atomic_inc(&epoch);
}

static int complete(struct usbd_class_data *c, struct net_buf *buf, int err)
{
    ARG_UNUSED(c);
    bool tx = USB_EP_DIR_IS_IN(udc_get_buf_info(buf)->ep);
    struct transfer *t = tx ? &in : &out;
    if (!tx && !err)
    {
        if (buf->len > sizeof(rx_packet))
            err = -EMSGSIZE;
        else
            memcpy(rx_packet, buf->data, buf->len);
    }
    t->result = err ? err : buf->len;
    net_buf_unref(buf);
    k_sem_give(&t->done);
    return 0;
}

/* Zephyr invokes this for each speed and rejects a class without it. */
static int class_init(struct usbd_class_data *c)
{
    ARG_UNUSED(c);
    return 0;
}

static const struct usbd_class_api api = {
    .init = class_init,
    .request = complete,
    .get_desc = descriptors,
    .enable = enable,
    .disable = disable,
};
USBD_DEFINE_CLASS(face_sdsio, &api, NULL, NULL);

uint32_t sds_transport_epoch(void) { return (uint32_t)atomic_get(&epoch); }

bool sds_transport_connected(uint32_t generation) { return atomic_get(&enabled) && generation == sds_transport_epoch(); }

static int submit(struct transfer *t, const void *data, size_t size, uint32_t generation)
{
    if (!sds_transport_connected(generation))
        return -ENOTCONN;
    bool high = usbd_bus_speed(&sds_device) == USBD_SPEED_HS;
    t->ep = data ? (high ? hs_in.bEndpointAddress : fs_in.bEndpointAddress)
                 : (high ? hs_out.bEndpointAddress : fs_out.bEndpointAddress);
    struct net_buf *buf = usbd_ep_buf_alloc(usb_class, t->ep, size);
    if (!buf)
        return -ENOMEM;
    if (data)
        net_buf_add_mem(buf, data, size);
    int ret = usbd_ep_enqueue(usb_class, buf);
    if (ret)
        net_buf_unref(buf);
    else
        t->pending = true;
    return ret == -EPIPE ? -ECONNRESET : ret;
}

static int wait_for(struct transfer *t, int ms)
{
    if (k_sem_take(&t->done, K_MSEC(ms)))
        return -EAGAIN;
    t->pending = false;
    return t->result == -EPIPE ? -ECONNRESET : t->result;
}

int sds_transport_send(const void *data, size_t size, uint32_t generation)
{
    const uint8_t *p = data;
    size_t packet_size = usbd_bus_speed(&sds_device) == USBD_SPEED_HS ? RX_MAX : 64;
    if (in.pending)
        return -EBUSY;
    while (size)
    {
        size_t chunk = MIN(size, TX_MAX);
        /* A short packet completes the server's larger libusb read. */
        if (chunk % packet_size == 0)
            --chunk;
        int ret = submit(&in, p, chunk, generation);
        if (ret)
            return ret;
        ret = wait_for(&in, 1000);
        if (!sds_transport_connected(generation))
            return -ENOTCONN;
        if (ret < 0)
            return ret == -EAGAIN ? -ETIMEDOUT : ret;
        size -= chunk;
        p += chunk;
    }
    return 0;
}

int sds_transport_receive(void *data, size_t size, uint32_t generation, int wait_ms)
{
    if (!sds_transport_connected(generation))
        return -ENOTCONN;
    if (rx_offset == rx_size)
    {
        if (!out.pending)
        {
            /* Request one packet so even a full packet terminates the UDC read. */
            size_t packet_size = usbd_bus_speed(&sds_device) == USBD_SPEED_HS ? RX_MAX : 64;
            int ret = submit(&out, NULL, packet_size, generation);
            if (ret)
                return ret;
        }
        int ret = wait_for(&out, wait_ms);
        if (!sds_transport_connected(generation))
            return -ENOTCONN;
        if (ret <= 0)
            return ret == 0 ? -EAGAIN : ret;
        rx_size = (size_t)ret;
        rx_offset = 0;
    }
    size = MIN(size, rx_size - rx_offset);
    memcpy(data, rx_packet + rx_offset, size);
    rx_offset += size;
    return (int)size;
}

static int drain(struct transfer *t)
{
    if (!t->pending)
        return 0;
    if (wait_for(t, 0) != -EAGAIN || !t->pending)
        return 0;
    int ret = usbd_ep_dequeue(&sds_device, t->ep);
    wait_for(t, 1000);
    return t->pending ? (ret ? ret : -ETIMEDOUT) : 0;
}

int sds_transport_retire(void)
{
    int rx_ret = drain(&out);
    int tx_ret = drain(&in);
    if (rx_ret || tx_ret)
        return rx_ret ? rx_ret : tx_ret;
    rx_offset = rx_size = 0;
    return 0;
}

int sds_transport_reconnect(void)
{
    int ret = sds_transport_retire();
    if (ret)
        return ret;
    ret = usbd_disable(&sds_device);
    if (ret)
        return ret;
    k_sleep(K_SECONDS(2));
    return usbd_enable(&sds_device);
}

int sds_transport_init(void)
{
    if (initialized)
        return -EALREADY;
    k_sem_init(&in.done, 0, 1);
    k_sem_init(&out.done, 0, 1);
    int ret = usbd_add_descriptor(&sds_device, &sds_lang);
    if (!ret)
        ret = usbd_add_descriptor(&sds_device, &sds_product);
    if (!ret)
        ret = usbd_add_configuration(&sds_device, USBD_SPEED_FS, &sds_fs);
    if (!ret)
        ret = usbd_add_configuration(&sds_device, USBD_SPEED_HS, &sds_hs);
    if (!ret)
        ret = usbd_register_class(&sds_device, "face_sdsio", USBD_SPEED_FS, 1);
    if (!ret)
        ret = usbd_register_class(&sds_device, "face_sdsio", USBD_SPEED_HS, 1);
    if (!ret)
    {
        usbd_self_powered(&sds_device, true);
        ret = usbd_init(&sds_device);
    }
    if (!ret && !IS_ENABLED(CONFIG_FACE_DYNAMIC))
        ret = usbd_enable(&sds_device);
    initialized = ret == 0;
    return ret;
}

#ifdef CONFIG_FACE_DYNAMIC
int face_usb_set_route(enum face_usb_route route)
{
    if (usb_route == route)
        return 0;
    int ret = sds_transport_retire();
    if (ret)
        return ret;
    if (usb_route != FACE_USB_OFF)
    {
        ret = usbd_disable(&sds_device);
        if (ret)
            return ret;
        usb_route = FACE_USB_OFF;
        /* Let libusb and the SDS monitor observe the disconnection. */
        k_sleep(K_SECONDS(2));
    }
    if (route == FACE_USB_OFF)
        return 0;

    const char *name = route == FACE_USB_SDS ? "SDSIO-Client" : "E8 mpipe video bridge";
    size_t len = strlen(name);
    memcpy(product, name, len);
    sds_product.bLength = 2 + 2 * len;
    ret = usbd_device_set_pid(&sds_device, route == FACE_USB_SDS ? CONFIG_FACE_DYNAMIC_SDS_PID : CONFIG_FACE_USB_PID);
    if (!ret)
        ret = usbd_enable(&sds_device);
    if (!ret)
        usb_route = route;
    return ret;
}
#endif
