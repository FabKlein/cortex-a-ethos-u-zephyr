/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

int sds_usb_init(void);
uint32_t sds_usb_epoch(void);
bool sds_usb_connected(uint32_t epoch);
int sds_usb_send(const void *data, size_t size, uint32_t epoch);
int sds_usb_receive(void *data, size_t size, uint32_t epoch, int wait_ms);
int sds_usb_retire(void);
int sds_usb_reconnect(void);

#ifdef CONFIG_FACE_DYNAMIC
enum face_usb_route
{
    FACE_USB_OFF,
    FACE_USB_VIDEO,
    FACE_USB_SDS,
};
/* Call only after the previous protocol has stopped using the endpoints. */
int face_usb_set_route(enum face_usb_route route);
#endif
