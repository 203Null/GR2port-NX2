// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The draw items of Gravity Rush 2's HUD. Each frame the game's main thread (FUN_0085e330) has the
// active widgets of its HUD table draw by their method 9, one after another, and each adds its draw
// items to the frame's pool. The table also holds the pause menu and the loading screen, which are
// not the HUD.
namespace Gr2Port::HudItems {

/// When the executable loads, with its base address: has the widgets draw through HudItems. Stubs
/// are written by c within capacity bytes of its buffer.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

/// Draw thread, as it runs the frame's items: whether a HUD widget added item.
bool Holds(VAddr item);

} // namespace Gr2Port::HudItems
