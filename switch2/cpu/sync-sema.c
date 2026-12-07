// SPDX-License-Identifier: GPL-2.0-or-later
#include "sync-sema.h"
#include "diag-wait.h"

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>

/* The counted queue and wake transitions come from the GRR Switch 2 runtime.
 * GR2 uses host pointers and calls the wrappers with the PS4 SysV ABI. */
enum {
    SemaSlots = 1024, Ps4Esrch = 3, Ps4Eacces = 13, Ps4Ebusy = 16,
    Ps4Einval = 22, Ps4Enfile = 23, Ps4Etimedout = 60, Ps4Ecanceled = 85, Waiting = 255,
};

typedef struct SemaWaiter {
    struct SemaWaiter *next;
    pthread_cond_t condition;
    int32_t need;
    unsigned error;
} SemaWaiter;

typedef struct {
    uint32_t id;
    int32_t tokens;
    int32_t initial;
    int32_t maximum;
    SemaWaiter *waiters;
} Sema;

static Sema semaphores[SemaSlots];
static uint32_t generation = 1;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Gr2CheckPointer valid;
static bool (*wait_poll_enabled)(void);
static bool (*wait_poll)(void);
static void (*wait_stop)(void);

void gr2_sema_configure(Gr2CheckPointer check) {
    valid = check;
}

void gr2_sema_set_wait_poll(bool (*enabled)(void), bool (*poll)(void), void (*stop)(void)) {
    wait_poll_enabled = enabled;
    wait_poll = poll;
    wait_stop = stop;
}

void gr2_sema_wake_all_for_shutdown(void) {
    pthread_mutex_lock(&lock);
    for (size_t i = 0; i < SemaSlots; ++i) {
        Sema *sema = &semaphores[i];
        if (!sema->id) continue;
        for (SemaWaiter *w = sema->waiters; w; w = w->next) {
            pthread_cond_broadcast(&w->condition);
        }
    }
    pthread_mutex_unlock(&lock);
}

static int32_t ps4_error(unsigned error) {
    return error ? (int32_t)(UINT32_C(0x80020000) | error) : 0;
}

static Sema *lookup(uint32_t id) {
    Sema *sema = &semaphores[id % SemaSlots];
    return id && sema->id == id ? sema : NULL;
}

static int32_t create_sema(uint32_t *out, const char *name, uint32_t attr,
                           int32_t initial, int32_t maximum, const void *options) {
    (void)options;
    if (!valid((uintptr_t)out, sizeof(*out)) || !valid((uintptr_t)name, 1) ||
        attr > 2 || initial < 0 || maximum <= 0 || initial > maximum)
        return ps4_error(Ps4Einval);
    pthread_mutex_lock(&lock);
    for (uint32_t slot = 0; slot < SemaSlots; ++slot) {
        Sema *sema = &semaphores[slot];
        if (sema->id)
            continue;
        const uint32_t id = generation * SemaSlots + slot;
        if (++generation > INT32_MAX / SemaSlots)
            generation = 1;
        *sema = (Sema){.id = id, .tokens = initial, .initial = initial, .maximum = maximum};
        memcpy(out, &id, sizeof(id));
        pthread_mutex_unlock(&lock);
        return 0;
    }
    pthread_mutex_unlock(&lock);
    return ps4_error(Ps4Enfile);
}

static void wake(SemaWaiter **link, unsigned error) {
    SemaWaiter *waiter = *link;
    *link = waiter->next;
    waiter->error = error;
    pthread_cond_signal(&waiter->condition);
}

static unsigned wake_all(Sema *sema, unsigned error) {
    unsigned count = 0;
    while (sema->waiters) {
        wake(&sema->waiters, error);
        ++count;
    }
    return count;
}

static int32_t delete_sema(uint32_t id) {
    pthread_mutex_lock(&lock);
    Sema *sema = lookup(id);
    if (sema) {
        wake_all(sema, Ps4Eacces);
        sema->id = 0;
    }
    pthread_mutex_unlock(&lock);
    return ps4_error(sema ? 0 : Ps4Esrch);
}

static uint64_t realtime_ns(void) {
    struct timespec time;
    clock_gettime(CLOCK_REALTIME, &time);
    return (uint64_t)time.tv_sec * UINT64_C(1000000000) + (uint64_t)time.tv_nsec;
}

