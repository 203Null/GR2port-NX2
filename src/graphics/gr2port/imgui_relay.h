// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/gr2port/device.h"

struct ImDrawData;
union SDL_Event;

namespace ImGui {
struct Texture;
}

namespace Gr2Port {
class Memory;
}

// ImGui's windows (save and load prompts, messages, notices) over the renderer's picture. Each
// ImGui frame's draw lists are copied on the present thread, with the pixels of the textures they
// sample, and the renderer draws them last, scaled from ImGui's canvas to the window.
namespace Gr2Port::ImGuiRelay {

/// Present thread, after ImGui::Render: copies the frame and answers ImGui's texture requests, as
/// its renderer backend.
void Capture(ImDrawData& draw_data);

/// Any thread: the RGBA8 pixels of a texture a layer decodes itself, width * height of them.
void KeepPixels(const ImGui::Texture* texture, const void* pixels, u32 width, u32 height);

/// Any thread: the layer's texture is gone.
void Forget(const ImGui::Texture* texture);

/// Main thread, for the ImGui backend: a mouse event of the window with the mouse in the
/// canvas's coordinates, in copy. Other events come back as they are.
const SDL_Event* ForImGui(const SDL_Event* event, SDL_Event& copy);

/// Any thread: a pixel of the window, x and y, in the canvas's coordinates. False until the canvas
/// shows.
bool ToCanvas(float& x, float& y);

/// ImGui's frame, as it hides the idle cursor: when the mouse is over the window, puts it back
/// where it is there to show the change, and returns true.
bool WarpBack();

/// Render thread, after Textures::Start.
bool Start(const Device& device, Memory& memory);

/// Render thread, after the device is lost and before Start runs again on a new one: drops the
/// pipeline, images and buffers of the lost device unmade, with the texture handles Start hands
/// out again. Update then uploads the textures from their pixels and gives them their handles.
void DeviceGone();

/// Render thread: the pipeline for the window's format. hdr_white is 0 for an SDR window, else the
/// HDR window's paper white in units of 10000 nits.
bool Resize(vk::Format window_format, float hdr_white);

/// Render thread, before the frame's last rendering: uploads the textures the latest ImGui frame
/// samples, and its vertices. Frames up to completed are done on the GPU.
void Update(vk::CommandBuffer cmd, u64 frame, u64 completed);

/// Render thread, inside the frame's last rendering, over the picture.
void Record(vk::CommandBuffer cmd, vk::Extent2D extent);

} // namespace Gr2Port::ImGuiRelay
