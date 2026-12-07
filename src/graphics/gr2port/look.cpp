// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>

#include "common/logging/log.h"
#include "graphics/gr2port/look.h"
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/merged_draws.h"
#include "graphics/gr2port/pass_times.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/scene.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/shaders/antialias_comp.h"
#include "graphics/gr2port/shaders/antialias_off_comp.h"
#include "graphics/gr2port/shaders/bloom_blur_frag.h"
#include "graphics/gr2port/shaders/bloom_depth_frag.h"
#include "graphics/gr2port/shaders/bloom_extract_frag.h"
#include "graphics/gr2port/shaders/character_speedups_vert.h"
#include "graphics/gr2port/shaders/character_vert.h"
#include "graphics/gr2port/shaders/composite_frag.h"
#include "graphics/gr2port/shaders/composite_hdr_frag.h"
#include "graphics/gr2port/shaders/composite_speedups_frag.h"
#include "graphics/gr2port/shaders/exposure_comp.h"
#include "graphics/gr2port/shaders/fullscreen_vert.h"
#include "graphics/gr2port/shaders/luminance_comp.h"
#include "graphics/gr2port/shaders/luminance_subgroup_comp.h"
#include "graphics/gr2port/shaders/sky_frag.h"
#include "graphics/gr2port/shaders/tonemap_composite_frag.h"
#include "graphics/gr2port/shaders/tonemap_composite_speedups_frag.h"
#include "graphics/gr2port/shaders/tonemap_encode_frag.h"
#include "graphics/gr2port/shaders/tonemap_frag.h"
#include "graphics/gr2port/shaders/upscale_sharpen_comp.h"
#include "graphics/gr2port/shaders/vision_frag.h"
#include "graphics/gr2port/textures.h"
#include "graphics/gr2port/ui.h"
#include "graphics/gr2port/upscaler.h"
#include "graphics/gr2port/velocity.h"

