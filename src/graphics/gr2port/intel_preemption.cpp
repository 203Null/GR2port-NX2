// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include "graphics/gr2port/intel_preemption.h"

#ifdef _WIN32

#include <algorithm>
#include <array>
#include <optional>
#include <string>

#include <SDL3/SDL_messagebox.h>
#include <windows.h>
// windows.h first
#include <objbase.h>
#include <shellapi.h>

#include "common/logging/log.h"
#include "common/string_util.h"
#include "common/types.h"
#include "core/language/language.h"

namespace Gr2Port::IntelPreemption {

namespace {

// Intel's Gen11 GPUs, as Linux's i915 lists them: Ice Lake, Elkhart Lake and Jasper Lake.
constexpr std::array<u32, 26> Gen11{
    0x8A50, 0x8A51, 0x8A52, 0x8A53, 0x8A54, 0x8A56, 0x8A57, 0x8A58, 0x8A59,
    0x8A5A, 0x8A5B, 0x8A5C, 0x8A5D, 0x8A70, 0x8A71, 0x4541, 0x4551, 0x4555,
    0x4557, 0x4570, 0x4571, 0x4E51, 0x4E55, 0x4E57, 0x4E61, 0x4E71,
};

constexpr const wchar_t* SchedulerKey =
    L"SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers\\Scheduler";

bool g_offered = false;

// Windows preempts GPU work unless EnablePreemption under the scheduler's key is 0.
bool PreemptionOn() {
    DWORD value = 1;
    DWORD size = sizeof(value);
    return RegGetValueW(HKEY_LOCAL_MACHINE, SchedulerKey, L"EnablePreemption", RRF_RT_REG_DWORD,
                        nullptr, &value, &size) != ERROR_SUCCESS ||
           value != 0;
}

// Runs the program name of the system folder with arguments, through verb, and waits for it: its
// exit code, or none when it did not start. The runas verb asks for an administrator's consent.
std::optional<DWORD> Run(const wchar_t* verb, const wchar_t* name, const wchar_t* arguments) {
    std::array<wchar_t, MAX_PATH> folder{};
    const UINT length = GetSystemDirectoryW(folder.data(), static_cast<UINT>(folder.size()));
    const std::wstring program = std::wstring{folder.data(), length} + L"\\" + name;
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = verb;
    info.lpFile = program.c_str();
    info.lpParameters = arguments;
    info.nShow = SW_HIDE;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool started = ShellExecuteExW(&info) && info.hProcess != nullptr;
    const DWORD error = GetLastError();
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    if (!started) {
        LOG_ERROR(Render_Vulkan, "GR2port: {} did not start: Windows error {}",
                  Common::UTF16ToUTF8(name), error);
        return std::nullopt;
    }
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    return code;
}

// Sets EnablePreemption to 0 through reg.exe, elevated, and restarts Windows. Windows error 1223
// is an administrator's refusal.
void TurnOffAndRestart() {
    const std::optional<DWORD> set =
        Run(L"runas", L"reg.exe",
            L"add \"HKLM\\SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers\\Scheduler\" /v "
            L"EnablePreemption /t REG_DWORD /d 0 /f");
    if (set != 0u) {
        LOG_ERROR(Render_Vulkan, "GR2port: Windows' GPU preemption stays on: reg.exe {}",
                  set ? "exited with " + std::to_string(*set) : std::string{"did not run"});
        return;
    }
    LOG_WARNING(Render_Vulkan,
                "GR2port: Windows' GPU preemption is off from Windows' next start; it restarts");
    Common::Log::Flush();
    if (Run(L"open", L"shutdown.exe", L"/r /t 0") != 0u) {
        LOG_ERROR(Render_Vulkan, "GR2port: Windows did not restart");
    }
}

} // namespace

void OfferToTurnOff(const Device& device) {
    if (g_offered || device.driver_id != vk::DriverId::eIntelProprietaryWindows) {
        return;
    }
    const u32 id = device.gpu.getProperties(device.dispatch).deviceID;
    if (std::ranges::find(Gen11, id) == Gen11.end() || !PreemptionOn()) {
        return;
    }
    g_offered = true;
    LOG_WARNING(Render_Vulkan,
                "GR2port: Intel Gen11 GPU {:#x} with Windows' GPU preemption on: the renderer "
                "offers to turn it off",
                id);
    const std::string text = Language::Text(
        "Your Intel GPU stopped responding. Would you like to disable Windows GPU preemption? It "
        "fixes this crashing. Windows asks for an administrator's permission and then restarts at "
        "once: progress since your last save is lost.");
    const std::string yes = Language::Text("Yes & restart");
    const std::string no = Language::Text("No");
    // Enter and Escape both answer No, so a key the game held does not restart Windows.
    const std::array<SDL_MessageBoxButtonData, 2> buttons{{
        {0, 1, yes.c_str()},
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0,
         no.c_str()},
    }};
    SDL_MessageBoxData box{};
    box.flags = SDL_MESSAGEBOX_WARNING;
    box.title = "Gravity Rush 2";
    box.message = text.c_str();
    box.numbuttons = static_cast<int>(buttons.size());
    box.buttons = buttons.data();
    int chosen = 0;
    if (!SDL_ShowMessageBox(&box, &chosen) || chosen != 1) {
        LOG_INFO(Render_Vulkan, "GR2port: the player keeps Windows' GPU preemption on");
        return;
    }
    TurnOffAndRestart();
}

} // namespace Gr2Port::IntelPreemption

#else

namespace Gr2Port::IntelPreemption {

void OfferToTurnOff(const Device&) {}

} // namespace Gr2Port::IntelPreemption

#endif
