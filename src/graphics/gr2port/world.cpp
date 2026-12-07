// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <utility>

#include "common/logging/log.h"
#include "graphics/gr2port/catcher_counts.h"
#include "graphics/gr2port/catcher_note.h"
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/merged_draws.h"
#include "graphics/gr2port/metaballs.h"
#include "graphics/gr2port/particles.h"
#include "graphics/gr2port/pass_times.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/point_lights.h"
#include "graphics/gr2port/scene_ring.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/shaders/deferred_frag.h"
#include "graphics/gr2port/shaders/deferred_speedups_frag.h"
#include "graphics/gr2port/shaders/fullscreen_vert.h"
#include "graphics/gr2port/shaders/occlusion_comp.h"
#include "graphics/gr2port/shaders/occlusion_depth_comp.h"
#include "graphics/gr2port/shaders/world_alpha_catcher_frag.h"
#include "graphics/gr2port/shaders/world_alpha_frag.h"
#include "graphics/gr2port/shaders/world_catcher_frag.h"
#include "graphics/gr2port/shaders/world_decal_frag.h"
#include "graphics/gr2port/shaders/world_decal_speedups_frag.h"
#include "graphics/gr2port/shaders/world_decal_vert.h"
#include "graphics/gr2port/shaders/world_frag.h"
#include "graphics/gr2port/shaders/world_lines_comp.h"
#include "graphics/gr2port/shaders/world_speedups_vert.h"
#include "graphics/gr2port/shaders/world_vert.h"
#include "graphics/gr2port/shadow_trace.h"
#include "graphics/gr2port/shadows.h"
#include "graphics/gr2port/textures.h"
#include "graphics/gr2port/upscaler.h"
#include "graphics/gr2port/vegetation.h"
#include "graphics/gr2port/world.h"

