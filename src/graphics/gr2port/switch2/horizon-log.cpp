// SPDX-License-Identifier: GPL-2.0-or-later
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <sys/stat.h>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "graphics/gr2port/switch2/horizon-log.h"

namespace {
std::mutex log_mutex;
FILE* log_stream;
Gr2HorizonLogObserver log_observer;
constexpr const char* kLogEnabledPath = "sdmc:/switch/gr2port/log-enabled.txt";
std::atomic<int> g_log_enabled{-1};

bool LoadLogEnabled() {
    FILE* f = std::fopen(kLogEnabledPath, "rb");
    if (!f) {
        return true; // Default ON for both Dev and Release builds.
    }
    char buf[16]{};
    const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
    std::fclose(f);
    if (n == 0) {
        return true;
    }
    return buf[0] != '0';
}

void EnsureLogEnabledInit() {
    if (g_log_enabled.load(std::memory_order_acquire) < 0) {
        g_log_enabled.store(LoadLogEnabled() ? 1 : 0, std::memory_order_release);
    }
}
}

extern "C" bool gr2_logging_enabled(void) {
    EnsureLogEnabledInit();
    return g_log_enabled.load(std::memory_order_acquire) != 0;
}

extern "C" void gr2_set_logging_enabled(bool enabled) {
    g_log_enabled.store(enabled ? 1 : 0, std::memory_order_release);
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/gr2port", 0777);
    FILE* f = std::fopen(kLogEnabledPath, "wb");
    if (f) {
        std::fputs(enabled ? "1\n" : "0\n", f);
        std::fclose(f);
    }
}

extern "C" void gr2_horizon_set_log(FILE* stream) {
    const std::scoped_lock lock(log_mutex);
    if (log_stream) std::fflush(log_stream);
    log_stream = stream;
}

extern "C" void gr2_horizon_set_log_observer(Gr2HorizonLogObserver observer) {
    const std::scoped_lock lock(log_mutex);
    log_observer = observer;
}

namespace Common::Log {

std::array<Level, NUM_LOG_CLASSES> g_class_levels = [] {
    std::array<Level, NUM_LOG_CLASSES> levels{};
    levels.fill(Level::Info);
    return levels;
}();

void Flush() {
    const std::scoped_lock lock(log_mutex);
    std::fflush(log_stream ? log_stream : stderr);
}

void VLog(Class log_class, Level level, const char* file, int line, const char* function,
          fmt::string_view format, fmt::format_args args) {
    if (!gr2_logging_enabled() && level < Level::Error) {
        return;
    }
    constexpr std::array Labels{"TRACE", "DEBUG", "INFO", "WARN", "ERROR", "CRITICAL", "OFF"};
    const std::scoped_lock lock(log_mutex);
    if (gr2_logging_enabled()) {
        FILE* const sink = log_stream ? log_stream : stderr;
        std::fprintf(sink, "[%s %u] %s:%d %s: ", Labels[static_cast<unsigned>(level)],
                     static_cast<unsigned>(log_class), file, line, function);
        fmt::vprint(sink, format, args);
        std::fputc('\n', sink);
        if (level >= Level::Warning) std::fflush(sink);
    }
    if (log_observer) {
        const std::string line = fmt::format("[{}] {}: {}\n", Labels[static_cast<unsigned>(level)],
                                             function, fmt::vformat(format, args));
        log_observer(line.data(), line.size());
    }
}

} // namespace Common::Log

void assert_fail_impl() {
    Common::Log::Flush();
    std::abort();
}

[[noreturn]] void unreachable_impl() {
    Common::Log::Flush();
    std::abort();
}

void assert_fail_debug_msg(const char* msg) {
    LOG_CRITICAL(Debug, "Assertion Failed: {}", msg);
    assert_fail_impl();
}
