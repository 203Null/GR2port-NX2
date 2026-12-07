// SPDX-License-Identifier: GPL-2.0-or-later
#include "sync-mutex.h"
#include "diag-wait.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>

enum { AttrCount = 64, MutexCount = 2048, CondCount = 1024 };
static Gr2CheckPointer pointer_check;
static bool (*wait_poll_enabled)(void);
static bool (*wait_poll)(void);
static void (*wait_stop)(void);
static pthread_mutex_t registry = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
    int used;
    int type;
    int protocol;
} MutexAttr;

typedef struct {
    atomic_int used;
    atomic_uint pending;
    pthread_mutex_t native;
} Mutex;

typedef struct {
    atomic_int used;
    atomic_uint pending;
    pthread_cond_t native;
} Condition;

static MutexAttr attrs[AttrCount];
static bool cond_attrs[AttrCount];
static Mutex mutexes[MutexCount];
static Condition conditions[CondCount];

void gr2_mutex_set_pointer_check(Gr2CheckPointer check) {
    pointer_check = check;
}

void gr2_mutex_set_wait_poll(bool (*enabled)(void), bool (*poll)(void), void (*stop)(void)) {
    wait_poll_enabled = enabled;
    wait_poll = poll;
    wait_stop = stop;
}

void gr2_mutex_wake_all_for_shutdown(void) {
    for (size_t i = 0; i < CondCount; ++i) {
        Condition *cond = &conditions[i];
        if (atomic_load_explicit(&cond->used, memory_order_acquire) &&
            atomic_load_explicit(&cond->pending, memory_order_acquire) > 0) {
            pthread_cond_broadcast(&cond->native);
        }
    }
}

static int32_t sce_error(int error) {
    if (error == EDEADLK)
        error = 11;
    else if (error == EAGAIN)
        error = 35;
    else if (error == ENOTSUP)
        error = 45;
    else if (error == ETIMEDOUT)
        error = 60;
    return error == 0 ? 0 : (int32_t)(UINT32_C(0x80020000) | (uint32_t)error);
}

static int valid(const void *guest_pointer, size_t bytes) {
    return pointer_check && pointer_check((uintptr_t)guest_pointer, bytes);
}

static uintptr_t read_handle(const void *guest_pointer) {
    uintptr_t handle;
    memcpy(&handle, guest_pointer, sizeof(handle));
    return handle;
}

static void write_handle(void *guest_pointer, uintptr_t handle) {
    memcpy(guest_pointer, &handle, sizeof(handle));
}

static MutexAttr *attr_from_guest(const void *guest_pointer) {
    if (!valid(guest_pointer, sizeof(uintptr_t)))
        return NULL;
    const uintptr_t handle = read_handle(guest_pointer);
    size_t offset = handle - (uintptr_t)attrs;
    if (offset >= sizeof(attrs) || offset % sizeof(*attrs))
        return NULL;
    MutexAttr *attr = &attrs[offset / sizeof(*attrs)];
    return attr->used ? attr : NULL;
}

static int32_t attr_init(void *out) {
    if (!valid(out, sizeof(uintptr_t)))
        return sce_error(EINVAL);
    pthread_mutex_lock(&registry);
    for (size_t i = 0; i < AttrCount; ++i) {
        if (!attrs[i].used) {
            attrs[i] = (MutexAttr){.used = 1, .type = PTHREAD_MUTEX_ERRORCHECK};
            write_handle(out, (uintptr_t)&attrs[i]);
            pthread_mutex_unlock(&registry);
            return 0;
        }
    }
    pthread_mutex_unlock(&registry);
    return sce_error(ENOMEM);
}

static int32_t attr_settype(void *pointer, int type) {
    MutexAttr *attr = attr_from_guest(pointer);
    if (!attr || type < 1 || type > 4)
        return sce_error(EINVAL);
    /* PS4 adaptive lockers use the normal mutex contract for correctness. */
    const int types[] = {PTHREAD_MUTEX_ERRORCHECK, PTHREAD_MUTEX_RECURSIVE,
                         PTHREAD_MUTEX_NORMAL, PTHREAD_MUTEX_NORMAL};
    attr->type = types[type - 1];
    return 0;
}

