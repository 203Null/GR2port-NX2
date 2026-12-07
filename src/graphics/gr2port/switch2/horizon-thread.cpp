// SPDX-License-Identifier: GPL-2.0-or-later
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>

#include "common/thread.h"
#include "graphics/gr2port/switch2/horizon-thread.h"

#ifdef __SWITCH__
#define u128 gr2_switch_u128
#include <switch.h>
#undef u128
#endif

namespace Gr2Port::Horizon {

namespace {
struct ThreadLaunch {
    void* (*entry)(void*);
};

void* LaunchThread(void* raw) {
    auto* launch = static_cast<ThreadLaunch*>(raw);
    auto* entry = launch->entry;
    delete launch;
#ifdef __SWITCH__
    std::uint64_t host_cores = 0;
    if (R_SUCCEEDED(svcGetInfo(&host_cores, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0))) {
        std::uint32_t allowed[32]{};
        std::uint32_t count = 0;
        std::uint32_t mask = 0;
        for (std::uint32_t i = 0; i < 32; ++i) {
            if (host_cores & (std::uint64_t{1} << i)) {
                allowed[count++] = i;
                mask |= std::uint32_t{1} << i;
            }
        }
        if (count > 0) {
            static std::atomic<std::uint32_t> next_slot{0};
            const std::uint32_t slot = next_slot.fetch_add(1, std::memory_order_relaxed);
            const std::uint32_t idx = (count > 1) ? (1 + (slot % (count - 1))) : 0;
            const std::int32_t preferred = static_cast<std::int32_t>(allowed[idx]);
            const Result rc = svcSetThreadCoreMask(threadGetSelf()->handle, preferred, mask);
            std::fprintf(stderr,
                         "Horizon graphics thread core bind: preferred=%d host_mask=0x%x rc=%#x\n",
                         static_cast<int>(preferred), static_cast<unsigned>(mask), rc);
        }
    }
#endif
    return entry(nullptr);
}
} // namespace

int StartThread(pthread_t& handle, void* (*entry)(void*), std::size_t stack_size, bool detached) {
    pthread_attr_t attributes;
    int result = pthread_attr_init(&attributes);
    if (result)
        return result;
    result = pthread_attr_setstacksize(&attributes, stack_size);
    if (!result && detached)
        result = pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    ThreadLaunch* launch = nullptr;
    if (!result) {
        launch = new ThreadLaunch{entry};
        result = pthread_create(&handle, &attributes, LaunchThread, launch);
        if (result)
            delete launch;
    }
    pthread_attr_destroy(&attributes);
    return result;
}

} // namespace Gr2Port::Horizon

namespace Common {

namespace {
thread_local std::string current_name;
}

void SetCurrentThreadName(const char* name) {
    current_name = name;
}

std::string GetCurrentThreadName() {
    return current_name;
}

bool AccurateSleep(std::chrono::nanoseconds duration, std::chrono::nanoseconds* remaining,
                   bool interruptible) {
    constexpr std::chrono::seconds second{1};
    if (remaining) *remaining = {};
    if (duration <= std::chrono::nanoseconds::zero()) return true;
    timespec request{static_cast<time_t>(duration / second),
                     static_cast<long>((duration % second).count())};
    timespec rest{};
    while (nanosleep(&request, &rest) < 0 && errno == EINTR) {
        if (interruptible) {
            if (remaining) *remaining = std::chrono::seconds(rest.tv_sec) +
                                        std::chrono::nanoseconds(rest.tv_nsec);
            return false;
        }
        request = rest;
    }
    return true;
}

} // namespace Common
