// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/gr2port/device.h"
#include "graphics/gr2port/scene.h"
#include "graphics/gr2port/scene_ring.h"

namespace Gr2Port {
class Memory;
} // namespace Gr2Port

// The character, Lambert, world and shadow caster vertex programs' lists with their draws merged,
// on the render thread: a program writes the draws' 16-bit indices into one list of 32-bit
// indices, each with its record in the upper 16 bits, and a run of merged draws is one draw.
// Turnip runs a list's small draws one after another, each waiting out its programs' latency: as
// one draw, the Character list's forward pass at Jirga Para Lhao takes 0.92 ms where its hundred
// draws took 1.4.
namespace Gr2Port::MergedDraws {

/// Creates the program that merges the lists.
bool Start(const Device& device, Memory& memory);

/// Render thread, after the device is lost and before Start runs again on a new one: drops the
/// slots' buffers unmade, as they vanish with the device, so Record makes them anew.
void DeviceGone();

/// Outside rendering, before the passes that draw the lists: merges the lists of packet_commands,
/// those of the packet in scene ring slot slot.
void Record(vk::CommandBuffer cmd, const Scene::Header& header,
            const SceneRing::Commands& packet_commands, u32 slot);

/// Inside rendering, with a pipeline of the list's vertex program bound: draws list as merged for
/// scene ring slot slot.
void Draw(vk::CommandBuffer cmd, Scene::DrawList list, u32 slot);

/// Inside a cascade's rendering, with a pipeline of the caster vertex program bound: draws caster
/// list list of cascade cascade as merged for scene ring slot slot.
void DrawCasters(vk::CommandBuffer cmd, u32 cascade, u32 list, u32 slot);

} // namespace Gr2Port::MergedDraws
