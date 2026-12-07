// SPDX-License-Identifier: GPL-2.0-or-later
#include "sync-rwlock.h"
#include "diag-wait.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>

/* GRR uses opaque guest rwlock handles. Replace newlib/libsysbase pthread_rwlock_t
 * (which only broadcasts readers on write-unlock and blocks recursive readers) with a
 * self-contained reader-preference rwlock built on pthread_mutex_t + pthread_cond_t. */
enum { LockCount = 1024 };
enum RwOp { RwRdLock, RwWrLock, RwTryRdLock, RwTryWrLock, RwUnlock };
typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    uint32_t readers;
    bool writer;
    pthread_t writer_tid;
    atomic_uint pending, held;
    atomic_int used;
} RwLock;

static RwLock locks[LockCount];
static pthread_mutex_t registry = PTHREAD_MUTEX_INITIALIZER;
static Gr2CheckPointer valid;
static bool (*wait_poll_enabled)(void);
static bool (*wait_poll)(void);
static void (*wait_stop)(void);

void gr2_rwlock_configure(Gr2CheckPointer check) {
    valid = check;
}

void gr2_rwlock_set_wait_poll(bool (*enabled)(void), bool (*poll)(void), void (*stop)(void)) {
    wait_poll_enabled = enabled;
    wait_poll = poll;
    wait_stop = stop;
}

void gr2_rwlock_wake_all_for_shutdown(void) {
    for (size_t i = 0; i < LockCount; ++i) {
        RwLock *lock = &locks[i];
        if (atomic_load_explicit(&lock->used, memory_order_acquire) != 1)
            continue;
        if (pthread_mutex_trylock(&lock->mu) == 0) {
            pthread_cond_broadcast(&lock->cv);
            pthread_mutex_unlock(&lock->mu);
        } else {
            pthread_cond_broadcast(&lock->cv);
        }
    }
}

