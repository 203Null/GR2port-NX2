// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>
#include <vector>

#include "graphics/gr2port/device.h"
#include "graphics/gr2port/settings.h"

namespace Gr2Port {
class Memory;
}

// The temporal upscaler that the Graphics settings choose in place of the game's antialiasing, on
// the render thread. With one running, the scene draws at the render size, each frame's scene
// draws move by a sub-pixel jitter, and the upscaler turns the toned colour, the depth and the
// velocity into the picture at the output size.
namespace Gr2Port::Upscaler {

/// Sub-pixel offset of the frame's scene draws, in render pixels: +x right, +y down.
struct Offset {
    float x = 0.0f;
    float y = 0.0f;
};

/// While the instance's extensions are chosen: with DLSS chosen, appends the instance extensions
/// NGX needs for DLSS; with XeSS chosen, loads XeSS and appends the instance extensions it needs on
/// Vulkan api_version.
void ExtendInstance(std::vector<const char*>& extensions, u32 api_version,
                    const vk::detail::DispatchLoaderDynamic& dispatch);

/// Right before the device is made from info: enables the features and extensions the chosen
/// upscaler and frame generation need that gpu supports. features chains vk11, vk12 and vk13.
void ExtendDevice(vk::Instance instance, vk::PhysicalDevice gpu,
                  const vk::detail::DispatchLoaderDynamic& dispatch, vk::DeviceCreateInfo& info,
                  vk::PhysicalDeviceFeatures2& features, vk::PhysicalDeviceVulkan11Features& vk11,
                  vk::PhysicalDeviceVulkan12Features& vk12,
                  vk::PhysicalDeviceVulkan13Features& vk13);

/// Whether ExtendDevice enabled derivatives in compute shaders, which FSR 4 Lite and FSR 3.1.6's
/// frame generation take.
bool ComputeDerivatives();

/// Right after the device and its dispatch are made: with DLSS chosen, starts NGX on the device.
void OnDeviceCreated(Device& device);

/// After the device is made, before the textures start: checks that the device runs the chosen
/// upscaler, else the game's antialiasing runs, and makes its context for picture, the size the
/// game will name, so every pipeline and DLSS's feature are made before the game starts.
bool Start(const Device& device, Memory& memory, vk::Extent2D picture);

/// With the GPU idle: frees the context and the images.
void Stop();

/// Render thread, after the device is lost and before Start runs again on a new one: frees the
/// lost device's context and images as Stop does. DLSS and XeSS stay off from here on.
void DeviceGone();

/// Whether an upscaler runs on the frame.
bool Active();

/// Currently active upscaler (matches RequestedUpscaler unless fallback occurred).
Settings::Upscaler ActiveUpscaler();

/// Upscaler requested by Settings / debug commands.
Settings::Upscaler RequestedUpscaler();

/// Canonical key strings (matching settings/wifi-debug names) for active and requested upscalers.
const char* ActiveKey();
const char* RequestedKey();

/// Non-empty diagnostic reason when the requested upscaler could not run and fell back.
const std::string& FallbackReason();

/// Whether the active upscaler is spatial (allows game Native TAA before upscaling).
bool IsSpatial();

/// Whether the active upscaler is temporal (replaces game Native TAA).
bool IsTemporal();

/// Whether the active upscaler consumes temporal velocity buffers.
bool NeedsVelocity();

/// Any thread: the scene's size for a picture of output.
vk::Extent2D RenderExtent(vk::Extent2D output);

/// The mip level bias of the scene's material samplers: log2 of the render width over the output
/// width minus one, or 0 without an upscaler.
float LodBias();

/// With the GPU idle and the queue the renderer's: keeps the context for the same sizes, else makes
/// it and the output image; then runs DLSS's start-up commands. When the context cannot be made,
/// the game's antialiasing runs and RenderExtent gives output. False when the output image is not
/// made.
bool Resize(vk::Extent2D render, vk::Extent2D output);

/// With the GPU idle, after Resize: the scene's depth and velocity at the render size.
void SetInputs(vk::Image depth, vk::ImageView depth_view, vk::Image velocity,
               vk::ImageView velocity_view);

/// With the GPU idle, after SetInputs: the toned colour the upscaler reads, at the render size.
void SetColor(vk::Image toned, vk::ImageView view, vk::Format format);

/// At the start of each frame of the world's passes, which upscale even when the scene draws
/// nothing: the renderer's frames up to frame - frames_in_flight have finished on the GPU.
void SetFrame(u64 frame, u32 frames_in_flight);

/// At the start of a frame that draws the scene, after SetFrame: picks the frame's jitter.
/// packet is the frame's scene packet, which gives the camera.
void BeginFrame(const u8* packet);

/// The jitter of the frame's scene draws; zero without an upscaler.
Offset Jitter();

/// The camera's terms and the time since the last frame that BeginFrame took, with or without an
/// upscaler. cut is set when the camera cut or the frames had a gap.
struct View {
    float near_plane;
    float far_plane;
    float fov;
    float frame_ms;
    bool cut;
};
View FrameView();

/// A viewport of the scene at extent, y at the bottom and height negative, moved by the frame's
/// jitter when jittered is set.
vk::Viewport SceneViewport(vk::Extent2D extent, bool jittered = true);

/// Outside rendering, after the tonemap: upscales the toned colour, in the shader read layout,
/// into the output image, which compute shaders then read in the general layout. The depth is in
/// the depth read layout and the velocity in the general layout. picture is an R8G8B8A8_UNORM
/// image at the output size in the general layout, made writable by a compute barrier; true when
/// the upscaler wrote the picture's sRGB there instead. color_override substitutes a pre-AA
/// image view (at render extent, in ShaderReadOnlyOptimal) for spatial upscalers.
bool Record(vk::CommandBuffer cmd, vk::Image picture, vk::ImageView picture_view,
            vk::ImageView color_override = {});

/// Updates the spatial sharpening strength in [0.0, 1.0].
void SetSharpening(float strength);

/// With the GPU idle, as the settings change: whether the picture is sharpened after the upscale.
/// True when the scene's images must be made again for it.
bool SetSharpened(bool sharpened);

vk::ImageView OutputView();

} // namespace Gr2Port::Upscaler
