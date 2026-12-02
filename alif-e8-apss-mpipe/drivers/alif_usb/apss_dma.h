/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <zephyr/devicetree.h>
#include <zephyr/sys/__assert.h>
#define APSS_USB_DMA __attribute__((section(".alif_media.usb"), aligned(64)))
/* SRAM1 is already identity-mapped as non-cacheable normal shared memory.
 * Restrict every DMA address to that bank: never apply Cortex-M TCM aliases. */
static inline uint32_t apss_dma_addr(const void *ptr)
{
    uintptr_t addr = (uintptr_t)ptr;
    __ASSERT(addr >= DT_REG_ADDR(DT_NODELABEL(sram1)) &&
                 addr < DT_REG_ADDR(DT_NODELABEL(sram1)) + DT_REG_SIZE(DT_NODELABEL(sram1)),
             "USB DMA buffer outside shared SRAM1");
    return addr;
}
