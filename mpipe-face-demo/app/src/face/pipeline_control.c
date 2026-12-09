/* Copyright 2026 Arm Limited and/or its affiliates.
 * SPDX-License-Identifier: Apache-2.0 */
#include "pipeline_internal.h"

#include <zephyr/mpipe/utils/mpipe_dump.h>
#include <zephyr/sys/printk.h>
#if defined(CONFIG_FACE_USB) || defined(CONFIG_FACE_DYNAMIC)
    #include "bridge.h"
#endif
#ifdef CONFIG_FACE_DYNAMIC
    #include "usb.h"
    #include <string.h>
    #include <zephyr/shell/shell.h>
#endif

/* The controller alone changes graph state. Workers report EOS/errors via zbus.
 *
 *                 shell request / SDS request / graph message
 *                                     |
 *                                     v
 * PLAYING --> stop admitting input --> READY --> select route --> PLAYING
 *                                      |
 *                                      +--> stay idle (off or waiting for SDS)
 *
 * Close SDS streams after the last admitted frame and stop the graph before
 * changing the USB identity or letting the next route use the buffers.
 */
ZBUS_MSG_SUBSCRIBER_DEFINE(control_sub);
volatile int32_t face_requested_state = -1;

#ifdef CONFIG_FACE_DYNAMIC
enum mode_request_state
{
    MODE_UNAVAILABLE = -2,
    MODE_NO_REQUEST = -1
};
/* A queued route stays in the mailbox until the controller reports its result. */
static atomic_t mode_request = ATOMIC_INIT(MODE_UNAVAILABLE);
atomic_t current_mode;
static const char *const mode_names[] = {"off", "lcd", "usb-camera", "sds"};

static void finish_mode_request(enum run_mode route, int result)
{
    atomic_set(&mode_request, MODE_NO_REQUEST);
    printk("mpipe mode %s result=%d\n", mode_names[route], result);
}

static int cmd_mode(const struct shell *shell, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    for (unsigned mode = 0; mode < ARRAY_SIZE(mode_names); ++mode)
    {
        if (!strcmp(argv[1], mode_names[mode]))
        {
            if (!atomic_cas(&mode_request, MODE_NO_REQUEST, mode))
            {
                if (atomic_get(&mode_request) == MODE_UNAVAILABLE)
                {
                    shell_error(shell, "Mode controller unavailable");
                    return -ESHUTDOWN;
                }
                shell_error(shell, "A mode request is pending");
                return -EBUSY;
            }
            shell_print(shell, "Requested %s", argv[1]);
            return 0;
        }
    }
    shell_error(shell, "Use lcd, usb-camera, sds or off");
    return -EINVAL;
}

