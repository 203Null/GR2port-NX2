// SPDX-License-Identifier: GPL-2.0-or-later
#include "sync-event.h"
#include "diag-wait.h"

#include <errno.h>
#include <stdbool.h>
#include <pthread.h>
#include <string.h>
#include <time.h>

/* GRR's event flag queue with direct guest pointers and a local wait lock. */
enum {
    EventSlots = 1024, WaitAnd = 1, WaitOr = 2, ClearAll = 0x10, ClearMatch = 0x20,
    Single = 0x10, Multi = 0x20, Waiting = 255,
    Permission = 1, Missing = 3, Deleted = 13, Busy = 16, Invalid = 22,
    Full = 23, TimedOut = 60, NameTooLong = 63, Canceled = 85,
};

typedef struct EventWaiter {
    struct EventWaiter *next;
    uint64_t bits, observed;
    unsigned mode, status;
} EventWaiter;

typedef struct {
    uint64_t id, bits;
    bool single;
    bool cond_init;
    pthread_cond_t cond;
    EventWaiter *waiters;
} EventFlag;

static EventFlag events[EventSlots];
static uint64_t generation = 1;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Gr2CheckPointer valid;
static bool (*wait_poll_enabled)(void);
static bool (*wait_poll)(void);
static void (*wait_stop)(void);

void gr2_event_configure(Gr2CheckPointer check) {
    valid = check;
}

void gr2_event_set_wait_poll(bool (*enabled)(void), bool (*poll)(void), void (*stop)(void)) {
    wait_poll_enabled = enabled;
    wait_poll = poll;
    wait_stop = stop;
}

void gr2_event_wake_all_for_shutdown(void) {
    pthread_mutex_lock(&lock);
    for (size_t i = 0; i < EventSlots; ++i) {
        if (events[i].id && events[i].cond_init)
            pthread_cond_broadcast(&events[i].cond);
    }
    pthread_mutex_unlock(&lock);
}

static int32_t ps4_error(unsigned error) {
    return error ? (int32_t)(UINT32_C(0x80020000) | error) : 0;
}

static EventFlag *lookup(uint64_t id) {
    EventFlag *event = &events[id % EventSlots];
    return id && event->id == id ? event : NULL;
}

static int32_t create_event(uint64_t *out, const char *name, uint32_t attrs,
                            uint64_t bits, const void *options) {
    const unsigned thread_mode = attrs & ~0xfu;
    if (!valid((uintptr_t)out, sizeof(*out)) || options || (attrs & 0xf) > 2 ||
        (thread_mode && thread_mode != Single && thread_mode != Multi))
        return ps4_error(Invalid);
    size_t length = 0;
    for (; length < 32; ++length) {
        if ((uintptr_t)name > UINTPTR_MAX - length || !valid((uintptr_t)name + length, 1))
            return ps4_error(Invalid);
        if (!name[length])
            break;
    }
    if (length == 32)
        return ps4_error(NameTooLong);

    pthread_mutex_lock(&lock);
    for (uint64_t slot = 0; slot < EventSlots; ++slot) {
        EventFlag *event = &events[slot];
        if (event->id)
            continue;
        const uint64_t id = generation++ * EventSlots + slot;
        pthread_cond_t cond = event->cond;
        bool cond_init = event->cond_init;
        if (!cond_init) {
            pthread_cond_init(&cond, NULL);
            cond_init = true;
        }
        *event = (EventFlag){.id = id, .bits = bits, .single = thread_mode != Multi,
                             .cond_init = cond_init, .cond = cond};
        memcpy(out, &id, sizeof(id));
        pthread_mutex_unlock(&lock);
        return 0;
    }
    pthread_mutex_unlock(&lock);
    return ps4_error(Full);
}

static bool satisfy(EventFlag *event, EventWaiter *waiter) {
    const uint64_t matched = event->bits & waiter->bits;
    const bool any = (waiter->mode & 0xf) == WaitOr;
    if (any ? matched == 0 : matched != waiter->bits)
        return false;
    waiter->observed = event->bits;
    waiter->status = 0;
    if (waiter->mode & ClearAll)
        event->bits = 0;
    else if (waiter->mode & ClearMatch)
        event->bits &= ~waiter->bits;
    return true;
}

