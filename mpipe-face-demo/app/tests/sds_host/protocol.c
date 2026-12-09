/* SPDX-License-Identifier: Apache-2.0 */
#include "client.c"

#include <poll.h>
#include <stdio.h>
#include <unistd.h>

static uint8_t input_file[SDS_INPUT_SIZE + SDS_BLOCK_HEADER_SIZE];
static uint8_t input_frame[SDS_INPUT_SIZE];
static uint8_t panel[SDS_PANEL_SIZE];
static uint8_t output[STREAM_COUNT][SDS_PANEL_SIZE + SDS_BLOCK_HEADER_SIZE];
static size_t output_sizes[STREAM_COUNT];
static uint8_t rx[SDS_IO_CHUNK + 2 * SDS_HEADER_SIZE];
static size_t rx_used, rx_read, file_size, file_offset;
static unsigned opened, closed;
static bool bad_id, bad_length, temporary_empty;
static int64_t uptime;
static bool stdio_transport;

int64_t k_uptime_get(void) { return uptime; }

bool sds_transport_connected(uint32_t gen) { return gen == 1; }
uint32_t sds_transport_epoch(void) { return 1; }
int sds_transport_init(void) { return 0; }
int sds_transport_retire(void) { return 0; }
int sds_transport_reconnect(void) { return 0; }

static void push(struct sds_header h, const void *data)
{
    assert(rx_used + SDS_HEADER_SIZE + h.size <= sizeof(rx));
    sds_encode(rx + rx_used, h);
    rx_used += SDS_HEADER_SIZE;
    if (h.size)
    {
        assert(data);
        memcpy(rx + rx_used, data, h.size);
        rx_used += h.size;
    }
}

int sds_transport_send(const void *data, size_t size, uint32_t gen)
{
    assert(sds_transport_connected(gen));
    if (stdio_transport)
    {
        if (fwrite(data, 1, size, stdout) != size || fflush(stdout))
            return -EIO;
        return 0;
    }
    struct sds_header h = sds_decode(data);
    assert(size == SDS_HEADER_SIZE + h.size);
    const uint8_t *payload = (const uint8_t *)data + SDS_HEADER_SIZE;
    switch (h.command)
    {
    case SDS_OPEN:
        assert(opened < STREAM_COUNT);
        assert(h.size == strlen(stream_names[opened]) + 1);
        assert(!memcmp(payload, stream_names[opened], h.size));
        push((struct sds_header){SDS_OPEN, ++opened, h.arg, 0}, NULL);
        break;
    case SDS_READ: {
        assert(h.id == 1 && h.arg <= SDS_IO_CHUNK && !h.size);
        push((struct sds_header){SDS_FLAGS, SDS_ALIVE, 0, 0}, NULL);
        if (temporary_empty)
        {
            temporary_empty = false;
            push((struct sds_header){SDS_READ, 1, 0, 0}, NULL);
            break;
        }
        if (bad_length)
        {
            sds_encode(rx + rx_used, (struct sds_header){SDS_READ, 1, 0, h.arg + 1});
            rx_used += SDS_HEADER_SIZE;
            break;
        }
        uint32_t take = MIN(file_size - file_offset, MIN(h.arg, 1009));
        push((struct sds_header){SDS_READ, bad_id ? 2 : 1, !take, take}, input_file + file_offset);
        file_offset += take;
        break;
    }
    case SDS_WRITE: {
        assert(h.id > 0 && h.id <= STREAM_COUNT);
        unsigned i = h.id - 1;
        assert(output_sizes[i] + h.size <= sizeof(output[i]));
        memcpy(output[i] + output_sizes[i], payload, h.size);
        output_sizes[i] += h.size;
        break;
    }
    case SDS_CLOSE:
        assert(h.id == ++closed);
        break;
    case SDS_PING:
        push((struct sds_header){SDS_PING, 0, 1, 0}, NULL);
        break;
    case SDS_INFO:
        break;
    default:
        assert(false);
    }
    return 0;
}

int sds_transport_receive(void *data, size_t size, uint32_t gen, int wait_ms)
{
    assert(sds_transport_connected(gen));
    if (stdio_transport)
    {
        struct pollfd fd = {.fd = STDIN_FILENO, .events = POLLIN};
        int ready = poll(&fd, 1, wait_ms);
        if (!ready)
        {
            uptime += wait_ms;
            return -EAGAIN;
        }
        if (ready < 0)
            return -errno;
        ssize_t count = read(fd.fd, data, MIN(size, 127));
        return count > 0 ? (int)count : -EIO;
    }
    if (rx_used == rx_read)
    {
        uptime += wait_ms;
        return -EAGAIN;
    }
    size_t take = MIN(MIN(size, 13), rx_used - rx_read);
    memcpy(data, rx + rx_read, take);
    rx_read += take;
    if (rx_read == rx_used)
        rx_read = rx_used = 0;
    return (int)take;
}