namespace Gr2Port::World {

namespace {

struct SurfacePush {
    u64 draws;
    u64 materials;
    u64 layer_materials;
};

struct DecalPush {
    u64 decals;
    u64 light;
};

// The light block, the point lights and their grid.
struct LightPush {
    u64 light;
    u64 point_lights;
    u64 grid;
    // With Speedups, what shows where no surface lies.
    alignas(16) float background[4];
};

// The light block, and the frame's place in the game's cycle of 26 frames.
struct FramePush {
    u64 light;
    s32 frame;
    /// 1 for the lines' comic look's outlines; 0 for the game's lines and the occlusion.
    u32 comic;
};

// The world's lines and its ambient occlusion: their value, the scaled distance, the samples
// averaged. Two images of each take turns as the frame's output and the last frame's history.
constexpr vk::Format LinesFormat = vk::Format::eR16G16B16A16Sfloat;
constexpr u32 LineImages = 2;
constexpr s32 LineFrames = 26;
constexpr u32 LinesGroupPixels = 16;
// The occlusion's depth levels 1 to 5, as the mips of one half-size image.
constexpr vk::Format DepthLevelFormat = vk::Format::eR32Sfloat;
constexpr u32 DepthLevels = 5;
constexpr u32 DepthLevelMinSize = 1u << DepthLevels;
// A decal's box, as twelve triangles.
constexpr u32 DecalBoxVertices = 36;
// The depth bias of a decal's front faces, in the depth format's steps and by the faces' slope.
constexpr float DecalDepthBias = 8192.0f;
constexpr float DecalSlopeBias = 2.0f;

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
// Below Original, the occlusion images are half the scene's size and the light pass filters them
// up; the occlusion computes every second pixel along each axis.
bool g_half_occlusion = false;
bool g_draw_decals = true;
std::array<Image, SurfaceFormats.size()> g_surfaces;
vk::Extent2D g_extent;
vk::Sampler g_sampler;
vk::Sampler g_linear_sampler;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorSetLayout g_lines_layout;
vk::DescriptorSetLayout g_occlusion_layout;
vk::DescriptorSetLayout g_depth_level_layout;
vk::DescriptorPool g_pool;
// Each indexed by the image that holds the frame's lines and occlusion.
std::array<vk::DescriptorSet, LineImages> g_sets;
std::array<vk::DescriptorSet, LineImages> g_lines_sets;
std::array<vk::DescriptorSet, LineImages> g_occlusion_sets;
std::array<Image, LineImages> g_lines;
std::array<Image, LineImages> g_occlusion;
bool g_lines_cleared = false;
u32 g_lines_image = 0;
s32 g_lines_frame = 0;
Image g_depth_levels;
std::array<vk::ImageView, DepthLevels> g_depth_level_views;
std::array<vk::DescriptorSet, 1> g_depth_level_set;
// The surface pipelines, in the order of the draw lists.
std::array<Pipeline, 4> g_surface_pipelines;
Pipeline g_decals;
// For a decal whose box is whole inside the view's depth: the box's front faces, which fail where
// the surface is nearer than they are.
Pipeline g_front_decals;
Pipeline g_light;
Pipeline g_lines_pipeline;
Pipeline g_occlusion_pipeline;
Pipeline g_depth_level_pipeline;

template <size_t N>
bool AllocateSets(const Device& d, vk::DescriptorSetLayout layout,
                  std::array<vk::DescriptorSet, N>& sets) {
    std::array<vk::DescriptorSetLayout, N> layouts;
    layouts.fill(layout);
    const auto [result, allocated] = d.device.allocateDescriptorSets(
        {.descriptorPool = g_pool, .descriptorSetCount = N, .pSetLayouts = layouts.data()},
        d.dispatch);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    std::ranges::copy(allocated, sets.begin());
    return true;
}

bool CreateSet(const Device& d) {
    const auto& dl = d.dispatch;
    const vk::SamplerCreateInfo sampler_info{
        .magFilter = vk::Filter::eNearest,
        .minFilter = vk::Filter::eNearest,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
    };
    g_sampler = d.device.createSampler(sampler_info, nullptr, dl).value;
    vk::SamplerCreateInfo linear_info = sampler_info;
    linear_info.magFilter = vk::Filter::eLinear;
    linear_info.minFilter = vk::Filter::eLinear;
    g_linear_sampler = d.device.createSampler(linear_info, nullptr, dl).value;
    constexpr auto Combined = vk::DescriptorType::eCombinedImageSampler;
    constexpr auto Storage = vk::DescriptorType::eStorageImage;
    constexpr auto Compute = vk::ShaderStageFlagBits::eCompute;
    // Depth, the surfaces, the lines, the occlusion and ShadowTrace's shadows.
    std::array<vk::DescriptorSetLayoutBinding, 4 + SurfaceFormats.size()> bindings;
    for (u32 i = 0; i < bindings.size(); i++) {
        bindings[i] = {i, Combined, 1, vk::ShaderStageFlagBits::eFragment,
                       (i == 5) ? nullptr : &g_sampler};
    }
    const std::array<vk::DescriptorSetLayoutBinding, 4> line_bindings{{
        {0, Combined, 1, Compute, &g_sampler},
        {1, Combined, 1, Compute, &g_linear_sampler},
        {2, Combined, 1, Compute, &g_linear_sampler},
        {3, Storage, 1, Compute},
    }};
    const std::array<vk::DescriptorSetLayoutBinding, 6> occlusion_bindings{{
        {0, Combined, 1, Compute, &g_sampler},
        {1, Combined, 1, Compute, &g_sampler},
        {2, Combined, 1, Compute, &g_sampler},
        {3, Combined, 1, Compute, &g_linear_sampler},
        {4, Storage, 1, Compute},
        {5, Combined, 1, Compute, &g_sampler},
    }};
    const std::array<vk::DescriptorSetLayoutBinding, 3> depth_level_bindings{{
        {0, Combined, 1, Compute, &g_sampler},
        {1, Storage, DepthLevels, Compute},
        {2, Combined, 1, Compute, &g_sampler},
    }};
    g_set_layout = CreateSetLayout(d, bindings);
    g_lines_layout = CreateSetLayout(d, line_bindings);
    g_occlusion_layout = CreateSetLayout(d, occlusion_bindings);
    g_depth_level_layout = CreateSetLayout(d, depth_level_bindings);
    const std::array<vk::DescriptorPoolSize, 2> sizes{{
        {Combined, LineImages * static_cast<u32>(bindings.size() + 3 + 5) + 2},
        {Storage, 2 * LineImages + DepthLevels},
    }};
    g_pool = d.device
                 .createDescriptorPool({.maxSets = 3 * LineImages + 1,
                                        .poolSizeCount = static_cast<u32>(sizes.size()),
                                        .pPoolSizes = sizes.data()},
                                       nullptr, dl)
                 .value;
    if (!g_sampler || !g_linear_sampler || !g_set_layout || !g_lines_layout ||
        !g_occlusion_layout || !g_depth_level_layout || !g_pool) {
        return false;
    }
    return AllocateSets(d, g_set_layout, g_sets) && AllocateSets(d, g_lines_layout, g_lines_sets) &&
           AllocateSets(d, g_occlusion_layout, g_occlusion_sets) &&
           AllocateSets(d, g_depth_level_layout, g_depth_level_set);
}

// Makes a compute pass's image writes readable, and orders the next frames' writes after this
// frame's reads of the images.
void WrittenBarrier(vk::CommandBuffer cmd) {
    const vk::PipelineStageFlags2 stages =
        vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eFragmentShader;
    const vk::MemoryBarrier2 written{
        .srcStageMask = stages,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask = stages,
        .dstAccessMask =
            vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageWrite,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &written},
                         g_device->dispatch);
}

Pipeline CreateSurfacePipeline(const Device& d, vk::Format depth_format,
                               std::span<const u32> fragment, vk::CullModeFlags cull) {
    static_assert(sizeof(SurfacePush) <= Catcher::Counts::Offset);
    const std::array texture_set{Textures::SetLayout()};
    const Pipeline pipeline = CreateGraphicsPipeline(
        d, {
               .vertex = Settings::Speedups() ? std::span<const u32>{WORLD_SPEEDUPS_VERT}
                                              : std::span<const u32>{WORLD_VERT},
               .fragment = fragment,
               .colors = SurfaceFormats,
               .depth = depth_format,
               .cull = cull,
               .depth_test = true,
               .push_constant_bytes = Catcher::Counts::PushBytes(sizeof(SurfacePush)),
               .set_layouts = texture_set,
           });
    Catcher::Counts::Counting(pipeline, vk::ShaderStageFlagBits::eAllGraphics);
    return pipeline;
}

// The game's Decal pass, with the surfaces drawn so far as attachments and depth readable: the back
// faces of each decal's box cover its pixels once, and blend the decal into what the box holds.
void RecordDecals(vk::CommandBuffer cmd, u32 decals, std::span<const u8> fronts, u64 address,
                  const Image& depth, std::span<const vk::RenderingAttachmentInfo> colors) {
    const auto& dl = g_device->dispatch;
    const vk::PipelineStageFlags2 depth_tests = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                                vk::PipelineStageFlagBits2::eLateFragmentTests;
    const vk::AccessFlags2 depth_writes = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                                          vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    const vk::MemoryBarrier2 surfaces_written{
        .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .dstAccessMask =
            vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite,
    };
    vk::ImageMemoryBarrier2 depth_barrier{
        .srcStageMask = depth_tests,
        .srcAccessMask = depth_writes,
        .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
        .oldLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
        .newLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
        .image = depth.image,
        .subresourceRange = {vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1},
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1,
                          .pMemoryBarriers = &surfaces_written,
                          .imageMemoryBarrierCount = 1,
                          .pImageMemoryBarriers = &depth_barrier},
                         dl);
    // The depth the pixel program reads is also the front faces' test.
    const vk::RenderingAttachmentInfo depth_attachment{
        .imageView = depth.view,
        .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eNone,
    };
    cmd.beginRendering({.renderArea = {{0, 0}, g_extent},
                        .layerCount = 1,
                        .colorAttachmentCount = static_cast<u32>(colors.size()),
                        .pColorAttachments = colors.data(),
                        .pDepthAttachment = &depth_attachment},
                       dl);
    const std::array sets{Textures::Set(), g_sets[0]};
    const DecalPush push{
        .decals = address + Scene::WorldDecalsOffset,
        .light = address + Scene::LightOffset,
    };
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_decals.layout, 0, sets, {}, dl);
    cmd.pushConstants(g_decals.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(push),
                      &push, dl);
    // The decals in their order, each run of one kind as a draw.
    for (u32 first = 0; first < decals;) {
        const bool front = first < fronts.size() && fronts[first] != 0;
        u32 end = first + 1;
        while (end < decals && (end < fronts.size() && fronts[end] != 0) == front) {
            end++;
        }
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                         front ? g_front_decals.pipeline : g_decals.pipeline, dl);
        if (front) {
            // The front faces' depth is nearer by more than the rasterizer's and the pixel
            // program's differences, so a pixel whose surface is in the box passes.
            cmd.setDepthBias(DecalDepthBias, 0.0f, DecalSlopeBias, dl);
        }
        cmd.draw(DecalBoxVertices, end - first, 0, first, dl);
        first = end;
    }
    cmd.endRendering(dl);
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eNone;
    depth_barrier.dstStageMask = depth_tests;
    depth_barrier.dstAccessMask = depth_writes;
    depth_barrier.oldLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    depth_barrier.newLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
    cmd.pipelineBarrier2({.memoryBarrierCount = 1,
                          .pMemoryBarriers = &surfaces_written,
                          .imageMemoryBarrierCount = 1,
                          .pImageMemoryBarriers = &depth_barrier},
                         dl);
}

