/* SPDX-License-Identifier: Apache-2.0 */
#ifndef YOLO26_APSS_DMA_H
#define YOLO26_APSS_DMA_H
#include <stdint.h>
/* APSS SRAM1 uses global identity-mapped bus addresses, unlike M55 TCM. */
static inline uintptr_t local_to_global(const void *p) { return (uintptr_t)p; }
#endif
