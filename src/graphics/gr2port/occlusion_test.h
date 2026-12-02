// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The game hides a model whose box tests as behind its occluders in a grid of 64x36 cells, each
// holding the nearest occluder depth over about a degree and a half of its own view. A model only
// a cell or two wide beside a facade, such as a window or a gas canister, tests as behind it in
// some views and not in others, and flickers as the view turns. With Far Environment detail or the
// field of view above the game's own, far more of them reach the test, and such models skip it:
// up to two cells, or three with a wider view and Far or Near Environment detail above its own.
namespace Gr2Port::OcclusionTest {

/// Hooks the game's occlusion test of a model.
bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace Gr2Port::OcclusionTest