static unsigned wait_queued(Sema *sema, int32_t need, uint32_t *timeout) {
    uint32_t us = 0;
    if (timeout) {
        if (!valid((uintptr_t)timeout, sizeof(*timeout)))
            return Ps4Einval;
        memcpy(&us, timeout, sizeof(us));
        if (!us)
            return Ps4Etimedout;
    }
    const uint64_t deadline = timeout ? realtime_ns() + (uint64_t)us * 1000 : 0;
    const struct timespec end = {
        .tv_sec = (time_t)(deadline / UINT64_C(1000000000)),
        .tv_nsec = (long)(deadline % UINT64_C(1000000000)),
    };
    SemaWaiter waiter = {.need = need, .error = Waiting};
    if (pthread_cond_init(&waiter.condition, NULL) != 0)
        return Ps4Ebusy;

    /* GR2 guest threads use the same host priority at this stage. */
    SemaWaiter **tail = &sema->waiters;
    while (*tail)
        tail = &(*tail)->next;
    *tail = &waiter;
    while (waiter.error == Waiting) {
        const bool polling = wait_poll_enabled && wait_poll_enabled();
        int result;
        if (polling) {
            const uint64_t now_ns = realtime_ns();
            uint64_t slice_ns = now_ns + UINT64_C(50000000);
            if (timeout && deadline < slice_ns)
                slice_ns = deadline;
            const struct timespec slice_end = {
                .tv_sec = (time_t)(slice_ns / UINT64_C(1000000000)),
                .tv_nsec = (long)(slice_ns % UINT64_C(1000000000)),
            };
            result = pthread_cond_timedwait(&waiter.condition, &lock, &slice_end);
        } else {
            result = timeout ? pthread_cond_timedwait(&waiter.condition, &lock, &end)
                             : pthread_cond_wait(&waiter.condition, &lock);
        }
        if (waiter.error == Waiting && wait_poll && wait_poll()) {
            SemaWaiter **link = &sema->waiters;
            while (*link && *link != &waiter)
                link = &(*link)->next;
            if (*link == &waiter)
                *link = waiter.next;
            pthread_cond_destroy(&waiter.condition);
            pthread_mutex_unlock(&lock);
            wait_stop();
        }
        if (result == ETIMEDOUT && waiter.error == Waiting && polling) {
            if (!timeout || realtime_ns() < deadline)
                continue;
        }
        if (result && waiter.error == Waiting) {
            SemaWaiter **link = &sema->waiters;
            while (*link != &waiter)
                link = &(*link)->next;
            *link = waiter.next;
            waiter.error = result == ETIMEDOUT ? Ps4Etimedout : Ps4Einval;
        }
    }
    pthread_cond_destroy(&waiter.condition);
    if (timeout) {
        const uint64_t now = realtime_ns();
        us = !waiter.error && now < deadline ? (uint32_t)((deadline - now) / 1000) : 0;
        memcpy(timeout, &us, sizeof(us));
    }
    return waiter.error;
}

static int32_t wait_count(uint32_t id, int32_t need, uint32_t *timeout, bool block) {
    pthread_mutex_lock(&lock);
    Sema *sema = lookup(id);
    unsigned error = 0;
    if (!sema)
        error = Ps4Esrch;
    else if (need <= 0)
        error = Ps4Einval;
    else if (sema->tokens >= need)
        sema->tokens -= need;
    else if (block) {
        gr2_wait_begin("sema", id);
        error = wait_queued(sema, need, timeout);
        gr2_wait_end();
    } else
        error = Ps4Ebusy;
    pthread_mutex_unlock(&lock);
    return ps4_error(error);
}

static int32_t wait_sema(uint32_t id, int32_t need, uint32_t *timeout) {
    return wait_count(id, need, timeout, true);
}

static int32_t poll_sema(uint32_t id, int32_t need) {
    return wait_count(id, need, NULL, false);
}

static int32_t signal_sema(uint32_t id, int32_t count) {
    pthread_mutex_lock(&lock);
    Sema *sema = lookup(id);
    unsigned error = 0;
    if (!sema)
        error = Ps4Esrch;
    else if (count <= 0 || count > sema->maximum - sema->tokens)
        error = Ps4Einval;
    else {
        sema->tokens += count;
        for (SemaWaiter **link = &sema->waiters; *link;) {
            if ((*link)->need <= sema->tokens) {
                sema->tokens -= (*link)->need;
                wake(link, 0);
            } else
                link = &(*link)->next;
        }
    }
    pthread_mutex_unlock(&lock);
    return ps4_error(error);
}

static int32_t cancel_sema(uint32_t id, int32_t count, int32_t *waiters) {
    if (waiters && !valid((uintptr_t)waiters, sizeof(*waiters)))
        return ps4_error(Ps4Einval);
    pthread_mutex_lock(&lock);
    Sema *sema = lookup(id);
    unsigned error = 0;
    if (!sema)
        error = Ps4Esrch;
    else if (count > sema->maximum)
        error = Ps4Einval;
    else {
        const int32_t canceled = (int32_t)wake_all(sema, Ps4Ecanceled);
        sema->tokens = count < 0 ? sema->initial : count;
        if (waiters)
            memcpy(waiters, &canceled, sizeof(canceled));
    }
    pthread_mutex_unlock(&lock);
    return ps4_error(error);
}

uintptr_t gr2_sema_import(const char *nid) {
    static const struct {
        const char *nid;
        uintptr_t function;
    } exports[] = {
        {"188x57JYp0g", (uintptr_t)create_sema}, {"Zxa0VhQVTsk", (uintptr_t)wait_sema},
        {"4czppHBiriw", (uintptr_t)signal_sema}, {"12wOHk8ywb0", (uintptr_t)poll_sema},
        {"4DM06U2BNEY", (uintptr_t)cancel_sema}, {"R1Jvn8bSCW8", (uintptr_t)delete_sema},
    };
    for (size_t i = 0; i < sizeof(exports) / sizeof(*exports); ++i)
        if (strcmp(nid, exports[i].nid) == 0)
            return exports[i].function;
    return 0;
}
