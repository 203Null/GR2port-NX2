// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <cstring>

#include "common/logging/log.h"
#include "graphics/gr2port/deformers.h"
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/shaders/branch_comp.h"
#include "graphics/gr2port/shaders/branch_frag.h"
#include "graphics/gr2port/shaders/branch_vert.h"
#include "graphics/gr2port/shaders/grass_comp.h"
#include "graphics/gr2port/shaders/grass_frag.h"
#include "graphics/gr2port/shaders/grass_vert.h"
#include "graphics/gr2port/shaders/leaf_frag.h"
#include "graphics/gr2port/shaders/leaf_shadow_budget_vert.h"
#include "graphics/gr2port/shaders/leaf_shadow_vert.h"
#include "graphics/gr2port/shaders/leaf_vert.h"
#include "graphics/gr2port/shaders/shadow_alpha_frag.h"
#include "graphics/gr2port/shadows.h"
#include "graphics/gr2port/textures.h"
#include "graphics/gr2port/vegetation.h"

namespace Gr2Port::Vegetation {

namespace {

struct ShadowPush {
    u64 leaves;
    u64 shadows;
    u32 cascade;
    u32 padding;
};

struct KernelPush {
    u64 grass;
    u64 blades;
    u64 effectors;
    u64 grid;
    u64 vertex_count;
};

struct GrassPush {
    u64 grass;
    u64 blades;
};

struct BranchKernelPush {
    u64 jobs;
    u64 effectors;
    u64 grid;
    Scene::BranchTiming timing;
    float step;
};

const Device* g_device = nullptr;
Buffer g_blades;
Pipeline g_kernel;
Pipeline g_grass;
Pipeline g_branch_kernel;
Pipeline g_branches;
Pipeline g_leaves;
Pipeline g_leaf_shadows;
Scene::BranchTiming g_logged_timing{};

void Bind(vk::CommandBuffer cmd, const Pipeline& pipeline, const void* push, u32 push_bytes) {
    const auto& dl = g_device->dispatch;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.layout, 0, Textures::Set(),
                           {}, dl);
    cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, push_bytes, push,
                      dl);
}

// Logs the Branch kernel's timing when it changes.
void LogTiming(const Scene::BranchTiming& timing) {
    if (std::memcmp(&timing, &g_logged_timing, sizeof(timing)) == 0) {
        return;
    }
    g_logged_timing = timing;
    LOG_INFO(Render_Vulkan,
             "GR2port: Branch kernel timing: phase steps {} on a steady hit, {} while shaken, "
             "{} as a shake starts; shake timer {} frames",
             timing.steady_phase, timing.shaken_phase, timing.start_phase, timing.shake_frames);
}

} // namespace

bool Start(const Device& device, Memory& memory, std::span<const vk::Format> surface_formats,
           vk::Format depth_format, vk::Format shadow_format) {
    g_device = &device;
    const std::array texture_set{Textures::SetLayout()};
    g_blades = memory.CreateBuffer(u64{Scene::MaxBlades} * Scene::BladeBytes,
                                   vk::BufferUsageFlagBits::eStorageBuffer, Placement::Device);
    g_kernel = CreateComputePipeline(device, GRASS_COMP, sizeof(KernelPush));
    g_grass = CreateGraphicsPipeline(device, {
                                                 .vertex = GRASS_VERT,
                                                 .fragment = GRASS_FRAG,
                                                 .colors = surface_formats,
                                                 .depth = depth_format,
                                                 .depth_test = true,
                                                 .push_constant_bytes = sizeof(GrassPush),
                                                 .set_layouts = texture_set,
                                             });
    g_branch_kernel = CreateComputePipeline(device, BRANCH_COMP, sizeof(BranchKernelPush));
    g_branches = CreateGraphicsPipeline(device, {
                                                    .vertex = BRANCH_VERT,
                                                    .fragment = BRANCH_FRAG,
                                                    .colors = surface_formats,
                                                    .depth = depth_format,
                                                    .depth_test = true,
                                                    .push_constant_bytes = sizeof(u64),
                                                    .set_layouts = texture_set,
                                                });
    if (!g_blades.buffer || !g_kernel.pipeline || !g_grass.pipeline || !g_branch_kernel.pipeline ||
        !g_branches.pipeline) {
        return false;
    }
    g_leaves = CreateGraphicsPipeline(device, {
                                                  .vertex = LEAF_VERT,
                                                  .fragment = LEAF_FRAG,
                                                  .colors = surface_formats,
                                                  .depth = depth_format,
                                                  .depth_test = true,
                                                  .push_constant_bytes = sizeof(u64),
                                                  .set_layouts = texture_set,
                                              });
    const std::span<const u32> shadow_vertex = Shadows::Budgeted(device)
                                                   ? std::span<const u32>{LEAF_SHADOW_BUDGET_VERT}
                                                   : std::span<const u32>{LEAF_SHADOW_VERT};
    g_leaf_shadows =
        CreateGraphicsPipeline(device, {
                                           .vertex = shadow_vertex,
                                           .fragment = SHADOW_ALPHA_FRAG,
                                           .depth = shadow_format,
                                           .depth_test = true,
                                           .depth_compare = vk::CompareOp::eLessOrEqual,
                                           .depth_bias = true,
                                           .push_constant_bytes = sizeof(ShadowPush),
                                           .set_layouts = texture_set,
                                       });
    return g_leaves.pipeline && g_leaf_shadows.pipeline;
}

