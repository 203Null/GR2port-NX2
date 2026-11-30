// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <cmath>

#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/sgsr2.h"
#include "graphics/gr2port/shaders/fullscreen_vert.h"
#include "graphics/gr2port/shaders/sgsr2_activate_frag.h"
#include "graphics/gr2port/shaders/sgsr2_convert_frag.h"
#include "graphics/gr2port/shaders/sgsr2_upscale_frag.h"
#include "graphics/gr2port/shaders/sgsr2_upscale_srgb_frag.h"

namespace Gr2Port::Sgsr2 {

namespace {

// The constants of shaders/sgsr2_params.glsl.
struct Params {
    std::array<u32, 2> render_size;
    std::array<u32, 2> display_size;
    std::array<float, 2> render_size_rcp;
    std::array<float, 2> display_size_rcp;
    std::array<float, 2> jitter;
    float pre_exposure;
    float camera_fov_angle_hor;
    u32 reset;
};

constexpr auto Compute = vk::PipelineStageFlagBits2::eComputeShader;
constexpr auto Fragment = vk::PipelineStageFlagBits2::eFragmentShader;
constexpr auto Targets = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
constexpr auto Reads = vk::AccessFlagBits2::eShaderSampledRead;
constexpr auto Writes = vk::AccessFlagBits2::eShaderStorageWrite;
constexpr auto TargetWrites = vk::AccessFlagBits2::eColorAttachmentWrite;

constexpr vk::Format YCoCgFormat = vk::Format::eR32Uint;
constexpr vk::Format MotionFormat = vk::Format::eR16G16B16A16Sfloat;
constexpr vk::Format LumaFormat = vk::Format::eR32Uint;
constexpr vk::Format HistoryFormat = vk::Format::eR16G16B16A16Sfloat;

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
vk::Sampler g_nearest;
vk::Sampler g_linear;
// Each pass is a draw over its two targets, which reads three images, as push descriptors.
vk::DescriptorSetLayout g_set_layout;
Pipeline g_convert;
Pipeline g_activate;
// The upscale draws the history to its first target and the colour to its second: an
// R16G16B16A16_SFLOAT image, or with srgb the picture's R8G8B8A8_UNORM image.
Pipeline g_upscale;
Pipeline g_upscale_srgb;
// At the render size: the colour in YCoCg, the motion with the depth and the alpha mask, then
// with the depth clip; the luma history of this frame and the last, by turns. At the output size:
// the history of this frame and the last, by turns.
Image g_ycocg;
Image g_motion_depth;
Image g_motion_clip;
std::array<Image, 2> g_luma;
std::array<Image, 2> g_history;
// The turn this frame writes, and whether the images still hold nothing.
u32 g_turn = 0;
bool g_fresh = true;

// Waits for the src stages' accesses before the dst stages' accesses.
void Barrier(vk::CommandBuffer cmd, vk::PipelineStageFlags2 src_stages, vk::AccessFlags2 src_access,
             vk::PipelineStageFlags2 dst_stages, vk::AccessFlags2 dst_access) {
    const vk::MemoryBarrier2 barrier{
        .srcStageMask = src_stages,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stages,
        .dstAccessMask = dst_access,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &barrier},
                         g_device->dispatch);
}

Pipeline MakePass(const Device& device, std::span<const u32> code,
                  const std::array<vk::Format, 2>& targets) {
    const std::array set_layouts{g_set_layout};
    return CreateGraphicsPipeline(device, {
                                              .vertex = FULLSCREEN_VERT,
                                              .fragment = code,
                                              .colors = targets,
                                              .push_constant_bytes = sizeof(Params),
                                              .set_layouts = set_layouts,
                                          });
}

// A pass over its targets, in the general layout, which reads the images of reads.
void Pass(vk::CommandBuffer cmd, const Pipeline& pipeline, const Params& params,
          const std::array<vk::DescriptorImageInfo, 3>& reads,
          const std::array<vk::ImageView, 2>& targets, vk::Extent2D extent) {
    const auto& dl = g_device->dispatch;
    std::array<vk::RenderingAttachmentInfo, 2> attachments;
    for (u32 t = 0; t < 2; t++) {
        attachments[t] = {.imageView = targets[t],
                          .imageLayout = vk::ImageLayout::eGeneral,
                          .loadOp = vk::AttachmentLoadOp::eDontCare,
                          .storeOp = vk::AttachmentStoreOp::eStore};
    }
    cmd.beginRendering({.renderArea = {{0, 0}, extent},
                        .layerCount = 1,
                        .colorAttachmentCount = static_cast<u32>(attachments.size()),
                        .pColorAttachments = attachments.data()},
                       dl);
    cmd.setViewport(0,
                    vk::Viewport{.width = static_cast<float>(extent.width),
                                 .height = static_cast<float>(extent.height),
                                 .maxDepth = 1.0f},
                    dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, extent}, dl);
    std::array<vk::WriteDescriptorSet, 3> descriptors;
    for (u32 b = 0; b < 3; b++) {
        descriptors[b] = {.dstBinding = b,
                          .descriptorCount = 1,
                          .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                          .pImageInfo = &reads[b]};
    }
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.pipeline, dl);
    cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eGraphics, pipeline.layout, 0, descriptors, dl);
    cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(params),
                      &params, dl);
    cmd.draw(3, 1, 0, 0, dl);
    cmd.endRendering(dl);
}

} // namespace

