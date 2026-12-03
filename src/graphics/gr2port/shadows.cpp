// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <vector>

#include "common/logging/log.h"
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/meshes.h"
#include "graphics/gr2port/particles.h"
#include "graphics/gr2port/pass_times.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/shaders/shadow_alpha_budget_speedups_vert.h"
#include "graphics/gr2port/shaders/shadow_alpha_budget_vert.h"
#include "graphics/gr2port/shaders/shadow_alpha_frag.h"
#include "graphics/gr2port/shaders/shadow_alpha_speedups_vert.h"
#include "graphics/gr2port/shaders/shadow_alpha_vert.h"
#include "graphics/gr2port/shaders/shadow_budget_comp.h"
#include "graphics/gr2port/shaders/shadow_budget_speedups_vert.h"
#include "graphics/gr2port/shaders/shadow_budget_vert.h"
#include "graphics/gr2port/shaders/shadow_speedups_vert.h"
#include "graphics/gr2port/shaders/shadow_vert.h"
#include "graphics/gr2port/shadows.h"
#include "graphics/gr2port/textures.h"
#include "graphics/gr2port/vegetation.h"

namespace Gr2Port::Shadows {

namespace {

// A map for each of the first two cascades and a map for the last, their sides by shadow quality
// in the order of Settings::Quality: the game's 2048 and 4096, then 2048 and 2048, then 1024 and
// 2048 for Low and for Off, 8192 and 16384 for Max, twice the game's for High, and 1024 and 1024
// for Lowest, whose last map takes 0.3 ms off its cascade on the Retroid Pocket 6. High and Max
// stretch the first two cascades over twice and three times the game's depths
// (shadow_distance.cpp): Max's larger maps keep the near texels as fine as before and halve the
// far ones. A device whose maps cannot reach a side takes its largest.
constexpr u32 LastCascade = Scene::Cascades - 1;
constexpr std::array<std::array<u32, 2>, 7> MapSides{{{2048, 4096},
                                                      {2048, 2048},
                                                      {1024, 2048},
                                                      {1024, 2048},
                                                      {8192, 16384},
                                                      {4096, 8192},
                                                      {1024, 1024}}};
u32 g_array_size = MapSides[0][0];
u32 g_last_size = MapSides[0][1];
// With shadows off the maps stay clear: every point is lit.
bool g_draw_casters = true;
// GCN polygon offset slopes count sixteenths.
constexpr float SlopeScale = 1.0f / 16.0f;

struct PushConstants {
    u64 casters;
    u64 shadows;
    u32 cascade;
    u32 padding;
};

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
// The first two cascades' layers, and the last cascade's map.
Image g_maps;
Image g_last_map;
std::array<vk::ImageView, Scene::Cascades> g_layers;
vk::Sampler g_sampler;
vk::Sampler g_depth_sampler;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_pool;
vk::DescriptorSet g_set;
// Indexed by caster list.
std::array<Pipeline, Scene::CasterLists> g_pipelines;

// The pass's time budget: over a hundred times a normal pass on an RTX A2000 (1.5 ms), and an
// eighth of Windows' 2 s timeout. A pass past it draws the rest of its vertices outside the maps.
constexpr double BudgetMs = 250.0;
// The device clock's rate is measured against timestamps at least this many nanoseconds apart.
constexpr double RateSpanNs = 1e9;

struct BudgetPush {
    u64 deadline;
    u64 sample;
    u32 budget[2];
};

bool g_budgeted = false;
Pipeline g_budget;
// Each frame slot's device clock as its pass began.
Buffer g_samples;
// Two a frame slot: after the budget's start and after the pass.
vk::QueryPool g_budget_queries;
std::vector<u8> g_slot_timed;
// The first sample of the clock and of the timestamps, then the budget in clock ticks; 0 until
// the rate is known, which leaves the deadline at never.
u64 g_first_clock = 0;
u64 g_first_tick = 0;
u64 g_budget_ticks = 0;
bool g_rate_measured = false;
// Passes that ran past the budget; the log names the 1st, 2nd, 4th and so on.
u64 g_over_budget = 0;

bool AlphaTested(u32 list) {
    return list >= 2;
}

u32 MapSize(u32 cascade) {
    return cascade == LastCascade ? g_last_size : g_array_size;
}

// How many times finer than the game's the cascade's map is, at least 1. The slope part of the
// depth bias counts texels, so a finer map takes that many times the game's slope factor to keep
// its bias in depth, which the taps at the game's offsets need.
float Finer(u32 cascade) {
    const u32 game_size = cascade == LastCascade ? MapSides[0][1] : MapSides[0][0];
    return std::max(static_cast<float>(MapSize(cascade)) / static_cast<float>(game_size), 1.0f);
}

bool CullsBackFaces(u32 list) {
    return list % 2 == 0;
}

bool CreateSet(const Device& d) {
    const auto& dl = d.dispatch;
    const auto features = d.gpu.getFormatProperties(DepthFormat, dl).optimalTilingFeatures;
    const vk::Filter filter = (features & vk::FormatFeatureFlagBits::eSampledImageFilterLinear)
                                  ? vk::Filter::eLinear
                                  : vk::Filter::eNearest;
    const vk::SamplerCreateInfo sampler_info{
        .magFilter = filter,
        .minFilter = filter,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
        .compareEnable = true,
        .compareOp = vk::CompareOp::eLess,
    };
    g_sampler = d.device.createSampler(sampler_info, nullptr, dl).value;
    const vk::SamplerCreateInfo depth_sampler_info{
        .magFilter = vk::Filter::eNearest,
        .minFilter = vk::Filter::eNearest,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
    };
    g_depth_sampler = d.device.createSampler(depth_sampler_info, nullptr, dl).value;
    constexpr vk::ShaderStageFlags Stages =
        vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute;
    constexpr auto Combined = vk::DescriptorType::eCombinedImageSampler;
    const std::array<vk::DescriptorSetLayoutBinding, 4> bindings{{
        {0, Combined, 1, Stages, &g_sampler},
        {1, Combined, 1, Stages, &g_depth_sampler},
        {2, Combined, 1, Stages, &g_sampler},
        {3, Combined, 1, Stages, &g_depth_sampler},
    }};
    g_set_layout = CreateSetLayout(d, bindings);
    const vk::DescriptorPoolSize size{vk::DescriptorType::eCombinedImageSampler,
                                      static_cast<u32>(bindings.size())};
    g_pool = d.device
                 .createDescriptorPool({.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size},
                                       nullptr, dl)
                 .value;
    if (!g_sampler || !g_depth_sampler || !g_set_layout || !g_pool) {
        return false;
    }
    const auto [result, sets] = d.device.allocateDescriptorSets(
        {.descriptorPool = g_pool, .descriptorSetCount = 1, .pSetLayouts = &g_set_layout}, dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_set = sets.front();
    return true;
}

// Points the set at the maps.
void WriteSet(const Device& d) {
    const vk::DescriptorImageInfo array_info{
        .imageView = g_maps.view,
        .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
    };
    const vk::DescriptorImageInfo last_info{
        .imageView = g_last_map.view,
        .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
    };
    std::array<vk::WriteDescriptorSet, 4> writes;
    for (u32 b = 0; b < writes.size(); b++) {
        writes[b] = {
            .dstSet = g_set,
            .dstBinding = b,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = b < 2 ? &array_info : &last_info,
        };
    }
    d.device.updateDescriptorSets(writes, {}, d.dispatch);
}

void Transition(vk::CommandBuffer cmd, vk::ImageLayout from, vk::ImageLayout to,
                vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
    const vk::ImageMemoryBarrier2 array_barrier{
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stage,
        .dstAccessMask = dst_access,
        .oldLayout = from,
        .newLayout = to,
        .image = g_maps.image,
        .subresourceRange = {vk::ImageAspectFlagBits::eDepth, 0, 1, 0, LastCascade},
    };
    std::array barriers{array_barrier, array_barrier};
    barriers[1].image = g_last_map.image;
    barriers[1].subresourceRange.layerCount = 1;
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(barriers.size()),
                          .pImageMemoryBarriers = barriers.data()},
                         g_device->dispatch);
}

// The timer's mark after part of cascade: opaque casters, alpha-tested casters, leaves, particles.
void MarkPart(vk::CommandBuffer cmd, u32 cascade, u32 part) {
    PassTimes::Mark(cmd,
                    static_cast<PassTimes::Pass>(static_cast<u32>(PassTimes::Pass::ShadowOpaque0) +
                                                 cascade * 4 + part));
}

} // namespace