static uint64_t realtime_ns(void) {
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    return (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
}

static void queue_wait(EventFlag *event, EventWaiter *waiter, uint32_t *timeout) {
    uint64_t deadline_ns = 0;
    struct timespec end;
    if (timeout) {
        uint32_t micros;
        memcpy(&micros, timeout, sizeof(micros));
        deadline_ns = realtime_ns() + (uint64_t)micros * 1000u;
        end.tv_sec = (time_t)(deadline_ns / UINT64_C(1000000000));
        end.tv_nsec = (long)(deadline_ns % UINT64_C(1000000000));
    }
    EventWaiter **link = &event->waiters;
    while (*link)
        link = &(*link)->next;
    *link = waiter;
    while (waiter->status == Waiting) {
        const bool polling = wait_poll_enabled && wait_poll_enabled();
        int result;
        if (polling) {
            uint64_t slice_ns = realtime_ns() + UINT64_C(50000000);
            if (timeout && deadline_ns < slice_ns)
                slice_ns = deadline_ns;
            const struct timespec slice_end = {
                .tv_sec = (time_t)(slice_ns / UINT64_C(1000000000)),
                .tv_nsec = (long)(slice_ns % UINT64_C(1000000000)),
            };
            result = pthread_cond_timedwait(&event->cond, &lock, &slice_end);
        } else {
            result = timeout ? pthread_cond_timedwait(&event->cond, &lock, &end)
                             : pthread_cond_wait(&event->cond, &lock);
        }
        if (waiter->status == Waiting && wait_poll && wait_poll()) {
            link = &event->waiters;
            while (*link && *link != waiter)
                link = &(*link)->next;
            if (*link == waiter)
                *link = waiter->next;
            pthread_mutex_unlock(&lock);
            wait_stop();
        }
        if (result == ETIMEDOUT && waiter->status == Waiting && polling) {
            if (!timeout || realtime_ns() < deadline_ns)
                continue;
        }
        if (result && waiter->status == Waiting) {
            link = &event->waiters;
            while (*link != waiter)
                link = &(*link)->next;
            *link = waiter->next;
            waiter->status = TimedOut;
            waiter->observed = event->bits;
            if (timeout)
                memset(timeout, 0, sizeof(*timeout));
        }
    }
}

static int32_t wait_flag(uint64_t id, uint64_t bits, uint32_t mode, uint64_t *observed,
                         uint32_t *timeout, bool block) {
    const unsigned match = mode & 0xf;
    const unsigned clear = mode & ~0xfu;
    if (!bits || (match != WaitAnd && match != WaitOr) ||
        (clear && clear != ClearAll && clear != ClearMatch) ||
        (observed && !valid((uintptr_t)observed, sizeof(*observed))) ||
        (timeout && !valid((uintptr_t)timeout, sizeof(*timeout))))
        return ps4_error(Invalid);

    pthread_mutex_lock(&lock);
    EventFlag *event = lookup(id);
    unsigned error;
    if (!event)
        error = Missing;
    else if (event->single && event->waiters)
        error = Permission;
    else {
        EventWaiter waiter = {.bits = bits, .mode = mode, .status = Waiting};
        if (!satisfy(event, &waiter)) {
            if (block) {
                gr2_wait_begin("event", id);
                queue_wait(event, &waiter, timeout);
                gr2_wait_end();
            } else {
                waiter.status = Busy;
                waiter.observed = event->bits;
            }
        }
        error = waiter.status;
        if (observed)
            memcpy(observed, &waiter.observed, sizeof(*observed));
    }
    pthread_mutex_unlock(&lock);
    return ps4_error(error);
}

static int32_t wait_event(uint64_t id, uint64_t bits, uint32_t mode, uint64_t *observed,
                          uint32_t *timeout) {
    return wait_flag(id, bits, mode, observed, timeout, true);
}

static int32_t poll_event(uint64_t id, uint64_t bits, uint32_t mode, uint64_t *observed) {
    return wait_flag(id, bits, mode, observed, NULL, false);
}

static int32_t set_event(uint64_t id, uint64_t bits) {
    pthread_mutex_lock(&lock);
    EventFlag *event = lookup(id);
    if (event) {
        event->bits |= bits;
        bool woke = false;
        for (EventWaiter **link = &event->waiters; *link;) {
            EventWaiter *waiter = *link;
            if (satisfy(event, waiter)) {
                *link = waiter->next;
                woke = true;
            } else
                link = &waiter->next;
        }
        if (woke)
            pthread_cond_broadcast(&event->cond);
    }
    pthread_mutex_unlock(&lock);
    return ps4_error(event ? 0 : Missing);
}

static int32_t clear_event(uint64_t id, uint64_t mask) {
    pthread_mutex_lock(&lock);
    EventFlag *event = lookup(id);
    if (event)
        event->bits &= mask;
    pthread_mutex_unlock(&lock);
    return ps4_error(event ? 0 : Missing);
}

static int32_t release_event(uint64_t id, uint64_t bits, int32_t *out, bool deleting) {
    if (out && !valid((uintptr_t)out, sizeof(*out)))
        return ps4_error(Invalid);
    pthread_mutex_lock(&lock);
    EventFlag *event = lookup(id);
    if (event) {
        int32_t count = 0;
        event->bits = bits;
        for (EventWaiter *waiter = event->waiters; waiter; waiter = waiter->next) {
            waiter->observed = bits;
            waiter->status = deleting ? Deleted : Canceled;
            ++count;
        }
        event->waiters = NULL;
        if (deleting)
            event->id = 0;
        if (out)
            memcpy(out, &count, sizeof(count));
        if (count)
            pthread_cond_broadcast(&event->cond);
    }
    pthread_mutex_unlock(&lock);
    return ps4_error(event ? 0 : Missing);
}

static int32_t delete_event(uint64_t id) {
    return release_event(id, 0, NULL, true);
}

static int32_t cancel_event(uint64_t id, uint64_t bits, int32_t *out) {
    return release_event(id, bits, out, false);
}

uintptr_t gr2_event_import(const char *nid) {
    static const struct { const char *nid; uintptr_t function; } exports[] = {
        {"BpFoboUJoZU", (uintptr_t)create_event}, {"8mql9OcQnd4", (uintptr_t)delete_event},
        {"IOnSvHzqu6A", (uintptr_t)set_event}, {"7uhBFWRAS60", (uintptr_t)clear_event},
        {"PZku4ZrXJqg", (uintptr_t)cancel_event}, {"JTvBflhYazQ", (uintptr_t)wait_event},
        {"9lvj5DjHZiA", (uintptr_t)poll_event},
    };
    for (size_t i = 0; i < sizeof(exports) / sizeof(*exports); ++i)
        if (strcmp(nid, exports[i].nid) == 0)
            return exports[i].function;
    return 0;
}