static int32_t attr_setprotocol(void *pointer, int protocol) {
    if (protocol < 0 || protocol > 2)
        return sce_error(EINVAL);
    pthread_mutex_lock(&registry);
    MutexAttr *attr = attr_from_guest(pointer);
    if (attr)
        attr->protocol = protocol;
    pthread_mutex_unlock(&registry);
    /* Like GRR, retain the PS4 attribute while using the host's mutex scheduler. */
    return attr ? 0 : sce_error(EINVAL);
}

static int32_t attr_getprotocol(const void *pointer, int *protocol) {
    if (!valid(protocol, sizeof(*protocol)))
        return sce_error(EINVAL);
    pthread_mutex_lock(&registry);
    const MutexAttr *attr = attr_from_guest(pointer);
    if (attr)
        memcpy(protocol, &attr->protocol, sizeof(*protocol));
    pthread_mutex_unlock(&registry);
    return attr ? 0 : sce_error(EINVAL);
}

static int32_t attr_destroy(void *pointer) {
    MutexAttr *attr = attr_from_guest(pointer);
    if (!attr)
        return sce_error(EINVAL);
    pthread_mutex_lock(&registry);
    attr->used = 0;
    write_handle(pointer, 0);
    pthread_mutex_unlock(&registry);
    return 0;
}

static int create_mutex(void *out, int type) {
    for (size_t i = 0; i < MutexCount; ++i) {
        Mutex *mutex = &mutexes[i];
        if (atomic_load_explicit(&mutex->used, memory_order_relaxed))
            continue;
        pthread_mutexattr_t attr;
        int error = pthread_mutexattr_init(&attr);
        if (error)
            return error;
        error = pthread_mutexattr_settype(&attr, type);
        if (!error)
            error = pthread_mutex_init(&mutex->native, &attr);
        pthread_mutexattr_destroy(&attr);
        if (error)
            return error;
        atomic_store_explicit(&mutex->pending, 0, memory_order_relaxed);
        atomic_store_explicit(&mutex->used, 1, memory_order_release);
        write_handle(out, (uintptr_t)mutex);
        return 0;
    }
    return ENOMEM;
}

static int32_t mutex_init(void *out, const void *guest_attr, const char *name) {
    (void)name;
    if (!valid(out, sizeof(uintptr_t)))
        return sce_error(EINVAL);
    MutexAttr *attr = guest_attr ? attr_from_guest(guest_attr) : NULL;
    if (guest_attr && !attr)
        return sce_error(EINVAL);
    pthread_mutex_lock(&registry);
    int result = create_mutex(out, attr ? attr->type : PTHREAD_MUTEX_ERRORCHECK);
    pthread_mutex_unlock(&registry);
    return sce_error(result);
}

static int get_mutex(void *pointer, Mutex **out, int lazy) {
    if (!valid(pointer, sizeof(uintptr_t)))
        return EINVAL;
    uintptr_t handle = read_handle(pointer);
    if (handle < 2 && lazy) {
        const int error = create_mutex(pointer, handle ? PTHREAD_MUTEX_NORMAL : PTHREAD_MUTEX_ERRORCHECK);
        if (error)
            return error;
        handle = read_handle(pointer);
    }
    size_t offset = handle - (uintptr_t)mutexes;
    if (offset >= sizeof(mutexes) || (offset % sizeof(*mutexes)))
        return EINVAL;
    Mutex *mutex = &mutexes[offset / sizeof(*mutexes)];
    if (atomic_load_explicit(&mutex->used, memory_order_acquire) != 1)
        return EINVAL;
    *out = mutex;
    return 0;
}