bool Choose(Settings::Quality quality) {
    const Device& d = *g_device;
    const auto& dl = d.dispatch;
    const bool casters = quality != Settings::Quality::Off;
    const vk::ImageUsageFlags usage =
        vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled;
    // The largest side the device's images, framebuffers, viewports and depth format reach.
    const auto limits = d.gpu.getProperties(dl).limits;
    u32 largest = std::min({limits.maxImageDimension2D, limits.maxFramebufferWidth,
                            limits.maxFramebufferHeight, limits.maxViewportDimensions[0],
                            limits.maxViewportDimensions[1]});
    const auto [format_result, format] = d.gpu.getImageFormatProperties(
        DepthFormat, vk::ImageType::e2D, vk::ImageTiling::eOptimal, usage, {}, dl);
    if (format_result == vk::Result::eSuccess) {
        largest = std::min({largest, format.maxExtent.width, format.maxExtent.height});
    }
    const std::array<u32, 2> sides{std::min(MapSides[static_cast<u32>(quality)][0], largest),
                                   std::min(MapSides[static_cast<u32>(quality)][1], largest)};
    // Without casters the maps only clear, at the sizes they have.
    if (g_maps.image && (!casters || (sides[0] == g_array_size && sides[1] == g_last_size))) {
        g_draw_casters = casters;
        return true;
    }
    Image maps = g_memory->CreateImage(DepthFormat, vk::Extent2D{sides[0], sides[0]}, usage,
                                       vk::ImageAspectFlagBits::eDepth, LastCascade);
    Image last_map = g_memory->CreateImage(DepthFormat, vk::Extent2D{sides[1], sides[1]}, usage,
                                           vk::ImageAspectFlagBits::eDepth);
    if (!maps.image || !last_map.image) {
        g_memory->Destroy(maps);
        g_memory->Destroy(last_map);
        return false;
    }
    for (u32 c = 0; c < LastCascade; c++) {
        if (g_layers[c]) {
            d.device.destroyImageView(g_layers[c], nullptr, dl);
        }
    }
    g_memory->Destroy(g_maps);
    g_memory->Destroy(g_last_map);
    g_maps = maps;
    g_last_map = last_map;
    g_array_size = sides[0];
    g_last_size = sides[1];
    g_draw_casters = casters;
    g_layers[LastCascade] = g_last_map.view;
    for (u32 c = 0; c < LastCascade; c++) {
        const vk::ImageViewCreateInfo info{
            .image = g_maps.image,
            .viewType = vk::ImageViewType::e2D,
            .format = DepthFormat,
            .subresourceRange = {vk::ImageAspectFlagBits::eDepth, 0, 1, c, 1},
        };
        g_layers[c] = d.device.createImageView(info, nullptr, dl).value;
    }
    WriteSet(d);
    return true;
}

