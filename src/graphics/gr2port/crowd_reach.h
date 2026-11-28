// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The game's crowd spawns people in a cube round the player, 55 m on each side of it, keeps them
// in one twice as large and draws them within 80 m of the eye: two values of mob_value.evd, which
// the game loads once as it starts and reads each frame. GamePatches::CrowdScale grows both.
namespace Gr2Port::CrowdReach {

/// Hooks the load of the crowd's values when the crowd reaches farther than the game's own.
bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace Gr2Port::CrowdReach