namespace Gr2Port::Look {

namespace {

// shaders/scene.glsl's Meter: the sum of log luminance, the exposure and the adapted brightness.
struct MeterState {
    s32 log_sum;
    float exposure;
    float adapted;
    u32 padding;
};

struct LuminancePush {
    u64 meter;
    std::array<u32, 2> size;
    std::array<u32, 2> offset;
};

struct ExposurePush {
    u64 grade;
    u64 meter;
    float tile_share;
    u32 padding;
};

struct CompositePush {
    u64 grade;
    u64 meter;
};

struct HdrCompositePush {
    CompositePush composite;
    float peak;
    u32 pad;
};

// The experimental speedups' Composite (Settings::Speedups): each channel's knots with the first
// and the last repeated.
struct KnotsCompositePush {
    CompositePush composite;
    std::array<std::array<float, 9>, 3> knots;
};

struct ExtractPush {
    u64 grade;
    std::array<float, 2> scene_pixel;
};

struct BlurPush {
    u64 grade;
    std::array<float, 2> step;
    u32 feedback;
    u32 padding;
};

// character.vert's push constants, which vision.frag shares; the character table's room is where
// the Renderer's CharacterPush keeps it.
struct GlowPush {
    u64 draws;
    u64 characters;
    u64 decals;
    u64 light;
    std::array<float, 2> target_inverse;
    std::array<u32, 10> unused;
    u32 character_room;
    u32 padding;
};
static_assert(offsetof(GlowPush, character_room) == 80);

// The depth copy shares the glow's rendering and writes no colour.
constexpr vk::PipelineColorBlendAttachmentState NoColor{};

// The bloom's images, a quarter of the scene's size, in a ring: a frame's bright pass and second
// blur write the current one, its first blur the next, and the last frame's result is the third.
constexpr u32 BloomImages = 3;
constexpr u32 BloomDivisor = 4;
// The game's antialias program: its groups, the two images it swaps each frame for its output and
// its history, and its constants, as the frame graph sets them. It writes its own sRGB encoding and
// reads back through sRGB. The source's size over the target's scales the velocity and stencil it
// reads.
constexpr u32 AntialiasImages = 2;
constexpr vk::Format AntialiasFormat = vk::Format::eR8G8B8A8Unorm;
constexpr vk::Format AntialiasReadFormat = vk::Format::eR8G8B8A8Srgb;
constexpr std::array AntialiasViewFormats{AntialiasFormat, AntialiasReadFormat};
constexpr u32 AntialiasGroupPixels = 8;
struct AntialiasConstants {
    std::array<float, 2> size;
    std::array<float, 2> inverse_size;
    std::array<float, 2> source_scale;
    float low_frequency;
    float high_frequency;
};
constexpr float AntialiasLowFrequency = 1.3f;
constexpr float AntialiasHighFrequency = 0.6f;
// The sets: the scene's colour; for each image as the current one, the tonemap's, the first
// blur's and the second blur's; the bright pass's; and the picture's for each antialias image.
constexpr u32 Sets = 1 + 3 * BloomImages + 1 + AntialiasImages;

// The game's luminance pass reads one pixel of each 8x8 tile in groups of 8x8 tiles.
constexpr u32 TilePixels = 8;
constexpr u32 GroupPixels = 64;
// The offset of the pixel in its tile runs through this table in each direction, the x offset
// faster, for 32 frames.
constexpr std::array<u32, 8> TileOffsets{0, 7, 6, 3, 1, 5, 2, 4};
constexpr u32 TileOffsetFrames = 32;
// The word of a character's pixel constants that holds its self-translucency.
constexpr u32 SelfTranslucencyConstant = 0x87;

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
Image g_scene;
Image g_toned;
std::array<Image, AntialiasImages> g_antialiased;
std::array<vk::ImageView, AntialiasImages> g_antialiased_read;
std::array<Image, AntialiasImages> g_render_aa;
std::array<vk::ImageView, AntialiasImages> g_render_aa_read;
u32 g_antialiased_image = 0;
bool g_antialiased_cleared = false;
bool g_render_aa_cleared = false;
vk::Extent2D g_extent;
vk::Sampler g_scene_sampler;
vk::Sampler g_depth_sampler;
vk::DescriptorSetLayout g_scene_layout;
// Two images with their own samplers, for the bloom and the composite.
vk::DescriptorSetLayout g_pair_layout;
vk::DescriptorPool g_pool;
vk::DescriptorSet g_scene_set;
vk::DescriptorSet g_extract_set;
vk::DescriptorSetLayout g_antialias_layout;
Buffer g_antialias_constants;
// Each indexed by the antialias image that holds the output.
std::array<vk::DescriptorSet, AntialiasImages> g_picture_sets;
std::array<vk::DescriptorSet, AntialiasImages> g_antialias_sets;
// Render-resolution TAA sets used before spatial upscaling.
std::array<vk::DescriptorSet, AntialiasImages> g_render_aa_sets;
// With an upscaler, the sets that encode its output into each antialias image.
std::array<vk::DescriptorSet, AntialiasImages> g_upscaled_sets;
// The antialias images' size: the picture's, which the upscaler fills from the scene's.
vk::Extent2D g_picture_extent;
// Each indexed by the current bloom image.
std::array<vk::DescriptorSet, BloomImages> g_composite_sets;
// The scene, the bloom and g_decode, for the composite that tones the scene itself.
std::array<vk::DescriptorSet, BloomImages> g_fused_sets;
std::array<vk::DescriptorSet, BloomImages> g_across_sets;
std::array<vk::DescriptorSet, BloomImages> g_down_sets;
std::array<Image, BloomImages> g_bloom;
bool g_bloom_cleared = false;
// The image that holds the last bloom, and whether the last frame ran bloom.
u32 g_bloom_image = 0;
bool g_bloom_ran = false;
// The game's glow draws into the bloom: the scene's depth at the bloom's size, which only they
// test against, its copy, and the televisions' glow.
vk::Format g_depth_format = vk::Format::eUndefined;
Image g_glow_depth;
Pipeline g_glow_depth_copy;
Pipeline g_glow;
Pipeline g_sky;
Pipeline g_luminance;
Pipeline g_exposure;
Pipeline g_composite;
// Composite for an HDR window, which also draws into the gain image.
Pipeline g_composite_hdr;
Pipeline g_tonemap;
// The tonemap that encodes the picture itself (tonemap.frag's ENCODE).
Pipeline g_tonemap_encode;
// The composite that tones the scene itself (tonemap.frag's COMPOSITE), for a frame whose
// composite reads each pixel of the picture at its own place; such a frame writes no picture.
Pipeline g_fused_composite;
vk::DescriptorSetLayout g_fused_layout;
bool g_fused = false;
// Its reads of the picture: texel i of a picture image holds i in each channel.
Image g_decode;
vk::ImageView g_decode_read;
Buffer g_decode_texels;
bool g_decode_ready = false;
Pipeline g_antialias;
Pipeline g_antialias_off;
// The encode of the upscaler's picture that also sharpens it, and its strength from 0 to 1.
Pipeline g_upscale_sharpen;
float g_sharpening = 0.0f;
// The graphics settings' bloom and antialiasing; without bloom the game's own no-bloom path runs.
bool g_bloom_enabled = true;
bool g_antialias_enabled = true;
Pipeline g_extract;
Pipeline g_blur;
vk::Format g_picture_format = vk::Format::eUndefined;
Buffer g_meter;
Buffer g_meter_read;
bool g_meter_cleared = false;
u32 g_meter_frame = 0;

bool CreateSceneSet(const Device& d) {
    const auto& dl = d.dispatch;
    const vk::SamplerCreateInfo sampler_info{
        .magFilter = vk::Filter::eLinear,
        .minFilter = vk::Filter::eLinear,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
    };
    g_scene_sampler = d.device.createSampler(sampler_info, nullptr, dl).value;
    vk::SamplerCreateInfo depth_info = sampler_info;
    depth_info.magFilter = vk::Filter::eNearest;
    depth_info.minFilter = vk::Filter::eNearest;
    g_depth_sampler = d.device.createSampler(depth_info, nullptr, dl).value;
    const vk::DescriptorSetLayoutBinding binding{
        0, vk::DescriptorType::eCombinedImageSampler, 1,
        vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute, &g_scene_sampler};
    g_scene_layout = CreateSetLayout(d, std::span{&binding, 1});
    const std::array<vk::DescriptorSetLayoutBinding, 2> pair{{
        {0, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
        {1, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
    }};
    g_pair_layout = CreateSetLayout(d, pair);
    const std::array<vk::DescriptorSetLayoutBinding, 3> fused{{
        {0, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
        {1, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
        {2, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
    }};
    g_fused_layout = CreateSetLayout(d, fused);
    // The toned colour, the sampler, the output, the history, the velocity and the scene.
    const std::array<vk::DescriptorSetLayoutBinding, 6> antialias{{
        {0, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eCompute},
        {1, vk::DescriptorType::eSampler, 1, vk::ShaderStageFlagBits::eCompute, &g_scene_sampler},
        {2, vk::DescriptorType::eStorageImage, 1, vk::ShaderStageFlagBits::eCompute},
        {3, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eCompute},
        {4, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eCompute},
        {5, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eCompute},
    }};
    g_antialias_layout = CreateSetLayout(d, antialias);
    // The antialias sets three times: native AA, upscaler encode, and render-res AA before spatial upscale.
    const std::array<vk::DescriptorPoolSize, 4> sizes{{
        {vk::DescriptorType::eCombinedImageSampler, 2 * Sets + 3 * BloomImages},
        {vk::DescriptorType::eSampledImage, 3 * 4 * AntialiasImages},
        {vk::DescriptorType::eSampler, 3 * AntialiasImages},
        {vk::DescriptorType::eStorageImage, 3 * AntialiasImages},
    }};
    g_pool = d.device
                 .createDescriptorPool({.maxSets = Sets + BloomImages + 3 * AntialiasImages,
                                        .poolSizeCount = static_cast<u32>(sizes.size()),
                                        .pPoolSizes = sizes.data()},
                                       nullptr, dl)
                 .value;
    if (!g_scene_sampler || !g_depth_sampler || !g_scene_layout || !g_pair_layout ||
        !g_fused_layout || !g_antialias_layout || !g_pool) {
        return false;
    }
    std::array<vk::DescriptorSetLayout, Sets> layouts;
    layouts.fill(g_pair_layout);
    layouts[0] = g_scene_layout;
    const auto [result, sets] = d.device.allocateDescriptorSets(
        {.descriptorPool = g_pool, .descriptorSetCount = Sets, .pSetLayouts = layouts.data()}, dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_scene_set = sets[0];
    for (u32 i = 0; i < BloomImages; i++) {
        g_composite_sets[i] = sets[1 + i];
        g_across_sets[i] = sets[1 + BloomImages + i];
        g_down_sets[i] = sets[1 + 2 * BloomImages + i];
    }
    g_extract_set = sets[1 + 3 * BloomImages];
    std::array<vk::DescriptorSetLayout, 3 * AntialiasImages> antialias_layouts;
    antialias_layouts.fill(g_antialias_layout);
    const auto [antialias_result, antialias_sets] =
        d.device.allocateDescriptorSets({.descriptorPool = g_pool,
                                         .descriptorSetCount = 3 * AntialiasImages,
                                         .pSetLayouts = antialias_layouts.data()},
                                        dl);
    if (antialias_result != vk::Result::eSuccess) {
        return false;
    }
    for (u32 i = 0; i < AntialiasImages; i++) {
        g_picture_sets[i] = sets[2 + 3 * BloomImages + i];
        g_antialias_sets[i] = antialias_sets[i];
        g_upscaled_sets[i] = antialias_sets[AntialiasImages + i];
        g_render_aa_sets[i] = antialias_sets[2 * AntialiasImages + i];
    }
    std::array<vk::DescriptorSetLayout, BloomImages> fused_layouts;
    fused_layouts.fill(g_fused_layout);
    const auto [fused_result, fused_sets] =
        d.device.allocateDescriptorSets({.descriptorPool = g_pool,
                                         .descriptorSetCount = BloomImages,
                                         .pSetLayouts = fused_layouts.data()},
                                        dl);
    if (fused_result != vk::Result::eSuccess) {
        return false;
    }
    std::copy(fused_sets.begin(), fused_sets.end(), g_fused_sets.begin());
    return true;
}

// Points a pair set's bindings at two images, each read with a sampler.
void WritePair(vk::DescriptorSet set, vk::ImageView first, vk::Sampler first_sampler,
               vk::ImageLayout first_layout, vk::ImageView second, vk::Sampler second_sampler,
               vk::ImageLayout second_layout) {
    const std::array<vk::DescriptorImageInfo, 2> infos{{
        {first_sampler, first, first_layout},
        {second_sampler, second, second_layout},
    }};
    std::array<vk::WriteDescriptorSet, 2> writes;
    for (u32 b = 0; b < writes.size(); b++) {
        writes[b] = {
            .dstSet = set,
            .dstBinding = b,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &infos[b],
        };
    }
    g_device->device.updateDescriptorSets(writes, {}, g_device->dispatch);
}

// Draws one full-screen pass into target and leaves it for reader's shaders to read.
void FullscreenPass(vk::CommandBuffer cmd, const Image& target, const Pipeline& pipeline,
                    vk::DescriptorSet set, const void* push, u32 push_bytes,
                    vk::PipelineStageFlags2 reader) {
    const auto& dl = g_device->dispatch;
    ImageBarrier(*g_device, cmd, target.image, vk::ImageLayout::eUndefined,
                 vk::ImageLayout::eColorAttachmentOptimal, reader, vk::AccessFlagBits2::eNone,
                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                 vk::AccessFlagBits2::eColorAttachmentWrite);
    const vk::RenderingAttachmentInfo color{
        .imageView = target.view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eDontCare,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    cmd.beginRendering({.renderArea = {{0, 0}, target.extent},
                        .layerCount = 1,
                        .colorAttachmentCount = 1,
                        .pColorAttachments = &color},
                       dl);
    const vk::Viewport viewport{
        .width = static_cast<float>(target.extent.width),
        .height = static_cast<float>(target.extent.height),
        .maxDepth = 1.0f,
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.layout, 0, set, {}, dl);
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, target.extent}, dl);
    cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, push_bytes, push,
                      dl);
    cmd.draw(3, 1, 0, 0, dl);
    cmd.endRendering(dl);
    ImageBarrier(*g_device, cmd, target.image, vk::ImageLayout::eColorAttachmentOptimal,
                 vk::ImageLayout::eShaderReadOnlyOptimal,
                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                 vk::AccessFlagBits2::eColorAttachmentWrite, reader,
                 vk::AccessFlagBits2::eShaderSampledRead);
}

// A bloom pass, which the next bloom pass and the tonemap read.
void BloomPass(vk::CommandBuffer cmd, const Image& target, const Pipeline& pipeline,
               vk::DescriptorSet set, const void* push, u32 push_bytes) {
    FullscreenPass(cmd, target, pipeline, set, push, push_bytes,
                   vk::PipelineStageFlagBits2::eFragmentShader);
}

void MeterBarrier(vk::CommandBuffer cmd, vk::PipelineStageFlags2 src_stage,
                  vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst_stage,
                  vk::AccessFlags2 dst_access) {
    const vk::MemoryBarrier2 barrier{
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stage,
        .dstAccessMask = dst_access,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &barrier},
                         g_device->dispatch);
}

} // namespace

bool Start(const Device& device, Memory& memory, vk::Format depth_format) {
    g_device = &device;
    g_memory = &memory;
    if (!CreateSceneSet(device)) {
        LOG_ERROR(Render_Vulkan, "GR2port: the scene colour's set failed");
        return false;
    }
    g_meter = memory.CreateBuffer(sizeof(MeterState),
                                  vk::BufferUsageFlagBits::eStorageBuffer |
                                      vk::BufferUsageFlagBits::eTransferDst |
                                      vk::BufferUsageFlagBits::eTransferSrc,
                                  Placement::Device);
    g_meter_read = memory.CreateBuffer(sizeof(MeterState), vk::BufferUsageFlagBits::eTransferDst,
                                       Placement::Readback);
    if (!g_meter.buffer || g_meter_read.mapped == nullptr) {
        return false;
    }
    std::memset(g_meter_read.mapped, 0, sizeof(MeterState));
    // Made as the picture images are, so that it reads through sRGB as they do.
    g_decode = memory.CreateImage(
        AntialiasFormat, {256, 1},
        vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
        vk::ImageAspectFlagBits::eColor, 1, 1, vk::ImageCreateFlagBits::eMutableFormat,
        Settings::Speedups() ? std::span<const vk::Format>{AntialiasViewFormats}
                             : std::span<const vk::Format>{});
    g_decode_texels = memory.CreateBuffer(256 * sizeof(u32), vk::BufferUsageFlagBits::eTransferSrc,
                                          Placement::Upload);
    if (!g_decode.image || g_decode_texels.mapped == nullptr) {
        return false;
    }
    for (u32 i = 0; i < 256; i++) {
        const u32 texel = i | i << 8 | i << 16 | 0xff000000u;
        std::memcpy(static_cast<u8*>(g_decode_texels.mapped) + i * sizeof(u32), &texel,
                    sizeof(texel));
    }
    const vk::ImageViewUsageCreateInfo decode_usage{.usage = vk::ImageUsageFlagBits::eSampled};
    g_decode_read = device.device
                        .createImageView(
                            {
                                .pNext = &decode_usage,
                                .image = g_decode.image,
                                .viewType = vk::ImageViewType::e2D,
                                .format = AntialiasReadFormat,
                                .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
                            },
                            nullptr, device.dispatch)
                        .value;
    if (!g_decode_read) {
        return false;
    }
    const std::array texture_set{Textures::SetLayout()};
    const std::array scene_set{g_scene_layout};
    g_sky = CreateGraphicsPipeline(device, {
                                               .vertex = FULLSCREEN_VERT,
                                               .fragment = SKY_FRAG,
                                               .color = SceneFormat,
                                               .depth = depth_format,
                                               .depth_test = true,
                                               .depth_compare = vk::CompareOp::eGreaterOrEqual,
                                               .push_constant_bytes = sizeof(u64),
                                               .set_layouts = texture_set,
                                           });
    // Under Turnip an atomic a tile costs more than a subgroup's sum.
    g_luminance = CreateComputePipeline(device,
                                        device.driver_id == vk::DriverId::eMesaTurnip
                                            ? std::span<const u32>{LUMINANCE_SUBGROUP_COMP}
                                            : std::span<const u32>{LUMINANCE_COMP},
                                        sizeof(LuminancePush), scene_set);
    g_exposure = CreateComputePipeline(device, EXPOSURE_COMP, sizeof(ExposurePush));
    const std::array pair_set{g_pair_layout};
    g_extract = CreateGraphicsPipeline(device, {
                                                   .vertex = FULLSCREEN_VERT,
                                                   .fragment = BLOOM_EXTRACT_FRAG,
                                                   .color = SceneFormat,
                                                   .push_constant_bytes = sizeof(ExtractPush),
                                                   .set_layouts = pair_set,
                                               });
    g_blur = CreateGraphicsPipeline(device, {
                                                .vertex = FULLSCREEN_VERT,
                                                .fragment = BLOOM_BLUR_FRAG,
                                                .color = SceneFormat,
                                                .push_constant_bytes = sizeof(BlurPush),
                                                .set_layouts = pair_set,
                                            });
    g_tonemap = CreateGraphicsPipeline(device, {
                                                   .vertex = FULLSCREEN_VERT,
                                                   .fragment = TONEMAP_FRAG,
                                                   .color = SceneFormat,
                                                   .push_constant_bytes = sizeof(CompositePush),
                                                   .set_layouts = pair_set,
                                               });
    g_tonemap_encode =
        CreateGraphicsPipeline(device, {
                                           .vertex = FULLSCREEN_VERT,
                                           .fragment = TONEMAP_ENCODE_FRAG,
                                           .color = AntialiasFormat,
                                           .push_constant_bytes = sizeof(CompositePush),
                                           .set_layouts = pair_set,
                                       });
    g_depth_format = depth_format;
    g_glow_depth_copy = CreateGraphicsPipeline(device, {
                                                           .vertex = FULLSCREEN_VERT,
                                                           .fragment = BLOOM_DEPTH_FRAG,
                                                           .color = SceneFormat,
                                                           .depth = depth_format,
                                                           .depth_test = true,
                                                           .depth_compare = vk::CompareOp::eAlways,
                                                           .blend = &NoColor,
                                                           .set_layouts = pair_set,
                                                       });
    g_glow = CreateGraphicsPipeline(
        device, {
                    .vertex = Settings::Speedups() ? std::span<const u32>{CHARACTER_SPEEDUPS_VERT}
                                                   : std::span<const u32>{CHARACTER_VERT},
                    .fragment = VISION_FRAG,
                    .color = SceneFormat,
                    .depth = depth_format,
                    .cull = vk::CullModeFlagBits::eBack,
                    .depth_test = true,
                    .depth_write = false,
                    .depth_compare = vk::CompareOp::eGreaterOrEqual,
                    .blend = &GlowBlend,
                    .push_constant_bytes = sizeof(GlowPush),
                    .set_layouts = texture_set,
                });
    const std::array antialias_set{g_antialias_layout};
    g_antialias = CreateComputePipeline(device, ANTIALIAS_COMP, sizeof(u64), antialias_set);
    g_antialias_off = CreateComputePipeline(device, ANTIALIAS_OFF_COMP, 0, antialias_set);
    g_upscale_sharpen =
        CreateComputePipeline(device, UPSCALE_SHARPEN_COMP, sizeof(g_sharpening), antialias_set);
    const Settings::Graphics& graphics = Settings::Get().graphics;
    Choose(graphics.bloom, graphics.antialiasing, graphics.upscale_sharpening);
    g_antialias_constants = memory.CreateBuffer(
        sizeof(AntialiasConstants), vk::BufferUsageFlagBits::eStorageBuffer, Placement::Upload);
    return g_sky.pipeline && g_luminance.pipeline && g_exposure.pipeline && g_extract.pipeline &&
           g_blur.pipeline && g_tonemap.pipeline && g_tonemap_encode.pipeline &&
           g_antialias.pipeline && g_antialias_off.pipeline && g_upscale_sharpen.pipeline &&
           g_glow_depth_copy.pipeline && g_glow.pipeline && g_antialias_constants.mapped != nullptr;
}

void DeviceGone() {
    g_scene = {};
    g_toned = {};
    g_antialiased = {};
    g_antialiased_read = {};
    g_bloom = {};
    g_glow_depth = {};
    g_composite = {};
    g_fused_composite = {};
    g_composite_hdr = {};
    g_picture_format = vk::Format::eUndefined;
    g_meter_cleared = false;
    g_decode_ready = false;
}

void Choose(bool bloom, bool antialiasing, u32 sharpening) {
    // The tonemap adds the last bloom, so a bloom that stops leaves its images clear.
    if (g_bloom_enabled && !bloom) {
        g_bloom_cleared = false;
    }
    if (!g_antialias_enabled && antialiasing) {
        g_antialiased_cleared = false;
        g_render_aa_cleared = false;
    }
    g_bloom_enabled = bloom;
    g_antialias_enabled = antialiasing;
    g_sharpening = static_cast<float>(sharpening) / 100.0f;
    Upscaler::SetSharpening(g_sharpening);
}

bool Resize(vk::Extent2D extent, vk::Extent2D output, vk::Format picture_format,
            vk::ImageView depth) {
    const auto& dl = g_device->dispatch;
    g_memory->Destroy(g_scene);
    g_scene = g_memory->CreateImage(SceneFormat, extent,
                                    vk::ImageUsageFlagBits::eColorAttachment |
                                        vk::ImageUsageFlagBits::eSampled |
                                        vk::ImageUsageFlagBits::eTransferSrc,
                                    vk::ImageAspectFlagBits::eColor);
    if (!g_scene.image) {
        return false;
    }
    g_extent = extent;
    const vk::DescriptorImageInfo info{
        .imageView = g_scene.view,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const vk::WriteDescriptorSet write{
        .dstSet = g_scene_set,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .pImageInfo = &info,
    };
    g_device->device.updateDescriptorSets(write, {}, dl);
    const vk::Extent2D bloom_extent{std::max(extent.width / BloomDivisor, 1u),
                                    std::max(extent.height / BloomDivisor, 1u)};
    for (Image& image : g_bloom) {
        g_memory->Destroy(image);
        image = g_memory->CreateImage(SceneFormat, bloom_extent,
                                      vk::ImageUsageFlagBits::eColorAttachment |
                                          vk::ImageUsageFlagBits::eSampled |
                                          vk::ImageUsageFlagBits::eTransferDst,
                                      vk::ImageAspectFlagBits::eColor);
        if (!image.image) {
            return false;
        }
    }
    g_memory->Destroy(g_glow_depth);
    g_glow_depth = g_memory->CreateImage(g_depth_format, bloom_extent,
                                         vk::ImageUsageFlagBits::eDepthStencilAttachment,
                                         vk::ImageAspectFlagBits::eDepth);
    if (!g_glow_depth.image) {
        return false;
    }
    g_bloom_cleared = false;
    g_bloom_ran = false;
    constexpr auto Read = vk::ImageLayout::eShaderReadOnlyOptimal;
    g_memory->Destroy(g_toned);
    g_toned = g_memory->CreateImage(SceneFormat, extent,
                                    vk::ImageUsageFlagBits::eColorAttachment |
                                        vk::ImageUsageFlagBits::eSampled |
                                        vk::ImageUsageFlagBits::eTransferSrc,
                                    vk::ImageAspectFlagBits::eColor);
    if (!g_toned.image) {
        return false;
    }
    Upscaler::SetColor(g_toned.image, g_toned.view, SceneFormat);
    for (u32 i = 0; i < AntialiasImages; i++) {
        g_device->device.destroyImageView(g_antialiased_read[i], nullptr, dl);
        g_memory->Destroy(g_antialiased[i]);
        g_antialiased[i] = g_memory->CreateImage(
            AntialiasFormat, output,
            vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eColorAttachment,
            vk::ImageAspectFlagBits::eColor, 1, 1, vk::ImageCreateFlagBits::eMutableFormat,
            Settings::Speedups() ? std::span<const vk::Format>{AntialiasViewFormats}
                                 : std::span<const vk::Format>{});
        if (!g_antialiased[i].image) {
            return false;
        }
        const vk::ImageViewUsageCreateInfo read_usage{.usage = vk::ImageUsageFlagBits::eSampled};
#ifdef GR2_HORIZON_NATIVE
        LOG_INFO(Render_Vulkan, "GR2port Horizon Look: creating antialias sRGB view {}", i);
#endif
        const auto [result, read_view] = g_device->device.createImageView(
            {
                .pNext = &read_usage,
                .image = g_antialiased[i].image,
                .viewType = vk::ImageViewType::e2D,
                .format = AntialiasReadFormat,
                .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
            },
            nullptr, dl);
        g_antialiased_read[i] = read_view;
        if (result != vk::Result::eSuccess || !read_view) {
            LOG_ERROR(Render_Vulkan, "GR2port: could not create antialias sRGB view {}: {}", i,
                      vk::to_string(result));
            return false;
        }
        g_device->device.destroyImageView(g_render_aa_read[i], nullptr, dl);
        g_render_aa_read[i] = nullptr;
        g_memory->Destroy(g_render_aa[i]);
        if (Upscaler::IsSpatial()) {
            g_render_aa[i] = g_memory->CreateImage(
                AntialiasFormat, extent,
                vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                    vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eColorAttachment,
                vk::ImageAspectFlagBits::eColor, 1, 1, vk::ImageCreateFlagBits::eMutableFormat,
                Settings::Speedups() ? std::span<const vk::Format>{AntialiasViewFormats}
                                     : std::span<const vk::Format>{});
            if (!g_render_aa[i].image) {
                return false;
            }
            const auto [rres, rview] = g_device->device.createImageView(
                {
                    .pNext = &read_usage,
                    .image = g_render_aa[i].image,
                    .viewType = vk::ImageViewType::e2D,
                    .format = AntialiasReadFormat,
                    .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
                },
                nullptr, dl);
            g_render_aa_read[i] = rview;
            if (rres != vk::Result::eSuccess || !rview) {
                return false;
            }
        }
    }
#ifdef GR2_HORIZON_NATIVE
    LOG_INFO(Render_Vulkan, "GR2port Horizon Look: writing antialias descriptors");
#endif
    g_antialiased_cleared = false;
    g_render_aa_cleared = false;
    g_picture_extent = output;
    const vk::DescriptorImageInfo toned_info{.imageView = g_toned.view, .imageLayout = Read};
    const vk::DescriptorImageInfo velocity_info{
        .imageView = Velocity::View(),
        .imageLayout = vk::ImageLayout::eGeneral,
    };
    const vk::DescriptorImageInfo scene_info{.imageView = g_scene.view, .imageLayout = Read};
    for (u32 i = 0; i < AntialiasImages; i++) {
        const vk::DescriptorImageInfo output_info{
            .imageView = g_antialiased[i].view,
            .imageLayout = vk::ImageLayout::eGeneral,
        };
        const vk::DescriptorImageInfo history_info{
            .imageView = g_antialiased_read[(i + 1) % AntialiasImages],
            .imageLayout = Read,
        };
        const auto sampled = [&](u32 binding, const vk::DescriptorImageInfo& image_info) {
            return vk::WriteDescriptorSet{
                .dstSet = g_antialias_sets[i],
                .dstBinding = binding,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eSampledImage,
                .pImageInfo = &image_info,
            };
        };
        const std::array<vk::WriteDescriptorSet, 5> antialias_writes{{
            sampled(0, toned_info),
            {
                .dstSet = g_antialias_sets[i],
                .dstBinding = 2,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eStorageImage,
                .pImageInfo = &output_info,
            },
            sampled(3, history_info),
            sampled(4, velocity_info),
            sampled(5, scene_info),
        }};
        g_device->device.updateDescriptorSets(antialias_writes, {}, dl);
        if (Upscaler::IsSpatial() && g_render_aa[i].image) {
            const vk::DescriptorImageInfo render_aa_out{
                .imageView = g_render_aa[i].view,
                .imageLayout = vk::ImageLayout::eGeneral,
            };
            const vk::DescriptorImageInfo render_aa_hist{
                .imageView = g_render_aa_read[(i + 1) % AntialiasImages],
                .imageLayout = Read,
            };
            const auto rsampled = [&](u32 binding, const vk::DescriptorImageInfo& image_info) {
                return vk::WriteDescriptorSet{
                    .dstSet = g_render_aa_sets[i],
                    .dstBinding = binding,
                    .descriptorCount = 1,
                    .descriptorType = vk::DescriptorType::eSampledImage,
                    .pImageInfo = &image_info,
                };
            };
            const std::array<vk::WriteDescriptorSet, 5> render_aa_writes{{
                rsampled(0, toned_info),
                {
                    .dstSet = g_render_aa_sets[i],
                    .dstBinding = 2,
                    .descriptorCount = 1,
                    .descriptorType = vk::DescriptorType::eStorageImage,
                    .pImageInfo = &render_aa_out,
                },
                rsampled(3, render_aa_hist),
                rsampled(4, velocity_info),
                rsampled(5, scene_info),
            }};
            g_device->device.updateDescriptorSets(render_aa_writes, {}, dl);
        }
        if (Upscaler::Active()) {
            const vk::DescriptorImageInfo upscaled_info{
                .imageView = Upscaler::OutputView(),
                .imageLayout = vk::ImageLayout::eGeneral,
            };
            const std::array<vk::WriteDescriptorSet, 2> upscaled_writes{{
                {
                    .dstSet = g_upscaled_sets[i],
                    .dstBinding = 0,
                    .descriptorCount = 1,
                    .descriptorType = vk::DescriptorType::eSampledImage,
                    .pImageInfo = &upscaled_info,
                },
                {
                    .dstSet = g_upscaled_sets[i],
                    .dstBinding = 2,
                    .descriptorCount = 1,
                    .descriptorType = vk::DescriptorType::eStorageImage,
                    .pImageInfo = &output_info,
                },
            }};
            g_device->device.updateDescriptorSets(upscaled_writes, {}, dl);
        }
        WritePair(g_picture_sets[i], g_antialiased_read[i], g_scene_sampler, Read, g_toned.view,
                  g_scene_sampler, Read);
    }
#ifdef GR2_HORIZON_NATIVE
    LOG_INFO(Render_Vulkan, "GR2port Horizon Look: updating constants and bloom descriptors");
#endif
    const float width = static_cast<float>(extent.width);
    const float height = static_cast<float>(extent.height);
    const AntialiasConstants antialias_constants{
        .size = {width, height},
        .inverse_size = {1.0f / width, 1.0f / height},
        .source_scale = {1.0f, 1.0f},
        .low_frequency = AntialiasLowFrequency,
        .high_frequency = AntialiasHighFrequency,
    };
    std::memcpy(g_antialias_constants.mapped, &antialias_constants, sizeof(antialias_constants));
    WritePair(g_extract_set, g_scene.view, g_scene_sampler, Read, depth, g_depth_sampler,
              vk::ImageLayout::eDepthStencilReadOnlyOptimal);
    for (u32 i = 0; i < BloomImages; i++) {
        const vk::ImageView current = g_bloom[i].view;
        const vk::ImageView next = g_bloom[(i + 1) % BloomImages].view;
        const vk::ImageView last = g_bloom[(i + 2) % BloomImages].view;
        WritePair(g_composite_sets[i], g_scene.view, g_scene_sampler, Read, current,
                  g_scene_sampler, Read);
        WritePair(g_fused_sets[i], g_scene.view, g_scene_sampler, Read, current, g_scene_sampler,
                  Read);
        const vk::DescriptorImageInfo decode_info{
            .sampler = g_scene_sampler, .imageView = g_decode_read, .imageLayout = Read};
        const vk::WriteDescriptorSet decode_write{
            .dstSet = g_fused_sets[i],
            .dstBinding = 2,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &decode_info,
        };
        g_device->device.updateDescriptorSets(decode_write, {}, dl);
        WritePair(g_across_sets[i], current, g_scene_sampler, Read, last, g_scene_sampler, Read);
        WritePair(g_down_sets[i], next, g_scene_sampler, Read, last, g_scene_sampler, Read);
    }
    if (g_picture_format != picture_format) {
#ifdef GR2_HORIZON_NATIVE
        LOG_INFO(Render_Vulkan, "GR2port Horizon Look: creating composite pipelines for {}",
                 vk::to_string(picture_format));
#endif
        const std::array scene_set{g_pair_layout};
        DestroyPipeline(*g_device, g_composite);
        const std::span<const u32> composite_fragment =
            Settings::Speedups() ? std::span<const u32>{COMPOSITE_SPEEDUPS_FRAG}
                                 : std::span<const u32>{COMPOSITE_FRAG};
        const u32 composite_push_bytes =
            Settings::Speedups() ? sizeof(KnotsCompositePush) : sizeof(CompositePush);
        g_composite =
            CreateGraphicsPipeline(*g_device, {
                                                  .vertex = FULLSCREEN_VERT,
                                                  .fragment = composite_fragment,
                                                  .color = picture_format,
                                                  .push_constant_bytes = composite_push_bytes,
                                                  .set_layouts = scene_set,
                                              });
        DestroyPipeline(*g_device, g_fused_composite);
#ifdef GR2_HORIZON_NATIVE
        LOG_INFO(Render_Vulkan, "GR2port Horizon Look: creating fused composite pipeline");
#endif
        const std::array fused_set{g_fused_layout};
        g_fused_composite = CreateGraphicsPipeline(
            *g_device, {
                           .vertex = FULLSCREEN_VERT,
                           .fragment = Settings::Speedups()
                                           ? std::span<const u32>{TONEMAP_COMPOSITE_SPEEDUPS_FRAG}
                                           : std::span<const u32>{TONEMAP_COMPOSITE_FRAG},
                           .color = picture_format,
                           .push_constant_bytes = composite_push_bytes,
                           .set_layouts = fused_set,
                       });
        DestroyPipeline(*g_device, g_composite_hdr);
#ifdef GR2_HORIZON_NATIVE
        LOG_INFO(Render_Vulkan, "GR2port Horizon Look: creating HDR composite pipeline");
#endif
        const std::array hdr_colors{picture_format, Ui::GainFormat};
        g_composite_hdr =
            CreateGraphicsPipeline(*g_device, {
                                                  .vertex = FULLSCREEN_VERT,
                                                  .fragment = COMPOSITE_HDR_FRAG,
                                                  .colors = hdr_colors,
                                                  .push_constant_bytes = sizeof(HdrCompositePush),
                                                  .set_layouts = scene_set,
                                              });
        g_picture_format = picture_format;
    }
#ifdef GR2_HORIZON_NATIVE
    LOG_INFO(Render_Vulkan, "GR2port Horizon Look: resize finished");
#endif
    return g_composite.pipeline && g_fused_composite.pipeline && g_composite_hdr.pipeline;
}

vk::Image SceneImage() {
    return g_scene.image;
}

vk::ImageView SceneView() {
    return g_scene.view;
}

void RecordSky(vk::CommandBuffer cmd, u64 packet_address) {
    const auto& dl = g_device->dispatch;
    // A negative height keeps the game's y-up clip space, as in the scene's draws.
    const vk::Viewport viewport = Upscaler::SceneViewport(g_extent);
    const u64 sky = packet_address + Scene::SkyOffset;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_sky.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_sky.layout, 0, Textures::Set(), {},
                           dl);
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, g_extent}, dl);
    cmd.pushConstants(g_sky.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(sky), &sky,
                      dl);
    cmd.draw(3, 1, 0, 0, dl);
}

void RecordMeter(vk::CommandBuffer cmd, u64 packet_address) {
    const auto& dl = g_device->dispatch;
    if (!g_meter_cleared) {
        g_meter_cleared = true;
        cmd.fillBuffer(g_meter.buffer, 0, sizeof(MeterState), 0, dl);
        MeterBarrier(cmd, vk::PipelineStageFlagBits2::eClear, vk::AccessFlagBits2::eTransferWrite,
                     vk::PipelineStageFlagBits2::eComputeShader,
                     vk::AccessFlagBits2::eShaderStorageRead |
                         vk::AccessFlagBits2::eShaderStorageWrite);
    }
    g_meter_frame = (g_meter_frame + 1) % TileOffsetFrames;
    const LuminancePush luminance{
        .meter = g_meter.address,
        .size = {g_extent.width, g_extent.height},
        .offset = {TileOffsets[g_meter_frame % TileOffsets.size()],
                   TileOffsets[g_meter_frame / TileOffsets.size()]},
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_luminance.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_luminance.layout, 0, g_scene_set, {},
                           dl);
    cmd.pushConstants(g_luminance.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(luminance),
                      &luminance, dl);
    cmd.dispatch((g_extent.width + GroupPixels - 1) / GroupPixels,
                 (g_extent.height + GroupPixels - 1) / GroupPixels, 1, dl);
    MeterBarrier(
        cmd, vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite,
        vk::PipelineStageFlagBits2::eComputeShader,
        vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite);
    const u32 tiles = ((g_extent.width + TilePixels - 1) / TilePixels) *
                      ((g_extent.height + TilePixels - 1) / TilePixels);
    const ExposurePush exposure{
        .grade = packet_address + Scene::GradeOffset,
        .meter = g_meter.address,
        .tile_share = 1.0f / static_cast<float>(tiles),
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_exposure.pipeline, dl);
    cmd.pushConstants(g_exposure.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(exposure),
                      &exposure, dl);
    cmd.dispatch(1, 1, 1, dl);
    // Also covers the next frame's measure of the sum this program clears.
    MeterBarrier(
        cmd, vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite,
        vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
        vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite);
}

namespace {

// The game's bloom passes 0 and 1b: the scene's depth at the bloom's size, then the televisions'
// glow added into target where that depth shows them, which leaves target for the blur to read.
void RecordGlow(vk::CommandBuffer cmd, const Scene::Header& header, u64 packet_address, u32 slot,
                const Image& target, const GlowDraws& character_glow) {
    const u32 count = header.draw_commands[static_cast<u32>(Scene::DrawList::VisionGlow)];
    const u32 characters = header.draw_commands[static_cast<u32>(Scene::DrawList::CharacterGlow)];
    if ((count == 0 && characters == 0) || !g_glow_depth.image) {
        return;
    }
    const auto& dl = g_device->dispatch;
    constexpr auto Tests = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                           vk::PipelineStageFlagBits2::eLateFragmentTests;
    ImageBarrier(
        *g_device, cmd, target.image, vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::ImageLayout::eColorAttachmentOptimal, vk::PipelineStageFlagBits2::eFragmentShader,
        vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite);
    // The last frame's glow tested against the depth.
    const vk::ImageMemoryBarrier2 depth_barrier{
        .srcStageMask = Tests,
        .srcAccessMask = vk::AccessFlagBits2::eNone,
        .dstStageMask = Tests,
        .dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                         vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
        .image = g_glow_depth.image,
        .subresourceRange = {vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1},
    };
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &depth_barrier},
                         dl);
    const vk::RenderingAttachmentInfo color{
        .imageView = target.view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    const vk::RenderingAttachmentInfo depth{
        .imageView = g_glow_depth.view,
        .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eDontCare,
        .storeOp = vk::AttachmentStoreOp::eDontCare,
    };
    cmd.beginRendering({.renderArea = {{0, 0}, target.extent},
                        .layerCount = 1,
                        .colorAttachmentCount = 1,
                        .pColorAttachments = &color,
                        .pDepthAttachment = &depth},
                       dl);
    const float width = static_cast<float>(target.extent.width);
    const float height = static_cast<float>(target.extent.height);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, target.extent}, dl);
    cmd.setViewport(0, vk::Viewport{.width = width, .height = height, .maxDepth = 1.0f}, dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_glow_depth_copy.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_glow_depth_copy.layout, 0,
                           g_extract_set, {}, dl);
    cmd.draw(3, 1, 0, 0, dl);
    if (count != 0) {
        // A negative height keeps the game's y-up clip space.
        cmd.setViewport(
            0, vk::Viewport{.y = height, .width = width, .height = -height, .maxDepth = 1.0f}, dl);
        const GlowPush push{
            .draws = packet_address + Scene::DrawsOffset,
            .characters = packet_address + Scene::CharactersOffset(header.room),
            .decals = packet_address + Scene::DecalsOffset(header.room),
            .light = packet_address + Scene::LightOffset,
            .target_inverse = {1.0f / width, -1.0f / height},
            .unused = {},
            .character_room = header.room.characters,
            .padding = 0,
        };
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_glow.pipeline, dl);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_glow.layout, 0, Textures::Set(),
                               {}, dl);
        cmd.pushConstants(g_glow.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(push),
                          &push, dl);
        MergedDraws::Draw(cmd, Scene::DrawList::VisionGlow, slot);
    }
    // The game draws category 9 after 25.
    if (characters != 0) {
        character_glow(cmd, target.extent);
    }
    cmd.endRendering(dl);
    ImageBarrier(
        *g_device, cmd, target.image, vk::ImageLayout::eColorAttachmentOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eFragmentShader,
        vk::AccessFlagBits2::eShaderSampledRead);
}

} // namespace