// Makes what the budget needs. The shadow programs read the deadline wherever Budgeted holds, so
// the pass starts only with all of it.
bool StartBudget(const Device& d, Memory& memory, u32 frames_in_flight) {
    g_budget = CreateComputePipeline(d, SHADOW_BUDGET_COMP, sizeof(BudgetPush));
    g_samples = memory.CreateBuffer(u64{frames_in_flight} * sizeof(u64),
                                    vk::BufferUsageFlagBits::eStorageBuffer, Placement::Readback);
    g_budget_queries = d.device
                           .createQueryPool({.queryType = vk::QueryType::eTimestamp,
                                             .queryCount = 2 * frames_in_flight},
                                            nullptr, d.dispatch)
                           .value;
    g_slot_timed.assign(frames_in_flight, 0);
    return g_budget.pipeline && g_samples.mapped != nullptr && g_budget_queries;
}

bool Start(const Device& device, Memory& memory, u32 frames_in_flight) {
    g_device = &device;
    g_memory = &memory;
    g_budgeted = Budgeted(device);
    if ((g_budgeted && !StartBudget(device, memory, frames_in_flight)) || !CreateSet(device) ||
        !Choose(Settings::Get().graphics.shadows)) {
        LOG_ERROR(Render_Vulkan, "GR2port: the shadow cascades' set, maps or time budget failed");
        return false;
    }
    const std::array texture_set{Textures::SetLayout()};
    // The vertex programs by alpha test, then by time budget and experimental speedups.
    const bool speedups = Settings::Speedups();
    const std::array<std::span<const u32>, 2> vertex{
        g_budgeted ? (speedups ? std::span<const u32>{SHADOW_BUDGET_SPEEDUPS_VERT}
                               : std::span<const u32>{SHADOW_BUDGET_VERT})
                   : (speedups ? std::span<const u32>{SHADOW_SPEEDUPS_VERT}
                               : std::span<const u32>{SHADOW_VERT}),
        g_budgeted ? (speedups ? std::span<const u32>{SHADOW_ALPHA_BUDGET_SPEEDUPS_VERT}
                               : std::span<const u32>{SHADOW_ALPHA_BUDGET_VERT})
                   : (speedups ? std::span<const u32>{SHADOW_ALPHA_SPEEDUPS_VERT}
                               : std::span<const u32>{SHADOW_ALPHA_VERT}),
    };
    for (u32 list = 0; list < Scene::CasterLists; list++) {
        const bool alpha_tested = AlphaTested(list);
        g_pipelines[list] = CreateGraphicsPipeline(
            device,
            {
                .vertex = vertex[alpha_tested ? 1 : 0],
                .fragment =
                    alpha_tested ? std::span<const u32>{SHADOW_ALPHA_FRAG} : std::span<const u32>{},
                .depth = DepthFormat,
                .cull = CullsBackFaces(list) ? vk::CullModeFlagBits::eBack
                                             : vk::CullModeFlagBits::eNone,
                .depth_test = true,
                .depth_compare = vk::CompareOp::eLessOrEqual,
                .depth_bias = true,
                .push_constant_bytes = sizeof(PushConstants),
                .set_layouts = alpha_tested ? std::span<const vk::DescriptorSetLayout>{texture_set}
                                            : std::span<const vk::DescriptorSetLayout>{},
            });
        if (!g_pipelines[list].pipeline) {
            return false;
        }
    }
    return true;
}

