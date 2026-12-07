#ifndef GR_AOT_HOST_H
#define GR_AOT_HOST_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __SWITCH__
#include <switch.h>
typedef Mutex GrHostMutex;
typedef CondVar GrHostCond;
typedef Thread GrHostThread;
#define GR_HOST_MUTEX_INITIALIZER 0
#define GR_HOST_COND_INITIALIZER 0
static inline void gr_host_lock(GrHostMutex *lock) { mutexLock(lock); }
static inline void gr_host_unlock(GrHostMutex *lock) { mutexUnlock(lock); }
static inline void gr_host_wait(GrHostCond *cond, GrHostMutex *lock) { condvarWait(cond, lock); }
static inline void gr_host_signal(GrHostCond *cond) { condvarWakeAll(cond); }
static inline void gr_host_signal_one(GrHostCond *cond) { condvarWakeOne(cond); }
static inline void gr_host_cond_destroy(GrHostCond *cond) { (void)cond; }
static inline uint64_t gr_host_monotonic_ns(void) { return armTicksToNs(armGetSystemTick()); }
static inline void gr_host_wait_until(GrHostCond *cond, GrHostMutex *lock, uint64_t deadline) {
    const uint64_t now = gr_host_monotonic_ns();
    if (now < deadline) condvarWaitTimeout(cond, lock, deadline - now);
}
static inline bool gr_host_sleep(uint32_t microseconds) {
    svcSleepThread((uint64_t)microseconds * 1000);
    return true;
}
static inline bool gr_host_start(GrHostThread *thread, void (*entry)(void *), void *arg) {
    if (R_FAILED(threadCreate(thread, entry, arg, NULL, 0x40000, 0x2c, -2))) return false;
    if (R_SUCCEEDED(threadStart(thread))) return true;
    threadClose(thread);
    return false;
}
static inline void gr_host_join(GrHostThread *thread) {
    threadWaitForExit(thread);
    threadClose(thread);
}
#else
#include <pthread.h>
#include <time.h>
typedef pthread_mutex_t GrHostMutex;
typedef pthread_cond_t GrHostCond;
typedef struct {
    pthread_t thread;
    void (*entry)(void *);
    void *arg;
} GrHostThread;
#define GR_HOST_MUTEX_INITIALIZER PTHREAD_MUTEX_INITIALIZER
#define GR_HOST_COND_INITIALIZER PTHREAD_COND_INITIALIZER
static inline void gr_host_lock(GrHostMutex *lock) { pthread_mutex_lock(lock); }
static inline void gr_host_unlock(GrHostMutex *lock) { pthread_mutex_unlock(lock); }
static inline void gr_host_wait(GrHostCond *cond, GrHostMutex *lock) { pthread_cond_wait(cond, lock); }
static inline void gr_host_signal(GrHostCond *cond) { pthread_cond_broadcast(cond); }
static inline void gr_host_signal_one(GrHostCond *cond) { pthread_cond_signal(cond); }
static inline void gr_host_cond_destroy(GrHostCond *cond) { pthread_cond_destroy(cond); }
static inline uint64_t gr_host_monotonic_ns(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * UINT64_C(1000000000) + now.tv_nsec;
}
static inline void gr_host_wait_until(GrHostCond *cond, GrHostMutex *lock, uint64_t deadline) {
    const struct timespec when = {deadline / UINT64_C(1000000000), deadline % UINT64_C(1000000000)};
    pthread_cond_clockwait(cond, lock, CLOCK_MONOTONIC, &when);
}
static inline bool gr_host_sleep(uint32_t microseconds) {
    const struct timespec duration = {microseconds / 1000000U, (microseconds % 1000000U) * 1000U};
    return nanosleep(&duration, NULL) == 0;
}
static inline void *gr_host_entry(void *arg) {
    GrHostThread *thread = arg;
    thread->entry(thread->arg);
    return NULL;
}
static inline bool gr_host_start(GrHostThread *thread, void (*entry)(void *), void *arg) {
    thread->entry = entry;
    thread->arg = arg;
    return pthread_create(&thread->thread, NULL, gr_host_entry, thread) == 0;
}
static inline void gr_host_join(GrHostThread *thread) { pthread_join(thread->thread, NULL); }
#endif

struct GrWaitCondition { GrHostCond host; };

#ifdef __SWITCH__
static inline bool gr_host_address_wait_available(void) {
    return envIsSyscallHinted(0x34) && envIsSyscallHinted(0x35);
}

static inline void gr_host_signal_condition(struct GrWaitCondition *condition) {
    __atomic_store_n(&condition->host, 1, __ATOMIC_RELEASE);
    if (gr_host_address_wait_available())
        svcSignalToAddress(&condition->host, SignalType_Signal, 0, 1);
}

static inline void gr_host_wait_condition(struct GrWaitCondition *condition,
                                          GrHostMutex *lock, uint64_t deadline) {
    bool address_wait = gr_host_address_wait_available();
    gr_host_unlock(lock);
    // The private notification is sticky across the unlock-to-sleep window.
    while (!__atomic_load_n(&condition->host, __ATOMIC_ACQUIRE)) {
        uint64_t interval = address_wait ? 20000000U : 1000000U;
        if (deadline) {
            const uint64_t now = gr_host_monotonic_ns();
            if (now >= deadline) break;
            if (deadline - now < interval) interval = deadline - now;
        }
        if (address_wait) {
            const Result rc = svcWaitForAddress(&condition->host, ArbitrationType_WaitIfEqual, 0, interval);
            // A bounded wait also covers a platform that declines notification.
            if (R_FAILED(rc) && rc != KERNELRESULT(TimedOut)) address_wait = false;
        } else {
            svcSleepThread(interval);
        }
    }
    gr_host_lock(lock);
}
#else
static inline void gr_host_signal_condition(struct GrWaitCondition *condition) {
    gr_host_signal_one(&condition->host);
}

static inline void gr_host_wait_condition(struct GrWaitCondition *condition,
                                          GrHostMutex *lock, uint64_t deadline) {
    if (deadline)
        gr_host_wait_until(&condition->host, lock, deadline);
    else
        gr_host_wait(&condition->host, lock);
}
#endif

#endif