static Mutex *fast_acquire_mutex(const void *pointer) {
#ifdef __SWITCH__
    if (!pointer)
        return NULL;
#else
    if (!valid(pointer, sizeof(uintptr_t)))
        return NULL;
#endif
    const uintptr_t handle = read_handle(pointer);
    const size_t offset = handle - (uintptr_t)mutexes;
    if (offset >= sizeof(mutexes) || (offset % sizeof(*mutexes)))
        return NULL;
    Mutex *mutex = &mutexes[offset / sizeof(*mutexes)];
    if (atomic_load_explicit(&mutex->used, memory_order_acquire) != 1)
        return NULL;
    atomic_fetch_add_explicit(&mutex->pending, 1, memory_order_seq_cst);
    if (atomic_load_explicit(&mutex->used, memory_order_seq_cst) == 1)
        return mutex;
    atomic_fetch_sub_explicit(&mutex->pending, 1, memory_order_release);
    return NULL;
}

static int run_mutex_op(void *pointer, Mutex *mutex, int (*operation)(pthread_mutex_t *)) {
    if (operation == pthread_mutex_lock) {
        int result = pthread_mutex_trylock(&mutex->native);
        if (result != EBUSY)
            return result;
        gr2_wait_begin("mutex", (uint64_t)(uintptr_t)pointer);
        result = pthread_mutex_lock(&mutex->native);
        gr2_wait_end();
        return result;
    }
    return operation(&mutex->native);
}

static int32_t mutex_call(void *pointer, int (*operation)(pthread_mutex_t *), int lazy) {
    Mutex *mutex = fast_acquire_mutex(pointer);
    if (mutex) {
        const int result = run_mutex_op(pointer, mutex, operation);
        atomic_fetch_sub_explicit(&mutex->pending, 1, memory_order_release);
        return sce_error(result);
    }
    pthread_mutex_lock(&registry);
    int result = get_mutex(pointer, &mutex, lazy);
    if (!result)
        atomic_fetch_add_explicit(&mutex->pending, 1, memory_order_relaxed);
    pthread_mutex_unlock(&registry);
    if (result)
        return sce_error(result);
    result = run_mutex_op(pointer, mutex, operation);
    atomic_fetch_sub_explicit(&mutex->pending, 1, memory_order_release);
    return sce_error(result);
}

static int32_t mutex_destroy(void *pointer) {
    if (!valid(pointer, sizeof(uintptr_t)))
        return sce_error(EINVAL);
    pthread_mutex_lock(&registry);
    Mutex *mutex;
    int result = 0;
    if (read_handle(pointer) >= 2) {
        result = get_mutex(pointer, &mutex, 0);
        if (!result) {
            atomic_store_explicit(&mutex->used, 2, memory_order_seq_cst);
            if (atomic_load_explicit(&mutex->pending, memory_order_seq_cst)) {
                atomic_store_explicit(&mutex->used, 1, memory_order_release);
                result = EBUSY;
            } else {
                result = pthread_mutex_destroy(&mutex->native);
                atomic_store_explicit(&mutex->used, result ? 1 : 0, memory_order_release);
            }
        }
    }
    if (!result)
        write_handle(pointer, 2);
    pthread_mutex_unlock(&registry);
    return sce_error(result);
}

static int32_t mutex_lock(void *pointer) {
    return mutex_call(pointer, pthread_mutex_lock, 1);
}

static int32_t mutex_trylock(void *pointer) {
    return mutex_call(pointer, pthread_mutex_trylock, 1);
}

static int32_t mutex_unlock(void *pointer) {
    return mutex_call(pointer, pthread_mutex_unlock, 0);
}

static bool *cond_attr_from_guest(const void *pointer) {
    if (!valid(pointer, sizeof(uintptr_t)))
        return NULL;
    const uintptr_t offset = read_handle(pointer) - (uintptr_t)cond_attrs;
    if (offset >= sizeof(cond_attrs) || offset % sizeof(cond_attrs[0]))
        return NULL;
    bool *attr = &cond_attrs[offset / sizeof(cond_attrs[0])];
    return *attr ? attr : NULL;
}