void Record(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet, u64 address,
            vk::Buffer buffer, u64 offset, vk::QueryPool timestamps, u32 first_query, u32 slot) {
    const auto& dl = g_device->dispatch;
    if (g_budgeted) {
        // The deadline for this frame's shadow programs, before their first vertex.
        cmd.resetQueryPool(g_budget_queries, 2 * slot, 2, dl);
        const BudgetPush push{
            .deadline = address + Scene::ShadowsOffset + offsetof(Scene::Shadows, deadline),
            .sample = g_samples.address + u64{slot} * sizeof(u64),
            .budget = {static_cast<u32>(g_budget_ticks), static_cast<u32>(g_budget_ticks >> 32)},
        };
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_budget.pipeline, dl);
        cmd.pushConstants(g_budget.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push),
                          &push, dl);
        cmd.dispatch(1, 1, 1, dl);
        cmd.writeTimestamp2(vk::PipelineStageFlagBits2::eComputeShader, g_budget_queries, 2 * slot,
                            dl);
        const vk::MemoryBarrier2 written{
            .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
            .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eVertexShader,
            .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead,
        };
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &written}, dl);
    }
    Transition(cmd, vk::ImageLayout::eUndefined, vk::ImageLayout::eDepthStencilAttachmentOptimal,
               vk::PipelineStageFlagBits2::eFragmentShader |
                   vk::PipelineStageFlagBits2::eComputeShader,
               vk::AccessFlagBits2::eNone,
               vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                   vk::PipelineStageFlagBits2::eLateFragmentTests,
               vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                   vk::AccessFlagBits2::eDepthStencilAttachmentWrite);
    PushConstants push{
        .casters = address + Scene::CastersOffset(header.room),
        .shadows = address + Scene::ShadowsOffset,
    };
    for (u32 c = 0; c < Scene::Cascades; c++) {
        const u32 size = MapSize(c);
        // Flipped as the main view's, which keeps the game's front faces.
        const vk::Viewport viewport{
            .x = 0.0f,
            .y = static_cast<float>(size),
            .width = static_cast<float>(size),
            .height = -static_cast<float>(size),
            .minDepth = 0.0f,
            .maxDepth = 1.0f,
        };
        const vk::Rect2D scissor{{0, 0}, vk::Extent2D{size, size}};
        const vk::RenderingAttachmentInfo depth{
            .imageView = g_layers[c],
            .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = {.depthStencil = {.depth = 1.0f}},
        };
        cmd.beginRendering({.renderArea = scissor, .layerCount = 1, .pDepthAttachment = &depth},
                           dl);
        cmd.setViewport(0, viewport, dl);
        cmd.setScissor(0, scissor, dl);
        cmd.setDepthBias(header.depth_bias[c][0], 0.0f,
                         header.depth_bias[c][1] * SlopeScale * Finer(c), dl);
        push.cascade = c;
        for (u32 list = 0; list < Scene::CasterLists; list++) {
            if (list == 2) {
                MarkPart(cmd, c, 0);
            }
            const u32 count = header.caster_commands[c][list];
            if (!g_draw_casters || (header.cascades >> c & 1) == 0 || count == 0) {
                continue;
            }
            const Pipeline& pipeline = g_pipelines[list];
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.pipeline, dl);
            if (AlphaTested(list)) {
                cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.layout, 0,
                                       Textures::Set(), {}, dl);
            }
            cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0,
                              sizeof(push), &push, dl);
            cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
            const u64 first = Scene::FirstCasterCommand(header, c, list);
            cmd.drawIndexedIndirect(buffer,
                                    offset + Scene::CasterCommandsOffset(header.room) +
                                        first * sizeof(Scene::Command),
                                    count, sizeof(Scene::Command), dl);
        }
        MarkPart(cmd, c, 1);
        if (g_draw_casters) {
            Vegetation::RecordShadows(cmd, header, address, buffer, offset, c);
        }
        MarkPart(cmd, c, 2);
        if (g_draw_casters && (header.cascades >> c & 1) != 0) {
            Particles::RecordShadows(cmd, header, packet, address, buffer, offset, c);
        }
        cmd.endRendering(dl);
        if (c + 1 < Scene::Cascades) {
            MarkPart(cmd, c, 3);
        }
        if (timestamps) {
            cmd.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, timestamps,
                                first_query + c, dl);
        }
    }
    Transition(cmd, vk::ImageLayout::eDepthStencilAttachmentOptimal,
               vk::ImageLayout::eDepthStencilReadOnlyOptimal,
               vk::PipelineStageFlagBits2::eLateFragmentTests,
               vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
               vk::PipelineStageFlagBits2::eFragmentShader |
                   vk::PipelineStageFlagBits2::eComputeShader,
               vk::AccessFlagBits2::eShaderSampledRead);
    if (g_budgeted) {
        cmd.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, g_budget_queries,
                            2 * slot + 1, dl);
        g_slot_timed[slot] = 1;
    }
}

