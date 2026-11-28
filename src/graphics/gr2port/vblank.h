// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>

#include "common/types.h"

// The period of the vblank that paces the game's frames. While presents wait for the monitor and
// the monitor's refresh rate is within a hundredth of the frame rate, or of a whole multiple or
// fraction of it, the vblank follows the monitor's rate: game frames and refreshes stay in step.
// Where each frame takes one refresh and the game waits for its renderer, the vblank runs a
// hundredth faster than the monitor, whose refreshes then pace the game.
namespace Gr2Port::Vblank {

/// Main thread: the refresh rate of the monitor the window is on, in Hz, or 0 when unknown.
void SetRefreshRate(double rate);

/// Any thread: the refresh rate SetRefreshRate stored.
double RefreshRate();

/// Render thread: whether the swapchain's presents wait for the monitor's refresh.
void SetSynced(bool synced);

/// Render thread: whether each of the game's frames takes two presents, as frame generation's do.
void SetTwoPresents(bool two);

/// Any thread: the frame rate the game runs at for its frame rate setting, frame_rate. Where each
/// frame's two presents wait for a monitor of 60 Hz or less, which then shows at most 30 frames a
/// second, it is the game's own 30 fps at most.
u32 FrameRate(u32 frame_rate);

/// Any thread: the vblank's period for the game's frame rate.
std::chrono::nanoseconds Period(u32 frame_rate);

} // namespace Gr2Port::Vblank
