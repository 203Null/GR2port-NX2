// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>

#include "common/logging/log.h"
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/point_lights.h"
#include "graphics/gr2port/scene.h"
#include "graphics/gr2port/shaders/fullscreen_vert.h"
#include "graphics/gr2port/shaders/shadow_trace_frag.h"
#include "graphics/gr2port/shadow_trace.h"

namespace Gr2Port::ShadowTrace {

namespace {

// The program exports two half floats; the light pass reads the first.
#ifdef GR2_HORIZON_NATIVE
// Use the half-float attachment layout already used by the other Horizon scene targets.
constexpr vk::Format Format = vk::Format::eR16G16B16A16Sfloat;
#else
constexpr vk::Format Format = vk::Format::eR16G16Sfloat;
#endif

struct Push {
    u64 constants;
    u64 point_lights;
    u64 light_grid;
};

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
vk::Sampler g_sampler;
vk::DescriptorSetLayout g_layout;
vk::DescriptorPool g_pool;
vk::DescriptorSet g_set;
Pipeline g_pipeline;
Image g_image;
// The image holds no shadow until the first trace.
bool g_cleared = false;

} // namespace

bool Start(const Device& device, Memory& memory) {
    g_device = &device;
    g_memory = &memory;
    const auto& dl = device.dispatch;
    const vk::SamplerCreateInfo sampler_info{
        .magFilter = vk::Filter::eNearest,
        .minFilter = vk::Filter::eNearest,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
    };
    g_sampler = device.device.createSampler(sampler_info, nullptr, dl).value;
    const vk::DescriptorSetLayoutBinding binding{0, vk::DescriptorType::eCombinedImageSampler, 1,
                                                 vk::ShaderStageFlagBits::eFragment, &g_sampler};
    g_layout = CreateSetLayout(device, std::span{&binding, 1});
    const vk::DescriptorPoolSize size{vk::DescriptorType::eCombinedImageSampler, 1};
    g_pool = device.device
                 .createDescriptorPool({.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size},
                                       nullptr, dl)
                 .value;
    if (!g_sampler || !g_layout || !g_pool) {
        return false;
    }
    const auto [result, sets] = device.device.allocateDescriptorSets(
        {.descriptorPool = g_pool, .descriptorSetCount = 1, .pSetLayouts = &g_layout}, dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_set = sets[0];
    const std::array set_layouts{g_layout};
    g_pipeline = CreateGraphicsPipeline(device, {
                                                    .vertex = FULLSCREEN_VERT,
                                                    .fragment = SHADOW_TRACE_FRAG,
                                                    .color = Format,
                                                    .push_constant_bytes = sizeof(Push),
                                                    .set_layouts = set_layouts,
                                                });
    return static_cast<bool>(g_pipeline.pipeline);
}

void DeviceGone() {
    g_image = {};
}

bool Resize(vk::Extent2D extent, vk::ImageView depth) {
    g_memory->Destroy(g_image);
    g_image = g_memory->CreateImage(Format, extent,
                                    vk::ImageUsageFlagBits::eColorAttachment |
                                        vk::ImageUsageFlagBits::eSampled |
                                        vk::ImageUsageFlagBits::eTransferDst,
                                    vk::ImageAspectFlagBits::eColor);
    if (!g_image.image) {
        return false;
    }
#ifdef GR2_HORIZON_NATIVE
    LOG_INFO(Render_Vulkan, "GR2port Horizon: shadow image view ready; updating depth descriptor");
#endif
    g_cleared = false;
    const vk::DescriptorImageInfo depth_info{
        .imageView = depth,
        .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
    };
    const vk::WriteDescriptorSet write{
        .dstSet = g_set,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .pImageInfo = &depth_info,
    };
    g_device->device.updateDescriptorSets(write, {}, g_device->dispatch);
    return true;
}

vk::ImageView View() {
    return g_image.view;
}

void Record(vk::CommandBuffer cmd, u64 address, bool traced) {
    const auto& dl = g_device->dispatch;
    constexpr auto Readers = vk::PipelineStageFlagBits2::eFragmentShader;
    constexpr auto Read = vk::AccessFlagBits2::eShaderSampledRead;
    if (!g_cleared) {
        g_cleared = true;
        ImageBarrier(*g_device, cmd, g_image.image, vk::ImageLayout::eUndefined,
                     vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eNone,
                     vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eClear,
                     vk::AccessFlagBits2::eTransferWrite);
        cmd.clearColorImage(g_image.image, vk::ImageLayout::eTransferDstOptimal,
                            vk::ClearColorValue{.float32 = std::array<float, 4>{}},
                            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
                            dl);
        ImageBarrier(*g_device, cmd, g_image.image, vk::ImageLayout::eTransferDstOptimal,
                     vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eClear,
                     vk::AccessFlagBits2::eTransferWrite, Readers, Read);
    }
    if (!traced) {
        return;
    }
    // The last frame's light pass read the image.
    ImageBarrier(*g_device, cmd, g_image.image, vk::ImageLayout::eShaderReadOnlyOptimal,
                 vk::ImageLayout::eColorAttachmentOptimal, Readers, vk::AccessFlagBits2::eNone,
                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                 vk::AccessFlagBits2::eColorAttachmentWrite);
    const vk::RenderingAttachmentInfo color{
        .imageView = g_image.view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eDontCare,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    cmd.beginRendering({.renderArea = {{0, 0}, g_image.extent},
                        .layerCount = 1,
                        .colorAttachmentCount = 1,
                        .pColorAttachments = &color},
                       dl);
    cmd.setViewport(0,
                    vk::Viewport{.width = static_cast<float>(g_image.extent.width),
                                 .height = static_cast<float>(g_image.extent.height),
                                 .maxDepth = 1.0f},
                    dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, g_image.extent}, dl);
    const Push push{
        .constants = address + Scene::ShadowTraceOffset,
        .point_lights = address + Scene::PointLightsOffset,
        .light_grid = PointLights::GridAddress(),
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_pipeline.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_pipeline.layout, 0, g_set, {}, dl);
    cmd.pushConstants(g_pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(push),
                      &push, dl);
    cmd.draw(3, 1, 0, 0, dl);
    cmd.endRendering(dl);
    ImageBarrier(*g_device, cmd, g_image.image, vk::ImageLayout::eColorAttachmentOptimal,
                 vk::ImageLayout::eShaderReadOnlyOptimal,
                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                 vk::AccessFlagBits2::eColorAttachmentWrite, Readers, Read);
}

} // namespace Gr2Port::ShadowTrace
