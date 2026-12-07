// SPDX-License-Identifier: GPL-2.0-or-later
/* PS4 pthread attributes are opaque handles to guest-defined settings, not host pthread_attr_t. */
#include "sync-thread.h"
#include <pthread.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

enum { ATTRS = 128 };
typedef struct {
    void *stack_start;
    size_t stack_size, guard_size;
    uint64_t affinity;
    int32_t policy, inherited, priority, detached;
    uint32_t used;
} Gr2ThreadAttr;

static Gr2ThreadAttr entries[ATTRS];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int (*pointer_check)(uintptr_t, size_t);
static _Thread_local uintptr_t current_thread;
static _Thread_local Gr2ThreadAttr current_attr;

void gr2_thread_attr_set_pointer_check(int (*check)(uintptr_t, size_t)) {
    pointer_check = check;
}

void gr2_thread_attr_set_current(uintptr_t thread, void *stack, size_t size) {
    current_thread = thread;
    current_attr = (Gr2ThreadAttr){.stack_start = stack, .stack_size = size, .affinity = 0x7f,
                                   .policy = 1, .inherited = 4, .priority = 700, .used = 1};
}

static int32_t sce(unsigned failure) {
    return failure ? (int32_t)(UINT32_C(0x80020000) | failure) : 0;
}

static int valid(const void *pointer, size_t size) {
    return pointer_check && pointer_check((uintptr_t)pointer, size);
}

/* All callers hold lock and have checked guest-pointer bounds. */
static Gr2ThreadAttr *lookup(const void *pointer) {
    uintptr_t handle;
    memcpy(&handle, pointer, sizeof(handle));
    uintptr_t offset = handle - (uintptr_t)entries;
    if (offset >= sizeof(entries) || offset % sizeof(*entries))
        return NULL;
    Gr2ThreadAttr *attr = &entries[offset / sizeof(*entries)];
    return attr->used ? attr : NULL;
}

bool gr2_thread_attr_read(const void *pointer, Gr2WorkerAttributes *out) {
    *out = (Gr2WorkerAttributes){.stack_size = 0x100000, .affinity = 0x7f};
    if (!pointer)
        return true;
    if (!valid(pointer, sizeof(uintptr_t)))
        return false;
    pthread_mutex_lock(&lock);
    const Gr2ThreadAttr *attr = lookup(pointer);
    if (attr) {
        out->stack_size = attr->stack_size;
        out->affinity = attr->affinity;
        out->detached = attr->detached != 0;
    }
    pthread_mutex_unlock(&lock);
    return attr != NULL;
}

static int32_t attr_init(void *out) {
    if (!valid(out, sizeof(uintptr_t)))
        return sce(22);
    pthread_mutex_lock(&lock);
    for (size_t i = 0; i < ATTRS; ++i) {
        if (entries[i].used)
            continue;
        entries[i] = (Gr2ThreadAttr){.stack_size = 0x100000, .affinity = 0x7f, .policy = 1,
                                    .inherited = 4, .priority = 700, .used = 1};
        uintptr_t handle = (uintptr_t)&entries[i];
        memcpy(out, &handle, sizeof(handle));
        pthread_mutex_unlock(&lock);
        return 0;
    }
    pthread_mutex_unlock(&lock);
    return sce(12);
}

