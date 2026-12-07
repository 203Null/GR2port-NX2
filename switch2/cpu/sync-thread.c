// SPDX-License-Identifier: GPL-2.0-or-later
#include "sync-thread.h"

#include <errno.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The GRR worker lifecycle uses a handle registry, one game stack per worker
 * and a separate native wait/join. GR2 gives guest-cpu a real virtual address
 * for that stack instead of translating offsets through a shared image. */
enum { WorkerCount = 128, StackAlignment = 0x4000, HostStack = 0x100000 };
typedef struct {
    uintptr_t id;
    pthread_t host;
    void *stack;
    size_t stack_size;
    uintptr_t entry, arg;
    uint64_t affinity;
    char name[32];
    bool detached, finished, joining;
} Worker;

static Worker workers[WorkerCount];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Gr2CheckPointer guest_valid;
static int (*guest_entry)(uintptr_t);
static Gr2RunWorker run_guest;
static uintptr_t generation = 1;
static _Thread_local uintptr_t self;
static _Thread_local uintptr_t self_stack_base;
static _Thread_local size_t self_stack_size;
static _Thread_local jmp_buf worker_exit_jmp;
static _Thread_local bool worker_exit_armed;
static atomic_bool shutdown_requested;

void gr2_workers_begin_shutdown(void) {
    atomic_store_explicit(&shutdown_requested, true, memory_order_release);
}

bool gr2_workers_shutting_down(void) {
    return atomic_load_explicit(&shutdown_requested, memory_order_acquire);
}

_Noreturn void gr2_worker_exit_now(void) {
    if (worker_exit_armed) {
        longjmp(worker_exit_jmp, 1);
    }
    pthread_exit(NULL);
}

void gr2_worker_exit_if_active(void) {
    if (worker_exit_armed) {
        longjmp(worker_exit_jmp, 1);
    }
}

size_t gr2_workers_format_live(char *dst, size_t cap) {
    if (!dst || !cap) return 0;
    size_t pos = 0;
    pthread_mutex_lock(&lock);
    for (size_t i = 0; i < WorkerCount && pos + 1 < cap; ++i) {
        const Worker *worker = &workers[i];
        if (!worker->id) continue;
        const int n = snprintf(dst + pos, cap - pos, "%s%s(fin=%d)",
                               pos ? ", " : "", worker->name[0] ? worker->name : "worker",
                               worker->finished ? 1 : 0);
        if (n <= 0) break;
        pos += ((size_t)n < cap - pos) ? (size_t)n : (cap - pos - 1);
    }
    pthread_mutex_unlock(&lock);
    dst[pos] = '\0';
    return pos;
}

void gr2_workers_configure(Gr2CheckPointer valid, int (*is_entry)(uintptr_t), Gr2RunWorker run) {
    guest_valid = valid;
    guest_entry = is_entry;
    run_guest = run;
}

uintptr_t gr2_worker_self(void) {
    return self ? self : (uintptr_t)pthread_self();
}

int32_t gr2_worker_thread_id(void) {
    return self ? (int32_t)self : 1;
}

static Worker *lookup(uintptr_t id) {
    Worker *worker = &workers[id % WorkerCount];
    return id && worker->id == id ? worker : NULL;
}

bool gr2_worker_stack_contains(uintptr_t address, size_t size) {
    const uintptr_t local_base = self_stack_base;
    const size_t local_size = self_stack_size;
    if (local_size && address >= local_base && address - local_base < local_size &&
        size <= local_size - (address - local_base)) {
        return true;
    }
    bool found = false;
    pthread_mutex_lock(&lock);
    for (size_t i = 0; i < WorkerCount; ++i) {
        const Worker *worker = &workers[i];
        const uintptr_t base = (uintptr_t)worker->stack;
        if (worker->id && address >= base && address - base < worker->stack_size &&
            size <= worker->stack_size - (address - base)) {
            found = true;
            break;
        }
    }
    pthread_mutex_unlock(&lock);
    return found;
}

static void reset(Worker *worker) {
    free(worker->stack);
    *worker = (Worker){0};
}

static void reap_detached(void) {
    for (size_t i = 0; i < WorkerCount; ++i) {
        Worker *worker = &workers[i];
        if (worker->id && worker->detached && worker->finished && !worker->joining &&
            pthread_join(worker->host, NULL) == 0)
            reset(worker);
    }
}

bool gr2_workers_quiescent(void) {
    bool idle = true;
    pthread_mutex_lock(&lock);
    for (size_t i = 0; i < WorkerCount; ++i) {
        Worker *worker = &workers[i];
        if (worker->id) {
            if (worker->finished && !worker->joining && pthread_join(worker->host, NULL) == 0)
                reset(worker);
            else
                idle = false;
        }
    }
    pthread_mutex_unlock(&lock);
    return idle;
}

static void *worker_run(void *data) {
    Worker * volatile worker = data;
    self = worker->id;
    self_stack_base = (uintptr_t)worker->stack;
    self_stack_size = worker->stack_size;
    void *value = NULL;
    worker_exit_armed = true;
    if (setjmp(worker_exit_jmp) == 0) {
        value = run_guest(worker->entry, worker->arg, worker->stack, worker->stack_size,
                          worker->affinity, worker->name);
    }
    worker_exit_armed = false;
    self_stack_base = 0;
    self_stack_size = 0;
    pthread_mutex_lock(&lock);
    worker->finished = true;
    pthread_mutex_unlock(&lock);
    return value;
}

