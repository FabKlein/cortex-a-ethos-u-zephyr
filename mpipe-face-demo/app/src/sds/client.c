/* SPDX-License-Identifier: Apache-2.0 */
#include "client.h"
#include "transport.h"
#include "wire.h"

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(face_sds, LOG_LEVEL_INF);

#if defined(CONFIG_FACE_SDS_EXTENDED_TIMEOUTS)
#define HEARTBEAT_MS 600000
#define IO_TIMEOUT_MS 600000
#define FRAME_IO_MS 600000
#elif defined(CONFIG_FACE_SDS_TCP)
/* FVP time can advance while the host is waiting on a socket. */
#define HEARTBEAT_MS 20000
#define IO_TIMEOUT_MS 20000
#define FRAME_IO_MS 120000
#else
#define HEARTBEAT_MS 1500
#define IO_TIMEOUT_MS 1500
#define FRAME_IO_MS 8000
#endif

enum stream
{
    INPUT,
    PANEL,
    DETECTIONS,
    METRICS,
    STREAM_COUNT
};
static const char *const stream_names[] = {"Input", "Panel", "Detections", "Metrics"};

enum job_type
{
    JOB_OPEN,
    JOB_CLOSE,
    JOB_READ,
    JOB_WRITE,
#ifdef CONFIG_FACE_DYNAMIC
    JOB_ACTIVATE
#endif
};
struct job
{
    enum job_type type;
    enum sds_mode mode;
    void *read_input;
    const void *input, *panel;
    const struct face_result *face;
    uint32_t timeslot;
    int error, status;
#ifdef CONFIG_FACE_DYNAMIC
    bool activate;
#endif
    struct k_sem done;
};

K_MSGQ_DEFINE(jobs, sizeof(struct job *), 2, sizeof(void *));
K_SEM_DEFINE(start_worker, 0, 1);
static atomic_t host_mode, abort_requested;
static uint32_t generation, flags, stream_id[STREAM_COUNT];
static uint32_t prior_slot;
static bool have_slot, online, broken;
static enum sds_mode mode;
static int64_t last_flags, last_info;
static uint8_t header_bytes[SDS_HEADER_SIZE];
static size_t header_used;
#ifdef CONFIG_FACE_DYNAMIC
static bool active;
#endif
static uint8_t tx[SDS_HEADER_SIZE + SDS_IO_CHUNK];

static void publish_mode(void)
{
    enum sds_mode requested = SDS_IDLE;
    if ((flags & (SDS_START | SDS_ALIVE)) == (SDS_START | SDS_ALIVE))
        requested = flags & SDS_PLAYBACK ? SDS_PLAY : SDS_RECORD;
#ifdef CONFIG_FACE_SDS_TCP
    if (requested == SDS_RECORD)
        requested = SDS_IDLE;
#endif
    atomic_set(&host_mode, requested);
}

enum sds_mode sds_requested_mode(void) { return atomic_get(&host_mode); }

static int send(struct sds_header header, const void *data)
{
    if (header.size > SDS_IO_CHUNK)
        return -EMSGSIZE;
    sds_encode(tx, header);
    if (header.size)
        memcpy(tx + SDS_HEADER_SIZE, data, header.size);
    return sds_transport_send(tx, SDS_HEADER_SIZE + header.size, generation);
}

static int receive_header(struct sds_header *header, int wait_ms)
{
    int ret = sds_transport_receive(header_bytes + header_used, sizeof(header_bytes) - header_used, generation, wait_ms);
    if (ret < 0)
        return ret;
    header_used += (size_t)ret;
    if (header_used != sizeof(header_bytes))
        return -EAGAIN;
    *header = sds_decode(header_bytes);
    header_used = 0;
    return 0;
}

static bool apply_flags(struct sds_header h)
{
    if (h.command != SDS_FLAGS || h.size)
        return false;
    last_flags = k_uptime_get();
    flags = (flags | h.id) & ~h.arg;
    if (!(flags & SDS_ALIVE) || flags & (SDS_RESET | SDS_TERMINATE))
        flags &= ~(SDS_START | SDS_RESET | SDS_TERMINATE);
    publish_mode();
    return true;
}

static int check_link(void)
{
    if (!sds_transport_connected(generation))
        return -ENOTCONN;
    if (atomic_get(&abort_requested))
        return -ECANCELED;
    if (online && !(flags & SDS_ALIVE))
        return -ENOTCONN;
    if (online && k_uptime_get() - last_flags >= HEARTBEAT_MS)
        return -ETIMEDOUT;
    return 0;
}

