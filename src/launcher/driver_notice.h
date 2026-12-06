// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <windows.h>

namespace Gr2Port::Launcher {

/// Over owner, tells a player with an NVIDIA RTX GPU, the GPUs that have DLSS, to update a driver
/// older than the one DLSS needs. Its Don't show again box turns the notice off for good.
void ShowDriverNotice(HWND owner);

/// Over owner, tells a player with an Intel Iris Xe GPU to update an older driver to 32.0.101.6881,
/// or to go back to it from a newer one, which can show the game a black screen. Its Don't show
/// again button turns the notice off for good.
void ShowIntelDriverNotice(HWND owner);

} // namespace Gr2Port::Launcher