static int cmd_status(const struct shell *shell, size_t argc, char **argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    shell_print(shell,
                "mode=%s streaming=%d error=%d",
                mode_names[atomic_get(&current_mode)],
                (int)atomic_get(&pipeline_running),
                (int)face_status_snapshot().error);
    return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(face_commands,
                               SHELL_CMD_ARG(mode, NULL, "Select lcd, usb-camera, sds or off", cmd_mode, 2, 0),
                               SHELL_CMD_ARG(status, NULL, "Show active mode and error", cmd_status, 1, 0),
                               SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(face, &face_commands, "Face demo control", NULL);

static int stop_route(void)
{
    enum run_mode old = atomic_get(&current_mode);
    if (old == MODE_SDS)
    {
        int ret = sds_client_activate(false);
        if (ret)
        {
            return ret;
        }
    }
    atomic_clear(&pipeline_running);
    usb_bridge_streaming(false);
    int ret = mpipe_element_set_state(face_graph(), MPIPE_STATE_READY);
    if (ret)
    {
        return ret;
    }
    if (old == MODE_LCD && face_lcd_usable())
    {
        ret = face_lcd_set_blanking(true);
        if (ret)
        {
            return ret;
        }
    }
    ret = face_usb_set_route(FACE_USB_OFF);
    if (!ret)
    {
        atomic_set(&current_mode, MODE_OFF);
    }
    return ret;
}

static int start_route(enum run_mode route)
{
    static bool lcd_initialized;
    if (route == MODE_OFF)
    {
        return 0;
    }
    if (!face_lcd_usable())
    {
        return -EIO;
    }
    if (route == MODE_SDS)
    {
        face_graph_set_leaky(false);
        int ret = face_usb_set_route(FACE_USB_SDS);
        if (!ret)
        {
            ret = sds_client_activate(true);
            if (ret)
            {
                int stop_ret = face_usb_set_route(FACE_USB_OFF);
                if (stop_ret)
                {
                    atomic_set(&current_mode, MODE_SDS);
                    return stop_ret;
                }
            }
            else
            {
                atomic_set(&current_mode, MODE_SDS);
            }
        }
        return ret;
    }

    int ret = face_camera_init();
    if (ret)
    {
        return ret;
    }
    if (route == MODE_LCD)
    {
        if (!lcd_initialized)
        {
            ret = face_lcd_init();
            lcd_initialized = !ret;
        }
        else
        {
            ret = face_lcd_set_blanking(false);
        }
    }
    if (ret)
    {
        return ret;
    }
    if (route == MODE_USB_CAMERA)
    {
        ret = face_usb_set_route(FACE_USB_VIDEO);
        if (ret)
        {
            return ret;
        }
        usb_bridge_streaming(true);
    }

    atomic_set(&current_mode, route);
    face_graph_set_leaky(route == MODE_LCD);
    atomic_clear(&sds_source_status);
    face_input_reset();
    atomic_set(&pipeline_running, 1);
    ret = mpipe_element_set_state(face_graph(), MPIPE_STATE_PLAYING);
    if (ret)
    {
        atomic_clear(&pipeline_running);
        usb_bridge_streaming(false);
        if (route == MODE_LCD)
        {
            int blank_ret = face_lcd_set_blanking(true);
            if (blank_ret)
                printk("mpipe LCD rollback failed: %d\n", blank_ret);
        }
        /* mpipe can leave some children started after a failed transition.
         * Keep the selected route recorded and require a reset before reuse.
         */
    }
    return ret;
}
#endif

#if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
static void run_sds_controller(void)
{
    int ret = mpipe_element_set_state(face_graph(), MPIPE_STATE_READY);
    if (ret)
    {
        FACE_STATUS_UPDATE(face_status.error = ret);
        return;
    }
    #ifdef CONFIG_FACE_DYNAMIC
    atomic_set(&mode_request, MODE_LCD);
    printk("mpipe runtime modes: face mode lcd|usb-camera|sds|off\n");
    #elif defined(CONFIG_FACE_SDS_TCP)
    printk("mpipe READY: SDSIO Ethernet replay\n");
    #else
    printk("mpipe READY: SDSIO camera recording / USB replay\n");
    #endif
    for (;;)
    {
        const struct zbus_channel *chan;
        struct mpipe_message msg;
        ret = zbus_sub_wait_msg(&control_sub, &chan, &msg, K_MSEC(40));
        int status = atomic_get(&sds_source_status);
        bool failed = (!ret && msg.type == MPIPE_MESSAGE_ERROR) || (status && status != -ENODATA);
        bool eof = (!ret && msg.type == MPIPE_MESSAGE_EOS) || status == -ENODATA;
        int stream_error = status;
        if (!stream_error && (failed || eof))
        {
            stream_error = failed ? msg.code : -ENODATA;
        }
        enum sds_mode requested = sds_requested_mode();
    #ifdef CONFIG_FACE_DYNAMIC
        enum run_mode route = atomic_get(&current_mode);
        int next = atomic_get(&mode_request);
        bool change = next >= 0 && next != route;
        bool route_failed = route != MODE_OFF && route != MODE_SDS && (failed || eof);
        if (next == route && !route_failed)
        {
            finish_mode_request(route, 0);
        }
    #else
        const bool change = false;
    #endif

        enum sds_mode active = atomic_get(&active_sds_mode);
        if (active != SDS_IDLE && (requested != active || failed || eof || change))
        {
            atomic_clear(&sds_admitting);
            int error = failed ? (status == -ENODATA ? msg.code : stream_error) : 0;
            if (!failed)
            {
                /* Let the current frame finish as a group before closing streams. */
                if (k_sem_take(&input_free, K_SECONDS(10)))
                {
                    error = -ETIMEDOUT;
                    sds_session_abort();
                }
                else
                {
                    k_sem_give(&input_free);
                }
            }
            atomic_clear(&pipeline_running);
            ret = mpipe_element_set_state(face_graph(), MPIPE_STATE_READY);
            int close_ret = sds_session_close(error ? error : ret);
            int session_error = error ? error : ret;
            if (!session_error && close_ret != -ENOTCONN)
            {
                session_error = close_ret;
            }
            FACE_STATUS_UPDATE(face_status.error = session_error);
            if (ret)
            {
                printk("mpipe SDS cleanup failed: %d, reset board\n", ret);
                return;
            }
            atomic_set(&active_sds_mode, SDS_IDLE);
            while (!zbus_sub_wait_msg(&control_sub, &chan, &msg, K_NO_WAIT))
            {
            }
            continue;
        }
    #ifdef CONFIG_FACE_DYNAMIC
        if (change || route_failed)
        {
            ret = stop_route();
            if (ret)
            {
                FACE_STATUS_UPDATE(face_status.error = ret);
                printk("mpipe mode cleanup failed: %d, reset board\n", ret);
                return;
            }
            while (!zbus_sub_wait_msg(&control_sub, &chan, &msg, K_NO_WAIT))
            {
            }
            atomic_clear(&sds_source_status);
            if (change)
            {
                ret = start_route(next);
                FACE_STATUS_UPDATE(face_status.error = ret);
                if (ret && atomic_get(&current_mode) != MODE_OFF)
                {
                    printk("mpipe start failed after route selection, reset board\n");
                    return;
                }
                finish_mode_request(next, ret);
            }
            else
            {
                FACE_STATUS_UPDATE(face_status.error = stream_error);
                if (next == route)
                    finish_mode_request(route, stream_error);
            }
            continue;
        }
        if (route != MODE_SDS)
        {
            continue;
        }
    #endif
        if (active != SDS_IDLE || requested == SDS_IDLE)
        {
            continue;
        }

        ret = sds_session_open(requested);
#ifndef CONFIG_FACE_SDS_TCP
        if (!ret && requested == SDS_RECORD)
        {
            ret = face_camera_init();
        }
#endif
        if (ret)
        {
            FACE_STATUS_UPDATE(face_status.error = ret);
            sds_session_close(ret);
            continue;
        }

        atomic_set(&active_sds_mode, requested);
        face_input_reset();
        atomic_clear(&sds_source_status);
        atomic_set(&pipeline_running, 1);
        atomic_set(&sds_admitting, 1);
        ret = mpipe_element_set_state(face_graph(), MPIPE_STATE_PLAYING);
        if (ret)
        {
            atomic_clear(&sds_admitting);
            atomic_clear(&pipeline_running);
            int cleanup = mpipe_element_set_state(face_graph(), MPIPE_STATE_READY);
            sds_session_close(ret);
            FACE_STATUS_UPDATE(face_status.error = ret);
            atomic_set(&active_sds_mode, SDS_IDLE);
            if (cleanup || requested == SDS_RECORD)
            {
                printk("mpipe SDS start failed (%d, cleanup %d), reset board\n", ret, cleanup);
                return;
            }
        }
        else
        {
            FACE_STATUS_UPDATE(face_status.error = 0);
        }
    }
}
#endif

static void controller(void *a, void *b, void *c)
{
    ARG_UNUSED(a);
    ARG_UNUSED(b);
    ARG_UNUSED(c);
    int ret = face_hardware_init();
    if (!ret)
        ret = face_detector_init();
    if (!ret)
        ret = face_detector_selftest();
    if (!ret)
        ret = face_graph_init();
    if (!ret)
    {
        ret = zbus_chan_add_obs(mpipe_element_get_bus_chan(face_graph()), &control_sub, K_FOREVER);
    }
#if defined(CONFIG_FACE_SDS) || defined(CONFIG_FACE_DYNAMIC)
    if (ret)
    {
        FACE_STATUS_UPDATE(face_status.error = ret);
        printk("mpipe SDS startup failed: %d\n", ret);
        return;
    }
    run_sds_controller();
    #ifdef CONFIG_FACE_DYNAMIC
    int pending = atomic_set(&mode_request, MODE_UNAVAILABLE);
    if (pending >= 0)
    {
        int error = face_status_snapshot().error;
        printk("mpipe mode %s result=%d\n", mode_names[pending], error ? error : -ESHUTDOWN);
    }
    #endif
#else
    #if defined(CONFIG_FACE_USB)
    atomic_set(&pipeline_running, 1);
    #endif
    if (!ret)
        ret = mpipe_element_set_state(face_graph(), MPIPE_STATE_PLAYING);
    if (ret)
    {
        FACE_STATUS_UPDATE(face_status.error = ret);
        printk("mpipe startup failed: %d\n", ret);
        return;
    }
    mpipe_dump_bin((struct mpipe_bin *)face_graph(), NULL, NULL);
    printk("mpipe PLAYING: %s -> tee -> [queue/U85, queue/pixelate/overlay/%s]\n",
           IS_ENABLED(CONFIG_FACE_USB) ? "USB" : "camera",
           IS_ENABLED(CONFIG_FACE_USB) ? "USB" : "LCD");
    while (true)
    {
        const struct zbus_channel *chan;
        struct mpipe_message msg;
        ret = zbus_sub_wait_msg(&control_sub, &chan, &msg, K_MSEC(250));
        if (!ret && (msg.type == MPIPE_MESSAGE_ERROR || msg.type == MPIPE_MESSAGE_EOS))
        {
            int error = msg.type == MPIPE_MESSAGE_ERROR ? msg.code : -ENODATA;
            FACE_STATUS_UPDATE(face_status.error = error);
            printk("mpipe bus: type=%u element=%u domain=%u error=%d\n",
                   msg.type,
                   msg.origin ? msg.origin->object.id : 0,
                   msg.domain,
                   error);
    #if defined(CONFIG_FACE_USB)
            atomic_clear(&pipeline_running);
            usb_bridge_streaming(false);
    #endif
            ret = mpipe_element_set_state(face_graph(), MPIPE_STATE_READY);
            if (ret)
            {
                printk("mpipe cleanup failed: %d\n", ret);
                return;
            }
        }
        int32_t request = face_requested_state;
        if (request >= MPIPE_STATE_READY && request <= MPIPE_STATE_PLAYING)
        {
            face_requested_state = -1;
    #if defined(CONFIG_FACE_USB)
            atomic_set(&pipeline_running, request == MPIPE_STATE_PLAYING);
            usb_bridge_streaming(request == MPIPE_STATE_PLAYING);
    #endif
            ret = mpipe_element_set_state(face_graph(), request);
            if (ret)
            {
                FACE_STATUS_UPDATE(face_status.error = ret);
            }
            else if (request == MPIPE_STATE_PLAYING)
            {
                FACE_STATUS_UPDATE(face_status.error = 0);
            }
            printk("mpipe requested state=%d result=%d\n", request, ret);
        }
    }
#endif
}
/* State negotiation recurses through the whole graph and needs its own stack. */
K_THREAD_DEFINE(face_control_tid, 16384, controller, NULL, NULL, NULL, 6, 0, 1000);