static void begin(enum sds_mode requested)
{
    assert(mode == SDS_IDLE);
    opened = closed = 0;
    memset(output_sizes, 0, sizeof(output_sizes));
    header_used = rx_read = rx_used = file_offset = 0;
    flags = 0;
    online = false;
    push((struct sds_header){SDS_FLAGS, SDS_ALIVE | SDS_START | (requested == SDS_PLAY ? SDS_PLAYBACK : 0), 0, 0},
         NULL);
    assert(!service());
    assert(!service());
    assert(online && sds_requested_mode() == requested);
    assert(!open_session(requested) && opened == STREAM_COUNT);
}

static void end(void)
{
    assert(!close_session(0));
    assert(closed == STREAM_COUNT && sds_requested_mode() == SDS_IDLE);
}

static void block_is(enum stream i, uint32_t timeslot, size_t size)
{
    assert(output_sizes[i] == size + SDS_BLOCK_HEADER_SIZE);
    assert(sds_get32(output[i]) == timeslot);
    assert(sds_get32(output[i] + 4) == size);
}

static void run_stdio_playback(void)
{
    stdio_transport = true;
    for (unsigned count = 0; !online && count < 100; ++count)
        assert(!service());
    assert(online && sds_requested_mode() == SDS_PLAY);
    assert(!open_session(SDS_PLAY));
    struct face_result face = {.count = 1, .elapsed_us = 1234};
    struct job frame = {.read_input = input_frame, .input = input_frame, .panel = panel, .face = &face};
    for (unsigned index = 0; index < 50; ++index)
    {
        assert(!read_frame(&frame) && frame.timeslot == index * 200);
        face.sequence = index + 1;
        /* The real detector and renderer run only on the board. */
        memcpy(panel, input_frame, sizeof(input_frame));
        assert(!write_frame(&frame));
    }
    assert(read_frame(&frame) == -ENODATA);
    assert(!close_session(0));
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--stdio") == 0)
    {
        run_stdio_playback();
        return 0;
    }
    struct face_result face = {.sequence = 1, .elapsed_us = 1234};
    struct job frame = {.read_input = input_frame, .input = input_frame, .panel = panel, .face = &face};
    sds_put32(input_file, 200);
    sds_put32(input_file + 4, SDS_INPUT_SIZE);
    memset(input_file + SDS_BLOCK_HEADER_SIZE, 0x7e, SDS_INPUT_SIZE);
    file_size = sizeof(input_file);

    begin(SDS_PLAY);
    temporary_empty = true;
    assert(!read_frame(&frame) && frame.timeslot == 200);
    assert(!memcmp(input_frame, input_file + SDS_BLOCK_HEADER_SIZE, sizeof(input_frame)));
    assert(!write_frame(&frame));
    assert(!output_sizes[INPUT]);
    block_is(PANEL, 200, SDS_PANEL_SIZE);
    block_is(DETECTIONS, 200, 0);
    block_is(METRICS, 200, 12);
    assert(sds_get32(output[METRICS] + 16) == 1234);
    assert(read_frame(&frame) == -ENODATA);
    file_offset = 0;
    assert(read_frame(&frame) == -EBADMSG); /* Duplicate timeslot. */
    end();

    begin(SDS_RECORD);
    face.count = 1;
    face.boxes[0].x1 = 1.0f;
    assert(!write_frame(&frame));
    block_is(INPUT, 200, SDS_INPUT_SIZE);
    block_is(DETECTIONS, 200, 20);
    assert(sds_get32(output[DETECTIONS] + 8) == 0x3f800000);
    push((struct sds_header){SDS_FLAGS, SDS_ALIVE, SDS_START, 0}, NULL);
    assert(!service() && !service() && sds_requested_mode() == SDS_IDLE);
    end();

    begin(SDS_PLAY);
    file_size = sizeof(input_file) - 1;
    assert(read_frame(&frame) == -EBADMSG);
    end();

    begin(SDS_PLAY);
    bad_id = true;
    assert(read_frame(&frame) == -EPROTO);
    bad_id = false;
    bad_length = true;
    rx_read = rx_used = 0;
    assert(read_frame(&frame) == -EPROTO);
    puts("SDSIO protocol and frame tests passed");
}
