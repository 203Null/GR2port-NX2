// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include "graphics/gr2port/contours.h"
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/meshes.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/shaders/contour_edges_comp.h"
#include "graphics/gr2port/shaders/contour_edges_speedups_comp.h"
#include "graphics/gr2port/shaders/contour_frag.h"
#include "graphics/gr2port/shaders/contour_speedups_vert.h"
#include "graphics/gr2port/shaders/contour_vert.h"
#include "graphics/gr2port/upscaler.h"

namespace Gr2Port::Contours {

namespace {

// The records, the meshes' indices and the edge masks; for contour_edges.comp, the records and the
// frame's triangles.
struct Push {
    u64 contours;
    u64 indices;
    u64 masks;
    u32 records;
    u32 triangles;
};

// With the experimental speedups: the records, the meshes' indices and the ribbons; for
// contour_edges.comp, the records' draws, the records and the frame's triangles.
struct RibbonPush {
    u64 contours;
    u64 indices;
    u64 ribbons;
    u64 draws;
    u32 records;
    u32 triangles;
};

const Device* g_device = nullptr;
// Whether the programs list the ribbons, with the experimental speedups, rather than mark them.
bool g_listed = false;
Pipeline g_edges;
Pipeline g_pipeline;
Buffer g_masks;
Buffer g_ribbons;
Buffer g_draws;

// Marks the edges that give a ribbon, in a mask a triangle.
void MarkEdges(vk::CommandBuffer cmd, const Scene::Header& header, u64 address) {
    const auto& dl = g_device->dispatch;
    // The deformers wrote the vertices of deformed meshes, and the last frame drew the masks.
    const vk::MemoryBarrier2 before{
        .srcStageMask =
            vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eVertexShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask =
            vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &before}, dl);
    const Push push{
        .contours = address + Scene::ContoursOffset,
        .indices = Meshes::IndexAddress(),
        .masks = g_masks.address,
        .records = header.contours,
        .triangles = header.contour_triangles,
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_edges.pipeline, dl);
    cmd.pushConstants(g_edges.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push), &push,
                      dl);
    cmd.dispatch((header.contour_triangles + 63) / 64, 1, 1, dl);
    const vk::MemoryBarrier2 after{
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eVertexShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &after}, dl);
}

// Lists the ribbons and counts them into the draws, which start from the packet's draws in buffer
// at offset.
void ListRibbons(vk::CommandBuffer cmd, const Scene::Header& header, u64 address, vk::Buffer buffer,
                 u64 offset) {
    const auto& dl = g_device->dispatch;
    // The deformers wrote the vertices of deformed meshes, and the last frame drew the ribbons from
    // its draws.
    const vk::MemoryBarrier2 before{
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader |
                        vk::PipelineStageFlagBits2::eVertexShader |
                        vk::PipelineStageFlagBits2::eDrawIndirect,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask =
            vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eCopy,
        .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead |
                         vk::AccessFlagBits2::eShaderStorageWrite |
                         vk::AccessFlagBits2::eTransferWrite,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &before}, dl);
    // The packet's draws give each record's first vertex and no vertices yet.
    const vk::BufferCopy draws{
        .srcOffset = offset + Scene::ContourCommandsOffset,
        .size = u64{header.contours} * sizeof(Scene::VertexCommand),
    };
    cmd.copyBuffer(buffer, g_draws.buffer, draws, dl);
    const vk::MemoryBarrier2 copied{
        .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask =
            vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &copied}, dl);
    const RibbonPush push{
        .contours = address + Scene::ContoursOffset,
        .indices = Meshes::IndexAddress(),
        .ribbons = g_ribbons.address,
        .draws = g_draws.address,
        .records = header.contours,
        .triangles = header.contour_triangles,
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_edges.pipeline, dl);
    cmd.pushConstants(g_edges.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push), &push,
                      dl);
    cmd.dispatch((header.contour_triangles + 63) / 64, 1, 1, dl);
    const vk::MemoryBarrier2 after{
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask =
            vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eDrawIndirect,
        .dstAccessMask =
            vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eIndirectCommandRead,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &after}, dl);
}

} // namespace