void RecordKernels(vk::CommandBuffer cmd, const Scene::Header& header, u64 address,
                   float game_step) {
    if (header.grass == 0 && header.branch_jobs == 0) {
        return;
    }
    const auto& dl = g_device->dispatch;
    // The grid was just computed, and earlier frames wrote and drew the blades and the branches.
    const vk::MemoryBarrier2 before{
        .srcStageMask =
            vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eVertexShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask =
            vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &before}, dl);
    if (header.branch_jobs != 0) {
        LogTiming(header.branch_timing);
        const BranchKernelPush push{
            .jobs = address + Scene::BranchJobsOffset(header.room),
            .effectors = address + Scene::EffectorsOffset,
            .grid = Deformers::GridAddress(),
            .timing = header.branch_timing,
            .step = game_step,
        };
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_branch_kernel.pipeline, dl);
        cmd.pushConstants(g_branch_kernel.layout, vk::ShaderStageFlagBits::eCompute, 0,
                          sizeof(push), &push, dl);
        cmd.dispatch(header.branch_groups, header.branch_jobs, 1, dl);
    }
    if (header.grass != 0) {
        const KernelPush push{
            .grass = address + Scene::GrassOffset(header.room),
            .blades = g_blades.address,
            .effectors = address + Scene::EffectorsOffset,
            .grid = Deformers::GridAddress(),
            .vertex_count = address + Scene::GrassCommandOffset,
        };
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_kernel.pipeline, dl);
        cmd.pushConstants(g_kernel.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push),
                          &push, dl);
        cmd.dispatch(header.grass_groups, header.grass, 1, dl);
    }
    const vk::MemoryBarrier2 after{
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask =
            vk::PipelineStageFlagBits2::eDrawIndirect | vk::PipelineStageFlagBits2::eVertexShader,
        .dstAccessMask =
            vk::AccessFlagBits2::eIndirectCommandRead | vk::AccessFlagBits2::eShaderStorageRead,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &after}, dl);
}

void RecordSurfaces(vk::CommandBuffer cmd, const Scene::Header& header, u64 address,
                    vk::Buffer buffer, u64 offset) {
    if (header.grass != 0) {
        const GrassPush push{
            .grass = address + Scene::GrassOffset(header.room),
            .blades = g_blades.address,
        };
        Bind(cmd, g_grass, &push, sizeof(push));
        cmd.drawIndirect(buffer, offset + Scene::GrassCommandOffset, 1,
                         sizeof(Scene::VertexCommand), g_device->dispatch);
    }
    if (header.branches != 0) {
        const u64 branches = address + Scene::BranchesOffset(header.room);
        Bind(cmd, g_branches, &branches, sizeof(branches));
        cmd.drawIndirect(buffer, offset + Scene::BranchCommandsOffset(header.room), header.branches,
                         sizeof(Scene::VertexCommand), g_device->dispatch);
    }
    if (!g_leaves.pipeline || header.leaf_commands == 0) {
        return;
    }
    const u64 leaves = address + Scene::LeavesOffset(header.room);
    Bind(cmd, g_leaves, &leaves, sizeof(leaves));
    cmd.drawIndirect(buffer, offset + Scene::LeafCommandsOffset(header.room), header.leaf_commands,
                     sizeof(Scene::VertexCommand), g_device->dispatch);
}

void RecordShadows(vk::CommandBuffer cmd, const Scene::Header& header, u64 address,
                   vk::Buffer buffer, u64 offset, u32 cascade) {
    const u32 count = header.leaf_shadow_commands[cascade];
    if (!g_leaf_shadows.pipeline || count == 0) {
        return;
    }
    const ShadowPush push{
        .leaves = address + Scene::LeavesOffset(header.room),
        .shadows = address + Scene::ShadowsOffset,
        .cascade = cascade,
    };
    Bind(cmd, g_leaf_shadows, &push, sizeof(push));
    constexpr u64 Bytes = sizeof(Scene::VertexCommand);
    cmd.drawIndirect(buffer,
                     offset + Scene::LeafShadowCommandsOffset(header.room) +
                         u64{cascade} * header.room.leaves * Bytes,
                     count, Bytes, g_device->dispatch);
}

} // namespace Gr2Port::Vegetation
