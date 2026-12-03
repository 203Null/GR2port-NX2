// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "input/game_functions.h"

namespace Input {
class GameController;
}

// The light bar of player 1's pad shows the player's gravity style: light yellow in Normal, light
// blue in Lunar and orange in Jupiter. It flashes red while the health is as low as the game's low
// health alarm takes it. Until the player's first frame, the pad keeps the system's colour.
namespace Input::LightBar {

/// Each frame of the player's controls: the gravity style and whether the health is low.
void SetPlayer(GameFunctions::Style style, bool low_health);

/// Starts showing the player's state on the controller's pad.
void Start(GameController* controller);

/// Shutdown: the light bar stops following the player.
void Stop();

} // namespace Input::LightBar
