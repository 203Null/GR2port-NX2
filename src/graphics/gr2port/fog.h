// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/gr2port/device.h"
#include "graphics/gr2port/scene.h"
#include "graphics/gr2port/settings.h"

namespace Gr2Port {
class Memory;
}

// The volumetric fog, on the render thread: the game's cloud maps, the fog's density, darkness and
// sun shadow in cells over the view, the light they scatter toward the eye, and the pass that lays
// it over the scene.
namespace Gr2Port::Fog {

/// After Textures::Start and Shadows::Start: creates the volumes, sets and pipelines. Without
/// storage images of 8-bit formats the fog stays off. Without the fog_shadows setting the sun's
/// shadow pass does not run and the sun lights every cell.
bool Start(const Device& device, Memory& memory, vk::Format scene_format);

/// Render thread, after the device is lost and before Start runs again on a new one: has the first
/// frame clear the volumes Start makes and copy the game's noise into them again.
void DeviceGone();

/// Render thread, between frames (GPU idle): updates fog grid quality and sun's shadow pass.
/// Returns true if volumes/views were recreated and downstream descriptors must rebind.
bool Choose(Settings::Quality quality, bool sun_shadow);

/// With the GPU idle: points the apply passes at the scene's depth and colour, and BehindSet at
/// behind in the colour's place.
void Resize(vk::ImageView depth, vk::ImageView scene, vk::ImageView behind);

/// The fog's scattered light for shaders to sample in the general layout, null when it is off.
vk::ImageView ScatteredView();

/// Outside rendering, after Shadows::Record: copies the game's noise once it exists, makes the
/// cloud maps again when their inputs changed, then fills the fog's cells for the packet at
/// address. Leaves the fog for fragment shaders to sample.
void RecordVolumes(vk::CommandBuffer cmd, const Scene::Header& header, u64 address);

/// Inside a rendering into the scene's colour, with the scene's depth readable: lays the fog over
/// the scene.
void RecordApply(vk::CommandBuffer cmd, u64 address, vk::Extent2D extent);

/// Whether the fog is ready, for RecordBehind.
bool BehindReady();

/// Inside a rendering into a copy's colour, with the scene's depth and colour readable: writes the
/// scene under the fog, as a copy of the scene and RecordApply over it would. If swapped is true,
/// the pass reads Resize's behind as the scene's colour.
void RecordBehind(vk::CommandBuffer cmd, u64 address, vk::Extent2D extent, bool swapped = false);

/// The layout of RecordBehind's set, and the set that reads Resize's behind as the scene's colour:
/// for a pipeline that runs fog_apply.frag's PANES program.
vk::DescriptorSetLayout ApplyLayout();
vk::DescriptorSet BehindSet();

/// Once per report: logs the fog's state and the packet's fog values.
void Log(const u8* packet);

} // namespace Gr2Port::Fog