static int32_t cond_attr_init(void *out) {
    if (!valid(out, sizeof(uintptr_t)))
        return sce_error(EINVAL);
    pthread_mutex_lock(&registry);
    for (size_t i = 0; i < AttrCount; ++i) {
        if (!cond_attrs[i]) {
            cond_attrs[i] = true;
            write_handle(out, (uintptr_t)&cond_attrs[i]);
            pthread_mutex_unlock(&registry);
            return 0;
        }
    }
    pthread_mutex_unlock(&registry);
    return sce_error(ENOMEM);
}

static int32_t cond_attr_destroy(void *pointer) {
    pthread_mutex_lock(&registry);
    bool *attr = cond_attr_from_guest(pointer);
    if (attr) {
        *attr = false;
        write_handle(pointer, 0);
    }
    pthread_mutex_unlock(&registry);
    return sce_error(attr ? 0 : EINVAL);
}

static int create_condition(void *out, Condition **result) {
    for (size_t i = 0; i < CondCount; ++i) {
        Condition *cond = &conditions[i];
        if (atomic_load_explicit(&cond->used, memory_order_relaxed))
            continue;
        const int error = pthread_cond_init(&cond->native, NULL);
        if (error)
            return error;
        atomic_store_explicit(&cond->pending, 0, memory_order_relaxed);
        atomic_store_explicit(&cond->used, 1, memory_order_release);
        write_handle(out, (uintptr_t)cond);
        *result = cond;
        return 0;
    }
    return ENOMEM;
}

static int get_condition(void *pointer, Condition **out, bool lazy) {
    if (!valid(pointer, sizeof(uintptr_t)))
        return EINVAL;
    const uintptr_t handle = read_handle(pointer);
    if (!handle && lazy)
        return create_condition(pointer, out);
    const uintptr_t offset = handle - (uintptr_t)conditions;
    if (offset >= sizeof(conditions) || offset % sizeof(*conditions))
        return EINVAL;
    Condition *cond = &conditions[offset / sizeof(*conditions)];
    if (atomic_load_explicit(&cond->used, memory_order_acquire) != 1)
        return EINVAL;
    *out = cond;
    return 0;
}

static Condition *fast_acquire_condition(const void *pointer) {
#ifdef __SWITCH__
    if (!pointer)
        return NULL;
#else
    if (!valid(pointer, sizeof(uintptr_t)))
        return NULL;
#endif
    const uintptr_t handle = read_handle(pointer);
    const uintptr_t offset = handle - (uintptr_t)conditions;
    if (offset >= sizeof(conditions) || offset % sizeof(*conditions))
        return NULL;
    Condition *cond = &conditions[offset / sizeof(*conditions)];
    if (atomic_load_explicit(&cond->used, memory_order_acquire) != 1)
        return NULL;
    atomic_fetch_add_explicit(&cond->pending, 1, memory_order_seq_cst);
    if (atomic_load_explicit(&cond->used, memory_order_seq_cst) == 1)
        return cond;
    atomic_fetch_sub_explicit(&cond->pending, 1, memory_order_release);
    return NULL;
}

static int32_t cond_init(void *out, const void *attr, const char *name) {
    (void)name;
    if (!valid(out, sizeof(uintptr_t)))
        return sce_error(EINVAL);
    pthread_mutex_lock(&registry);
    Condition *cond;
    const int error = attr && !cond_attr_from_guest(attr) ? EINVAL : create_condition(out, &cond);
    pthread_mutex_unlock(&registry);
    return sce_error(error);
}

static int32_t cond_destroy(void *cond_pointer) {
    pthread_mutex_lock(&registry);
    Condition *cond;
    int error = get_condition(cond_pointer, &cond, false);
    if (!error) {
        atomic_store_explicit(&cond->used, 2, memory_order_seq_cst);
        if (atomic_load_explicit(&cond->pending, memory_order_seq_cst)) {
            atomic_store_explicit(&cond->used, 1, memory_order_release);
            error = EBUSY;
        } else {
            error = pthread_cond_destroy(&cond->native);
            atomic_store_explicit(&cond->used, error ? 1 : 0, memory_order_release);
            if (!error)
                write_handle(cond_pointer, 1);
        }
    }
    pthread_mutex_unlock(&registry);
    return sce_error(error);
}

