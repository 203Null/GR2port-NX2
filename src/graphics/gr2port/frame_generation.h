// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>

#include "graphics/gr2port/device.h"
#include "graphics/gr2port/memory.h"

namespace Gr2Port {
class Memory;
class Swapchain;
} // namespace Gr2Port

// FSR 3.1's frame generation, on the render thread: from each two of the game's frames, the frame
// halfway between them, which the window shows half a frame before the later one. It moves the
// world's picture without the screen drawing and draws the later frame's screen drawing over it.
// FSR 3.1.6's runs where the device takes derivatives in compute shaders, else FSR 3.1.4's.
namespace Gr2Port::FrameGeneration {

/// After Upscaler::Start: with frame generation chosen and the GPU able to run it, makes the
/// context for the picture the game will name and render, the scene's size for it, before the game
/// starts, so every pipeline goes into the pipeline cache.
void Start(const Device& device, Memory& memory, vk::Extent2D render, vk::Extent2D picture);

/// Render thread, after the device is lost and the paced presents are done, before Start runs
/// again on a new one: frees the lost device's contexts and images and drops its other objects.
void DeviceGone();

/// Whether the context was made: the velocity pass then writes the motion it reads.
bool Made();

/// With the GPU idle, after Textures::Start: keeps the context for the same sizes, else makes it
/// again for a scene of render and a picture of picture, and names its picture
/// Scene::GeneratedHandle. depth views the scene's depth.
void Resize(vk::Extent2D render, vk::Extent2D picture, vk::ImageView depth);

/// Render thread, before the frame's images are acquired: whether the frame takes a generated
/// present before its own, which it does whenever the window's present is SDR.
bool Presents(bool hdr);

/// Outside rendering, before the screen drawing's first run of the HUD on the back buffer, picture
/// of extent, which rests in the shader read layout: copies it as the picture without the HUD.
void CopyHudless(vk::CommandBuffer cmd, vk::Image picture, vk::Extent2D extent);

/// The picture without the HUD that this frame's CopyHudless copied, which the screen drawing's
/// later runs that are not the HUD's draw into too; null when it copied none.
const Image* Hudless();

/// Outside rendering, after the screen drawing: makes the frame between the last frame and this
/// one from the scene's depth (in the depth read layout) and motion (in the general layout) and
/// from picture, the back buffer, at the size Resize took. If world is false, the back buffer holds
/// no world of this frame's, and frame generation moves it by what it sees alone. Frames up to
/// completed are done on the GPU. False when the generated frame is not to be shown: the history
/// starts again, or this frame's picture without the HUD was not copied. The generated picture is
/// then sampled through Scene::GeneratedHandle in the shader read layout.
bool Record(vk::CommandBuffer cmd, u64 frame, u64 completed, vk::Image depth, vk::Image motion,
            vk::Image picture, vk::Extent2D picture_extent, bool world);

/// Render thread, or the thread of the paced presents, between a frame's two presents: waits until
/// half the game's frame time has passed since presented, the generated frame's present.
void WaitHalfFrame(std::chrono::steady_clock::time_point presented);

/// Render thread, after the submit of a frame whose presents swapchain paces (Swapchain::Paced):
/// hands them to the thread of the paced presents, which waits for the frame's fence done,
/// presents image generated with present id low_latency where reflex is true, between the low
/// latency calls around the frame's first present, and image index half a frame later, while the
/// render thread goes on to the next frame.
void HandPresents(Swapchain& swapchain, vk::Fence done, u32 generated, u32 index, u64 low_latency,
                  bool reflex);

/// Render thread: waits until the thread of the paced presents has waited for the fences of all
/// frames handed to it but the last kept, or with kept 0 until it has presented them all, as it
/// must before a fence is reset, the device waits idle or the swapchain is made again. False when
/// a present since the last call found that the swapchain needs creating.
bool WaitPresents(u32 kept);

} // namespace Gr2Port::FrameGeneration