bool Start(const Device& device, Memory& memory, vk::Format color_format, vk::Format depth_format) {
    g_device = &device;
    g_listed = Settings::Speedups();
    bool buffers = false;
    if (g_listed) {
        // Room for a ribbon on each edge of the frame's triangles.
        g_ribbons = memory.CreateBuffer(u64{Scene::MaxContourTriangles} * 3 * sizeof(u32),
                                        vk::BufferUsageFlagBits::eStorageBuffer, Placement::Device);
        g_draws = memory.CreateBuffer(u64{Scene::MaxContours} * sizeof(Scene::VertexCommand),
                                      vk::BufferUsageFlagBits::eStorageBuffer |
                                          vk::BufferUsageFlagBits::eIndirectBuffer |
                                          vk::BufferUsageFlagBits::eTransferDst,
                                      Placement::Device);
        buffers = g_ribbons.buffer && g_draws.buffer;
    } else {
        g_masks = memory.CreateBuffer(u64{Scene::MaxContourTriangles} * sizeof(u32),
                                      vk::BufferUsageFlagBits::eStorageBuffer, Placement::Device);
        buffers = static_cast<bool>(g_masks.buffer);
    }
    const u32 push_bytes = g_listed ? sizeof(RibbonPush) : sizeof(Push);
    g_edges = CreateComputePipeline(device,
                                    g_listed ? std::span<const u32>{CONTOUR_EDGES_SPEEDUPS_COMP}
                                             : std::span<const u32>{CONTOUR_EDGES_COMP},
                                    push_bytes);
    g_pipeline = CreateGraphicsPipeline(
        device, {
                    .vertex = g_listed ? std::span<const u32>{CONTOUR_SPEEDUPS_VERT}
                                       : std::span<const u32>{CONTOUR_VERT},
                    .fragment = CONTOUR_FRAG,
                    .color = color_format,
                    .depth = depth_format,
                    .depth_test = true,
                    .depth_write = false,
                    .depth_compare = vk::CompareOp::eGreaterOrEqual,
                    .alpha_blend = true,
                    .clear_target_alpha = true,
                    .push_constant_bytes = push_bytes,
                });
    return buffers && g_edges.pipeline && g_pipeline.pipeline;
}

void RecordEdges(vk::CommandBuffer cmd, const Scene::Header& header, u64 address, vk::Buffer buffer,
                 u64 offset) {
    if (header.contour_triangles == 0) {
        return;
    }
    if (g_listed) {
        ListRibbons(cmd, header, address, buffer, offset);
    } else {
        MarkEdges(cmd, header, address);
    }
}

void Record(vk::CommandBuffer cmd, const Scene::Header& header, u64 address, vk::Buffer buffer,
            u64 offset, vk::Extent2D extent) {
    if (!g_pipeline.pipeline || header.contour_triangles == 0) {
        return;
    }
    const auto& dl = g_device->dispatch;
    // A negative height keeps the game's y-up clip space.
    const vk::Viewport viewport = Upscaler::SceneViewport(extent);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_pipeline.pipeline, dl);
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, extent}, dl);
    if (g_listed) {
        const RibbonPush push{
            .contours = address + Scene::ContoursOffset,
            .indices = Meshes::IndexAddress(),
            .ribbons = g_ribbons.address,
        };
        cmd.pushConstants(g_pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(push),
                          &push, dl);
        cmd.drawIndirect(g_draws.buffer, 0, header.contours, sizeof(Scene::VertexCommand), dl);
        return;
    }
    const Push push{
        .contours = address + Scene::ContoursOffset,
        .indices = Meshes::IndexAddress(),
        .masks = g_masks.address,
    };
    cmd.pushConstants(g_pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(push),
                      &push, dl);
    cmd.drawIndirect(buffer, offset + Scene::ContourCommandsOffset, header.contours,
                     sizeof(Scene::VertexCommand), dl);
}

} // namespace Gr2Port::Contours