static int condition_deadline(uint64_t usec, struct timespec *deadline) {
    if (clock_gettime(CLOCK_REALTIME, deadline) != 0)
        return errno;
    deadline->tv_sec += (time_t)(usec / 1000000);
    deadline->tv_nsec += (long)(usec % 1000000) * 1000;
    if (deadline->tv_nsec >= 1000000000) {
        deadline->tv_nsec -= 1000000000;
        ++deadline->tv_sec;
    }
    return 0;
}

static int32_t cond_wait_until(void *cond_pointer, void *mutex_pointer,
                               const struct timespec *deadline) {
    Condition *cond = fast_acquire_condition(cond_pointer);
    Mutex *mutex = cond ? fast_acquire_mutex(mutex_pointer) : NULL;
    if (!cond || !mutex) {
        if (cond) {
            atomic_fetch_sub_explicit(&cond->pending, 1, memory_order_release);
            cond = NULL;
        }
        pthread_mutex_lock(&registry);
        int error = get_condition(cond_pointer, &cond, true);
        if (!error)
            error = get_mutex(mutex_pointer, &mutex, 0);
        if (!error) {
            atomic_fetch_add_explicit(&cond->pending, 1, memory_order_relaxed);
            atomic_fetch_add_explicit(&mutex->pending, 1, memory_order_relaxed);
        }
        pthread_mutex_unlock(&registry);
        if (error)
            return sce_error(error);
    }
    int error = 0;
    bool reload = false;
    gr2_wait_begin("cond", (uint64_t)(uintptr_t)cond_pointer);
    if (deadline) {
        error = pthread_cond_timedwait(&cond->native, &mutex->native, deadline);
    } else if (wait_poll_enabled && wait_poll_enabled()) {
        do {
            struct timespec next_poll;
            if (condition_deadline(100000, &next_poll)) {
                error = pthread_cond_wait(&cond->native, &mutex->native);
                break;
            }
            error = pthread_cond_timedwait(&cond->native, &mutex->native, &next_poll);
            reload = error == ETIMEDOUT && wait_poll();
        } while (error == ETIMEDOUT && !reload);
    } else {
        error = pthread_cond_wait(&cond->native, &mutex->native);
    }
    gr2_wait_end();
    if (!reload && wait_poll && wait_poll()) {
        reload = true;
    }
    atomic_fetch_sub_explicit(&mutex->pending, 1, memory_order_release);
    atomic_fetch_sub_explicit(&cond->pending, 1, memory_order_release);
    if (reload) {
        pthread_mutex_unlock(&mutex->native);
        wait_stop();
    }
    return sce_error(error);
}

static int32_t cond_wait(void *cond, void *mutex) {
    return cond_wait_until(cond, mutex, NULL);
}

static int32_t cond_reltimedwait(void *cond, void *mutex, uint64_t usec) {
    struct timespec deadline;
    const int error = condition_deadline(usec, &deadline);
    return error ? sce_error(error) : cond_wait_until(cond, mutex, &deadline);
}

static int32_t notify_condition(void *cond_pointer, int (*notify)(pthread_cond_t *)) {
    Condition *cond = fast_acquire_condition(cond_pointer);
    if (cond) {
        const int error = notify(&cond->native);
        atomic_fetch_sub_explicit(&cond->pending, 1, memory_order_release);
        return sce_error(error);
    }
    pthread_mutex_lock(&registry);
    int error = get_condition(cond_pointer, &cond, true);
    if (!error)
        error = notify(&cond->native);
    pthread_mutex_unlock(&registry);
    return sce_error(error);
}