void Collect(u32 slot) {
    if (!g_budgeted || g_slot_timed[slot] == 0) {
        return;
    }
    g_slot_timed[slot] = 0;
    std::array<u64, 2> ticks{};
    if (g_device->device.getQueryPoolResults(
            g_budget_queries, 2 * slot, 2, sizeof(ticks), ticks.data(), sizeof(u64),
            vk::QueryResultFlagBits::e64, g_device->dispatch) != vk::Result::eSuccess ||
        ticks[1] < ticks[0]) {
        return;
    }
    const double period = g_device->timestamp_period;
    if (g_rate_measured) {
        const double ms = static_cast<double>(ticks[1] - ticks[0]) * period * 1e-6;
        if (g_budget_ticks != 0 && ms >= BudgetMs && std::has_single_bit(++g_over_budget)) {
            LOG_WARNING(Render_Vulkan,
                        "GR2port: a shadow pass ran {:.0f} ms, past its budget of {:.0f} ms: "
                        "the shadows it had not drawn by then were left out ({} passes so far)",
                        ms, BudgetMs, g_over_budget);
        }
        return;
    }
    u64 clock = 0;
    std::memcpy(&clock, g_samples.mapped + u64{slot} * sizeof(u64), sizeof(clock));
    if (g_first_tick == 0 || ticks[0] < g_first_tick || clock < g_first_clock) {
        g_first_clock = clock;
        g_first_tick = ticks[0];
        return;
    }
    const double ns = static_cast<double>(ticks[0] - g_first_tick) * period;
    if (ns < RateSpanNs) {
        return;
    }
    g_rate_measured = true;
    const double per_ns = static_cast<double>(clock - g_first_clock) / ns;
    // A rate outside 1 MHz to 100 GHz is no clock's: the budget stays off.
    if (per_ns < 1e-3 || per_ns > 100.0) {
        LOG_WARNING(Render_Vulkan,
                    "GR2port: the device clock ran {:.6f} ticks a nanosecond, too far from any "
                    "clock's rate: the shadow pass has no time budget",
                    per_ns);
        return;
    }
    g_budget_ticks = static_cast<u64>(per_ns * BudgetMs * 1e6);
    LOG_INFO(Render_Vulkan,
             "GR2port: the shadow pass's time budget is {:.0f} ms, {} device clock ticks at {:.4f} "
             "ticks a nanosecond",
             BudgetMs, g_budget_ticks, per_ns);
}

vk::DescriptorSetLayout SetLayout() {
    return g_set_layout;
}

vk::DescriptorSet Set() {
    return g_set;
}

} // namespace Gr2Port::Shadows