// The first frame after Resize clears the lines and occlusion and readies the depth levels, for
// the passes that write them and the light pass that reads them. Each frame then turns to its
// output image and to the next frame of the game's cycle.
void StartHistories(vk::CommandBuffer cmd) {
    const auto& dl = g_device->dispatch;
    if (!g_lines_cleared) {
        g_lines_cleared = true;
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        const std::array histories{g_lines[0].image, g_lines[1].image, g_occlusion[0].image,
                                   g_occlusion[1].image};
        std::array<vk::ImageMemoryBarrier2, histories.size() + 1> barriers;
        for (u32 i = 0; i < barriers.size(); i++) {
            barriers[i] = {
                .dstStageMask = vk::PipelineStageFlagBits2::eClear,
                .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
                .oldLayout = vk::ImageLayout::eUndefined,
                .newLayout = vk::ImageLayout::eGeneral,
                .image = i < histories.size() ? histories[i] : g_depth_levels.image,
                .subresourceRange = range,
            };
        }
        barriers.back().subresourceRange.levelCount = DepthLevels;
        cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(barriers.size()),
                              .pImageMemoryBarriers = barriers.data()},
                             dl);
        for (const vk::Image image : histories) {
            cmd.clearColorImage(image, vk::ImageLayout::eGeneral,
                                vk::ClearColorValue{.float32 = std::array<float, 4>{}}, range, dl);
        }
        const vk::MemoryBarrier2 cleared{
            .srcStageMask = vk::PipelineStageFlagBits2::eClear,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader |
                            vk::PipelineStageFlagBits2::eFragmentShader,
            .dstAccessMask =
                vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageWrite,
        };
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &cleared}, dl);
    }
    g_lines_image = (g_lines_image + 1) % LineImages;
    g_lines_frame = (g_lines_frame + 1) % LineFrames;
}

