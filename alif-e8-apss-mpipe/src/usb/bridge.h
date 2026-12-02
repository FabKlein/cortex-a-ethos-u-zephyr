/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
int usb_bridge_init(void);
void usb_bridge_streaming(bool active);
int usb_bridge_receive(uint8_t *frame, uint32_t *sequence, uint32_t *session);
int usb_bridge_present(const void *panel, uint32_t sequence, uint32_t session, uint32_t faces);
/* Implemented by the pipeline; checked during cancelable transport waits. */
bool face_usb_playing(void);
