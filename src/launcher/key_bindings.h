// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <windows.h>

#include "common/types.h"
#include "launcher/input_config.h"

// The Win32 launcher's Key Bindings and Button Bindings dialogs.
namespace Gr2Port::Launcher {

/// Shows the Key Bindings dialog over owner, opened on the control type the game used last, with
/// the photo functions' pad bindings from pad and the keyboard hotkeys after the functions. No
/// row takes keys from a hotkey or from trophy_keys, the trophy list's. Returns the edited keys
/// on OK and leaves the edited hotkeys in hotkeys.
std::optional<KeyBindings> EditKeyBindings(HWND owner, const KeyBindings& keys, u32 control_type,
                                           const PadBindings& pad, HotkeyInputs& hotkeys,
                                           std::string_view trophy_keys);

/// Shows the Button Bindings dialog over owner, opened on the control type the game used last,
/// naming the pad's buttons as layout's prompts show them ("xbox", "switch", ...). Returns the
/// edited buttons and back paddles on OK.
std::optional<PadBindings> EditPadBindings(HWND owner, const PadBindings& bindings,
                                           u32 control_type, std::string_view layout);

/// Waits over owner for up to three keys, or pad buttons when pad is set, held together until all
/// are released, and returns them as an input config line's inputs ("lctrl, t"). Empty when the
/// countdown ends first.
std::string CaptureCombination(HWND owner, HFONT font, UINT dpi, const std::wstring& function,
                               bool pad);

/// The text of an input config line's inputs ("l3, r3" -> "L3 + R3"), with pad buttons named as
/// layout's prompts show them.
std::wstring CombinationText(std::string_view inputs, bool pad, std::string_view layout);

} // namespace Gr2Port::Launcher