bool BuildOcclusionPipeline(const Device& device) {
    const std::array occlusion_sets{g_occlusion_layout};
    // The scene's pixels per occlusion texel along each axis.
    const s32 occlusion_scale = g_half_occlusion ? 2 : 1;
    const vk::SpecializationMapEntry scale_entry{.constantID = 0, .offset = 0, .size = sizeof(s32)};
    const vk::SpecializationInfo scale_info{
        .mapEntryCount = 1,
        .pMapEntries = &scale_entry,
        .dataSize = sizeof(occlusion_scale),
        .pData = &occlusion_scale,
    };
    g_occlusion_pipeline = CreateComputePipeline(device, OCCLUSION_COMP, sizeof(FramePush),
                                                 occlusion_sets, &scale_info);
    return static_cast<bool>(g_occlusion_pipeline.pipeline);
}

} // namespace

bool Start(const Device& device, Memory& memory, vk::Format depth_format, vk::Format scene_format) {
    g_device = &device;
    g_memory = &memory;
    const Settings::Graphics graphics = Settings::Get().graphics;
    g_half_occlusion = graphics.ambient_occlusion != Settings::Quality::Original;
    g_draw_decals = graphics.decals;
    if (!CreateSet(device)) {
        LOG_ERROR(Render_Vulkan, "GR2port: the surfaces' set failed");
        return false;
    }
    constexpr auto Back = vk::CullModeFlagBits::eBack;
    constexpr auto None = vk::CullModeFlagBits::eNone;
    std::span<const u32> opaque{WORLD_FRAG};
    std::span<const u32> tested{WORLD_ALPHA_FRAG};
    // The catcher's builds count the lanes the per-draw loop's turns do not reach.
    if (Catcher::On) {
        opaque = WORLD_CATCHER_FRAG;
        tested = WORLD_ALPHA_CATCHER_FRAG;
    }
    g_surface_pipelines = {CreateSurfacePipeline(device, depth_format, opaque, Back),
                           CreateSurfacePipeline(device, depth_format, opaque, None),
                           CreateSurfacePipeline(device, depth_format, tested, Back),
                           CreateSurfacePipeline(device, depth_format, tested, None)};
    const std::array decal_sets{Textures::SetLayout(), g_set_layout};
    const std::span<const u32> decal_fragment =
        Settings::Speedups() ? std::span<const u32>{WORLD_DECAL_SPEEDUPS_FRAG}
                             : std::span<const u32>{WORLD_DECAL_FRAG};
    g_decals = CreateGraphicsPipeline(device, {
                                                  .vertex = WORLD_DECAL_VERT,
                                                  .fragment = decal_fragment,
                                                  .colors = SurfaceFormats,
                                                  .depth = depth_format,
                                                  .cull = vk::CullModeFlagBits::eFront,
                                                  .alpha_blend = true,
                                                  .keep_target_alpha = true,
                                                  .push_constant_bytes = sizeof(DecalPush),
                                                  .set_layouts = decal_sets,
                                              });
    g_front_decals =
        CreateGraphicsPipeline(device, {
                                           .vertex = WORLD_DECAL_VERT,
                                           .fragment = decal_fragment,
                                           .colors = SurfaceFormats,
                                           .depth = depth_format,
                                           .cull = vk::CullModeFlagBits::eBack,
                                           .depth_test = true,
                                           .depth_write = false,
                                           .depth_compare = vk::CompareOp::eGreaterOrEqual,
                                           .depth_bias = true,
                                           .alpha_blend = true,
                                           .keep_target_alpha = true,
                                           .push_constant_bytes = sizeof(DecalPush),
                                           .set_layouts = decal_sets,
                                       });
    const std::array light_sets{Textures::SetLayout(), Shadows::SetLayout(), g_set_layout};
    const std::span<const u32> light_fragment = Settings::Speedups()
                                                    ? std::span<const u32>{DEFERRED_SPEEDUPS_FRAG}
                                                    : std::span<const u32>{DEFERRED_FRAG};
    g_light = CreateGraphicsPipeline(device, {
                                                 .vertex = FULLSCREEN_VERT,
                                                 .fragment = light_fragment,
                                                 .color = scene_format,
                                                 .push_constant_bytes = sizeof(LightPush),
                                                 .set_layouts = light_sets,
                                             });
    const std::array line_sets{g_lines_layout};
    g_lines_pipeline =
        CreateComputePipeline(device, WORLD_LINES_COMP, sizeof(FramePush), line_sets);
    const bool occlusion_ok = BuildOcclusionPipeline(device);
    const std::array depth_level_sets{g_depth_level_layout};
    g_depth_level_pipeline =
        CreateComputePipeline(device, OCCLUSION_DEPTH_COMP, 0, depth_level_sets);
    return std::ranges::all_of(g_surface_pipelines,
                               [](const Pipeline& pipeline) { return !!pipeline.pipeline; }) &&
           g_decals.pipeline && g_front_decals.pipeline && g_light.pipeline &&
           g_lines_pipeline.pipeline && occlusion_ok && g_depth_level_pipeline.pipeline &&
           Metaballs::Start(device, memory, depth_format);
}

