// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/gr2port/device.h"
#include "graphics/gr2port/scene.h"

namespace Gr2Port {
class Memory;
}

// The characters' ink lines, the game's G2_CH_Contour pass: the silhouette edges of each mesh's
// triangles with adjacency become ribbons, blended over the scene. A compute pass marks the edges
// before the scene's rendering, as the game's geometry program tests them, and the vertex program
// draws their ribbons. With the experimental speedups the compute pass lists the edges that give a
// ribbon instead, and the vertex program draws the listed ribbons only.
namespace Gr2Port::Contours {

/// Creates the pipelines and the edge masks, or with the experimental speedups the ribbon list and
/// the outlines' draws.
bool Start(const Device& device, Memory& memory, vk::Format color_format, vk::Format depth_format);

/// Render thread, after the device is lost and before Start runs again on a new one: drops the
/// buffers of the lost device unmade, with their room, for Start and Hold to make new ones.
void DeviceGone();

/// Outside a rendering, after the deformers: marks the edges of the packet's outlines that give a
/// ribbon. With the experimental speedups it lists the ribbons and counts them into the draws,
/// from the packet's draws in buffer at offset.
void RecordEdges(vk::CommandBuffer cmd, const Scene::Header& header, u64 address, vk::Buffer buffer,
                 u64 offset);

/// Inside the scene's forward rendering, after RecordEdges: draws the packet's outlines.
void Record(vk::CommandBuffer cmd, const Scene::Header& header, u64 address, vk::Buffer buffer,
            u64 offset, vk::Extent2D extent);

/// Render thread, before frame: gives the buffers room for the outlines and triangles of packets
/// with room, in new buffers when they have less. False when no memory was left.
bool Hold(const Scene::Room& room, u64 frame);

/// Render thread: frees the buffers replaced before the frames up to done.
void Free(u64 done);

} // namespace Gr2Port::Contours
