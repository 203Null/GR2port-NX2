// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// Code patches to the executable of Gravity Rush 2 that the served online content needs: without
// them a served challenge or notice ends in a double free, and the player's own name is missing
// from two screens.
namespace Libraries::Gr2Online::Patches {

/// Installs every patch that is not installed yet. Cheap once all are in. Called from the HTTP
/// library, which the game initialises before it asks the server for anything.
void Apply();

/// Recompiled mode, before the recompiled C loads for the executable at base: writes the sites
/// that get fixed bytes, which the functions holding them run as C with. A function that a patch
/// makes return at once keeps its C as it is; Apply hooks its entry.
void WriteSites(u64 base);

/// Recompiled mode, after that C loaded and before the hook code's does: hooks the sites that
/// take the player's name, with their stubs written by c within capacity bytes of its buffer,
/// GR2port's hook code.
void HookNames(u64 base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace Libraries::Gr2Online::Patches