void DeviceGone() {
    g_surfaces = {};
    g_lines = {};
    g_occlusion = {};
    g_depth_levels = {};
    g_depth_level_views = {};
}

void Choose(bool decals) {
    g_draw_decals = decals;
}

bool ChooseOcclusion(bool half_res) {
    if (half_res == g_half_occlusion || g_device == nullptr) {
        return false;
    }
    const auto& dl = g_device->dispatch;
    if (g_occlusion_pipeline.pipeline) {
        g_device->device.destroyPipeline(g_occlusion_pipeline.pipeline, nullptr, dl);
        g_occlusion_pipeline.pipeline = vk::Pipeline{};
    }
    if (g_occlusion_pipeline.layout) {
        g_device->device.destroyPipelineLayout(g_occlusion_pipeline.layout, nullptr, dl);
        g_occlusion_pipeline.layout = vk::PipelineLayout{};
    }
    g_half_occlusion = half_res;
    return BuildOcclusionPipeline(*g_device);
}

void ClearHistories() {
    g_lines_cleared = false;
}

bool Resize(vk::Extent2D extent, vk::ImageView depth, vk::ImageView character_depth) {
    g_extent = extent;
    for (u32 i = 0; i < SurfaceFormats.size(); i++) {
        g_memory->Destroy(g_surfaces[i]);
        g_surfaces[i] = g_memory->CreateImage(SurfaceFormats[i], extent,
                                              vk::ImageUsageFlagBits::eColorAttachment |
                                                  vk::ImageUsageFlagBits::eSampled,
                                              vk::ImageAspectFlagBits::eColor);
        if (!g_surfaces[i].image) {
            return false;
        }
    }
    const auto& dl = g_device->dispatch;
    // Half the scene's size rounds up, for a texel at each second pixel.
    const vk::Extent2D occlusion_extent =
        g_half_occlusion ? vk::Extent2D{(extent.width + 1) / 2, (extent.height + 1) / 2} : extent;
    const std::array<std::pair<std::array<Image, LineImages>*, vk::Extent2D>, 2> histories{{
        {&g_lines, extent},
        {&g_occlusion, occlusion_extent},
    }};
    for (const auto& [images, images_extent] : histories) {
        for (Image& image : *images) {
            g_memory->Destroy(image);
            image = g_memory->CreateImage(LinesFormat, images_extent,
                                          vk::ImageUsageFlagBits::eStorage |
                                              vk::ImageUsageFlagBits::eSampled |
                                              vk::ImageUsageFlagBits::eTransferDst,
                                          vk::ImageAspectFlagBits::eColor);
            if (!image.image) {
                return false;
            }
        }
    }
    for (vk::ImageView& view : g_depth_level_views) {
        if (view) {
            g_device->device.destroyImageView(view, nullptr, dl);
            view = vk::ImageView{};
        }
    }
    g_memory->Destroy(g_depth_levels);
    // At least one texel in the top level.
    const vk::Extent2D level_extent{std::max(extent.width / 2, DepthLevelMinSize),
                                    std::max(extent.height / 2, DepthLevelMinSize)};
    g_depth_levels =
        g_memory->CreateImage(DepthLevelFormat, level_extent,
                              vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
                              vk::ImageAspectFlagBits::eColor, 1, DepthLevels);
    if (!g_depth_levels.image) {
        return false;
    }
    for (u32 k = 0; k < DepthLevels; k++) {
        const vk::ImageViewCreateInfo info{
            .image = g_depth_levels.image,
            .viewType = vk::ImageViewType::e2D,
            .format = DepthLevelFormat,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, k, 1, 0, 1},
        };
        g_depth_level_views[k] = g_device->device.createImageView(info, nullptr, dl).value;
    }
    g_lines_cleared = false;
    const vk::DescriptorImageInfo depth_info{
        .imageView = depth,
        .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
    };
    const vk::DescriptorImageInfo character_depth_info{
        .imageView = character_depth,
        .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
    };
    const auto read_info = [](const Image& image, vk::ImageLayout layout) {
        return vk::DescriptorImageInfo{.imageView = image.view, .imageLayout = layout};
    };
    const auto write = [](vk::DescriptorSet set, u32 binding, vk::DescriptorType type,
                          const vk::DescriptorImageInfo* info) {
        return vk::WriteDescriptorSet{
            .dstSet = set,
            .dstBinding = binding,
            .descriptorCount = 1,
            .descriptorType = type,
            .pImageInfo = info,
        };
    };
    constexpr auto Combined = vk::DescriptorType::eCombinedImageSampler;
    const auto surface_info = [&read_info](u32 i) {
        return read_info(g_surfaces[i], vk::ImageLayout::eShaderReadOnlyOptimal);
    };
    constexpr auto Storage = vk::DescriptorType::eStorageImage;
    const std::array surface_infos{surface_info(0), surface_info(1), surface_info(2)};
    const vk::DescriptorImageInfo levels_info =
        read_info(g_depth_levels, vk::ImageLayout::eGeneral);
    const vk::DescriptorImageInfo traced_info{
        .imageView = ShadowTrace::View(),
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    for (u32 i = 0; i < LineImages; i++) {
        const u32 last = (i + 1) % LineImages;
        const vk::DescriptorImageInfo output = read_info(g_lines[i], vk::ImageLayout::eGeneral);
        const vk::DescriptorImageInfo history = read_info(g_lines[last], vk::ImageLayout::eGeneral);
        const vk::DescriptorImageInfo occlusion{
            .sampler = g_half_occlusion ? g_linear_sampler : g_sampler,
            .imageView = g_occlusion[i].view,
            .imageLayout = vk::ImageLayout::eGeneral,
        };
        const vk::DescriptorImageInfo occlusion_history =
            read_info(g_occlusion[last], vk::ImageLayout::eGeneral);
        const std::array<vk::WriteDescriptorSet, 17> writes{
            write(g_sets[i], 0, Combined, &depth_info),
            write(g_sets[i], 1, Combined, &surface_infos[0]),
            write(g_sets[i], 2, Combined, &surface_infos[1]),
            write(g_sets[i], 3, Combined, &surface_infos[2]),
            write(g_sets[i], 4, Combined, &output),
            write(g_sets[i], 5, Combined, &occlusion),
            write(g_sets[i], 6, Combined, &traced_info),
            write(g_lines_sets[i], 0, Combined, &depth_info),
            write(g_lines_sets[i], 1, Combined, &surface_infos[1]),
            write(g_lines_sets[i], 2, Combined, &history),
            write(g_lines_sets[i], 3, Storage, &output),
            write(g_occlusion_sets[i], 0, Combined, &depth_info),
            write(g_occlusion_sets[i], 1, Combined, &levels_info),
            write(g_occlusion_sets[i], 2, Combined, &surface_infos[1]),
            write(g_occlusion_sets[i], 3, Combined, &occlusion_history),
            write(g_occlusion_sets[i], 4, Storage, &occlusion),
            write(g_occlusion_sets[i], 5, Combined, &character_depth_info),
        };
        g_device->device.updateDescriptorSets(writes, {}, dl);
    }
    std::array<vk::DescriptorImageInfo, DepthLevels> levels;
    for (u32 k = 0; k < DepthLevels; k++) {
        levels[k] = {.imageView = g_depth_level_views[k], .imageLayout = vk::ImageLayout::eGeneral};
    }
    std::array<vk::WriteDescriptorSet, 3> level_writes{
        write(g_depth_level_set[0], 0, Combined, &depth_info),
        write(g_depth_level_set[0], 1, Storage, levels.data()),
        write(g_depth_level_set[0], 2, Combined, &character_depth_info),
    };
    level_writes[1].descriptorCount = DepthLevels;
    g_device->device.updateDescriptorSets(level_writes, {}, dl);
    return Metaballs::Resize(extent, g_surfaces[1].view);
}

