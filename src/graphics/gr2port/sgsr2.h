// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/gr2port/device.h"
#include "graphics/gr2port/upscaler.h"

namespace Gr2Port {
class Memory;
}

// Snapdragon Game Super Resolution 2, Qualcomm's temporal upscaler for Adreno GPUs, as the
// Upscaler setting's SGSR 2: the convert, activate and upscale passes of its 3-pass variant, as
// fragment passes (shaders/sgsr2_*.frag), on the render thread.
namespace Gr2Port::Sgsr2 {

/// Makes the passes' pipelines and samplers. False when one cannot be made.
bool Start(const Device& device, Memory& memory);

/// With the GPU idle: frees the images, the pipelines and the samplers.
void Stop();

/// With the GPU idle: makes the images for the sizes, freeing the old ones. False when one finds
/// no room.
bool Make(vk::Extent2D render, vk::Extent2D output);

/// With the GPU idle: frees the images.
void Free();

/// Whether Make made the images.
bool Ready();

/// A frame's inputs and output.
struct Frame {
    /// The scene's reverse depth, in the shader read layout.
    vk::ImageView depth;
    /// The scene's clip-space motion from this frame to the last, y up, in the general layout.
    vk::ImageView velocity;
    /// The toned colour, in the shader read layout.
    vk::ImageView color;
    /// In the general layout: the picture, an R8G8B8A8_UNORM image that takes the sRGB, when srgb
    /// is set, else an R16G16B16A16_SFLOAT image.
    vk::ImageView output;
    bool srgb = false;
    vk::Extent2D render;
    vk::Extent2D output_extent;
    Upscaler::Offset jitter;
    float vertical_fov = 0.0f;
    /// The history is dropped, as after a camera cut.
    bool reset = false;
};

/// Outside rendering: the three passes, after the inputs were written.
void Record(vk::CommandBuffer cmd, const Frame& frame);

} // namespace Gr2Port::Sgsr2
