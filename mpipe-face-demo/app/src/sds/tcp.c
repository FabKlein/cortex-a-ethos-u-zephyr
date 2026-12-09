/* SPDX-License-Identifier: Apache-2.0 */
#include "transport.h"

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>

#define SDS_TCP_PORT 5522
#define SDS_TCP_SEND_TIMEOUT_MS 20000

/* The SDS worker owns both sockets after initialization. */
static int listener = -1;
static int peer = -1;
static uint32_t generation;

int sds_transport_init(void)
{
    const struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_port = htons(SDS_TCP_PORT),
        .sin_addr.s_addr = INADDR_ANY,
    };

    listener = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener < 0)
    {
        return -errno;
    }
    if (zsock_bind(listener, (const struct sockaddr *)&address, sizeof(address)) < 0 || zsock_listen(listener, 1) < 0)
    {
        int error = -errno;

        zsock_close(listener);
        listener = -1;
        return error;
    }
    return 0;
}

uint32_t sds_transport_epoch(void)
{
    struct zsock_pollfd event = {.fd = listener, .events = ZSOCK_POLLIN};

    if (peer < 0 && zsock_poll(&event, 1, 0) > 0 && (event.revents & ZSOCK_POLLIN))
    {
        peer = zsock_accept(listener, NULL, NULL);
        if (peer >= 0)
        {
            const int enabled = 1;

            zsock_setsockopt(peer, IPPROTO_TCP, ZSOCK_TCP_NODELAY, &enabled, sizeof(enabled));
            ++generation;
        }
    }
    return generation;
}

bool sds_transport_connected(uint32_t epoch) { return peer >= 0 && epoch == generation; }

int sds_transport_send(const void *data, size_t size, uint32_t epoch)
{
    if (!sds_transport_connected(epoch))
    {
        return -ENOTCONN;
    }

    struct zsock_pollfd event = {.fd = peer, .events = ZSOCK_POLLOUT};
    const uint8_t *bytes = data;
    const int64_t deadline = k_uptime_get() + SDS_TCP_SEND_TIMEOUT_MS;

    while (size)
    {
        int remaining = deadline - k_uptime_get();

        if (remaining <= 0)
        {
            return -ETIMEDOUT;
        }
        int ready = zsock_poll(&event, 1, remaining);

        if (ready <= 0)
        {
            return ready ? -errno : -ETIMEDOUT;
        }
        if (event.revents & (ZSOCK_POLLERR | ZSOCK_POLLHUP | ZSOCK_POLLNVAL))
        {
            return -ENOTCONN;
        }
        ssize_t sent = zsock_send(peer, bytes, size, ZSOCK_MSG_DONTWAIT);

        if (sent < 0)
        {
            if (errno == EAGAIN)
            {
                continue;
            }
            return -errno;
        }
        if (sent == 0)
        {
            return -ENOTCONN;
        }
        bytes += sent;
        size -= sent;
    }
    return 0;
}

int sds_transport_receive(void *data, size_t size, uint32_t epoch, int wait_ms)
{
    if (!sds_transport_connected(epoch))
    {
        return -ENOTCONN;
    }

    struct zsock_pollfd event = {.fd = peer, .events = ZSOCK_POLLIN};
    int ready = zsock_poll(&event, 1, wait_ms);

    if (ready <= 0)
    {
        return ready ? -errno : -EAGAIN;
    }
    if (!(event.revents & ZSOCK_POLLIN))
    {
        return -ENOTCONN;
    }

    ssize_t count = zsock_recv(peer, data, size, ZSOCK_MSG_DONTWAIT);

    return count < 0 ? -errno : count ? count : -ENOTCONN;
}

int sds_transport_retire(void)
{
    /* A new peer has a fresh TCP byte stream. */
    return 0;
}

int sds_transport_reconnect(void)
{
    zsock_close(peer);
    peer = -1;
    return 0;
}
