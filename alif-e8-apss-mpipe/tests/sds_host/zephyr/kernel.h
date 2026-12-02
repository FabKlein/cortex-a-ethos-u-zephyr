/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

/* The host test invokes the protocol worker's request handler synchronously. */
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#define ARG_UNUSED(x) (void)(x)
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define BUILD_ASSERT(x) _Static_assert(x, #x)

typedef int atomic_t;
static inline int atomic_get(atomic_t *a) { return *a; }
static inline void atomic_set(atomic_t *a, int val) { *a = val; }
static inline void atomic_clear(atomic_t *a) { *a = 0; }

struct k_sem
{
    int unused;
};
#define K_SEM_DEFINE(name, ...) struct k_sem name
#define K_MSGQ_DEFINE(name, ...) static int name
#define K_THREAD_DEFINE(name, stack, fn, ...) void (*name)(void *, void *, void *) = fn
#define K_FOREVER (-1)
#define K_MSEC(x) (x)
#define k_sem_init(...) ((void)0)
#define k_sem_give(...) ((void)0)
#define k_sem_take(...) ((void)0)
#define k_msgq_put(queue, ...) ((void)(queue), -ENOSYS)
#define k_msgq_get(queue, ...) ((void)(queue), -ENOSYS)
int64_t k_uptime_get(void);