static int wait_reply(uint32_t command, struct sds_header *reply)
{
    int64_t deadline = k_uptime_get() + IO_TIMEOUT_MS;
    while (k_uptime_get() < deadline)
    {
        int ret = receive_header(reply, 10);
        if (!ret && reply->command == command)
            return check_link();
        if (!ret && !apply_flags(*reply))
            return -EPROTO;
        if (ret && ret != -EAGAIN)
            return ret;
        ret = check_link();
        if (ret)
            return ret;
    }
    return -ETIMEDOUT;
}

static int poll_flags(int wait_ms)
{
    struct sds_header h;
    int ret = receive_header(&h, wait_ms);
    while (!ret)
    {
        if (!apply_flags(h))
            return -EPROTO;
        ret = receive_header(&h, 0);
    }
    return ret == -EAGAIN ? check_link() : ret;
}

static int report(int error)
{
    static const char message[] = "E8 mpipe SDS session";
    uint8_t detail[8 + sizeof(message) - 1];
    if (error)
    {
        sds_put32(detail, (uint32_t)error);
        sds_put32(detail + 4, 0);
        memcpy(detail + 8, message, sizeof(message) - 1);
    }
    last_info = k_uptime_get();
    return send((struct sds_header){SDS_INFO, flags, UINT32_MAX, error ? sizeof(detail) : 0}, detail);
}

static int open_stream(enum stream stream, bool write)
{
    const char *name = stream_names[stream];
    struct sds_header reply;
    int ret = send((struct sds_header){SDS_OPEN, 0, write, strlen(name) + 1}, name);
    if (!ret)
        ret = wait_reply(SDS_OPEN, &reply);
    if (ret)
        return ret;
    if (reply.arg != (uint32_t)write || reply.size)
        return -EPROTO;
    if (!reply.id)
        return -ENOENT;
    for (unsigned i = 0; i < STREAM_COUNT; ++i)
    {
        if (stream_id[i] == reply.id)
            return -EPROTO;
    }
    stream_id[stream] = reply.id;
    return 0;
}

static int open_session(enum sds_mode requested)
{
    if (!online || mode != SDS_IDLE || sds_requested_mode() != requested)
        return -EPIPE;
    /* Publish the mode before OPEN so server and target agree on file suffixes. */
    int ret = report(0);
    for (unsigned i = 0; !ret && i < STREAM_COUNT; ++i)
    {
        if (sds_requested_mode() != requested)
            return -EPIPE;
        ret = open_stream(i, i != INPUT || requested == SDS_RECORD);
    }
    if (!ret)
    {
        mode = requested;
        have_slot = false;
        LOG_INF("%s streams opened", requested == SDS_RECORD ? "Record" : "Play");
    }
    return ret;
}

static int close_session(int error)
{
    int ret = 0;
    for (unsigned i = 0; !ret && i < STREAM_COUNT; ++i)
    {
        if (stream_id[i])
            ret = send((struct sds_header){SDS_CLOSE, stream_id[i], 0, 0}, NULL);
        stream_id[i] = 0;
    }
    mode = SDS_IDLE;
    flags &= ~SDS_START;
    publish_mode();
    if (!ret)
        ret = report(error);
    LOG_INF("Session closed (%d)", error);
    return ret;
}

static int read_reply_data(void *dst, size_t size, int64_t deadline)
{
    uint8_t *p = dst;
    while (size && k_uptime_get() < deadline)
    {
        int ret = sds_transport_receive(p, size, generation, 10);
        if (ret == -EAGAIN)
        {
            ret = check_link();
            if (!ret)
                continue;
        }
        if (ret < 0)
            return ret;
        p += ret;
        size -= ret;
    }
    return size ? -ETIMEDOUT : 0;
}

/* SDSIO READ operates on file bytes. A READ can return less data than
 * requested, including a temporary empty response with EOF clear. */
static int read_exact(void *dst, size_t size, int64_t deadline)
{
    const size_t original = size;
    uint8_t *p = dst;
    while (size && k_uptime_get() < deadline)
    {
        if (sds_requested_mode() != SDS_PLAY)
            return -EPIPE;
        uint32_t count = MIN(size, SDS_IO_CHUNK);
        struct sds_header reply;
        int ret = send((struct sds_header){SDS_READ, stream_id[INPUT], count, 0}, NULL);
        if (!ret)
            ret = wait_reply(SDS_READ, &reply);
        if (ret)
            return ret;
        if (reply.id != stream_id[INPUT] || reply.size > count || reply.arg > 1 || (reply.arg && reply.size))
            return -EPROTO;
        if (reply.arg)
            return size == original ? -ENODATA : -EBADMSG;
        ret = read_reply_data(p, reply.size, deadline);
        if (ret)
            return ret;
        p += reply.size;
        size -= reply.size;
        ret = poll_flags(0);
        if (ret)
            return ret;
    }
    return size ? -ETIMEDOUT : 0;
}

