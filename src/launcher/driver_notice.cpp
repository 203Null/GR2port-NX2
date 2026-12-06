// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <windows.h>
// windows.h first
#include <commctrl.h>
#include <dxgi.h>

#include "common/types.h"
#include "core/emulator_settings.h"
#include "core/language/language.h"
#include "launcher/driver_notice.h"

#pragma comment(lib, "dxgi.lib")

namespace Gr2Port::Launcher {

namespace {

constexpr const wchar_t* Title = L"Gravity Rush 2";

constexpr UINT NvidiaVendor = 0x10de;

// An NVIDIA driver's version in hundredths: 59597 is 595.97, the oldest driver DLSS needs.
constexpr u32 OldestDriver = 59597;

// The version in hundredths of the NVIDIA driver Windows numbers version: Windows' 32.0.15.9597
// is NVIDIA's 595.97, the last digit of the third number and then the fourth number.
u32 NvidiaVersion(LARGE_INTEGER version) {
    return HIWORD(version.LowPart) % 10 * 10000 + LOWORD(version.LowPart);
}

constexpr UINT IntelVendor = 0x8086;

// Intel's driver 32.0.101.6881, the last one that shows Gravity Rush 2 on an Iris Xe GPU without a
// black screen, as Windows numbers a driver: four 16-bit numbers, the first highest.
constexpr u64 IntelStableDriver = (u64{32} << 48) | (u64{101} << 16) | 6881;

// The driver version of the first GPU of vendor whose name holds name; none for a PC without one,
// or when Windows does not tell the version.
std::optional<LARGE_INTEGER> DriverVersion(UINT vendor, std::wstring_view name) {
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) {
        return std::nullopt;
    }
    std::optional<LARGE_INTEGER> found;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; !found && SUCCEEDED(factory->EnumAdapters1(i, &adapter)); i++) {
        DXGI_ADAPTER_DESC1 desc{};
        LARGE_INTEGER version{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && desc.VendorId == vendor &&
            (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0 &&
            std::wstring_view{desc.Description}.find(name) != std::wstring_view::npos &&
            SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version))) {
            found = version;
        }
        adapter->Release();
    }
    factory->Release();
    return found;
}

// A version in hundredths as NVIDIA writes it.
std::wstring Shown(u32 version) {
    const u32 hundredths = version % 100;
    return std::to_wstring(version / 100) + (hundredths < 10 ? L".0" : L".") +
           std::to_wstring(hundredths);
}

// A version as Windows writes a driver's: 32.0.101.6881.
std::wstring Dotted(u64 version) {
    return std::to_wstring(version >> 48) + L"." + std::to_wstring(version >> 32 & 0xffff) + L"." +
           std::to_wstring(version >> 16 & 0xffff) + L"." + std::to_wstring(version & 0xffff);
}

} // namespace

void ShowDriverNotice(HWND owner) {
    if (!EmulatorSettings.IsNvidiaDriverNotice()) {
        return;
    }
    const std::optional<LARGE_INTEGER> driver = DriverVersion(NvidiaVendor, L"RTX");
    const u32 version = driver ? NvidiaVersion(*driver) : OldestDriver;
    if (version >= OldestDriver) {
        return;
    }
    const std::array<std::wstring, 2> versions{Shown(version), Shown(OldestDriver)};
    const std::wstring heading = Language::Text(L"Update your graphics driver");
    const std::wstring text = Language::Text(
        L"Your NVIDIA graphics driver is version {0}. Update it to version {1} or newer to use "
        L"DLSS.",
        versions);
    const std::wstring box = Language::Text(L"Don't show again");

    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof(config);
    config.hwndParent = owner;
    // Escape and a pad's back button close it as OK does.
    config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
    config.dwCommonButtons = TDCBF_OK_BUTTON;
    config.pszWindowTitle = Title;
    config.pszMainIcon = TD_WARNING_ICON;
    config.pszMainInstruction = heading.c_str();
    config.pszContent = text.c_str();
    config.pszVerificationText = box.c_str();
    BOOL ticked = FALSE;
    if (SUCCEEDED(TaskDialogIndirect(&config, nullptr, nullptr, &ticked)) && ticked) {
        EmulatorSettings.SetNvidiaDriverNotice(false);
        EmulatorSettings.Save();
    }
}

void ShowIntelDriverNotice(HWND owner) {
    if (!EmulatorSettings.IsIntelDriverNotice()) {
        return;
    }
    const std::optional<LARGE_INTEGER> driver = DriverVersion(IntelVendor, L"Iris(R) Xe");
    if (!driver || static_cast<u64>(driver->QuadPart) == IntelStableDriver) {
        return;
    }
    const u64 version = static_cast<u64>(driver->QuadPart);
    const std::array<std::wstring, 2> versions{Dotted(version), Dotted(IntelStableDriver)};
    const bool older = version < IntelStableDriver;
    const std::wstring heading = older ? Language::Text(L"Update your graphics driver")
                                       : Language::Text(L"Downgrade your graphics driver");
    const std::wstring text =
        older ? Language::Text(L"Your Intel Iris Xe graphics driver is version {0}. Update it to "
                               L"version {1}, the last stable driver for Gravity Rush 2.",
                               versions)
              : Language::Text(L"Your Intel Iris Xe graphics driver is version {0}. Drivers newer "
                               L"than {1} can show a black screen in Gravity Rush 2. Downgrade to "
                               L"version {1}, the last stable driver, to avoid it.",
                               versions);
    const std::wstring ok = Language::Text(L"OK");
    const std::wstring never = Language::Text(L"Don't show again");
    constexpr int DontShow = 100;
    const std::array<TASKDIALOG_BUTTON, 2> buttons{{{IDOK, ok.c_str()}, {DontShow, never.c_str()}}};

    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof(config);
    config.hwndParent = owner;
    // Escape and a pad's back button close it as OK does.
    config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
    config.pszWindowTitle = Title;
    config.pszMainIcon = TD_WARNING_ICON;
    config.pszMainInstruction = heading.c_str();
    config.pszContent = text.c_str();
    config.cButtons = static_cast<UINT>(buttons.size());
    config.pButtons = buttons.data();
    config.nDefaultButton = IDOK;
    int chosen = IDOK;
    if (SUCCEEDED(TaskDialogIndirect(&config, &chosen, nullptr, nullptr)) && chosen == DontShow) {
        EmulatorSettings.SetIntelDriverNotice(false);
        EmulatorSettings.Save();
    }
}

} // namespace Gr2Port::Launcher