void RecordBloom(vk::CommandBuffer cmd, const Scene::Header& header, u64 packet_address, u32 slot,
                 const GlowDraws& character_glow) {
    const auto& dl = g_device->dispatch;
    const u32 bloom = header.bloom;
    if (!g_bloom_cleared) {
        g_bloom_cleared = true;
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        for (const Image& image : g_bloom) {
            ImageBarrier(*g_device, cmd, image.image, vk::ImageLayout::eUndefined,
                         vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eNone,
                         vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eClear,
                         vk::AccessFlagBits2::eTransferWrite);
            cmd.clearColorImage(image.image, vk::ImageLayout::eTransferDstOptimal,
                                vk::ClearColorValue{.float32 = std::array<float, 4>{}}, range, dl);
            ImageBarrier(*g_device, cmd, image.image, vk::ImageLayout::eTransferDstOptimal,
                         vk::ImageLayout::eShaderReadOnlyOptimal,
                         vk::PipelineStageFlagBits2::eClear, vk::AccessFlagBits2::eTransferWrite,
                         vk::PipelineStageFlagBits2::eFragmentShader,
                         vk::AccessFlagBits2::eShaderSampledRead);
        }
    }
    if (!g_bloom_enabled || (bloom & Scene::BloomOn) == 0) {
        g_bloom_ran = false;
        return;
    }
    // As the game: the image after the last bloom's, or the first after a frame without bloom.
    const u32 current = g_bloom_ran ? (g_bloom_image + 1) % BloomImages : 0;
    const u32 next = (current + 1) % BloomImages;
    const u64 grade = packet_address + Scene::GradeOffset;
    const ExtractPush extract{
        .grade = grade,
        .scene_pixel = {1.0f / static_cast<float>(g_extent.width),
                        1.0f / static_cast<float>(g_extent.height)},
    };
    BloomPass(cmd, g_bloom[current], g_extract, g_extract_set, &extract, sizeof(extract));
    RecordGlow(cmd, header, packet_address, slot, g_bloom[current], character_glow);
    const vk::Extent2D size = g_bloom[current].extent;
    const BlurPush across{
        .grade = grade,
        .step = {1.0f / static_cast<float>(size.width), 0.0f},
    };
    BloomPass(cmd, g_bloom[next], g_blur, g_across_sets[current], &across, sizeof(across));
    const BlurPush down{
        .grade = grade,
        .step = {0.0f, 1.0f / static_cast<float>(size.height)},
        .feedback = g_bloom_ran && (bloom & Scene::BloomFeedback) != 0 ? 1u : 0u,
    };
    BloomPass(cmd, g_bloom[current], g_blur, g_down_sets[current], &down, sizeof(down));
    g_bloom_image = current;
    g_bloom_ran = true;
}