static int read_frame(struct job *job)
{
    if (mode != SDS_PLAY)
        return -EPIPE;
    int64_t deadline = k_uptime_get() + FRAME_IO_MS;
    uint8_t block[SDS_BLOCK_HEADER_SIZE];
    int ret = read_exact(block, sizeof(block), deadline);
    if (ret)
        return ret;
    uint32_t slot = sds_get32(block);
    if (sds_get32(block + 4) != SDS_INPUT_SIZE || (have_slot && slot <= prior_slot))
        return -EBADMSG;
    ret = read_exact(job->read_input, SDS_INPUT_SIZE, deadline);
    if (ret)
        return ret == -ENODATA ? -EBADMSG : ret;
    job->timeslot = prior_slot = slot;
    have_slot = true;
    return 0;
}

static int write_bytes(enum stream stream, const void *data, size_t size, int64_t deadline)
{
    const uint8_t *p = data;
    while (size)
    {
        if (k_uptime_get() >= deadline)
            return -ETIMEDOUT;
        int ret = poll_flags(0);
        if (ret)
            return ret;
        uint32_t chunk = MIN(size, SDS_IO_CHUNK - SDS_HEADER_SIZE - 1);
        ret = send((struct sds_header){SDS_WRITE, stream_id[stream], 0, chunk}, p);
        if (ret)
            return ret;
        p += chunk;
        size -= chunk;
    }
    return 0;
}

static int write_block(enum stream stream, uint32_t timeslot, const void *data, size_t size, int64_t deadline)
{
    uint8_t block[SDS_BLOCK_HEADER_SIZE];
    sds_put32(block, timeslot);
    sds_put32(block + 4, size);
    int ret = write_bytes(stream, block, sizeof(block), deadline);
    return ret ? ret : write_bytes(stream, data, size, deadline);
}

static void write_float(uint8_t *dst, float value)
{
    uint32_t bits;
    BUILD_ASSERT(sizeof(bits) == sizeof(value));
    memcpy(&bits, &value, sizeof(bits));
    sds_put32(dst, bits);
}

static int write_frame(const struct job *job)
{
    if (mode == SDS_IDLE)
        return -EPIPE;
    const struct face_result *r = job->face;
    if (r->count > FACE_MAX)
        return -EINVAL;
    int64_t deadline = k_uptime_get() + FRAME_IO_MS;
    uint32_t slot = job->timeslot;
    int ret = 0;
    if (mode == SDS_RECORD)
        ret = write_block(INPUT, slot, job->input, SDS_INPUT_SIZE, deadline);
    if (!ret)
        ret = write_block(PANEL, slot, job->panel, SDS_PANEL_SIZE, deadline);
    uint8_t boxes[FACE_MAX * 20];
    for (unsigned i = 0; i < r->count; ++i)
    {
        const struct face_box *box = &r->boxes[i];
        uint8_t *p = boxes + i * 20;
        write_float(p, box->x1);
        write_float(p + 4, box->y1);
        write_float(p + 8, box->x2);
        write_float(p + 12, box->y2);
        write_float(p + 16, box->score);
    }
    if (!ret)
        ret = write_block(DETECTIONS, slot, boxes, r->count * 20, deadline);
    uint8_t metrics[12];
    sds_put32(metrics, r->sequence);
    sds_put32(metrics + 4, r->count);
    sds_put32(metrics + 8, r->elapsed_us);
    return ret ? ret : write_block(METRICS, slot, metrics, sizeof(metrics), deadline);
}

static void lose_link(int error)
{
    LOG_WRN("SDSIO transport lost (%d)", error);
    online = false;
    mode = SDS_IDLE;
    flags = 0;
    publish_mode();
    memset(stream_id, 0, sizeof(stream_id));
    header_used = 0;
    atomic_clear(&abort_requested);
    if (sds_transport_connected(generation))
        error = sds_transport_reconnect();
    else
        error = sds_transport_retire();
    if (error)
    {
        LOG_ERR("SDSIO cleanup failed (%d), reset board", error);
        broken = true;
    }
}