static uint64_t realtime_ns(void) {
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    return (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
}

static int32_t ps4(int code) {
    if (!code)
        return 0;
    if (code == EAGAIN)
        code = 35;
    if (code == EDEADLK)
        code = 11;
    return (int32_t)(UINT32_C(0x80020000) | (uint32_t)code);
}

static RwLock *lookup(uintptr_t handle) {
    const uintptr_t offset = handle - (uintptr_t)locks;
    if (offset >= sizeof(locks) || offset % sizeof(*locks))
        return NULL;
    RwLock *lock = &locks[offset / sizeof(*locks)];
    return atomic_load_explicit(&lock->used, memory_order_acquire) == 1 ? lock : NULL;
}

static RwLock *fast_acquire_rwlock(const void *pointer) {
#ifdef __SWITCH__
    if (!pointer)
        return NULL;
#else
    if (!valid || !valid((uintptr_t)pointer, sizeof(uintptr_t)))
        return NULL;
#endif
    uintptr_t value;
    memcpy(&value, pointer, sizeof(value));
    const uintptr_t offset = value - (uintptr_t)locks;
    if (offset >= sizeof(locks) || offset % sizeof(*locks))
        return NULL;
    RwLock *lock = &locks[offset / sizeof(*locks)];
    if (atomic_load_explicit(&lock->used, memory_order_acquire) != 1)
        return NULL;
    atomic_fetch_add_explicit(&lock->pending, 1, memory_order_seq_cst);
    if (atomic_load_explicit(&lock->used, memory_order_seq_cst) == 1)
        return lock;
    atomic_fetch_sub_explicit(&lock->pending, 1, memory_order_release);
    return NULL;
}

static int create_locked(void *out, RwLock **result) {
    for (size_t i = 0; i < LockCount; ++i) {
        RwLock *lock = &locks[i];
        if (atomic_load_explicit(&lock->used, memory_order_relaxed))
            continue;
        int error = pthread_mutex_init(&lock->mu, NULL);
        if (error)
            return error;
        error = pthread_cond_init(&lock->cv, NULL);
        if (error) {
            pthread_mutex_destroy(&lock->mu);
            return error;
        }
        lock->readers = 0;
        lock->writer = false;
        atomic_store_explicit(&lock->pending, 0, memory_order_relaxed);
        atomic_store_explicit(&lock->held, 0, memory_order_relaxed);
        atomic_store_explicit(&lock->used, 1, memory_order_release);
        const uintptr_t handle = (uintptr_t)lock;
        memcpy(out, &handle, sizeof(handle));
        *result = lock;
        return 0;
    }
    return ENOMEM;
}

static int32_t init_rwlock(void *out, const void *attr, const char *name) {
    (void)name;
    if (!valid((uintptr_t)out, sizeof(uintptr_t)) || attr)
        return ps4(EINVAL);
    pthread_mutex_lock(&registry);
    RwLock *lock;
    const int result = create_locked(out, &lock);
    pthread_mutex_unlock(&registry);
    return ps4(result);
}

static int32_t destroy_rwlock(void *handle) {
    if (!valid((uintptr_t)handle, sizeof(uintptr_t)))
        return ps4(EINVAL);
    pthread_mutex_lock(&registry);
    uintptr_t value;
    memcpy(&value, handle, sizeof(value));
    RwLock *lock = lookup(value);
    int error = EINVAL;
    if (lock) {
        atomic_store_explicit(&lock->used, 2, memory_order_seq_cst);
        if (atomic_load_explicit(&lock->held, memory_order_seq_cst) ||
            atomic_load_explicit(&lock->pending, memory_order_seq_cst)) {
            atomic_store_explicit(&lock->used, 1, memory_order_release);
            error = EBUSY;
        } else {
            const int c_err = pthread_cond_destroy(&lock->cv);
            const int m_err = pthread_mutex_destroy(&lock->mu);
            error = c_err ? c_err : m_err;
            atomic_store_explicit(&lock->used, error ? 1 : 0, memory_order_release);
            if (!error) {
                const uintptr_t zero = 0;
                memcpy(handle, &zero, sizeof(zero));
            }
        }
    }
    pthread_mutex_unlock(&registry);
    return ps4(error);
}

static int rw_wait_loop(RwLock *lock, void *handle, const char *kind, bool for_writer) {
    gr2_wait_begin(kind, (uint64_t)(uintptr_t)handle);
    while (for_writer ? (lock->writer || lock->readers > 0) : lock->writer) {
        if (wait_poll_enabled && wait_poll_enabled()) {
            const uint64_t slice_ns = realtime_ns() + UINT64_C(50000000);
            const struct timespec end = {
                .tv_sec = (time_t)(slice_ns / UINT64_C(1000000000)),
                .tv_nsec = (long)(slice_ns % UINT64_C(1000000000)),
            };
            (void)pthread_cond_timedwait(&lock->cv, &lock->mu, &end);
            if ((for_writer ? (lock->writer || lock->readers > 0) : lock->writer) &&
                wait_poll && wait_poll()) {
                gr2_wait_end();
                pthread_mutex_unlock(&lock->mu);
                atomic_fetch_sub_explicit(&lock->pending, 1, memory_order_release);
                wait_stop();
            }
        } else {
            pthread_cond_wait(&lock->cv, &lock->mu);
        }
    }
    gr2_wait_end();
    return 0;
}

static int apply_op(RwLock *lock, void *handle, enum RwOp op) {
    int error = 0;
    pthread_mutex_lock(&lock->mu);
    switch (op) {
    case RwTryRdLock:
        if (lock->writer) {
            error = EBUSY;
        } else {
            ++lock->readers;
            atomic_fetch_add_explicit(&lock->held, 1, memory_order_release);
        }
        break;
    case RwTryWrLock:
        if (lock->writer || lock->readers > 0) {
            error = EBUSY;
        } else {
            lock->writer = true;
            lock->writer_tid = pthread_self();
            atomic_fetch_add_explicit(&lock->held, 1, memory_order_release);
        }
        break;
    case RwRdLock:
        if (lock->writer && pthread_equal(lock->writer_tid, pthread_self())) {
            error = EDEADLK;
        } else {
            if (lock->writer)
                rw_wait_loop(lock, handle, "rwlock_rd", false);
            ++lock->readers;
            atomic_fetch_add_explicit(&lock->held, 1, memory_order_release);
        }
        break;
    case RwWrLock:
        if (lock->writer && pthread_equal(lock->writer_tid, pthread_self())) {
            error = EDEADLK;
        } else {
            if (lock->writer || lock->readers > 0)
                rw_wait_loop(lock, handle, "rwlock_wr", true);
            lock->writer = true;
            lock->writer_tid = pthread_self();
            atomic_fetch_add_explicit(&lock->held, 1, memory_order_release);
        }
        break;
    case RwUnlock:
        if (lock->writer) {
            lock->writer = false;
            atomic_fetch_sub_explicit(&lock->held, 1, memory_order_release);
            pthread_cond_broadcast(&lock->cv);
        } else if (lock->readers > 0) {
            --lock->readers;
            atomic_fetch_sub_explicit(&lock->held, 1, memory_order_release);
            if (lock->readers == 0)
                pthread_cond_broadcast(&lock->cv);
        } else {
            error = EINVAL;
        }
        break;
    }
    pthread_mutex_unlock(&lock->mu);
    return error;
}

static int32_t operate(void *handle, enum RwOp op) {
    const bool unlocking = (op == RwUnlock);
    RwLock *lock = fast_acquire_rwlock(handle);
    if (lock) {
        if (unlocking && !atomic_load_explicit(&lock->held, memory_order_acquire)) {
            atomic_fetch_sub_explicit(&lock->pending, 1, memory_order_release);
            return ps4(EINVAL);
        }
        const int error = apply_op(lock, handle, op);
        atomic_fetch_sub_explicit(&lock->pending, 1, memory_order_release);
        return ps4(error);
    }
    if (!valid((uintptr_t)handle, sizeof(uintptr_t)))
        return ps4(EINVAL);
    pthread_mutex_lock(&registry);
    uintptr_t value;
    memcpy(&value, handle, sizeof(value));
    lock = lookup(value);
    int error = 0;
    if (!value && !unlocking)
        error = create_locked(handle, &lock);
    if (!lock || (unlocking && !atomic_load_explicit(&lock->held, memory_order_acquire))) {
        pthread_mutex_unlock(&registry);
        return ps4(error ? error : EINVAL);
    }
    atomic_fetch_add_explicit(&lock->pending, 1, memory_order_relaxed);
    pthread_mutex_unlock(&registry);
    error = apply_op(lock, handle, op);
    atomic_fetch_sub_explicit(&lock->pending, 1, memory_order_release);
    return ps4(error);
}

static int32_t rdlock(void *handle) { return operate(handle, RwRdLock); }
static int32_t wrlock(void *handle) { return operate(handle, RwWrLock); }
static int32_t tryread(void *handle) { return operate(handle, RwTryRdLock); }
static int32_t trywrite(void *handle) { return operate(handle, RwTryWrLock); }
static int32_t unlock(void *handle) { return operate(handle, RwUnlock); }

uintptr_t gr2_rwlock_import(const char *nid) {
    static const struct { const char *nid; uintptr_t function; } exports[] = {
        {"6ULAa0fq4jA", (uintptr_t)init_rwlock}, {"BB+kb08Tl9A", (uintptr_t)destroy_rwlock},
        {"Ox9i0c7L5w0", (uintptr_t)rdlock}, {"mqdNorrB+gI", (uintptr_t)wrlock},
        {"XD3mDeybCnk", (uintptr_t)tryread}, {"bIHoZCTomsI", (uintptr_t)trywrite},
        {"+L98PIbGttk", (uintptr_t)unlock},
    };
    for (size_t i = 0; i < sizeof(exports) / sizeof(*exports); ++i)
        if (strcmp(nid, exports[i].nid) == 0)
            return exports[i].function;
    return 0;
}
