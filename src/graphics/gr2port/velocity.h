// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/gr2port/device.h"

namespace Gr2Port {
class Memory;
}

// The game's Velocity step, on the render thread: how far each pixel moved on the screen since the
// last frame, in clip space.
namespace Gr2Port::Velocity {

/// Creates the pipeline.
bool Start(const Device& device, Memory& memory);

/// Render thread, after the device is lost and before Start runs again on a new one: drops the
/// images and the clip histories unmade, as they vanish with the device, and gives the history its
/// first room again.
void DeviceGone();

/// With the GPU idle: recreates the pipeline if upscaler/FG motion flags changed at runtime.
bool Reconfigure();

/// With the GPU idle: creates the image at extent, to fill from the scene's and the characters'
/// depth.
bool Resize(vk::Extent2D extent, vk::ImageView depth, vk::ImageView character_depth);

/// Outside rendering: a drawn frame, with both depths readable, gets its motion, any other frame
/// holds still. Compute shaders can then read the image in the general layout.
void Record(vk::CommandBuffer cmd, bool drawn, u64 packet_address);

vk::ImageView View();

/// The upscaler's and frame generation's motion, R16G16 like View's but with characters moving
/// with the camera where CharacterMotion does not measure them, in the general layout after Record.
vk::Image MotionImage();
vk::ImageView MotionView();

/// With an upscaler or frame generation, on a GPU whose vertex shaders may write storage buffers,
/// the characters' depth pass measures the Character list's own motion for MotionImage.
bool CharacterMotion();
/// The image of that motion, in CharacterMotionFormat at the scene's size, which the pass clears to
/// UnmeasuredMotion and leaves in the shader read-only layout for Record.
inline constexpr vk::Format CharacterMotionFormat = vk::Format::eR16G16Sfloat;
inline constexpr float UnmeasuredMotion = 4096.0f;
vk::Image CharacterMotionImage();
vk::ImageView CharacterMotionView();
/// The device address of the clip history's half for the packet frame, which keeps the
/// Character list's clip positions for the next frame.
u64 ClipHistory(u64 frame);
/// Any thread: the vertices each half of the clip history holds.
u32 ClipRoom();
/// Render thread, before recording frame, with CharacterMotion: gives each half room for at
/// least vertices. The old halves stay until the frames before frame are done. True when the
/// history grew, which leaves the last frame's positions behind.
bool GrowClipHistory(u32 vertices, u64 frame);
/// Render thread: frees the halves the frames up to done no longer read.
void FreeClipHistories(u64 done);

} // namespace Gr2Port::Velocity
