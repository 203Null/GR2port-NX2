// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <span>
#include <vector>

#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/motion_blur.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/scene.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/shaders/motion_blur_compress_comp.h"
#include "graphics/gr2port/shaders/motion_blur_copy_frag.h"
#include "graphics/gr2port/shaders/motion_blur_frag.h"
#include "graphics/gr2port/shaders/motion_blur_neighbor_comp.h"
#include "graphics/gr2port/shaders/motion_blur_tile_comp.h"
#include "graphics/gr2port/shaders/motion_blur_tiles_vert.h"
#include "graphics/gr2port/shaders/motion_blur_vert.h"
#include "graphics/gr2port/upscaler.h"

namespace Gr2Port::MotionBlur {

namespace {

constexpr vk::Format WorkFormat = vk::Format::eR16G16B16A16Sfloat;
// The game's tiles, and the compression's group of 16 by 16 pixels.
constexpr vk::Extent2D Tiles{64, 60};
constexpr u32 GroupPixels = 16;
constexpr u64 TileConstantsOffset = 32;

constexpr auto Sampled = vk::DescriptorType::eSampledImage;
constexpr auto Combined = vk::DescriptorType::eCombinedImageSampler;
constexpr auto Storage = vk::DescriptorType::eStorageImage;
constexpr auto SamplerType = vk::DescriptorType::eSampler;

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
vk::Format g_scene_format;
vk::Sampler g_point;
vk::Sampler g_linear;
vk::DescriptorSetLayout g_compress_layout;
vk::DescriptorSetLayout g_max_layout;
vk::DescriptorSetLayout g_blur_layout;
vk::DescriptorPool g_pool;
vk::DescriptorSet g_compress_set;
vk::DescriptorSet g_tile_set;
vk::DescriptorSet g_neighbor_set;
// The reconstruction from the scene into the second image, and back.
std::array<vk::DescriptorSet, 2> g_blur_sets;
// Motion blur Low's reconstruction, which reads the motion in place of the compressed image.
vk::DescriptorSet g_low_set;
Pipeline g_compress;
Pipeline g_tile;
Pipeline g_neighbor;
// The reconstruction, and motion blur Low's with its copy back into the scene.
Pipeline g_blur;
Pipeline g_blur_low;
Pipeline g_copy;
Image g_compressed;
Image g_tile_max;
Image g_neighbor_max;
Image g_second;
vk::Image g_scene;
vk::ImageView g_scene_view;
// Motion blur Low: one reconstruction, its taps twice as far apart, over the tiles that move
// only, into the second image; those tiles then go back into the scene. An upscaler picks it too.
bool g_low = false;
bool g_enabled = true;

// The SPIR-V code with its boolean specialization constant id made true by default, or none when
// the code has no such constant.
std::vector<u32> WithConstantTrue(std::span<const u32> code, u32 id) {
    constexpr size_t HeaderWords = 5;
    constexpr u32 OpDecorate = 71;
    constexpr u32 DecorationSpecId = 1;
    constexpr u32 OpSpecConstantTrue = 48;
    constexpr u32 OpSpecConstantFalse = 49;
    std::vector<u32> words(code.begin(), code.end());
    u32 constant = 0;
    for (size_t i = HeaderWords; i < words.size();) {
        const u32 count = words[i] >> 16;
        const u32 opcode = words[i] & 0xffffu;
        if (count == 0 || i + count > words.size()) {
            break;
        }
        if (opcode == OpDecorate && count == 4 && words[i + 2] == DecorationSpecId &&
            words[i + 3] == id) {
            constant = words[i + 1];
        } else if (opcode == OpSpecConstantFalse && count == 3 && constant != 0 &&
                   words[i + 2] == constant) {
            words[i] = (count << 16) | OpSpecConstantTrue;
            return words;
        }
        i += count;
    }
    return {};
}

// Draws pipeline with set into target, with the constants of the packet at address: over all of
// it, or with motion blur Low over the tiles that move, keeping the rest.
void Draw(vk::CommandBuffer cmd, const Pipeline& pipeline, vk::DescriptorSet set,
          vk::ImageView target, u64 address, bool low) {
    const auto& dl = g_device->dispatch;
    const vk::RenderingAttachmentInfo color{
        .imageView = target,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = low ? vk::AttachmentLoadOp::eLoad : vk::AttachmentLoadOp::eDontCare,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    const vk::Extent2D extent = g_second.extent;
    cmd.beginRendering({.renderArea = {{0, 0}, extent},
                        .layerCount = 1,
                        .colorAttachmentCount = 1,
                        .pColorAttachments = &color},
                       dl);
    cmd.setViewport(0,
                    vk::Viewport{.width = static_cast<float>(extent.width),
                                 .height = static_cast<float>(extent.height),
                                 .maxDepth = 1.0f},
                    dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, extent}, dl);
    const u64 constants = address + Scene::MotionBlurOffset;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.layout, 0, set, {}, dl);
    cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(constants),
                      &constants, dl);
    if (low) {
        cmd.draw(6, Tiles.width * Tiles.height, 0, 0, dl);
    } else {
        cmd.draw(3, 1, 0, 0, dl);
    }
    cmd.endRendering(dl);
}

} // namespace

