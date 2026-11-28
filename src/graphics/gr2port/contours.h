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
// draws their ribbons.
namespace Gr2Port::Contours {

/// Creates the pipelines and the edge masks.
bool Start(const Device& device, Memory& memory, vk::Format color_format, vk::Format depth_format);

/// Outside a rendering, after the deformers: marks the edges of the packet's outlines that give a
/// ribbon.
void RecordEdges(vk::CommandBuffer cmd, const Scene::Header& header, u64 address);

/// Inside the scene's forward rendering, after RecordEdges: draws the packet's outlines.
void Record(vk::CommandBuffer cmd, const Scene::Header& header, u64 address, vk::Buffer buffer,
            u64 offset, vk::Extent2D extent);

} // namespace Gr2Port::Contours
