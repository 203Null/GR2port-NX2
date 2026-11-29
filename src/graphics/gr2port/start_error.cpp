// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <atomic>
#include <cstdlib>
#include <exception>
#include <string>
#include <string_view>
#include <thread>

#include <SDL3/SDL_messagebox.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include "common/logging/log.h"
#include "common/string_util.h"
#include "common/types.h"
#include "core/language/language.h"
#include "graphics/gr2port/start_error.h"

namespace Gr2Port::StartError {

namespace {

// The thread that runs a start, the step it is at, and the terminate handler from before it.
std::atomic<std::thread::id> g_thread{};
const char* const* g_step = nullptr;
std::terminate_handler g_before = nullptr;

#ifdef _WIN32

// Windows raises a C++ throw with this code; the record holds the throw's type information and
// the base of the library whose code threw, which that information's offsets count from.
constexpr DWORD CppThrow = 0xE06D7363;

// The last throw on the start's thread: the library and the thrown type's decorated name.
HMODULE g_thrower = nullptr;
std::array<char, 256> g_type{};

// Sees each throw before any handler does, so a throw that ends in terminate is named too.
LONG CALLBACK NoteThrow(EXCEPTION_POINTERS* info) {
    const EXCEPTION_RECORD& record = *info->ExceptionRecord;
    if (record.ExceptionCode != CppThrow || record.NumberParameters < 4 ||
        std::this_thread::get_id() != g_thread.load()) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const uintptr_t base = record.ExceptionInformation[3];
    const auto* throw_info = reinterpret_cast<const s32*>(record.ExceptionInformation[2]);
    g_thrower = reinterpret_cast<HMODULE>(base);
    g_type[0] = 0;
    // The throw information's fourth word leads to the catchable types, the first of them the
    // thrown type; its type descriptor's name follows two pointers.
    if (base != 0 && throw_info != nullptr) {
        const auto* types = reinterpret_cast<const s32*>(base + throw_info[3]);
        if (types[0] > 0) {
            const auto* type = reinterpret_cast<const s32*>(base + types[1]);
            const char* name = reinterpret_cast<const char*>(base + type[1] + 2 * sizeof(void*));
            strncpy_s(g_type.data(), g_type.size(), name, _TRUNCATE);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// ".?AVout_of_range@std@@" as code writes it, "std::out_of_range"; another form as it is.
std::string TypeName(std::string_view decorated) {
    if (decorated.size() < 7 || !decorated.starts_with(".?A") || !decorated.ends_with("@@")) {
        return std::string{decorated};
    }
    std::string_view rest = decorated.substr(4, decorated.size() - 6);
    std::string name;
    while (!rest.empty()) {
        const size_t at = rest.rfind('@');
        name += name.empty() ? "" : "::";
        name += at == std::string_view::npos ? rest : rest.substr(at + 1);
        rest = at == std::string_view::npos ? std::string_view{} : rest.substr(0, at);
    }
    return name;
}

std::string Thrower() {
    if (g_thrower == nullptr) {
        return {};
    }
    std::array<wchar_t, 1024> path{};
    const DWORD length =
        GetModuleFileNameW(g_thrower, path.data(), static_cast<DWORD>(path.size()));
    return Common::UTF16ToUTF8({path.data(), length});
}

std::string ThrownType() {
    return g_type[0] != 0 ? TypeName(g_type.data()) : std::string{};
}

#else

std::string Thrower() {
    return {};
}

std::string ThrownType() {
    return {};
}

#endif

[[noreturn]] void Tell(const std::string& what) {
    const char* const step = g_step != nullptr ? *g_step : "starting";
    const std::string thrower = Thrower();
    const std::string type = ThrownType();
    std::string error = type.empty() ? what : what.empty() ? type : type + ": " + what;
    if (error.empty()) {
        error = "an error of an unknown type";
    }
    LOG_CRITICAL(Render_Vulkan, "GR2port: the renderer's start threw while {}: {}; thrown by {}",
                 step, error, thrower.empty() ? "an unknown library" : thrower);
    Common::Log::Flush();
#ifndef __APPLE__
    // macOS shows a message box through the main thread, which may be waiting for this start.
    const std::string doing = Language::Text(step);
    std::string text;
    if (thrower.empty()) {
        const std::array<std::string, 2> values{doing, error};
        text = Language::Text(
            "Gravity Rush 2 could not start its graphics: an error while {0}: {1}", values);
    } else {
        const std::array<std::string, 3> values{thrower, doing, error};
        text = Language::Text(
            "Gravity Rush 2 could not start its graphics: {0} raised an error while {1}: {2}",
            values);
    }
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Gravity Rush 2", text.c_str(), nullptr);
#endif
    std::_Exit(1);
}

// A throw through a noexcept function ends here instead of in a catch block. The handler is the
// thread's own on Windows and the process's elsewhere, where another thread's goes on as before.
void OnTerminate() {
    if (std::this_thread::get_id() != g_thread.load()) {
        if (g_before != nullptr) {
            g_before();
        }
        std::abort();
    }
    std::string what;
    if (const std::exception_ptr thrown = std::current_exception()) {
        try {
            std::rethrow_exception(thrown);
        } catch (const std::exception& error) {
            what = error.what();
        } catch (...) {
        }
    }
    Tell(what);
}

} // namespace

bool Run(const std::function<bool()>& start, const char* const& step) {
    g_step = &step;
    g_thread = std::this_thread::get_id();
#ifdef _WIN32
    void* const watch = AddVectoredExceptionHandler(0, NoteThrow);
#endif
    g_before = std::set_terminate(OnTerminate);
    bool ready = false;
    try {
        ready = start();
    } catch (const std::exception& error) {
        Tell(error.what());
    } catch (...) {
        Tell({});
    }
    std::set_terminate(g_before);
#ifdef _WIN32
    RemoveVectoredExceptionHandler(watch);
#endif
    g_thread = std::thread::id{};
    return ready;
}

} // namespace Gr2Port::StartError