void RecordAntialias(vk::CommandBuffer cmd, u64 packet_address, const u8* packet, bool hdr,
                     vk::Extent2D world, vk::QueryPool query_pool, u32 upscaler_start_query,
                     u32 upscaler_end_query) {
    const auto& dl = g_device->dispatch;
    constexpr auto Compute = vk::PipelineStageFlagBits2::eComputeShader;
    constexpr auto Fragment = vk::PipelineStageFlagBits2::eFragmentShader;
    constexpr auto Read = vk::AccessFlagBits2::eShaderSampledRead;
    const auto write_zero_upscaler = [&] {
        if (query_pool) {
            cmd.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, query_pool,
                                upscaler_start_query, dl);
            cmd.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, query_pool,
                                upscaler_end_query, dl);
        }
    };
    if (!g_decode_ready) {
        g_decode_ready = true;
        ImageBarrier(*g_device, cmd, g_decode.image, vk::ImageLayout::eUndefined,
                     vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eNone,
                     vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eCopy,
                     vk::AccessFlagBits2::eTransferWrite);
        cmd.copyBufferToImage(g_decode_texels.buffer, g_decode.image,
                              vk::ImageLayout::eTransferDstOptimal,
                              vk::BufferImageCopy{
                                  .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                                  .imageExtent = {256, 1, 1},
                              },
                              dl);
        ImageBarrier(*g_device, cmd, g_decode.image, vk::ImageLayout::eTransferDstOptimal,
                     vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eCopy,
                     vk::AccessFlagBits2::eTransferWrite, Fragment, Read);
    }
    // The last frame's fused composite wrote no picture for the antialiasing's history.
    if (g_antialias_enabled && g_fused) {
        g_antialiased_cleared = false;
    }
    if (!g_antialiased_cleared) {
        g_antialiased_cleared = true;
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        for (const Image& image : g_antialiased) {
            ImageBarrier(*g_device, cmd, image.image, vk::ImageLayout::eUndefined,
                         vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eNone,
                         vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eClear,
                         vk::AccessFlagBits2::eTransferWrite);
            cmd.clearColorImage(image.image, vk::ImageLayout::eTransferDstOptimal,
                                vk::ClearColorValue{.float32 = std::array<float, 4>{}}, range, dl);
            ImageBarrier(*g_device, cmd, image.image, vk::ImageLayout::eTransferDstOptimal,
                         vk::ImageLayout::eShaderReadOnlyOptimal,
                         vk::PipelineStageFlagBits2::eClear, vk::AccessFlagBits2::eTransferWrite,
                         Compute | Fragment, Read);
        }
    }
    if (Upscaler::IsSpatial() && !g_render_aa_cleared) {
        g_render_aa_cleared = true;
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        for (const Image& image : g_render_aa) {
            if (!image.image) {
                continue;
            }
            ImageBarrier(*g_device, cmd, image.image, vk::ImageLayout::eUndefined,
                         vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eNone,
                         vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eClear,
                         vk::AccessFlagBits2::eTransferWrite);
            cmd.clearColorImage(image.image, vk::ImageLayout::eTransferDstOptimal,
                                vk::ClearColorValue{.float32 = std::array<float, 4>{}}, range, dl);
            ImageBarrier(*g_device, cmd, image.image, vk::ImageLayout::eTransferDstOptimal,
                         vk::ImageLayout::eShaderReadOnlyOptimal,
                         vk::PipelineStageFlagBits2::eClear, vk::AccessFlagBits2::eTransferWrite,
                         Compute | Fragment, Read);
        }
    }
    const CompositePush tonemap{
        .grade = packet_address + Scene::GradeOffset,
        .meter = g_meter.address,
    };
    // With neither antialiasing nor an upscaler, the tonemap on Turnip encodes the picture itself,
    // as antialias_off.comp would, which spares writing and reading back the toned scene. It
    // rounds as an Adreno stores the toned scene (0 of 147 million pixels differ); other GPUs may
    // round otherwise.
    const bool encoded = !hdr && !Upscaler::Active() && !g_antialias_enabled &&
                         g_device->driver_id == vk::DriverId::eMesaTurnip;
    // Where the composite reads each pixel of the picture at its own place, without the lens and
    // at the picture's size, it tones the scene itself, which spares writing and reading back the
    // picture. It matches a composite that fetches each texel of the picture (0 of 157 million
    // pixels differ); the bilinear read blends a 256th of a neighbour into about 1% of them.
    Scene::Grade grade;
    std::memcpy(&grade, packet + Scene::GradeOffset, sizeof(grade));
    g_fused = encoded && grade.distorted == 0 && world == g_picture_extent;
    if (g_fused) {
        write_zero_upscaler();
        return;
    }
    if (!encoded) {
        FullscreenPass(cmd, g_toned, g_tonemap, g_composite_sets[g_bloom_image], &tonemap,
                       sizeof(tonemap), Compute | Fragment);
        PassTimes::Mark(cmd, PassTimes::Pass::Tonemap);
    }
    g_antialiased_image = (g_antialiased_image + 1) % AntialiasImages;
    if (encoded) {
        // The picture reads the output, and the next frame reads it as its history.
        FullscreenPass(cmd, g_antialiased[g_antialiased_image], g_tonemap_encode,
                       g_composite_sets[g_bloom_image], &tonemap, sizeof(tonemap),
                       Compute | Fragment);
        PassTimes::Mark(cmd, PassTimes::Pass::Tonemap);
        write_zero_upscaler();
        return;
    }
    const vk::Image output = g_antialiased[g_antialiased_image].image;
    constexpr auto ColorOut = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
    // The last frame read this image as its history.
    ImageBarrier(*g_device, cmd, output, vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral,
                 Compute | Fragment, vk::AccessFlagBits2::eNone, Compute | ColorOut,
                 vk::AccessFlagBits2::eShaderStorageWrite |
                     vk::AccessFlagBits2::eColorAttachmentWrite);
    const Image& picture = g_antialiased[g_antialiased_image];
    vk::ImageView spatial_color = g_toned.view;
    if (Upscaler::IsSpatial() && g_antialias_enabled && g_render_aa[g_antialiased_image].image) {
        const Image& render_out = g_render_aa[g_antialiased_image];
        ImageBarrier(*g_device, cmd, render_out.image, vk::ImageLayout::eUndefined,
                     vk::ImageLayout::eGeneral, Compute, vk::AccessFlagBits2::eNone, Compute,
                     vk::AccessFlagBits2::eShaderStorageWrite);
        const u64 constants = g_antialias_constants.address;
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_antialias.pipeline, dl);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_antialias.layout, 0,
                               g_render_aa_sets[g_antialiased_image], {}, dl);
        cmd.pushConstants(g_antialias.layout, vk::ShaderStageFlagBits::eCompute, 0,
                          sizeof(constants), &constants, dl);
        cmd.dispatch((g_extent.width + AntialiasGroupPixels - 1) / AntialiasGroupPixels,
                     (g_extent.height + AntialiasGroupPixels - 1) / AntialiasGroupPixels, 1, dl);
        ImageBarrier(*g_device, cmd, render_out.image, vk::ImageLayout::eGeneral,
                     vk::ImageLayout::eShaderReadOnlyOptimal, Compute,
                     vk::AccessFlagBits2::eShaderStorageWrite, Compute | Fragment, Read);
        spatial_color = g_render_aa_read[g_antialiased_image];
    }
    // The upscaler fills the picture from the toned scene: its sRGB, or an output image that the
    // encode writes the sRGB of.
    if (query_pool) {
        cmd.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, query_pool,
                            upscaler_start_query, dl);
    }
    const bool upscaler_active = Upscaler::Active();
    const bool upscaler_encoded =
        upscaler_active && Upscaler::Record(cmd, picture.image, picture.view, spatial_color);
    if (query_pool) {
        cmd.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, query_pool,
                            upscaler_end_query, dl);
    }
    PassTimes::Mark(cmd, PassTimes::Pass::Upscaler);
    if (!upscaler_encoded) {
        if (upscaler_active) {
            const Pipeline& encode = g_sharpening > 0.0f ? g_upscale_sharpen : g_antialias_off;
            cmd.bindPipeline(vk::PipelineBindPoint::eCompute, encode.pipeline, dl);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, encode.layout, 0,
                                   g_upscaled_sets[g_antialiased_image], {}, dl);
            if (g_sharpening > 0.0f) {
                cmd.pushConstants(encode.layout, vk::ShaderStageFlagBits::eCompute, 0,
                                  sizeof(g_sharpening), &g_sharpening, dl);
            }
        } else {
            const u64 constants = g_antialias_constants.address;
            const Pipeline& pipeline = g_antialias_enabled ? g_antialias : g_antialias_off;
            cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline.pipeline, dl);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, pipeline.layout, 0,
                                   g_antialias_sets[g_antialiased_image], {}, dl);
            if (g_antialias_enabled) {
                cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eCompute, 0,
                                  sizeof(constants), &constants, dl);
            }
        }
        cmd.dispatch((g_picture_extent.width + AntialiasGroupPixels - 1) / AntialiasGroupPixels,
                     (g_picture_extent.height + AntialiasGroupPixels - 1) / AntialiasGroupPixels, 1,
                     dl);
    }
    // The picture reads the output, and the next frame reads it as its history.
    ImageBarrier(*g_device, cmd, output, vk::ImageLayout::eGeneral,
                 vk::ImageLayout::eShaderReadOnlyOptimal, Compute | ColorOut,
                 vk::AccessFlagBits2::eShaderStorageWrite |
                     vk::AccessFlagBits2::eColorAttachmentWrite,
                 Compute | Fragment, Read);
}

