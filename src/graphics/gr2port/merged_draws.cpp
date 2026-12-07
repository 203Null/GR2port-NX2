// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include "graphics/gr2port/merged_draws.h"

#include <algorithm>
#include <array>
#include <optional>
#include <vector>

#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/meshes.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/scene_ring.h"
#include "graphics/gr2port/shaders/merged_draws_comp.h"

namespace Gr2Port::MergedDraws {

namespace {

// A list the character, Lambert, world or shadow caster vertex programs draw: a draw list, or a
// cascade's caster list (the cascade times Scene::CasterLists plus the list); and the most indices
// of a draw it merges: a larger draw goes on its own.
struct List {
    Scene::DrawList list;
    u32 casters;
    u32 merged_limit;
};

// The character programs' draws wait out a long latency at any size. A world draw of more than
// 6144 indices takes far longer than its latency, and leaving the 50 or so of them out of the
// merged list leaves out about half of the world's indices; the casters are the world's draws.
constexpr u32 AnySize = ~0u;
constexpr u32 WorldLimit = 6144;
constexpr u32 NoCasters = ~0u;
constexpr std::array DrawLists{
    List{Scene::DrawList::OpaqueCulled, NoCasters, WorldLimit},
    List{Scene::DrawList::Opaque, NoCasters, WorldLimit},
    List{Scene::DrawList::AlphaCulled, NoCasters, WorldLimit},
    List{Scene::DrawList::Alpha, NoCasters, WorldLimit},
    List{Scene::DrawList::Character, NoCasters, AnySize},
    List{Scene::DrawList::Interior, NoCasters, AnySize},
    List{Scene::DrawList::Lambert, NoCasters, AnySize},
    List{Scene::DrawList::Vision, NoCasters, AnySize},
    List{Scene::DrawList::VisionGlow, NoCasters, AnySize},
    List{Scene::DrawList::CharacterGlow, NoCasters, AnySize},
};
constexpr u32 CasterListCount = Scene::Cascades * Scene::CasterLists;
// The draw lists, then the cascades' caster lists.
constexpr auto Lists = [] {
    std::array<List, DrawLists.size() + CasterListCount> lists{};
    std::ranges::copy(DrawLists, lists.begin());
    for (u32 i = 0; i < CasterListCount; i++) {
        lists[DrawLists.size() + i] = {Scene::DrawList::Count, i, WorldLimit};
    }
    return lists;
}();

// A list's commands, as the packet holds them: where they start, the list's first and their
// count.
const Scene::Command* CommandsOf(const SceneRing::Commands& commands, const List& list) {
    return list.casters == NoCasters ? commands.draws.data() : commands.casters.data();
}

u32 FirstOf(const Scene::Header& header, const List& list) {
    return list.casters == NoCasters
               ? Scene::FirstCommand(header, list.list)
               : Scene::FirstCasterCommand(header, list.casters / Scene::CasterLists,
                                           list.casters % Scene::CasterLists);
}

u32 CountOf(const Scene::Header& header, const List& list) {
    return list.casters == NoCasters ? header.draw_commands[static_cast<u32>(list.list)]
                                     : header.caster_commands[list.casters / Scene::CasterLists]
                                                             [list.casters % Scene::CasterLists];
}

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

// A run of a list's merged draws, from first in the merged list, or a draw on its own, from first
// in the meshes' index buffer.
struct Segment {
    bool merged;
    u32 first;
    u32 count;
    u32 record;
};

// A scene ring slot's draws and merged indices, which grow with its frames, and each list's
// segments in order.
struct Slot {
    Buffer draws;
    Buffer indices;
    std::array<std::vector<Segment>, Lists.size()> segments;
};

#ifdef GR2_HORIZON_NATIVE
constexpr u32 MergedSlots = 2;
#else
constexpr u32 MergedSlots = SceneRing::Slots;
#endif
const Device* g_device = nullptr;
Memory* g_memory = nullptr;
Pipeline g_pipeline;
std::array<Slot, MergedSlots> g_slots;

// Makes buffer anew, at least twice as large, when it holds less than bytes: the slot's last frame
// is done with it.
bool Hold(Buffer& buffer, u64 bytes, vk::BufferUsageFlags usage, Placement placement) {
    if (buffer.size >= bytes) {
        return true;
    }
    u64 size;
#ifdef GR2_HORIZON_NATIVE
    constexpr u64 Step = 4ULL << 20;
    if (bytes > Step) {
        size = ((bytes + Step - 1) / Step) * Step;
    } else {
        size = std::max<u64>(2 * buffer.size, 64 << 10);
        while (size < bytes) {
            size *= 2;
        }
    }
#else
    size = std::max<u64>(2 * buffer.size, 64 << 10);
    while (size < bytes) {
        size *= 2;
    }
#endif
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

void DeviceGone() {
    g_slots = {};
}

void Record(vk::CommandBuffer cmd, const Scene::Header& header,
            const SceneRing::Commands& packet_commands, u32 slot_index) {
    const auto& dl = g_device->dispatch;
    Slot& slot = g_slots[slot_index % MergedSlots];
    for (std::vector<Segment>& segments : slot.segments) {
        segments.clear();
    }
    // Each command draws one instance, or none when blanked.
    const auto drawn = [](const Scene::Command& command) {
        return command.instance_count != 0 ? command.index_count : 0;
    };
    u32 draws = 0;
    u64 indices = 0;
    for (const List& list : Lists) {
        const Scene::Command* const commands =
            CommandsOf(packet_commands, list) + FirstOf(header, list);
        for (u32 i = 0; i < CountOf(header, list); i++) {
            const u32 count = drawn(commands[i]);
            if (count != 0 && count <= list.merged_limit) {
                draws++;
                indices += count;
            }
        }
    }
    if (draws != 0 &&
        (!Hold(slot.draws, u64{draws} * sizeof(MergedDraw), vk::BufferUsageFlagBits::eStorageBuffer,
               Placement::Upload) ||
         !Hold(slot.indices, indices * sizeof(u32),
               vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eIndexBuffer,
               Placement::Device))) {
        return;
    }
    auto* const out = reinterpret_cast<MergedDraw*>(slot.draws.mapped);
    u32 written = 0;
    u32 merged = 0;
    for (u32 l = 0; l < Lists.size(); l++) {
        const Scene::Command* const commands =
            CommandsOf(packet_commands, Lists[l]) + FirstOf(header, Lists[l]);
        std::vector<Segment>& segments = slot.segments[l];
        for (u32 i = 0; i < CountOf(header, Lists[l]); i++) {
            const Scene::Command& command = commands[i];
            const u32 count = drawn(command);
            if (count == 0) {
                continue;
            }
            if (count > Lists[l].merged_limit) {
                segments.push_back({.merged = false,
                                    .first = command.first_index,
                                    .count = count,
                                    .record = command.first_instance});
                continue;
            }
            out[written++] = {
                .first_index = command.first_index,
                .index_count = count,
                .merged = merged,
                .record = command.first_instance,
            };
            if (segments.empty() || !segments.back().merged) {
                segments.push_back({.merged = true, .first = merged, .count = 0, .record = 0});
            }
            segments.back().count += count;
            merged += count;
        }
    }
    if (draws == 0) {
        return;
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

namespace {

// Draws list l's segments as merged for scene ring slot slot_index.
void DrawSegments(vk::CommandBuffer cmd, u32 l, u32 slot_index) {
    const auto& dl = g_device->dispatch;
    const Slot& slot = g_slots[slot_index % MergedSlots];
    std::optional<bool> bound;
    for (const Segment& segment : slot.segments[l]) {
        if (bound != segment.merged) {
            bound = segment.merged;
            if (segment.merged) {
                cmd.bindIndexBuffer(slot.indices.buffer, 0, vk::IndexType::eUint32, dl);
            } else {
                cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
            }
        }
        // A draw on its own takes its record as its vertex offset, which puts it in its indices'
        // upper 16 bits as in the merged list.
        const s32 vertex_offset = segment.merged ? 0 : static_cast<s32>(segment.record << 16);
        cmd.drawIndexed(segment.count, 1, segment.first, vertex_offset, 0, dl);
    }
}

} // namespace

void Draw(vk::CommandBuffer cmd, Scene::DrawList list, u32 slot_index) {
    DrawSegments(
        cmd, static_cast<u32>(std::ranges::find(DrawLists, list, &List::list) - DrawLists.begin()),
        slot_index);
}

void DrawCasters(vk::CommandBuffer cmd, u32 cascade, u32 list, u32 slot_index) {
    DrawSegments(cmd, static_cast<u32>(DrawLists.size()) + cascade * Scene::CasterLists + list,
                 slot_index);
}

} // namespace Gr2Port::MergedDraws