static bool copy_name(char *out, size_t capacity, const char *name) {
    if (name) {
        const uintptr_t address = (uintptr_t)name;
        for (size_t i = 0; i + 1 < capacity; ++i) {
            if (address > UINTPTR_MAX - i || !guest_valid(address + i, 1))
                return false;
            out[i] = name[i];
            if (!out[i])
                return true;
        }
        out[capacity - 1] = '\0';
    } else {
        strcpy(out, "GR2 worker");
    }
    return true;
}

static int ps4_errno(int host) {
    if (host == EAGAIN)
        return 35;
    if (host == EDEADLK)
        return 11;
    return host;
}

static int create_thread(uintptr_t *out, const void *guest_attr, uintptr_t entry,
                         uintptr_t arg, const char *name) {
    if (gr2_workers_shutting_down())
        return ps4_errno(EAGAIN);
    Gr2WorkerAttributes attr;
    char label[32] = {0};
    if (!guest_valid((uintptr_t)out, sizeof(*out)) || !guest_entry(entry) ||
        !gr2_thread_attr_read(guest_attr, &attr) || !copy_name(label, sizeof(label), name))
        return EINVAL;
    if (attr.stack_size < StackAlignment || attr.stack_size > SIZE_MAX - (StackAlignment - 1))
        return 35;
    const size_t bytes = (attr.stack_size + StackAlignment - 1) & ~(size_t)(StackAlignment - 1);
    void *stack = aligned_alloc(StackAlignment, bytes);
    if (!stack)
        return 35;
    memset(stack, 0, bytes);
    pthread_attr_t host_attr;
    int result = pthread_attr_init(&host_attr);
    if (result) {
        free(stack);
        return ps4_errno(result);
    }
    result = pthread_attr_setstacksize(&host_attr, HostStack);
    if (result) {
        pthread_attr_destroy(&host_attr);
        free(stack);
        return ps4_errno(result);
    }

    pthread_mutex_lock(&lock);
    reap_detached();
    result = EAGAIN;
    for (size_t i = 0; i < WorkerCount; ++i) {
        Worker *worker = &workers[i];
        if (worker->id)
            continue;
        const uintptr_t id = generation++ * WorkerCount + i;
        *worker = (Worker){.id = id, .stack = stack, .stack_size = attr.stack_size,
                           .entry = entry, .arg = arg, .affinity = attr.affinity,
                           .detached = attr.detached};
        memcpy(worker->name, label, sizeof(label));
        memcpy(out, &id, sizeof(id));
        result = pthread_create(&worker->host, &host_attr, worker_run, worker);
        if (result != 0) {
            *worker = (Worker){0};
            const uintptr_t zero = 0;
            memcpy(out, &zero, sizeof(zero));
        }
        break;
    }
    pthread_mutex_unlock(&lock);
    pthread_attr_destroy(&host_attr);
    if (result)
        free(stack);
    return ps4_errno(result);
}

static int join_thread(uintptr_t id, uintptr_t *out) {
    if (id == gr2_worker_self())
        return 11;
    if (out && !guest_valid((uintptr_t)out, sizeof(*out)))
        return EINVAL;
    pthread_mutex_lock(&lock);
    Worker *worker = lookup(id);
    if (!worker || worker->detached || worker->joining) {
        pthread_mutex_unlock(&lock);
        return worker ? EINVAL : ESRCH;
    }
    worker->joining = true;
    pthread_mutex_unlock(&lock);

    void *value = NULL;
    const int result = pthread_join(worker->host, &value);
    if (!result && out) {
        const uintptr_t guest_value = (uintptr_t)value;
        memcpy(out, &guest_value, sizeof(guest_value));
    }
    pthread_mutex_lock(&lock);
    if (!result)
        reset(worker);
    else
        worker->joining = false;
    pthread_mutex_unlock(&lock);
    return ps4_errno(result);
}

static int detach_thread(uintptr_t id) {
    pthread_mutex_lock(&lock);
    Worker *worker = lookup(id);
    int result = ESRCH;
    if (worker) {
        result = EINVAL;
        if (!worker->detached && !worker->joining) {
            worker->detached = true;
            reap_detached();
            result = 0;
        }
    }
    pthread_mutex_unlock(&lock);
    return result;
}

static int32_t sce_result(int error) {
    return error ? (int32_t)(UINT32_C(0x80020000) | (uint32_t)error) : 0;
}

static int32_t sce_create(uintptr_t *out, const void *attr, uintptr_t entry, uintptr_t arg,
                          const char *name) {
    return sce_result(create_thread(out, attr, entry, arg, name));
}

static int32_t sce_join(uintptr_t id, uintptr_t *out) {
    return sce_result(join_thread(id, out));
}

static int32_t sce_detach(uintptr_t id) {
    return sce_result(detach_thread(id));
}

static int posix_create(uintptr_t *out, const void *attr, uintptr_t entry, uintptr_t arg) {
    return create_thread(out, attr, entry, arg, NULL);
}

uintptr_t gr2_worker_import(const char *nid) {
    static const struct { const char *nid; uintptr_t address; } imports[] = {
        {"6UgtwV+0zb4", (uintptr_t)sce_create}, {"onNY9Byn-W8", (uintptr_t)sce_join},
        {"4qGrR6eoP9Y", (uintptr_t)sce_detach}, {"Jmi+9w9u0E4", (uintptr_t)create_thread},
        {"h9CcP3J0oVM", (uintptr_t)join_thread}, {"+U1R4WtXvoc", (uintptr_t)detach_thread},
        {"OxhIB8LB-PQ", (uintptr_t)posix_create},
    };
    for (size_t i = 0; i < sizeof(imports) / sizeof(*imports); ++i)
        if (strcmp(nid, imports[i].nid) == 0)
            return imports[i].address;
    return 0;
}