void RecordComposite(vk::CommandBuffer cmd, u64 packet_address, const u8* packet,
                     vk::Extent2D extent, float peak) {
    const auto& dl = g_device->dispatch;
    const vk::Viewport viewport{
        .x = 0.0f,
        .y = 0.0f,
        .width = static_cast<float>(extent.width),
        .height = static_cast<float>(extent.height),
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    const HdrCompositePush push{
        .composite =
            {
                .grade = packet_address + Scene::GradeOffset,
                .meter = g_meter.address,
            },
        .peak = peak,
    };
    const bool hdr = peak > 0.0f;
    const Pipeline& pipeline = hdr ? g_composite_hdr : g_fused ? g_fused_composite : g_composite;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.pipeline, dl);
    cmd.bindDescriptorSets(
        vk::PipelineBindPoint::eGraphics, pipeline.layout, 0,
        g_fused ? g_fused_sets[g_bloom_image] : g_picture_sets[g_antialiased_image], {}, dl);
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, extent}, dl);
    if (!hdr && Settings::Speedups()) {
        Scene::Grade grade;
        std::memcpy(&grade, packet + Scene::GradeOffset, sizeof(grade));
        KnotsCompositePush knots_push{.composite = push.composite};
        for (u32 channel = 0; channel < 3; channel++) {
            auto& knots = knots_push.knots[channel];
            knots[0] = grade.knots[channel][0];
            for (u32 i = 0; i < 7; i++) {
                knots[i + 1] = grade.knots[channel][i];
            }
            knots[8] = grade.knots[channel][6];
        }
        cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0,
                          sizeof(knots_push), &knots_push, dl);
    } else {
        cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0,
                          hdr ? u32{sizeof(push)} : u32{sizeof(push.composite)}, &push, dl);
    }
    cmd.draw(3, 1, 0, 0, dl);
}