vk::ImageView AlbedoView() {
    return g_surfaces[0].view;
}

void RecordSurfaces(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet,
                    bool drawn, u64 address, vk::Buffer buffer, u64 offset, u32 slot,
                    const Image& depth) {
    const auto& dl = g_device->dispatch;
    if (drawn) {
        StartHistories(cmd);
    }
    Particles::RecordColorBackup(cmd, header, drawn);
    std::array<vk::ImageMemoryBarrier2, SurfaceFormats.size()> barriers;
    std::array<vk::RenderingAttachmentInfo, SurfaceFormats.size()> colors;
    for (u32 i = 0; i < SurfaceFormats.size(); i++) {
        // The last frame's light pass sampled the image.
        barriers[i] = {
            .srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
            .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .image = g_surfaces[i].image,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        };
        colors[i] = {
            .imageView = g_surfaces[i].view,
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = {.color =
                               vk::ClearColorValue{
                                   .float32 = std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}}},
        };
    }
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(barriers.size()),
                          .pImageMemoryBarriers = barriers.data()},
                         dl);
    vk::RenderingAttachmentInfo depth_attachment{
        .imageView = depth.view,
        .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eClear,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue = {.depthStencil = {.depth = 0.0f}},
    };
    cmd.beginRendering({.renderArea = {{0, 0}, g_extent},
                        .layerCount = 1,
                        .colorAttachmentCount = static_cast<u32>(colors.size()),
                        .pColorAttachments = colors.data(),
                        .pDepthAttachment = &depth_attachment},
                       dl);
    // A negative height keeps the game's y-up clip space.
    const vk::Viewport viewport = Upscaler::SceneViewport(g_extent);
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, g_extent}, dl);
    const SurfacePush push{
        .draws = address + Scene::DrawsOffset,
        .materials = address + Scene::MaterialsOffset(header.room),
        .layer_materials = address + Scene::LayerMaterialsOffset(header.room),
    };
    for (u32 list = 0; drawn && list < g_surface_pipelines.size(); list++) {
        if (header.draw_commands[list] != 0) {
            const Pipeline& pipeline = g_surface_pipelines[list];
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.pipeline, dl);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.layout, 0,
                                   Textures::Set(), {}, dl);
            cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0,
                              sizeof(push), &push, dl);
            MergedDraws::Draw(cmd, static_cast<Scene::DrawList>(list), slot);
        }
    }
    PassTimes::Mark(cmd, PassTimes::Pass::WorldOpaque);
    // The game's stencil keeps vegetation out of its decals: here, the vegetation draws after them.
    if (drawn && g_draw_decals && header.world_decals != 0) {
        cmd.endRendering(dl);
        for (vk::RenderingAttachmentInfo& color : colors) {
            color.loadOp = vk::AttachmentLoadOp::eLoad;
        }
        RecordDecals(cmd, header.world_decals, SceneRing::SlotCommands(slot).decal_fronts, address,
                     depth, colors);
        PassTimes::Mark(cmd, PassTimes::Pass::WorldDecals);
        depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
        cmd.beginRendering({.renderArea = {{0, 0}, g_extent},
                            .layerCount = 1,
                            .colorAttachmentCount = static_cast<u32>(colors.size()),
                            .pColorAttachments = colors.data(),
                            .pDepthAttachment = &depth_attachment},
                           dl);
    }
    // The game draws metaballs after the other world categories and before vegetation; their
    // rendering adds the mask that stands for their stencil.
    if (drawn && header.metaballs != 0) {
        cmd.endRendering(dl);
        for (vk::RenderingAttachmentInfo& color : colors) {
            color.loadOp = vk::AttachmentLoadOp::eLoad;
        }
        depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
        Metaballs::RecordSurfaces(cmd, header, address, buffer, offset, colors, depth_attachment);
        PassTimes::Mark(cmd, PassTimes::Pass::Metaballs);
        cmd.beginRendering({.renderArea = {{0, 0}, g_extent},
                            .layerCount = 1,
                            .colorAttachmentCount = static_cast<u32>(colors.size()),
                            .pColorAttachments = colors.data(),
                            .pDepthAttachment = &depth_attachment},
                           dl);
    }
    bool rendering = true;
    if (drawn) {
        Vegetation::RecordSurfaces(cmd, header, address, buffer, offset);
        PassTimes::Mark(cmd, PassTimes::Pass::Vegetation);
        // The particles collide with the world without the mesh particles and characters.
        cmd.endRendering(dl);
        rendering = false;
        Particles::RecordCollision(cmd, depth);
        if (Particles::HasSurfaces(header)) {
            for (vk::RenderingAttachmentInfo& color : colors) {
                color.loadOp = vk::AttachmentLoadOp::eLoad;
            }
            depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
            cmd.beginRendering({.renderArea = {{0, 0}, g_extent},
                                .layerCount = 1,
                                .colorAttachmentCount = static_cast<u32>(colors.size()),
                                .pColorAttachments = colors.data(),
                                .pDepthAttachment = &depth_attachment},
                               dl);
            Particles::RecordSurfaces(cmd, header, packet, address, buffer, offset);
            rendering = true;
        }
        PassTimes::Mark(cmd, PassTimes::Pass::ParticleSurfaces);
    }
    if (rendering) {
        cmd.endRendering(dl);
    }
    for (vk::ImageMemoryBarrier2& barrier : barriers) {
        barrier.srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
        barrier.srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite;
        barrier.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader |
                               vk::PipelineStageFlagBits2::eComputeShader;
        barrier.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
        barrier.oldLayout = vk::ImageLayout::eColorAttachmentOptimal;
        barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    }
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(barriers.size()),
                          .pImageMemoryBarriers = barriers.data()},
                         dl);
    if (drawn) {
        Metaballs::RecordBlur(cmd, header, g_surfaces[1]);
        Particles::RecordEmitterColors(cmd, header, address);
    }
    PassTimes::Mark(cmd, PassTimes::Pass::SurfacesEnd);
}

