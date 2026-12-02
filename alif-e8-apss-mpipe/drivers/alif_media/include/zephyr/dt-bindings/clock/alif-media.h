/* SPDX-License-Identifier: Apache-2.0 */
#ifndef YOLO26_ALIF_MEDIA_CLOCKS_H
#define YOLO26_ALIF_MEDIA_CLOCKS_H
#include <zephyr/dt-bindings/clock/alif-clocks-common.h>
#define ALIF_MEDIA_CGU_REG 0x14
#define MEDIA_PIXEL(offset) (1 | ((offset) << 3) | (1 << 16) | (1 << 19) | (4 << 21))
#define MEDIA_GATE(offset, bit) (1 | ((offset) << 3) | ((bit) << 11) | (1 << 16))
#define MEDIA_CDC_PIXEL MEDIA_PIXEL(4)
#define MEDIA_CSI_PIXEL MEDIA_PIXEL(8)
#define MEDIA_CPI MEDIA_GATE(0x0c, 0)
#define MEDIA_DPI MEDIA_GATE(0x0c, 1)
#define MEDIA_CSI MEDIA_GATE(0x0c, 24)
#define MEDIA_DSI MEDIA_GATE(0x0c, 28)
#define MEDIA_TXDPHY MEDIA_GATE(0x40, 0)
#define MEDIA_RXDPHY MEDIA_GATE(0x40, 4)
#define MEDIA_PLLREF MEDIA_GATE(0x40, 8)
#define MEDIA_BYPASS MEDIA_GATE(0x40, 12)
#endif
