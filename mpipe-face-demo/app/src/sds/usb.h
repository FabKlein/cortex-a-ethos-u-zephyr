/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "transport.h"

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