static int32_t attr_destroy(void *pointer) {
    if (!valid(pointer, sizeof(uintptr_t)))
        return sce(22);
    int32_t result = sce(22);
    pthread_mutex_lock(&lock);
    Gr2ThreadAttr *attr = lookup(pointer);
    if (attr) {
        uintptr_t zero = 0;
        attr->used = 0;
        memcpy(pointer, &zero, sizeof(zero));
        result = 0;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

static int32_t attr_set(void *pointer, size_t offset, const void *value, size_t size) {
    if (!valid(pointer, sizeof(uintptr_t)))
        return sce(22);
    int32_t result = sce(22);
    pthread_mutex_lock(&lock);
    Gr2ThreadAttr *attr = lookup(pointer);
    if (attr) {
        memcpy((unsigned char *)attr + offset, value, size);
        result = 0;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

#define SET(pointer, field, value) \
    attr_set(pointer, offsetof(Gr2ThreadAttr, field), &(value), sizeof(value))

static int32_t attr_stack(void *pointer, size_t stack_size) {
    if (stack_size < 0x4000)
        return sce(22);
    return SET(pointer, stack_size, stack_size);
}

static int32_t attr_guard(void *pointer, size_t guard_size) {
    return SET(pointer, guard_size, guard_size);
}

static int32_t attr_affinity(void *pointer, uint64_t affinity) {
    if (!affinity || (affinity & ~UINT64_C(0xff)))
        return sce(22);
    return SET(pointer, affinity, affinity);
}

static int32_t attr_policy(void *pointer, int32_t policy) {
    if (!valid(pointer, sizeof(uintptr_t)))
        return sce(22);
    if (policy < 1 || policy > 3)
        return sce(45);
    int32_t result = sce(22);
    pthread_mutex_lock(&lock);
    Gr2ThreadAttr *attr = lookup(pointer);
    if (attr) {
        attr->policy = policy;
        attr->priority = policy == 2 ? 900 : 700;
        result = 0;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

static int32_t attr_inherited(void *pointer, int32_t inherited) {
    if (inherited != 0 && inherited != 4)
        return sce(22);
    return SET(pointer, inherited, inherited);
}

static int32_t attr_detach(void *pointer, int32_t detached) {
    if (detached != 0 && detached != 1)
        return sce(22);
    return SET(pointer, detached, detached);
}

static int32_t attr_priority(void *pointer, const int32_t *guest_priority) {
    if (!valid(guest_priority, sizeof(*guest_priority)))
        return sce(22);
    int32_t priority;
    memcpy(&priority, guest_priority, sizeof(priority));
    if (!valid(pointer, sizeof(uintptr_t)))
        return sce(22);
    int32_t result = sce(22);
    pthread_mutex_lock(&lock);
    Gr2ThreadAttr *attr = lookup(pointer);
    if (attr && ((attr->policy == 2 && priority >= 0x300 && priority <= 0x3bf) ||
                 (attr->policy != 2 && priority >= 0x100 && priority <= 0x2ff))) {
        attr->priority = priority;
        result = 0;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

static int32_t attr_current(uintptr_t thread, void *out) {
    if (thread != current_thread || !valid(out, sizeof(uintptr_t)))
        return sce(22);
    int32_t result = sce(22);
    pthread_mutex_lock(&lock);
    Gr2ThreadAttr *attr = lookup(out);
    if (attr) {
        *attr = current_attr;
        result = 0;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

static int32_t attr_get(const void *pointer, size_t offset, void *value, size_t size) {
    if (!valid(pointer, sizeof(uintptr_t)) || !valid(value, size))
        return sce(22);
    int32_t result = sce(22);
    pthread_mutex_lock(&lock);
    const Gr2ThreadAttr *attr = lookup(pointer);
    if (attr) {
        memcpy(value, (const unsigned char *)attr + offset, size);
        result = 0;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

#define GET(pointer, field, value) \
    attr_get(pointer, offsetof(Gr2ThreadAttr, field), value, sizeof(*(value)))

static int32_t attr_stack_start(const void *pointer, void **start) {
    return GET(pointer, stack_start, start);
}

static int32_t attr_stack_size(const void *pointer, size_t *size) {
    return GET(pointer, stack_size, size);
}

static int32_t attr_stack_range(const void *pointer, void **start, size_t *size) {
    int32_t result = attr_stack_start(pointer, start);
    return result ? result : attr_stack_size(pointer, size);
}

static int32_t attr_get_affinity(const void *pointer, uint64_t *affinity) {
    return GET(pointer, affinity, affinity);
}

static int32_t attr_get_guard(const void *pointer, size_t *guard) {
    return GET(pointer, guard_size, guard);
}

static int32_t sce_to_posix(int32_t rc) {
    return rc < 0 ? (rc & 0xff) : rc;
}

static int32_t posix_attr_init(void *out) { return sce_to_posix(attr_init(out)); }
static int32_t posix_attr_destroy(void *p) { return sce_to_posix(attr_destroy(p)); }
static int32_t posix_attr_stack(void *p, size_t s) { return sce_to_posix(attr_stack(p, s)); }
static int32_t posix_attr_detach(void *p, int32_t d) { return sce_to_posix(attr_detach(p, d)); }

uintptr_t gr2_thread_attr_import(const char *nid) {
    static const struct { const char *nid; uintptr_t address; } bindings[] = {
        {"nsYoNRywwNg", (uintptr_t)attr_init},
        {"x1X76arYMxU", (uintptr_t)attr_current},
        {"Ru36fiTtJzA", (uintptr_t)attr_stack_start},
        {"-fA+7ZlGDQs", (uintptr_t)attr_stack_size},
        {"-quPa4SEJUw", (uintptr_t)attr_stack_range},
        {"8+s5BzZjxSg", (uintptr_t)attr_get_affinity},
        {"txHtngJ+eyc", (uintptr_t)attr_get_guard},
        {"62KCwEMmzcM", (uintptr_t)attr_destroy},
        {"UTXzJbWhhTE", (uintptr_t)attr_stack},
        {"El+cQ20DynU", (uintptr_t)attr_guard},
        {"3qxgM4ezETA", (uintptr_t)attr_affinity},
        {"4+h9EzwKF4I", (uintptr_t)attr_policy},
        {"eXbUSpEaTsA", (uintptr_t)attr_inherited},
        {"-Wreprtu0Qs", (uintptr_t)attr_detach},
        {"DzES9hQF4f4", (uintptr_t)attr_priority},
        {"wtkt-teR1so", (uintptr_t)posix_attr_init},
        {"zHchY8ft5pk", (uintptr_t)posix_attr_destroy},
        {"2Q0z6rnBrTE", (uintptr_t)posix_attr_stack},
        {"E+tyo3lp5Lw", (uintptr_t)posix_attr_detach},
    };
    for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
        if (strcmp(nid, bindings[i].nid) == 0)
            return bindings[i].address;
    return 0;
}
