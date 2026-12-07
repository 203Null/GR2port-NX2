// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cmath>

#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/sgsr2_2pass.h"
#include "graphics/gr2port/shaders/fullscreen_vert.h"
#include "graphics/gr2port/shaders/sgsr2_2pass_convert_frag.h"
#include "graphics/gr2port/shaders/sgsr2_2pass_upscale_frag.h"
#include "graphics/gr2port/shaders/sgsr2_2pass_upscale_srgb_frag.h"

namespace Gr2Port::Sgsr2TwoPass {

namespace {

// Must match shaders/sgsr2_2pass_params.glsl.
struct Params {
    std::array<u32, 2> render_size;
    std::array<u32, 2> display_size;
    std::array<float, 2> render_size_rcp;
    std::array<float, 2> display_size_rcp;
    std::array<float, 2> jitter_offset;
    std::array<float, 2> scale_ratio;
    float camera_fov_angle_hor;
    float min_lerp_contribution;
    u32 same_camera;
    u32 reset;
};
static_assert(sizeof(Params) == 64);

constexpr auto Compute = vk::PipelineStageFlagBits2::eComputeShader;
constexpr auto Fragment = vk::PipelineStageFlagBits2::eFragmentShader;
constexpr auto Targets = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
constexpr auto Reads = vk::AccessFlagBits2::eShaderSampledRead;
constexpr auto Writes = vk::AccessFlagBits2::eShaderStorageWrite;
constexpr auto TargetWrites = vk::AccessFlagBits2::eColorAttachmentWrite;

constexpr vk::Format MotionClipFormat = vk::Format::eR16G16B16A16Sfloat;
constexpr vk::Format HistoryFormat = vk::Format::eR16G16B16A16Sfloat;

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
vk::Sampler g_nearest;
vk::Sampler g_linear;
vk::DescriptorSetLayout g_convert_layout;
vk::DescriptorSetLayout g_upscale_layout;
Pipeline g_convert;
Pipeline g_upscale;
Pipeline g_upscale_srgb;

// Dedicated 2-pass buffers: no YCoCg or Luma history buffers allocated.
Image g_motion_clip;
std::array<Image, 2> g_history;
u32 g_turn = 0;
bool g_fresh = true;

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

vk::DescriptorSetLayout MakePushLayout(u32 binding_count) {
    std::array<vk::DescriptorSetLayoutBinding, 3> bindings;
    for (u32 i = 0; i < binding_count; ++i) {
        bindings[i] = {i, vk::DescriptorType::eCombinedImageSampler, 1,
                       vk::ShaderStageFlagBits::eFragment};
    }
    return g_device->device
        .createDescriptorSetLayout(
            {.flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
             .bindingCount = binding_count,
             .pBindings = bindings.data()},
            nullptr, g_device->dispatch)
        .value;
}

template <size_t N>
Pipeline MakePass(const Device& device, vk::DescriptorSetLayout set_layout,
                  std::span<const u32> code, const std::array<vk::Format, N>& targets) {
    const std::array set_layouts{set_layout};
    return CreateGraphicsPipeline(device, {
                                              .vertex = FULLSCREEN_VERT,
                                              .fragment = code,
                                              .colors = targets,
                                              .push_constant_bytes = sizeof(Params),
                                              .set_layouts = set_layouts,
                                          });
}

template <size_t ReadCount, size_t TargetCount>
void Pass(vk::CommandBuffer cmd, const Pipeline& pipeline, const Params& params,
          const std::array<vk::DescriptorImageInfo, ReadCount>& reads,
          const std::array<vk::ImageView, TargetCount>& targets, vk::Extent2D extent) {
    const auto& dl = g_device->dispatch;
    std::array<vk::RenderingAttachmentInfo, TargetCount> attachments;
    for (u32 t = 0; t < TargetCount; ++t) {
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
    std::array<vk::WriteDescriptorSet, ReadCount> descriptors;
    for (u32 b = 0; b < ReadCount; ++b) {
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
    g_convert_layout = MakePushLayout(2);
    g_upscale_layout = MakePushLayout(3);
    if (!g_nearest || !g_linear || !g_convert_layout || !g_upscale_layout) {
        return false;
    }
    g_convert = MakePass<1>(device, g_convert_layout, SGSR2_2PASS_CONVERT_FRAG, {MotionClipFormat});
    g_upscale = MakePass<2>(device, g_upscale_layout, SGSR2_2PASS_UPSCALE_FRAG,
                            {HistoryFormat, HistoryFormat});
    g_upscale_srgb = MakePass<2>(device, g_upscale_layout, SGSR2_2PASS_UPSCALE_SRGB_FRAG,
                                 {HistoryFormat, vk::Format::eR8G8B8A8Unorm});
    return g_convert.pipeline && g_upscale.pipeline && g_upscale_srgb.pipeline;
}

void Stop() {
    if (g_device == nullptr) {
        return;
    }
    Free();
    const auto& dl = g_device->dispatch;
    for (Pipeline* pipeline : {&g_convert, &g_upscale, &g_upscale_srgb}) {
        DestroyPipeline(*g_device, *pipeline);
    }
    if (g_convert_layout) {
        g_device->device.destroyDescriptorSetLayout(g_convert_layout, nullptr, dl);
        g_convert_layout = nullptr;
    }
    if (g_upscale_layout) {
        g_device->device.destroyDescriptorSetLayout(g_upscale_layout, nullptr, dl);
        g_upscale_layout = nullptr;
    }
    if (g_nearest) {
        g_device->device.destroySampler(g_nearest, nullptr, dl);
        g_nearest = nullptr;
    }
    if (g_linear) {
        g_device->device.destroySampler(g_linear, nullptr, dl);
        g_linear = nullptr;
    }
}

void Free() {
    if (g_memory == nullptr) {
        return;
    }
    for (Image* image : {&g_motion_clip, &g_history[0], &g_history[1]}) {
        g_memory->Destroy(*image);
    }
}

bool Make(vk::Extent2D render, vk::Extent2D output) {
    Free();
    constexpr auto Usage = vk::ImageUsageFlagBits::eColorAttachment |
                           vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
    constexpr auto Color = vk::ImageAspectFlagBits::eColor;
    g_motion_clip = g_memory->CreateImage(MotionClipFormat, render, Usage, Color);
    for (u32 turn = 0; turn < 2; ++turn) {
        g_history[turn] = g_memory->CreateImage(HistoryFormat, output, Usage, Color);
    }
    g_fresh = true;
    return Ready();
}

bool Ready() {
    return g_motion_clip.image && g_history[0].image && g_history[1].image;
}

void Record(vk::CommandBuffer cmd, const Frame& frame) {
    const auto& dl = g_device->dispatch;
    constexpr auto Clear = vk::PipelineStageFlagBits2::eClear;
    constexpr auto Cleared = vk::AccessFlagBits2::eTransferWrite;
    const bool reset = frame.reset || g_fresh;
    if (reset) {
        for (Image* image : {&g_motion_clip, &g_history[0], &g_history[1]}) {
            ImageBarrier(*g_device, cmd, image->image, vk::ImageLayout::eUndefined,
                         vk::ImageLayout::eGeneral, Fragment | Targets, Reads | TargetWrites, Clear,
                         Cleared);
        }
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        for (Image* image : {&g_history[0], &g_history[1]}) {
            cmd.clearColorImage(image->image, vk::ImageLayout::eGeneral, vk::ClearColorValue{},
                                range, dl);
        }
        g_fresh = false;
    }
    Barrier(cmd, Compute | Fragment | Targets | Clear, Writes | TargetWrites | Cleared,
            Fragment | Targets, Reads | TargetWrites);
    const u32 last = g_turn;
    g_turn ^= 1;
    const float rw = static_cast<float>(frame.render.width);
    const float rh = static_cast<float>(frame.render.height);
    const float dw = static_cast<float>(frame.output_extent.width);
    const float dh = static_cast<float>(frame.output_extent.height);
    const float scale_x = dw / rw;
    const float scale_y = dh / rh;
    const float area_cube = std::pow(scale_x * scale_y, 3.0f);
    const float min_lerp = (!reset && frame.same_camera && frame.same_camera_frames >= 2u)
                               ? std::min(0.3f, 0.05f * static_cast<float>(frame.same_camera_frames))
                               : 0.0f;
    const Params params{
        .render_size = {frame.render.width, frame.render.height},
        .display_size = {frame.output_extent.width, frame.output_extent.height},
        .render_size_rcp = {1.0f / rw, 1.0f / rh},
        .display_size_rcp = {1.0f / dw, 1.0f / dh},
        .jitter_offset = {frame.jitter.x, frame.jitter.y},
        .scale_ratio = {std::min(scale_x, 1.99f), std::min(20.0f, area_cube)},
        .camera_fov_angle_hor = std::tan(0.5f * frame.vertical_fov) * rw / rh,
        .min_lerp_contribution = min_lerp,
        .same_camera = (!reset && frame.same_camera) ? 1u : 0u,
        .reset = reset ? 1u : 0u,
    };
    constexpr auto Read = vk::ImageLayout::eShaderReadOnlyOptimal;
    constexpr auto General = vk::ImageLayout::eGeneral;
    Pass<2, 1>(cmd, g_convert, params,
               {{{g_nearest, frame.depth, Read}, {g_nearest, frame.velocity, General}}},
               {g_motion_clip.view}, frame.render);
    Barrier(cmd, Targets, TargetWrites, Fragment, Reads);
    Pass<3, 2>(cmd, frame.srgb ? g_upscale_srgb : g_upscale, params,
               {{{g_linear, g_history[last].view, General},
                 {g_linear, g_motion_clip.view, General},
                 {g_nearest, frame.color, Read}}},
               {g_history[g_turn].view, frame.output}, frame.output_extent);
    Barrier(cmd, Targets, TargetWrites, Compute | Fragment, Reads | Writes);
}

} // namespace Gr2Port::Sgsr2TwoPass