bool Start(const Device& device, Memory& memory) {
    g_device = &device;
    g_memory = &memory;
    const auto& dl = device.dispatch;
    vk::SamplerCreateInfo sampler_info{
        .magFilter = vk::Filter::eNearest,
        .minFilter = vk::Filter::eNearest,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
    };
    g_nearest = device.device.createSampler(sampler_info, nullptr, dl).value;
    sampler_info.magFilter = vk::Filter::eLinear;
    sampler_info.minFilter = vk::Filter::eLinear;
    g_linear = device.device.createSampler(sampler_info, nullptr, dl).value;
    const std::array<vk::DescriptorSetLayoutBinding, 3> bindings{{
        {0, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
        {1, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
        {2, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
    }};
    g_set_layout = device.device
                       .createDescriptorSetLayout(
                           {.flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
                            .bindingCount = static_cast<u32>(bindings.size()),
                            .pBindings = bindings.data()},
                           nullptr, dl)
                       .value;
    if (!g_nearest || !g_linear || !g_set_layout) {
        return false;
    }
    g_convert = MakePass(device, SGSR2_CONVERT_FRAG, {YCoCgFormat, MotionFormat});
    g_activate = MakePass(device, SGSR2_ACTIVATE_FRAG, {MotionFormat, LumaFormat});
    g_upscale = MakePass(device, SGSR2_UPSCALE_FRAG, {HistoryFormat, HistoryFormat});
    g_upscale_srgb =
        MakePass(device, SGSR2_UPSCALE_SRGB_FRAG, {HistoryFormat, vk::Format::eR8G8B8A8Unorm});
    return g_convert.pipeline && g_activate.pipeline && g_upscale.pipeline &&
           g_upscale_srgb.pipeline;
}

void Stop() {
    if (g_device == nullptr) {
        return;
    }
    Free();
    const auto& dl = g_device->dispatch;
    for (Pipeline* pipeline : {&g_convert, &g_activate, &g_upscale, &g_upscale_srgb}) {
        DestroyPipeline(*g_device, *pipeline);
    }
    g_device->device.destroyDescriptorSetLayout(g_set_layout, nullptr, dl);
    g_device->device.destroySampler(g_nearest, nullptr, dl);
    g_device->device.destroySampler(g_linear, nullptr, dl);
    g_set_layout = nullptr;
    g_nearest = nullptr;
    g_linear = nullptr;
}

void Free() {
    if (g_memory == nullptr) {
        return;
    }
    for (Image* image : {&g_ycocg, &g_motion_depth, &g_motion_clip, &g_luma[0], &g_luma[1],
                         &g_history[0], &g_history[1]}) {
        g_memory->Destroy(*image);
    }
}

bool Make(vk::Extent2D render, vk::Extent2D output) {
    Free();
    constexpr auto Usage = vk::ImageUsageFlagBits::eColorAttachment |
                           vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
    constexpr auto Color = vk::ImageAspectFlagBits::eColor;
    g_ycocg = g_memory->CreateImage(YCoCgFormat, render, Usage, Color);
    g_motion_depth = g_memory->CreateImage(MotionFormat, render, Usage, Color);
    g_motion_clip = g_memory->CreateImage(MotionFormat, render, Usage, Color);
    for (u32 turn = 0; turn < 2; turn++) {
        g_luma[turn] = g_memory->CreateImage(LumaFormat, render, Usage, Color);
        g_history[turn] = g_memory->CreateImage(HistoryFormat, output, Usage, Color);
    }
    g_fresh = true;
    return Ready();
}

bool Ready() {
    return g_ycocg.image && g_motion_depth.image && g_motion_clip.image && g_luma[0].image &&
           g_luma[1].image && g_history[0].image && g_history[1].image;
}

void Record(vk::CommandBuffer cmd, const Frame& frame) {
    const auto& dl = g_device->dispatch;
    constexpr auto Clear = vk::PipelineStageFlagBits2::eClear;
    constexpr auto Cleared = vk::AccessFlagBits2::eTransferWrite;
    const bool reset = frame.reset || g_fresh;
    if (reset) {
        // The histories start empty: a reset frame takes none of their colour, but a NaN in them
        // would still reach the picture.
        for (Image* image : {&g_ycocg, &g_motion_depth, &g_motion_clip, &g_luma[0], &g_luma[1],
                             &g_history[0], &g_history[1]}) {
            ImageBarrier(*g_device, cmd, image->image, vk::ImageLayout::eUndefined,
                         vk::ImageLayout::eGeneral, Fragment | Targets, Reads | TargetWrites, Clear,
                         Cleared);
        }
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        for (Image* image : {&g_luma[0], &g_luma[1], &g_history[0], &g_history[1]}) {
            cmd.clearColorImage(image->image, vk::ImageLayout::eGeneral, vk::ClearColorValue{},
                                range, dl);
        }
        g_fresh = false;
    }
    // The inputs, which compute shaders were made ready to read, and the clears come before the
    // passes; the last frame's passes read what this frame's draw over.
    Barrier(cmd, Compute | Fragment | Targets | Clear, Writes | TargetWrites | Cleared,
            Fragment | Targets, Reads | TargetWrites);
    const u32 last = g_turn;
    g_turn ^= 1;
    const float width = static_cast<float>(frame.render.width);
    const float height = static_cast<float>(frame.render.height);
    const Params params{
        .render_size = {frame.render.width, frame.render.height},
        .display_size = {frame.output_extent.width, frame.output_extent.height},
        .render_size_rcp = {1.0f / width, 1.0f / height},
        .display_size_rcp = {1.0f / static_cast<float>(frame.output_extent.width),
                             1.0f / static_cast<float>(frame.output_extent.height)},
        .jitter = {frame.jitter.x, frame.jitter.y},
        .pre_exposure = 1.0f,
        .camera_fov_angle_hor = std::tan(0.5f * frame.vertical_fov) * width / height,
        .reset = reset ? 1u : 0u,
    };
    constexpr auto Read = vk::ImageLayout::eShaderReadOnlyOptimal;
    constexpr auto General = vk::ImageLayout::eGeneral;
    Pass(cmd, g_convert, params,
         {{{g_nearest, frame.depth, Read},
           {g_nearest, frame.velocity, General},
           {g_nearest, frame.color, Read}}},
         {g_ycocg.view, g_motion_depth.view}, frame.render);
    Barrier(cmd, Targets, TargetWrites, Fragment, Reads);
    Pass(cmd, g_activate, params,
         {{{g_nearest, g_luma[last].view, General},
           {g_nearest, g_motion_depth.view, General},
           {g_nearest, g_ycocg.view, General}}},
         {g_motion_clip.view, g_luma[g_turn].view}, frame.render);
    Barrier(cmd, Targets, TargetWrites, Fragment, Reads);
    Pass(cmd, frame.srgb ? g_upscale_srgb : g_upscale, params,
         {{{g_linear, g_history[last].view, General},
           {g_linear, g_motion_clip.view, General},
           {g_nearest, g_ycocg.view, General}}},
         {g_history[g_turn].view, frame.output}, frame.output_extent);
    // The caller's compute shaders and the picture read the output.
    Barrier(cmd, Targets, TargetWrites, Compute | Fragment, Reads | Writes);
}

} // namespace Gr2Port::Sgsr2
