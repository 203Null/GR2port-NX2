// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include "graphics/gr2port/merged_draws.h"

#include <algorithm>
#include <array>

#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/meshes.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/scene_ring.h"
#include "graphics/gr2port/shaders/merged_draws_comp.h"

namespace Gr2Port::MergedDraws {

namespace {

// The lists the character and Lambert vertex programs draw.
constexpr std::array Lists{Scene::DrawList::Character,  Scene::DrawList::Interior,
                           Scene::DrawList::Lambert,    Scene::DrawList::Vision,
                           Scene::DrawList::VisionGlow, Scene::DrawList::CharacterGlow};

// A draw as merged_draws.comp reads it: its indices in the meshes' index buffer, where they start
// in the merged list, and its record.
struct MergedDraw {
    u32 first_index;
    u32 index_count;
    u32 merged;
    u32 record;
};

struct Push {
    u64 mesh_indices;
    u64 draws;
    u64 merged;
};

// A scene ring slot's draws and merged indices, which grow with its frames, and each list's first
// index and index count in them.
struct Slot {
    Buffer draws;
    Buffer indices;
    std::array<u32, Lists.size()> first{};
    std::array<u32, Lists.size()> count{};
};

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
Pipeline g_pipeline;
std::array<Slot, SceneRing::Slots> g_slots;

// Makes buffer anew, at least twice as large, when it holds less than bytes: the slot's last frame
// is done with it.
bool Hold(Buffer& buffer, u64 bytes, vk::BufferUsageFlags usage, Placement placement) {
    if (buffer.size >= bytes) {
        return true;
    }
    u64 size = std::max<u64>(2 * buffer.size, 64 << 10);
    while (size < bytes) {
        size *= 2;
    }
    g_memory->Destroy(buffer);
    buffer = g_memory->CreateBuffer(size, usage, placement);
    return static_cast<bool>(buffer.buffer);
}

} // namespace

bool Start(const Device& device, Memory& memory) {
    g_device = &device;
    g_memory = &memory;
    g_pipeline = CreateComputePipeline(device, MERGED_DRAWS_COMP, sizeof(Push));
    return static_cast<bool>(g_pipeline.pipeline);
}

void Record(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet, u32 slot_index) {
    const auto& dl = g_device->dispatch;
    Slot& slot = g_slots[slot_index];
    slot.count = {};
    const auto* commands =
        reinterpret_cast<const Scene::Command*>(packet + Scene::CommandsOffset(header.room));
    // Each command draws one instance, or none when blanked.
    const auto drawn = [](const Scene::Command& command) {
        return command.instance_count != 0 ? command.index_count : 0;
    };
    u32 draws = 0;
    u64 indices = 0;
    for (const Scene::DrawList list : Lists) {
        const u32 first = Scene::FirstCommand(header, list);
        const u32 count = header.draw_commands[static_cast<u32>(list)];
        draws += count;
        for (u32 i = 0; i < count; i++) {
            indices += drawn(commands[first + i]);
        }
    }
    if (indices == 0 ||
        !Hold(slot.draws, u64{draws} * sizeof(MergedDraw), vk::BufferUsageFlagBits::eStorageBuffer,
              Placement::Upload) ||
        !Hold(slot.indices, indices * sizeof(u32),
              vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eIndexBuffer,
              Placement::Device)) {
        return;
    }
    auto* const out = reinterpret_cast<MergedDraw*>(slot.draws.mapped);
    u32 written = 0;
    u32 merged = 0;
    for (u32 l = 0; l < Lists.size(); l++) {
        const u32 first = Scene::FirstCommand(header, Lists[l]);
        const u32 count = header.draw_commands[static_cast<u32>(Lists[l])];
        slot.first[l] = merged;
        for (u32 i = 0; i < count; i++) {
            const Scene::Command& command = commands[first + i];
            out[written++] = {
                .first_index = command.first_index,
                .index_count = drawn(command),
                .merged = merged,
                .record = command.first_instance,
            };
            merged += drawn(command);
        }
        slot.count[l] = merged - slot.first[l];
    }
    const Push push{
        .mesh_indices = Meshes::IndexAddress(),
        .draws = slot.draws.address,
        .merged = slot.indices.address,
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_pipeline.pipeline, dl);
    cmd.pushConstants(g_pipeline.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push), &push,
                      dl);
    cmd.dispatch(draws, 1, 1, dl);
    const vk::MemoryBarrier2 merged_barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eIndexInput,
        .dstAccessMask = vk::AccessFlagBits2::eIndexRead,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &merged_barrier}, dl);
}

void Draw(vk::CommandBuffer cmd, Scene::DrawList list, u32 slot_index) {
    const Slot& slot = g_slots[slot_index];
    const u32 l = static_cast<u32>(std::ranges::find(Lists, list) - Lists.begin());
    if (slot.count[l] == 0) {
        return;
    }
    const auto& dl = g_device->dispatch;
    cmd.bindIndexBuffer(slot.indices.buffer, 0, vk::IndexType::eUint32, dl);
    cmd.drawIndexed(slot.count[l], 1, slot.first[l], 0, 0, dl);
}

} // namespace Gr2Port::MergedDraws
