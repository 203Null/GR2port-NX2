// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/point_lights.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/shaders/light_grid_comp.h"
#include "graphics/gr2port/shaders/light_grid_speedups_comp.h"

namespace Gr2Port::PointLights {

namespace {

constexpr u64 GridBytes = u64{Scene::LightGridColumns} * Scene::LightGridRows *
                          Scene::LightGridSlices * Scene::LightsPerCell * sizeof(u32);

struct GridPush {
    u64 light;
    u64 lights;
    u64 grid;
};

const Device* g_device = nullptr;
Pipeline g_pipeline;
Buffer g_grid;
// Whether the grid's lists are set: until the first frame clears them, the memory is undefined.
bool g_grid_cleared = false;

} // namespace

bool Start(const Device& device, Memory& memory) {
    g_device = &device;
    g_pipeline =
        CreateComputePipeline(device,
                              Settings::Speedups() ? std::span<const u32>{LIGHT_GRID_SPEEDUPS_COMP}
                                                   : std::span<const u32>{LIGHT_GRID_COMP},
                              sizeof(GridPush));
    g_grid = memory.CreateBuffer(
        GridBytes, vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst,
        Placement::Device);
    return g_pipeline.pipeline && g_grid.buffer;
}

void DeviceGone() {
    g_grid_cleared = false;
}

void Record(vk::CommandBuffer cmd, const Scene::Header& header, u64 address) {
    const auto& dl = g_device->dispatch;
    // Every cell's list is empty (~0) until the first build, for the passes that read the grid
    // before it.
    if (!g_grid_cleared) {
        g_grid_cleared = true;
        cmd.fillBuffer(g_grid.buffer, 0, VK_WHOLE_SIZE, ~0u, dl);
        const vk::MemoryBarrier2 cleared{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllTransfer,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader |
                            vk::PipelineStageFlagBits2::eComputeShader,
            .dstAccessMask =
                vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite,
        };
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &cleared}, dl);
    }
    if (header.point_lights == 0) {
        return;
    }
    const GridPush push{
        .light = address + Scene::LightOffset,
        .lights = address + Scene::PointLightsOffset,
        .grid = g_grid.address,
    };
    // The last frame's passes read the grid.
    const vk::MemoryBarrier2 before{
        .srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader |
                        vk::PipelineStageFlagBits2::eComputeShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageRead,
        .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &before}, dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_pipeline.pipeline, dl);
    cmd.pushConstants(g_pipeline.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push), &push,
                      dl);
    // The experimental speedups' program takes a thread per cell, 8 x 8 cells to a workgroup.
    if (Settings::Speedups()) {
        cmd.dispatch((Scene::LightGridColumns + 7) / 8, (Scene::LightGridRows + 7) / 8,
                     Scene::LightGridSlices, dl);
    } else {
        cmd.dispatch(Scene::LightGridColumns, Scene::LightGridRows, Scene::LightGridSlices, dl);
    }
    const vk::MemoryBarrier2 after{
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader |
                        vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &after}, dl);
}

u64 GridAddress() {
    return g_grid.address;
}

} // namespace Gr2Port::PointLights