static int32_t cond_signal(void *cond) { return notify_condition(cond, pthread_cond_signal); }
static int32_t cond_broadcast(void *cond) { return notify_condition(cond, pthread_cond_broadcast); }

static int32_t posix_result(int32_t result) {
    return (uint32_t)result & 0xffff;
}

static int32_t posix_attr_init(void *out) {
    return posix_result(attr_init(out));
}

static int32_t posix_attr_destroy(void *pointer) {
    return posix_result(attr_destroy(pointer));
}

static int32_t posix_attr_type(void *pointer, int value) {
    return posix_result(attr_settype(pointer, value));
}

static int32_t posix_attr_protocol(void *pointer, int value) {
    return posix_result(attr_setprotocol(pointer, value));
}

static int32_t posix_attr_getprotocol(const void *pointer, int *value) {
    return posix_result(attr_getprotocol(pointer, value));
}

static int32_t posix_mutex_init(void *out, const void *attr) {
    return posix_result(mutex_init(out, attr, NULL));
}

static int32_t posix_mutex_destroy(void *pointer) {
    return posix_result(mutex_destroy(pointer));
}

static int32_t posix_mutex_lock(void *pointer) {
    return posix_result(mutex_lock(pointer));
}

static int32_t posix_mutex_trylock(void *pointer) {
    return posix_result(mutex_trylock(pointer));
}

static int32_t posix_mutex_unlock(void *pointer) {
    return posix_result(mutex_unlock(pointer));
}

uintptr_t gr2_mutex_import(const char *nid) {
    static const struct { const char *nid; uintptr_t address; } bindings[] = {
        {"dQHWEsJtoE4", (uintptr_t)posix_attr_init},
        {"HF7lK46xzjY", (uintptr_t)posix_attr_destroy},
        {"mDmgMOGVUqg", (uintptr_t)posix_attr_type},
        {"5txKfcMUAok", (uintptr_t)posix_attr_protocol},
        {"yDaWxUE50s0", (uintptr_t)posix_attr_getprotocol},
        {"ttHNfU+qDBU", (uintptr_t)posix_mutex_init},
        {"ltCfaGr2JGE", (uintptr_t)posix_mutex_destroy},
        {"7H0iTOciTLo", (uintptr_t)posix_mutex_lock},
        {"K-jXhbt2gn4", (uintptr_t)posix_mutex_trylock},
        {"2Z+PpY6CaJg", (uintptr_t)posix_mutex_unlock},
        {"F8bUHwAG284", (uintptr_t)attr_init},
        {"n2MMpvU8igI", (uintptr_t)attr_init},
        {"iMp8QpE+XO4", (uintptr_t)attr_settype},
        {"1FGvU0i9saQ", (uintptr_t)attr_setprotocol},
        {"cmo1RIYva9o", (uintptr_t)mutex_init},
        {"smWEktiyyG0", (uintptr_t)attr_destroy},
        {"2Of0f+3mhhE", (uintptr_t)mutex_destroy},
        {"9UK1vLZQft4", (uintptr_t)mutex_lock},
        {"tn3VlD0hG60", (uintptr_t)mutex_unlock},
        {"upoVrzMHFeE", (uintptr_t)mutex_trylock},
        {"m5-2bsNfv7s", (uintptr_t)cond_attr_init},
        {"waPcxYiR3WA", (uintptr_t)cond_attr_destroy},
        {"2Tb92quprl0", (uintptr_t)cond_init},
        {"g+PZd2hiacg", (uintptr_t)cond_destroy},
        {"WKAXJ4XBPQ4", (uintptr_t)cond_wait},
        {"BmMjYxmew1w", (uintptr_t)cond_reltimedwait},
        {"kDh-NfxgMtE", (uintptr_t)cond_signal},
        {"JGgj7Uvrl+A", (uintptr_t)cond_broadcast},
    };
    for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
        if (strcmp(nid, bindings[i].nid) == 0)
            return bindings[i].address;
    return 0;
}
