// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/gr2port/device.h"
#include "graphics/gr2port/scene.h"

namespace Gr2Port {
class Memory;
struct Image;
} // namespace Gr2Port

// The game's G2_BG_Glass, after the scene's forward draws and before its fog. A copy of the scene's
// colour takes the fog, as the game's BackupColorBuffer2 does, and each pane refracts that copy.
// Without glass refraction the panes blend over the scene in two passes and read no copy.
// In a frame that FogsOnce the scene's image and the copy's change places up to the fog: the draws
// before the panes go to the copy's image, the copy's pass writes the scene under the fog into the
// scene's image, which the panes refract, and RecordPaneFog then moves the panes' pixels over.
namespace Gr2Port::Glass {

/// After Textures::Start and Shadows::Start: creates the pipelines with glass refraction and
/// without, and takes the setting's choice.
bool Start(const Device& device, Memory& memory, vk::Format scene_format, vk::Format depth_format);

/// Render thread, after the device is lost and before Start runs again on a new one: drops the
/// scene's copy of the lost device unmade, for Resize to make a new one.
void DeviceGone();

/// Render thread, between frames: whether the panes refract the scene's copy.
void Choose(bool refraction);

/// With the GPU idle: creates the scene's copy at extent.
bool Resize(vk::Extent2D extent);

/// The scene's copy, for what else refracts it. Readable after Prepare.
vk::ImageView BehindView();
vk::Image BehindImage();

/// Whether the frame of the packet at data draws its fog once: it has panes that refract, and no
/// particle before them, no water, no effect in front and no reader of the copy but the panes. The
/// frame's draws before Record then go to BehindImage as they would to the scene, and
/// RecordPaneFog takes the place of the fog's pass over the scene.
bool FogsOnce(const Scene::Header& header, const u8* data);

/// Outside rendering, on the first frame after a resize: leaves the copy clear and readable.
void Prepare(vk::CommandBuffer cmd);

/// Outside rendering, with the scene's colour and depth as attachments: when the packet at address,
/// which is at offset in buffer, has water or an effect that reads the copy, or glass with
/// refraction, copies the scene; then draws the panes into it. Leaves the scene's colour and depth
/// as attachments. If fogs_once is true, BehindImage is the attachment that holds the scene so far:
/// the scene's image takes it under the fog, the panes draw into BehindImage, and the scene's image
/// is left readable.
void Record(vk::CommandBuffer cmd, const Scene::Header& header, u64 address, vk::Buffer buffer,
            u64 offset, const Image& depth, vk::Extent2D extent, bool fogs_once);

/// Outside rendering, after Record with fogs_once, with the scene's depth readable: the fog over
/// the pixels of the panes' triangles, from BehindImage into the scene. Leaves the scene's colour
/// as an attachment and the copy readable.
void RecordPaneFog(vk::CommandBuffer cmd, const Scene::Header& header, u64 address,
                   vk::Buffer buffer, u64 offset, vk::Extent2D extent);

} // namespace Gr2Port::Glass
