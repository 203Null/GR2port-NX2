// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include "graphics/gr2port/contours.h"
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/meshes.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/shaders/contour_edges_comp.h"
#include "graphics/gr2port/shaders/contour_frag.h"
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

const Device* g_device = nullptr;
Pipeline g_edges;
Pipeline g_pipeline;
Buffer g_masks;

} // namespace

bool Start(const Device& device, Memory& memory, vk::Format color_format, vk::Format depth_format) {
    g_device = &device;
    g_masks = memory.CreateBuffer(u64{Scene::MaxContourTriangles} * sizeof(u32),
                                  vk::BufferUsageFlagBits::eStorageBuffer, Placement::Device);
    g_edges = CreateComputePipeline(device, CONTOUR_EDGES_COMP, sizeof(Push));
    g_pipeline = CreateGraphicsPipeline(device, {
                                                    .vertex = CONTOUR_VERT,
                                                    .fragment = CONTOUR_FRAG,
                                                    .color = color_format,
                                                    .depth = depth_format,
                                                    .depth_test = true,
                                                    .depth_write = false,
                                                    .depth_compare = vk::CompareOp::eGreaterOrEqual,
                                                    .alpha_blend = true,
                                                    .clear_target_alpha = true,
                                                    .push_constant_bytes = sizeof(Push),
                                                });
    return g_masks.buffer && g_edges.pipeline && g_pipeline.pipeline;
}

void RecordEdges(vk::CommandBuffer cmd, const Scene::Header& header, u64 address) {
    if (header.contour_triangles == 0) {
        return;
    }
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

void Record(vk::CommandBuffer cmd, const Scene::Header& header, u64 address, vk::Buffer buffer,
            u64 offset, vk::Extent2D extent) {
    if (!g_pipeline.pipeline || header.contour_triangles == 0) {
        return;
    }
    const auto& dl = g_device->dispatch;
    // A negative height keeps the game's y-up clip space.
    const vk::Viewport viewport = Upscaler::SceneViewport(extent);
    const Push push{
        .contours = address + Scene::ContoursOffset,
        .indices = Meshes::IndexAddress(),
        .masks = g_masks.address,
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_pipeline.pipeline, dl);
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, extent}, dl);
    cmd.pushConstants(g_pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(push),
                      &push, dl);
    cmd.drawIndirect(buffer, offset + Scene::ContourCommandsOffset, header.contours,
                     sizeof(Scene::VertexCommand), dl);
}

} // namespace Gr2Port::Contours