void LogAndReadMeter(vk::CommandBuffer cmd, const u8* packet) {
    const auto& dl = g_device->dispatch;
    Scene::Header header;
    std::memcpy(&header, packet, sizeof(header));
    Scene::Sky sky;
    std::memcpy(&sky, packet + Scene::SkyOffset, sizeof(sky));
    Scene::Grade grade;
    std::memcpy(&grade, packet + Scene::GradeOffset, sizeof(grade));
    MeterState meter;
    std::memcpy(&meter, g_meter_read.mapped, sizeof(meter));
    const float* knots = grade.knots[0];
    LOG_INFO(Render_Vulkan,
             "GR2port look: exposure {:.3f} stops, range {:.3f}, speed {:.4f}, key {:.3f}; last "
             "read exposure {:.3f}, adapted {:.4f}; saturation {:.3f}, lens {}; R curve {:.3f} "
             "{:.3f} {:.3f} {:.3f} {:.3f} {:.3f} {:.3f}",
             grade.exposure, grade.adaption_range, grade.adaption_speed, grade.key_value,
             meter.exposure, meter.adapted, grade.saturation, grade.distorted, knots[0], knots[1],
             knots[2], knots[3], knots[4], knots[5], knots[6]);
    LOG_INFO(Render_Vulkan,
             "GR2port bloom: flags {}, low ({:.3f} {:.3f} {:.3f} {:.3f}), high ({:.3f} {:.3f} "
             "{:.3f} {:.3f}), correction ({:.3f} {:.3f} {:.3f} {:.3f}), depths ({:.3f} {:.3f} "
             "{:.3f} {:.3f}), strength ({:.3f} {:.3f} {:.3f}), width ({:.3f} {:.3f}), feedback "
             "{:.3f}",
             header.bloom, grade.bloom_low[0], grade.bloom_low[1], grade.bloom_low[2],
             grade.bloom_low[3], grade.bloom_high[0], grade.bloom_high[1], grade.bloom_high[2],
             grade.bloom_high[3], grade.bloom_correction[0], grade.bloom_correction[1],
             grade.bloom_correction[2], grade.bloom_correction[3], grade.bloom_depths[0],
             grade.bloom_depths[1], grade.bloom_depths[2], grade.bloom_depths[3],
             grade.bloom_strength[0], grade.bloom_strength[1], grade.bloom_strength[2],
             grade.bloom_width[0], grade.bloom_width[1], grade.bloom_feedback);
    if (header.sky == 0) {
        LOG_INFO(Render_Vulkan, "GR2port sky: none, background ({:.3f} {:.3f} {:.3f})",
                 header.background[0], header.background[1], header.background[2]);
    } else {
        LOG_INFO(Render_Vulkan,
                 "GR2port sky: cube maps {} {} (blend {:.3f}), clouds {} opacity {:.3f}, sun "
                 "({:.2f} {:.2f} {:.2f}) size {:.4f} outer {:.2f} direction ({:.3f} {:.3f} {:.3f})",
                 sky.cubes[0], sky.cubes[1], sky.blend, sky.cloud, sky.cloud_color[3],
                 sky.sun_color[0], sky.sun_color[1], sky.sun_color[2], sky.sun_size, sky.sun_outer,
                 sky.sun_direction[0], sky.sun_direction[1], sky.sun_direction[2]);
    }
    Scene::Light light;
    std::memcpy(&light, packet + Scene::LightOffset, sizeof(light));
    const float* projection = light.shadow_projection[0];
    LOG_INFO(Render_Vulkan,
             "GR2port world: ambient cube maps {} {} and {} {} (blend {:.3f}), strength {:.3f}, "
             "{} occluders, toning {:.3f}, gradation from {:.1f} over {:.1f}, background from "
             "{:.1f} over {:.1f} strength {:.3f} level {:.2f}, shadows split at {:.1f} {:.1f}, end "
             "at {:.1f}; first cascade rows ({:.4f} {:.4f} {:.4f} {:.4f}) ({:.4f} {:.4f} {:.4f} "
             "{:.4f}) ({:.4f} {:.4f} {:.4f} {:.4f}) ({:.4f} {:.4f} {:.4f} {:.4f})",
             light.radiance[0], light.irradiance[0], light.radiance[1], light.irradiance[1],
             light.ibl_blend, light.ibl_intensity, light.occluders, light.toning,
             light.gradation_start, 1.0f / light.gradation_range, light.background_start,
             1.0f / light.background_range, light.background_intensity, light.background_lod,
             light.split_depths[1], light.split_depths[2], light.shadow_fade_start + 10.0f,
             projection[0], projection[1], projection[2], projection[3], projection[4],
             projection[5], projection[6], projection[7], projection[8], projection[9],
             projection[10], projection[11], projection[12], projection[13], projection[14],
             projection[15]);
    u32 without_normal_map = 0;
    u32 without_detail = 0;
    u32 without_reflection = 0;
    u32 translucent = 0;
    for (u32 i = 0; i < header.characters; i++) {
        Scene::Character character;
        std::memcpy(&character,
                    packet + Scene::CharactersOffset(header.room) + i * sizeof(character),
                    sizeof(character));
        without_normal_map += character.normal_map == 0;
        without_detail += character.detail == 0;
        without_reflection += character.reflection == 0;
        translucent += character.pixel_constants[SelfTranslucencyConstant] != 0;
    }
    LOG_INFO(Render_Vulkan,
             "GR2port characters: {} draws, {} without a normal map, {} without a detail map, {} "
             "without a reflection map, {} with self-translucency",
             header.characters, without_normal_map, without_detail, without_reflection,
             translucent);
    if (!g_meter_cleared) {
        return;
    }
    MeterBarrier(cmd, vk::PipelineStageFlagBits2::eComputeShader,
                 vk::AccessFlagBits2::eShaderStorageWrite, vk::PipelineStageFlagBits2::eCopy,
                 vk::AccessFlagBits2::eTransferRead);
    const vk::BufferCopy region{.size = sizeof(MeterState)};
    cmd.copyBuffer(g_meter.buffer, g_meter_read.buffer, region, dl);
}

} // namespace Gr2Port::Look