void RecordLines(vk::CommandBuffer cmd, u64 address, bool comic) {
    const auto& dl = g_device->dispatch;
    const FramePush push{
        .light = address + Scene::LightOffset,
        .frame = g_lines_frame,
        .comic = comic ? 1u : 0u,
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_lines_pipeline.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_lines_pipeline.layout, 0,
                           g_lines_sets[g_lines_image], {}, dl);
    cmd.pushConstants(g_lines_pipeline.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push),
                      &push, dl);
    cmd.dispatch((g_extent.width + LinesGroupPixels - 1) / LinesGroupPixels,
                 (g_extent.height + LinesGroupPixels - 1) / LinesGroupPixels, 1, dl);
    WrittenBarrier(cmd);
}

void RecordOcclusion(vk::CommandBuffer cmd, u64 address) {
    const auto& dl = g_device->dispatch;
    const auto groups = [](u32 pixels) {
        return (pixels + LinesGroupPixels - 1) / LinesGroupPixels;
    };
    // A group of the first level's dispatch also writes its texels of the levels above.
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_depth_level_pipeline.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_depth_level_pipeline.layout, 0,
                           g_depth_level_set, {}, dl);
    cmd.dispatch(groups(g_depth_levels.extent.width), groups(g_depth_levels.extent.height), 1, dl);
    const vk::MemoryBarrier2 levels_written{
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &levels_written}, dl);
    const FramePush push{
        .light = address + Scene::LightOffset,
        .frame = g_lines_frame,
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_occlusion_pipeline.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_occlusion_pipeline.layout, 0,
                           g_occlusion_sets[g_lines_image], {}, dl);
    cmd.pushConstants(g_occlusion_pipeline.layout, vk::ShaderStageFlagBits::eCompute, 0,
                      sizeof(push), &push, dl);
    const vk::Extent2D occlusion_extent = g_occlusion[g_lines_image].extent;
    cmd.dispatch(groups(occlusion_extent.width), groups(occlusion_extent.height), 1, dl);
    WrittenBarrier(cmd);
}

void RecordLight(vk::CommandBuffer cmd, u64 address, std::span<const float, 3> background) {
    const auto& dl = g_device->dispatch;
    const vk::Viewport viewport{
        .x = 0.0f,
        .y = 0.0f,
        .width = static_cast<float>(g_extent.width),
        .height = static_cast<float>(g_extent.height),
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    const std::array sets{Textures::Set(), Shadows::Set(), g_sets[g_lines_image]};
    const LightPush push{
        .light = address + Scene::LightOffset,
        .point_lights = address + Scene::PointLightsOffset,
        .grid = PointLights::GridAddress(),
        .background = {background[0], background[1], background[2], 0.0f},
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_light.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_light.layout, 0, sets, {}, dl);
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, g_extent}, dl);
    cmd.pushConstants(g_light.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(push), &push,
                      dl);
    cmd.draw(3, 1, 0, 0, dl);
}

} // namespace Gr2Port::World
