// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

union SDL_Event;

namespace Input {
class GameController;
}

namespace Xbyak {
class CodeGenerator;
}

// The keyboard and the mouse in the episode select that Episode Select (All Complete) starts the
// game at. The select's script moves its cursor with D-pad up and down, or ten rows with L1 and
// R1, goes in with D-pad right and back with D-pad left, and writes its rows with the debug print
// in each frame. While the debug print writes and the player's controls do not run, the select's
// keys and mouse buttons press those pad buttons in place of their own bindings.
namespace Gr2Port::EpisodeMenu {

/// With Episode Select (All Complete) on, observes the debug print.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

/// Game thread: the player's controls run in this frame.
void OnPlayerControls();

/// Event thread: while the select shows, a key, a left or right click or the wheel presses the
/// select's pad button for it; a key or button released later lets it go. Returns whether the
/// event was taken.
bool OnInput(const SDL_Event& event, Input::GameController* controller);

} // namespace Gr2Port::EpisodeMenu
