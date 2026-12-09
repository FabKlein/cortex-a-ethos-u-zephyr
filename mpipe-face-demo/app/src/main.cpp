// SPDX-License-Identifier: Apache-2.0
#include "face/face.h"
#include <ethosu_driver.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>
#if defined(CONFIG_FACE_PERF_AUTORECORD)
    #include <zephyr/shell/shell.h>
    #include <zephyr/shell/shell_uart.h>
#endif

namespace {
atomic_t npu_completions;
}

// Shared_Sram export keeps constants in MRAM and scratch in SRAM1;
// no separate region-2 fast-scratch cache is needed.
extern "C" {
uint32_t app_npu_completed(void) { return static_cast<uint32_t>(atomic_get(&npu_completions)); }
size_t ethosu_fast_scratch_size = 0;
unsigned char *ethosu_fast_scratch = nullptr;

#ifndef CONFIG_FACE_FVP_MEMORY
unsigned int ethosu_config_select(uint64_t address, int) { return (address & 0xA0000000ULL) != 0 ? 2U : 0U; }
#endif
void ethosu_inference_end(struct ethosu_driver *driver, void *)
{
    if (driver->job.result == 0)
    {
        atomic_inc(&npu_completions);
    }
}
}

int main()
{
#ifdef CONFIG_FACE_SDS_TCP
    printk("%s mpipe face demo | Zephyr + ExecuTorch + U85-256\n", CONFIG_BOARD_TARGET);
#else
    const char *core = IS_ENABLED(CONFIG_CPU_CORTEX_M55) ? "RTSS-HP" : "APSS";
    printk("Alif E8 %s mpipe face demo | Zephyr 4.5 + ExecuTorch + U85-256\n", core);
#endif
#if defined(CONFIG_FACE_PERF_AUTORECORD)
    bool profile_started = false;
#endif
    for (;;)
    {
        k_sleep(K_SECONDS(5));
        face_load_sample();
#if defined(CONFIG_FACE_PERF_AUTORECORD)
        /* The boot fixture is completion 1. Wait until the graph has inferred
         * several live frames before measuring the steady-state LCD path.
         */
        if (!profile_started && app_npu_completed() >= 4)
        {
            profile_started = true;
            int ret = shell_execute_cmd(shell_backend_uart_get_ptr(), "perf record 8000 149");
            if (ret)
                printk("Perf startup failed: %d\n", ret);
        }
#endif
    }
}