bool Start(const Device& device, Memory& memory, vk::Format scene_format) {
    g_device = &device;
    g_memory = &memory;
    g_scene_format = scene_format;
    const auto& dl = device.dispatch;
    vk::SamplerCreateInfo sampler_info{
        .magFilter = vk::Filter::eNearest,
        .minFilter = vk::Filter::eNearest,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
    };
    g_point = device.device.createSampler(sampler_info, nullptr, dl).value;
    sampler_info.magFilter = vk::Filter::eLinear;
    sampler_info.minFilter = vk::Filter::eLinear;
    g_linear = device.device.createSampler(sampler_info, nullptr, dl).value;
    constexpr auto Compute = vk::ShaderStageFlagBits::eCompute;
    constexpr auto Fragment = vk::ShaderStageFlagBits::eFragment;
    // Motion blur Low's tiles read the neighbour maxima.
    constexpr auto Tiled = vk::ShaderStageFlagBits::eVertex | Fragment;
    const std::array<vk::DescriptorSetLayoutBinding, 4> compress_bindings{{
        {0, Sampled, 1, Compute},
        {1, Sampled, 1, Compute},
        {2, SamplerType, 1, Compute, &g_point},
        {3, Storage, 1, Compute},
    }};
    const std::array<vk::DescriptorSetLayoutBinding, 2> max_bindings{{
        {0, Combined, 1, Compute, &g_point},
        {1, Storage, 1, Compute},
    }};
    const std::array<vk::DescriptorSetLayoutBinding, 7> blur_bindings{{
        {0, Sampled, 1, Fragment},
        {1, Sampled, 1, Tiled},
        {2, Sampled, 1, Fragment},
        {3, SamplerType, 1, Fragment, &g_linear},
        {4, SamplerType, 1, Tiled, &g_point},
        {5, Sampled, 1, Fragment},
        {6, Sampled, 1, Fragment},
    }};
    g_compress_layout = CreateSetLayout(*g_device, compress_bindings);
    g_max_layout = CreateSetLayout(*g_device, max_bindings);
    g_blur_layout = CreateSetLayout(*g_device, blur_bindings);
    const std::array<vk::DescriptorPoolSize, 4> sizes{{
        {Sampled, 2 + 3 * 5},
        {SamplerType, 1 + 3 * 2},
        {Combined, 2},
        {Storage, 3},
    }};
    g_pool = device.device
                 .createDescriptorPool({.maxSets = 6,
                                        .poolSizeCount = static_cast<u32>(sizes.size()),
                                        .pPoolSizes = sizes.data()},
                                       nullptr, dl)
                 .value;
    if (!g_point || !g_linear || !g_compress_layout || !g_max_layout || !g_blur_layout || !g_pool) {
        return false;
    }
    const std::array layouts{g_compress_layout, g_max_layout,  g_max_layout,
                             g_blur_layout,     g_blur_layout, g_blur_layout};
    const auto [result, sets] = device.device.allocateDescriptorSets(
        {.descriptorPool = g_pool,
         .descriptorSetCount = static_cast<u32>(layouts.size()),
         .pSetLayouts = layouts.data()},
        dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_compress_set = sets[0];
    g_tile_set = sets[1];
    g_neighbor_set = sets[2];
    g_blur_sets = {sets[3], sets[4]};
    g_low_set = sets[5];
    const std::array compress_sets{g_compress_layout};
    const std::array max_sets{g_max_layout};
    const std::array blur_sets{g_blur_layout};
    g_compress =
        CreateComputePipeline(device, MOTION_BLUR_COMPRESS_COMP, sizeof(u64), compress_sets);
    g_tile = CreateComputePipeline(device, MOTION_BLUR_TILE_COMP, sizeof(u64), max_sets);
    g_neighbor = CreateComputePipeline(device, MOTION_BLUR_NEIGHBOR_COMP, 0, max_sets);
    g_low = Settings::Get().graphics.motion_blur == Settings::Quality::Low;
    g_enabled = Settings::Get().graphics.motion_blur != Settings::Quality::Off;
    // The reconstruction's constant id 0, Low.
    const std::vector<u32> low_code = WithConstantTrue(MOTION_BLUR_FRAG, 0);
    if (low_code.empty()) {
        return false;
    }
    GraphicsPipelineInfo info{
        .vertex = MOTION_BLUR_VERT,
        .fragment = MOTION_BLUR_FRAG,
        .color = scene_format,
        .push_constant_bytes = sizeof(u64),
        .set_layouts = blur_sets,
    };
    g_blur = CreateGraphicsPipeline(device, info);
    info.vertex = MOTION_BLUR_TILES_VERT;
    info.fragment = low_code;
    g_blur_low = CreateGraphicsPipeline(device, info);
    info.fragment = MOTION_BLUR_COPY_FRAG;
    g_copy = CreateGraphicsPipeline(device, info);
    return g_compress.pipeline && g_tile.pipeline && g_neighbor.pipeline && g_blur.pipeline &&
           g_blur_low.pipeline && g_copy.pipeline;
}

void DeviceGone() {
    g_compressed = {};
    g_tile_max = {};
    g_neighbor_max = {};
    g_second = {};
}

void Choose(bool low, bool enabled) {
    g_low = low;
    g_enabled = enabled;
}

bool Resize(vk::Extent2D extent, vk::ImageView velocity, vk::ImageView depth,
            vk::ImageView character_depth, vk::Image scene, vk::ImageView scene_view) {
    for (Image* image : {&g_compressed, &g_tile_max, &g_neighbor_max, &g_second}) {
        g_memory->Destroy(*image);
    }
#ifdef GR2_HORIZON_NATIVE
    if (!g_enabled) {
        g_scene = scene;
        g_scene_view = scene_view;
        return true;
    }
#endif
    constexpr auto Work = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled;
    constexpr auto Color = vk::ImageAspectFlagBits::eColor;
    g_compressed = g_memory->CreateImage(WorkFormat, extent, Work, Color);
    g_tile_max = g_memory->CreateImage(WorkFormat, Tiles, Work, Color);
    g_neighbor_max = g_memory->CreateImage(WorkFormat, Tiles, Work, Color);
    // The reconstruction draws into the second image.
    g_second = g_memory->CreateImage(
        g_scene_format, extent,
        vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled, Color);
    if (!g_compressed.image || !g_tile_max.image || !g_neighbor_max.image || !g_second.image) {
        return false;
    }
    g_scene = scene;
    g_scene_view = scene_view;
    constexpr auto General = vk::ImageLayout::eGeneral;
    constexpr auto DepthRead = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    constexpr auto ShaderRead = vk::ImageLayout::eShaderReadOnlyOptimal;
    const auto info = [](vk::ImageView view, vk::ImageLayout layout) {
        return vk::DescriptorImageInfo{.imageView = view, .imageLayout = layout};
    };
    const std::array infos{
        info(velocity, General),            // 0
        info(depth, DepthRead),             // 1
        info(g_compressed.view, General),   // 2
        info(g_tile_max.view, General),     // 3
        info(g_neighbor_max.view, General), // 4
        info(scene_view, ShaderRead),       // 5
        info(g_second.view, ShaderRead),    // 6
        info(character_depth, DepthRead),   // 7
    };
    const auto write = [](vk::DescriptorSet set, u32 binding, vk::DescriptorType type,
                          const vk::DescriptorImageInfo& image) {
        return vk::WriteDescriptorSet{
            .dstSet = set,
            .dstBinding = binding,
            .descriptorCount = 1,
            .descriptorType = type,
            .pImageInfo = &image,
        };
    };
    std::vector<vk::WriteDescriptorSet> writes{
        write(g_compress_set, 0, Sampled, infos[0]), write(g_compress_set, 1, Sampled, infos[1]),
        write(g_compress_set, 3, Storage, infos[2]), write(g_tile_set, 0, Combined, infos[0]),
        write(g_tile_set, 1, Storage, infos[3]),     write(g_neighbor_set, 0, Combined, infos[3]),
        write(g_neighbor_set, 1, Storage, infos[4]),
    };
    for (u32 i = 0; i < g_blur_sets.size(); i++) {
        const vk::DescriptorSet set = g_blur_sets[i];
        writes.push_back(write(set, 0, Sampled, infos[i == 0 ? 5 : 6]));
        writes.push_back(write(set, 1, Sampled, infos[4]));
        writes.push_back(write(set, 2, Sampled, infos[2]));
        writes.push_back(write(set, 5, Sampled, infos[1]));
        writes.push_back(write(set, 6, Sampled, infos[7]));
    }
    writes.push_back(write(g_low_set, 0, Sampled, infos[5]));
    writes.push_back(write(g_low_set, 1, Sampled, infos[4]));
    writes.push_back(write(g_low_set, 2, Sampled, infos[0]));
    writes.push_back(write(g_low_set, 5, Sampled, infos[1]));
    writes.push_back(write(g_low_set, 6, Sampled, infos[7]));
    g_device->device.updateDescriptorSets(writes, {}, g_device->dispatch);
    return true;
}

void Record(vk::CommandBuffer cmd, u64 address) {
    if (!g_enabled || !g_second.image || !g_compressed.image) {
        return;
    }
    const auto& dl = g_device->dispatch;
    constexpr auto Compute = vk::PipelineStageFlagBits2::eComputeShader;
    constexpr auto Fragment = vk::PipelineStageFlagBits2::eFragmentShader;
    // Motion blur Low's tiles read the neighbour maxima.
    constexpr auto Reads = vk::PipelineStageFlagBits2::eVertexShader | Fragment;
    constexpr auto Output = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
    constexpr auto Write = vk::AccessFlagBits2::eShaderStorageWrite;
    constexpr auto Read = vk::AccessFlagBits2::eShaderSampledRead;
    constexpr auto AttachmentWrite = vk::AccessFlagBits2::eColorAttachmentWrite;
    // Low's draws load the targets, keeping the tiles they leave.
    constexpr auto Drawn = AttachmentWrite | vk::AccessFlagBits2::eColorAttachmentRead;
    constexpr auto General = vk::ImageLayout::eGeneral;
    constexpr auto ShaderRead = vk::ImageLayout::eShaderReadOnlyOptimal;
    constexpr auto Attachment = vk::ImageLayout::eColorAttachmentOptimal;
    // The last frame's reconstruction read the images.
    for (const Image* image : {&g_compressed, &g_tile_max, &g_neighbor_max}) {
        ImageBarrier(*g_device, cmd, image->image, vk::ImageLayout::eUndefined, General,
                     Reads | Compute, vk::AccessFlagBits2::eNone, Compute, Write);
    }
    const u64 compress_constants = address + Scene::MotionBlurOffset;
    // An upscaler, which can turn itself off, lowers the blur too. Low compresses at its taps.
    const bool low = g_low || Upscaler::Active();
    if (!low) {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_compress.pipeline, dl);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_compress.layout, 0,
                               g_compress_set, {}, dl);
        cmd.pushConstants(g_compress.layout, vk::ShaderStageFlagBits::eCompute, 0,
                          sizeof(compress_constants), &compress_constants, dl);
        const vk::Extent2D extent = g_compressed.extent;
        cmd.dispatch((extent.width + GroupPixels - 1) / GroupPixels,
                     (extent.height + GroupPixels - 1) / GroupPixels, 1, dl);
    }
    const u64 tile_constants = compress_constants + TileConstantsOffset;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_tile.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_tile.layout, 0, g_tile_set, {}, dl);
    cmd.pushConstants(g_tile.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(tile_constants),
                      &tile_constants, dl);
    cmd.dispatch(Tiles.width, Tiles.height, 1, dl);
    ImageBarrier(*g_device, cmd, g_tile_max.image, General, General, Compute, Write, Compute, Read);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_neighbor.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_neighbor.layout, 0, g_neighbor_set,
                           {}, dl);
    cmd.dispatch(Tiles.width, Tiles.height, 1, dl);
    for (const Image* image : {&g_compressed, &g_neighbor_max}) {
        ImageBarrier(*g_device, cmd, image->image, General, General, Compute, Write, Reads, Read);
    }
    if (low) {
        // Low's reconstruction reads the motion, which Velocity left for compute reads.
        const vk::MemoryBarrier2 motion{
            .srcStageMask = Compute,
            .srcAccessMask = Write,
            .dstStageMask = Fragment,
            .dstAccessMask = Read,
        };
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &motion}, dl);
    }
    // The reconstruction into the second image.
    ImageBarrier(*g_device, cmd, g_second.image, vk::ImageLayout::eUndefined, Attachment, Fragment,
                 vk::AccessFlagBits2::eNone, Output, Drawn);
    Draw(cmd, low ? g_blur_low : g_blur, low ? g_low_set : g_blur_sets[0], g_second.view, address,
         low);
    ImageBarrier(*g_device, cmd, g_second.image, Attachment, ShaderRead, Output, AttachmentWrite,
                 Fragment, Read);
    ImageBarrier(*g_device, cmd, g_scene, ShaderRead, Attachment, Fragment | Compute, Read, Output,
                 Drawn);
    // From the second image back into the scene: the game's second reconstruction, or motion blur
    // Low's copy.
    Draw(cmd, low ? g_copy : g_blur, g_blur_sets[1], g_scene_view, address, low);
    ImageBarrier(*g_device, cmd, g_scene, Attachment, ShaderRead, Output, AttachmentWrite,
                 Fragment | Compute, Read);
}

} // namespace Gr2Port::MotionBlur
