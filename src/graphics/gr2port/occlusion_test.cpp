// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <limits>

#include "common/logging/log.h"
#include "core/recompiled/recompiled.h"
#include "graphics/gr2port/field_of_view.h"
#include "graphics/gr2port/hooks.h"
#include "graphics/gr2port/occlusion_test.h"
#include "graphics/gr2port/settings.h"

namespace Gr2Port::OcclusionTest {

namespace {

// FUN_013f80d0(system, node), which tests a model's node against the occluders, and its children
// through itself.
constexpr Hooks::Entry Test{0x13f80d0, 6, Hooks::FramePrologue};

// The system's world-to-clip matrix of the grid, row-vector: clip = (x, y, z, 1) * matrix.
constexpr u64 SystemClip = 0xccb00;
// The grid's half width and half height in cells.
constexpr float HalfWidth = 32.0f;
constexpr float HalfHeight = 18.0f;
// A node's box in world space: its centre and its half extents.
constexpr u64 NodeCentre = 0x1d0;
constexpr u64 NodeHalf = 0x1e0;
// A box at most this many cells across and down skips the test; with a wider view than the
// game's and Far or Near Environment detail above its own, at most WiderSmallCells.
constexpr float SmallCells = 2.0f;
constexpr float WiderSmallCells = 3.0f;

using TestFunction = void PS4_SYSV_ABI (*)(VAddr system, VAddr node);
TestFunction g_test = nullptr;
// Far Environment detail above the game's own keeps areas' models farther than the game tests,
// and Near Environment detail above its own keeps their small meshes.
bool g_far_areas = false;
bool g_near_meshes = false;

// Whether the node's box lies in front of the eye and covers at most the given number of cells
// of the grid across and down.
bool Small(VAddr system, VAddr node, float cells) {
    const auto* m = reinterpret_cast<const float*>(system + SystemClip);
    const auto* centre = reinterpret_cast<const float*>(node + NodeCentre);
    const auto* half = reinterpret_cast<const float*>(node + NodeHalf);
    constexpr float Unbounded = std::numeric_limits<float>::infinity();
    float low_x = Unbounded;
    float high_x = -Unbounded;
    float low_y = Unbounded;
    float high_y = -Unbounded;
    for (u32 corner = 0; corner < 8; corner++) {
        const float x = centre[0] + ((corner & 1) != 0 ? half[0] : -half[0]);
        const float y = centre[1] + ((corner & 2) != 0 ? half[1] : -half[1]);
        const float z = centre[2] + ((corner & 4) != 0 ? half[2] : -half[2]);
        const float w = x * m[3] + y * m[7] + z * m[11] + m[15];
        // A corner at or behind the eye, or not a number, leaves the node to the game's test.
        if (!(w > 0.0f)) {
            return false;
        }
        const float px = (x * m[0] + y * m[4] + z * m[8] + m[12]) / w;
        const float py = (x * m[1] + y * m[5] + z * m[9] + m[13]) / w;
        low_x = std::min(low_x, px);
        high_x = std::max(high_x, px);
        low_y = std::min(low_y, py);
        high_y = std::max(high_y, py);
    }
    return (high_x - low_x) * HalfWidth <= cells && (high_y - low_y) * HalfHeight <= cells;
}

void PS4_SYSV_ABI TestNode(VAddr system, VAddr node) {
    // A wider view than the game's widens the cells too.
    const bool wider = FieldOfView::Scale() > 1.0f;
    if (wider || g_far_areas) {
        const float cells = wider && (g_far_areas || g_near_meshes) ? WiderSmallCells : SmallCells;
        if (Small(system, node, cells)) {
            return;
        }
    }
    Core::Recompiled::Call(g_test, system, node);
}

} // namespace

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    const void* original = nullptr;
    if (!Hooks::Hooked(Hooks::Replace(module_base, Test, c, capacity,
                                      reinterpret_cast<const void*>(&TestNode), &original))) {
        LOG_ERROR(Render_Vulkan, "GR2port: the game's occlusion test is not the expected code");
        return false;
    }
    g_test = reinterpret_cast<TestFunction>(const_cast<void*>(original));
    g_far_areas = Settings::Get().graphics.far_environment_detail > 100;
    g_near_meshes = Settings::Get().graphics.near_environment_detail > 100;
    return true;
}

} // namespace Gr2Port::OcclusionTest
