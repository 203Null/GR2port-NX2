// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/gr2port/device.h"
#include "graphics/gr2port/upscaler.h"

namespace Gr2Port {
class Memory;
}

// Qualcomm Snapdragon Game Super Resolution 2 (2-pass fragment variant):
// Pass 1 (sgsr2_2pass_convert.frag): depth dilation + velocity + depthclip -> MotionDepthClipAlphaBuffer
// Pass 2 (sgsr2_2pass_upscale.frag): Lanczos spatial upsample + temporal blend -> History + Output.
namespace Gr2Port::Sgsr2TwoPass {

bool Start(const Device& device, Memory& memory);
void Stop();
bool Make(vk::Extent2D render, vk::Extent2D output);
void Free();
bool Ready();

struct Frame {
    vk::ImageView depth;
    vk::ImageView velocity;
    vk::ImageView color;
    vk::ImageView output;
    bool srgb = false;
    vk::Extent2D render;
    vk::Extent2D output_extent;
    Upscaler::Offset jitter;
    float vertical_fov = 0.0f;
    bool same_camera = false;
    u32 same_camera_frames = 0;
    bool reset = false;
};

void Record(vk::CommandBuffer cmd, const Frame& frame);

} // namespace Gr2Port::Sgsr2TwoPass
