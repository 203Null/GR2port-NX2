// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/gr2port/device.h"
#include "graphics/gr2port/scene.h"
#include "graphics/gr2port/settings.h"

namespace Gr2Port {
class Memory;
}

// The key light's shadow cascades, drawn each frame from the scene packet's casters into the
// renderer's own depth maps with the game's cascade matrices and depth bias.
namespace Gr2Port::Shadows {

/// The game's cascade maps are all D16.
inline constexpr vk::Format DepthFormat = vk::Format::eD16Unorm;

/// The shadow pass has a time budget where the GPU has a device clock and timestamps: past it, the
/// rest of the pass's vertices land outside the maps. The shadow pipelines then take the
/// programs built with SHADOW_BUDGET. Android and macOS go without it: the clock read at each
/// shadow vertex costs the Adreno 740 3.2 to 3.9 ms a frame.
inline bool Budgeted(const Device& device) {
#if defined(__ANDROID__) || defined(__APPLE__)
    return false;
#else
    return device.device_clock && device.timestamp_period != 0.0;
#endif
}

/// Render thread: creates the cascade maps, their sampler and set, the caster pipelines and, with
/// a budget, what measures it for frames_in_flight frame slots.
bool Start(const Device& device, Memory& memory, u32 frames_in_flight);

/// Render thread, after the device is lost and before Start runs again on a new one: drops the
/// maps of the lost device unmade, for Start to make new ones.
void DeviceGone();

/// Render thread, with the GPU idle: takes a shadow quality. Its casters draw unless it is Off,
/// into maps of its sizes, made again when they differ. False when the maps have no memory; the
/// cascades then stay as they were.
bool Choose(Settings::Quality quality);

/// Render thread, outside rendering: draws the casters of the packet at address into the
/// cascades and leaves them for fragment and compute shaders to sample. The packet is at offset in
/// buffer.
/// With a query pool, writes a timestamp after each cascade from first_query on. With a budget,
/// starts it for frame slot slot. The casters draw as merged for scene ring slot scene_slot.
void Record(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet, u64 address,
            vk::Buffer buffer, u64 offset, vk::QueryPool timestamps, u32 first_query, u32 slot,
            u32 scene_slot);

/// Render thread, once the GPU is done with frame slot slot: measures the device clock's rate
/// until the budget is known, and logs a pass that ran past it.
void Collect(u32 slot);

/// The set with the cascades for fragment shaders: the first two cascades at binding 0 as a
/// sampler2DArrayShadow and at 1 as a sampler2DArray of their depth; the last cascade at binding 2
/// as a sampler2DShadow and at 3 as a sampler2D.
vk::DescriptorSetLayout SetLayout();
vk::DescriptorSet Set();

} // namespace Gr2Port::Shadows
