// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// Raven's crow flies toward a point that FUN_00d25930 moves around a center: on each game step it
// turns the point's offsets by an angle in degrees, 3.5 for the crow, and one of them by half of
// it. On each game step FUN_011283f0 also gives the crow an impulse toward the point, as large as
// the distance up to a limit, 0.3 while the crow circles. At 120 fps the point circles 4 times as
// fast as at 30 fps and the crow's pull is 4 times as strong, so the crow flies in tight circles.
// The crow lands once the player has stood still for 6 seconds and flies up again when the player
// moves: FUN_0112c0d0 counts the time the player stands still and starts the count again when the
// player moved 0.05 or more since the last game step. At 120 fps that takes 4 times the speed, so
// the crow lands and stays down while the player floats or walks slowly. The stubs here multiply
// the angle, the impulse and the distance by the game step's time in 30 fps frames, which is 1 at
// 30 fps.
namespace Gr2Port::CrowCircle {

/// Scales the turn of the point the crow flies toward, the crow's pull toward it, and the distance
/// the player has to move for the crow to fly up, by the game step's time.
bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace Gr2Port::CrowCircle
