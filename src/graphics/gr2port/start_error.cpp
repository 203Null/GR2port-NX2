// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cwctype>
#include <exception>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifndef GR2_HORIZON_NATIVE
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_misc.h>
#endif
#include <fmt/format.h>

#ifdef _WIN32
#include <windows.h>
#include <winver.h>
#pragma comment(lib, "version.lib")
#endif

#include "common/logging/log.h"
#include "common/string_util.h"
#include "common/types.h"
#include "core/language/language.h"
#include "graphics/gr2port/start_error.h"

namespace Gr2Port::StartError {

#ifdef GR2_HORIZON_NATIVE

bool Run(const std::function<bool()>& start, const char* const& step) {
    try {
        return start();
    } catch (const std::exception& error) {
        LOG_CRITICAL(Render_Vulkan, "GR2port: graphics start failed while {}: {}", step, error.what());
    } catch (...) {
        LOG_CRITICAL(Render_Vulkan, "GR2port: graphics start failed while {}", step);
    }
    Common::Log::Flush();
    return false;
}

#else
namespace {

// The thread that runs a start, the step it is at, and the terminate handler from before it.
std::atomic<std::thread::id> g_thread{};
const char* const* g_step = nullptr;
std::terminate_handler g_before = nullptr;

std::string Dotted(const std::array<u16, 4>& version) {
    return fmt::format("{}.{}.{}.{}", version[0], version[1], version[2], version[3]);
}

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

std::wstring ThrowerPath() {
    if (g_thrower == nullptr) {
        return {};
    }
    std::array<wchar_t, 1024> path{};
    const DWORD length =
        GetModuleFileNameW(g_thrower, path.data(), static_cast<DWORD>(path.size()));
    return {path.data(), length};
}

std::string Thrower() {
    return Common::UTF16ToUTF8(ThrowerPath());
}

std::string ThrownType() {
    return g_type[0] != 0 ? TypeName(g_type.data()) : std::string{};
}

// The four parts of the thrower's file version, all 0 when it has none.
std::array<u16, 4> ThrowerVersion() {
    const std::wstring path = ThrowerPath();
    DWORD handle = 0;
    const DWORD size = path.empty() ? 0 : GetFileVersionInfoSizeW(path.c_str(), &handle);
    std::vector<u8> data(size);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT length = 0;
    if (size == 0 || !GetFileVersionInfoW(path.c_str(), 0, size, data.data()) ||
        !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) ||
        length < sizeof(VS_FIXEDFILEINFO)) {
        return {};
    }
    return {HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
            HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS)};
}

// Intel's graphics drivers install into DriverStore folders named after their iigd_*.inf.
bool ThrownByIntelGraphics() {
    std::wstring path = ThrowerPath();
    std::ranges::transform(path, path.begin(), towlower);
    return path.find(L"\\iigd_") != std::wstring::npos;
}

// Intel's drivers before 31.0.101.5379 can fail to start a program whose file name holds a
// character outside ASCII, as the game's does. IntelDriverPage finds the newest driver for the GPU.
constexpr std::array<u16, 4> IntelFixedVersion{31, 0, 101, 5379};
constexpr const char* IntelDriverPage =
    "https://www.intel.com/content/www/us/en/support/detect.html";

// The dialog for a throw in Intel's graphics driver: out of date when older than the fix, and a
// button that opens Intel's driver page.
void TellIntel(const std::string& doing, const std::string& error) {
    const std::array<u16, 4> version = ThrowerVersion();
    const std::array<std::string, 3> values{
        version[0] != 0 ? Dotted(version) : Language::Text("unknown"), doing, error};
    const std::string text = Language::Text(
        version[0] != 0 && version < IntelFixedVersion
            ? "Your Intel graphics driver is out of date: version {0} raised an error while {1}: "
              "{2}. Update it to version 31.0.101.5379 or newer, then start Gravity Rush 2 again."
            : "Your Intel graphics driver, version {0}, raised an error while {1}: {2}. Update or "
              "reinstall it, then start Gravity Rush 2 again.",
        values);
    const std::string get = Language::Text("Get Intel's driver");
    const std::string close = Language::Text("Close");
    const std::array<SDL_MessageBoxButtonData, 2> buttons{{
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, get.c_str()},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, close.c_str()},
    }};
    const SDL_MessageBoxData box{SDL_MESSAGEBOX_ERROR,
                                 nullptr,
                                 "Gravity Rush 2",
                                 text.c_str(),
                                 static_cast<int>(buttons.size()),
                                 buttons.data(),
                                 nullptr};
    int chosen = 0;
    if (SDL_ShowMessageBox(&box, &chosen) && chosen == 1) {
        SDL_OpenURL(IntelDriverPage);
    }
}

#else

std::string Thrower() {
    return {};
}

std::string ThrownType() {
    return {};
}

std::array<u16, 4> ThrowerVersion() {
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
    const std::array<u16, 4> version = ThrowerVersion();
    LOG_CRITICAL(Render_Vulkan, "GR2port: the graphics start threw while {}: {}; thrown by {}{}",
                 step, error, thrower.empty() ? "an unknown library" : thrower,
                 version[0] != 0 ? ", version " + Dotted(version) : "");
    Common::Log::Flush();
#ifndef __APPLE__
    // macOS shows a message box through the main thread, which may be waiting for this start.
    const std::string doing = Language::Text(step);
#ifdef _WIN32
    if (ThrownByIntelGraphics()) {
        TellIntel(doing, error);
        std::_Exit(1);
    }
#endif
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
#endif

} // namespace Gr2Port::StartError
