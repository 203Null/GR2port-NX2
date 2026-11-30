// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>

// A throw out of the graphics start (the GPU listing, the renderer's start), named for the
// player: the library whose code threw, the error and the step, in the log and a dialog, after
// which the game ends.
namespace Gr2Port::StartError {

/// start's result. A throw that leaves start, or ends in terminate on its thread, ends the game
/// once the log and a dialog name it; step names what start does, in English, as it goes.
bool Run(const std::function<bool()>& start, const char* const& step);

} // namespace Gr2Port::StartError