static int service(void)
{
    uint32_t current = sds_transport_epoch();
#ifdef CONFIG_FACE_DYNAMIC
    if (!active)
        return 0;
#endif
    if (broken)
        return 0;
    if (current != generation)
    {
        if (online || header_used)
            lose_link(-ENOTCONN);
        else
        {
            int ret = sds_transport_retire();
            if (ret)
            {
                broken = true;
                LOG_ERR("SDSIO USB drain failed (%d), reset board", ret);
            }
        }
        generation = current;
    }
    if (broken || !sds_transport_connected(generation))
        return 0;
    int ret = poll_flags(online ? 0 : 5);
    if (!ret && !online && (flags & SDS_ALIVE))
    {
        struct sds_header reply;
        ret = send((struct sds_header){SDS_PING, 0, 0, 0}, NULL);
        if (!ret)
            ret = wait_reply(SDS_PING, &reply);
        if (!ret && (reply.id || reply.arg != 1 || reply.size))
            ret = -EPROTO;
        if (!ret)
        {
            online = true;
            ret = report(0);
        }
    }
    if (!ret && online && k_uptime_get() - last_info >= 100)
        ret = report(0);
    return ret;
}

static int run_job(struct job *job)
{
#ifdef CONFIG_FACE_DYNAMIC
    if (job->type == JOB_ACTIVATE)
    {
        if (broken)
            return -EIO;
        if (active && !job->activate)
        {
            int ret = sds_transport_retire();
            if (ret)
                return ret;
        }
        online = false;
        flags = 0;
        publish_mode();
        memset(stream_id, 0, sizeof(stream_id));
        mode = SDS_IDLE;
        header_used = 0;
        atomic_clear(&abort_requested);
        active = job->activate;
        generation = sds_transport_epoch();
        return 0;
    }
#endif
    if (broken || !online)
        return -ENOTCONN;
    switch (job->type)
    {
    case JOB_OPEN:
        return open_session(job->mode);
    case JOB_CLOSE:
        return close_session(job->error);
    case JOB_READ:
        return read_frame(job);
    case JOB_WRITE:
        return write_frame(job);
#ifdef CONFIG_FACE_DYNAMIC
    case JOB_ACTIVATE:
        break;
#endif
    }
    return -EINVAL;
}

static void worker(void *a, void *b, void *c)
{
    ARG_UNUSED(a);
    ARG_UNUSED(b);
    ARG_UNUSED(c);
    k_sem_take(&start_worker, K_FOREVER);
    for (;;)
    {
        int ret = service();
        if (ret)
            lose_link(ret);

        struct job *job;
        if (k_msgq_get(&jobs, &job, K_MSEC(10)))
            continue;
        ret = run_job(job);
#ifdef CONFIG_FACE_DYNAMIC
        if (job->type == JOB_ACTIVATE)
        {
            job->status = ret;
            k_sem_give(&job->done);
            continue;
        }
#endif
        if (ret < 0 && ret != -EPIPE && ret != -ENODATA && ret != -EBADMSG && ret != -ENOENT &&
            (ret != -ENOTCONN || online))
        {
            /* Close admission before the source or sink sees the error. */
            atomic_set(&host_mode, SDS_IDLE);
            job->status = ret;
            k_sem_give(&job->done);
            lose_link(ret);
        }
        else
        {
            job->status = ret;
            k_sem_give(&job->done);
        }
    }
}

K_THREAD_DEFINE(sds_io_thread, 4096, worker, NULL, NULL, NULL, 7, 0, 0);

/* The queue holds references to caller-owned jobs. The worker always retires
 * the job before the caller releases any frame or returns from its stack. */
static int submit(struct job *job)
{
    k_sem_init(&job->done, 0, 1);
    int ret = k_msgq_put(&jobs, &job, K_MSEC(100));
    if (ret)
        return ret;
    k_sem_take(&job->done, K_FOREVER);
    return job->status;
}

int sds_client_init(void)
{
    int ret = sds_transport_init();
    if (!ret)
        k_sem_give(&start_worker);
    return ret;
}

int sds_session_open(enum sds_mode requested) { return submit(&(struct job){.type = JOB_OPEN, .mode = requested}); }

int sds_session_close(int error) { return submit(&(struct job){.type = JOB_CLOSE, .error = error}); }

void sds_session_abort(void) { atomic_set(&abort_requested, 1); }

int sds_read_frame(void *input, uint32_t *timeslot)
{
    struct job job = {.type = JOB_READ, .read_input = input};
    int ret = submit(&job);
    if (!ret)
        *timeslot = job.timeslot;
    return ret;
}

int sds_write_frame(const void *input, const void *panel, uint32_t timeslot, const struct face_result *result)
{
    return submit(
        &(struct job){.type = JOB_WRITE, .input = input, .panel = panel, .timeslot = timeslot, .face = result});
}

#ifdef CONFIG_FACE_DYNAMIC
int sds_client_activate(bool enable) { return submit(&(struct job){.type = JOB_ACTIVATE, .activate = enable}); }
#endif
