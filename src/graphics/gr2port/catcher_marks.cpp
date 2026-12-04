// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <fmt/ranges.h>

#include "common/logging/log.h"
#include "graphics/gr2port/catcher_marks.h"
#include "graphics/gr2port/catcher_note.h"
#include "graphics/gr2port/device_lost.h"
#include "graphics/gr2port/memory.h"

namespace Gr2Port::Catcher::Marks {

namespace {

enum class Kind : u8 {
    Draw,
    DrawIndexed,
    DrawIndirect,
    DrawIndexedIndirect,
    Dispatch,
    DispatchIndirect,
};

// The push constants a call keeps: Vulkan promises 128 bytes and GPUs give 256 at most.
constexpr u32 PushBytes = 256;

// What a draw or dispatch runs with besides its pipeline and arguments, as the render thread last
// set it on this thread.
struct State {
    std::array<u8, PushBytes> push{};
    u32 push_bytes = 0;
    VkBuffer index_buffer = VK_NULL_HANDLE;
    u64 index_offset = 0;
    VkIndexType index_type = VK_INDEX_TYPE_UINT16;
    std::array<VkDescriptorSet, 4> sets{};
    VkViewport viewport{};
    VkRect2D scissor{};
    VkExtent2D area{};
    u32 colors = 0;
    bool depth = false;
    VkCullModeFlags cull = 0;
    std::array<float, 3> depth_bias{};
};

// A draw or dispatch the render thread recorded: its pipeline, the frame and pass it belongs to,
// its arguments and its state. A multi-draw goes to the GPU as one call per draw, so each draw
// has marks of its own: draws counts the multi-draw's draws, and draw which this one is.
struct Call {
    u32 serial = 0;
    u32 frame = 0;
    DeviceLost::Pass pass = DeviceLost::Pass::FrameStart;
    Kind kind = Kind::Draw;
    VkPipeline pipeline = VK_NULL_HANDLE;
    std::array<u64, 5> args{};
    u32 draw = 0;
    u32 draws = 0;
    State state;
};

// A push constant that points at a block of records: where the address sits in the push
// constants, where the block's array starts and its records' size; a block of no array has a
// stride of 0.
struct Table {
    u32 push = 0;
    u32 array = 0;
    u32 stride = 0;
    bool operator==(const Table&) const = default;
};

// The marks' buffer holds Slots reached marks, then Slots finished ones; a call's marks go to the
// slots of its serial, so no write lands where an earlier one is still on its way.
constexpr u32 Slots = 4096;
// The calls kept for the report: several frames in flight and those before them.
constexpr u32 KeptCalls = 65536;
constexpr u32 ShownCalls = 16;
// The calls the GPU began and did not finish that the report lists.
constexpr u32 BegunCalls = 256;
// The calls whose state and data the report shows in full, of those the GPU began and did not
// finish, and the bytes it shows of each block and record.
constexpr u32 DumpedCalls = 24;
constexpr u64 BlockBytes = 512;
constexpr u64 RecordBytes = 1024;
constexpr u32 HexLineBytes = 64;

struct Code {
    u64 sum = 0;
    u32 words = 0;
    std::vector<Table> tables;
};

PFN_vkCmdBindPipeline g_bind = nullptr;
PFN_vkCmdWriteBufferMarkerAMD g_write_mark = nullptr;
PFN_vkCmdDraw g_draw = nullptr;
PFN_vkCmdDrawIndexed g_draw_indexed = nullptr;
PFN_vkCmdDrawIndirect g_draw_indirect = nullptr;
PFN_vkCmdDrawIndexedIndirect g_draw_indexed_indirect = nullptr;
PFN_vkCmdDispatch g_dispatch = nullptr;
PFN_vkCmdDispatchIndirect g_dispatch_indirect = nullptr;
PFN_vkCmdPushConstants g_push = nullptr;
PFN_vkCmdBindIndexBuffer g_bind_index = nullptr;
PFN_vkCmdBindDescriptorSets g_bind_sets = nullptr;
PFN_vkCmdSetViewport g_viewport = nullptr;
PFN_vkCmdSetScissor g_scissor = nullptr;
PFN_vkCmdBeginRendering g_begin_rendering = nullptr;
PFN_vkCmdSetCullMode g_cull = nullptr;
PFN_vkCmdSetDepthBias g_depth_bias = nullptr;
PFN_vkCreateShaderModule g_create_module = nullptr;
PFN_vkDestroyShaderModule g_destroy_module = nullptr;
PFN_vkCreateGraphicsPipelines g_create_graphics = nullptr;
PFN_vkCreateComputePipelines g_create_compute = nullptr;
PFN_vkDestroyPipeline g_destroy_pipeline = nullptr;

// The shader modules and pipelines by their code, and the record tables of each pipeline.
std::mutex g_mutex;
std::unordered_map<VkShaderModule, Code> g_modules;
std::unordered_map<VkPipeline, std::string> g_pipelines;
std::unordered_map<VkPipeline, std::vector<Table>> g_tables;

std::mutex g_calls_mutex;
std::unique_ptr<Call[]> g_calls;
u32 g_serial = 0;

Buffer g_marks;
thread_local bool t_marking = false;
// The pipelines bound last on this thread and their state, graphics then compute.
thread_local std::array<VkPipeline, 2> t_bound{};
thread_local std::array<State, 2> t_state{};

// FNV-1a over the code, as the pipeline module's reports sum it.
u64 Sum(const u32* code, size_t bytes) {
    u64 sum = 0xcbf29ce484222325;
    for (const std::byte byte : std::as_bytes(std::span{code, bytes / sizeof(u32)})) {
        sum = (sum ^ std::to_integer<u64>(byte)) * 0x100000001b3;
    }
    return sum;
}

// The push constants of a module that point at buffer_reference blocks, from the SPIR-V's types,
// offsets and strides: each block's arrays give a table, a block of none a table of stride 0.
std::vector<Table> Tables(const u32* code, size_t bytes) {
    constexpr u32 OpTypeArray = 28;
    constexpr u32 OpTypeRuntimeArray = 29;
    constexpr u32 OpTypeStruct = 30;
    constexpr u32 OpTypePointer = 32;
    constexpr u32 OpVariable = 59;
    constexpr u32 OpDecorate = 71;
    constexpr u32 OpMemberDecorate = 72;
    constexpr u32 ArrayStride = 6;
    constexpr u32 Offset = 35;
    constexpr u32 PushConstant = 9;
    constexpr u32 PhysicalStorageBuffer = 5349;
    const size_t words = bytes / sizeof(u32);
    std::unordered_map<u32, u32> strides;
    std::unordered_map<u64, u32> offsets;
    std::unordered_map<u32, std::vector<u32>> structs;
    std::unordered_map<u32, std::pair<u32, u32>> pointers;
    std::unordered_set<u32> arrays;
    std::vector<u32> pushed;
    // The module's header takes 5 words; each instruction's first word holds its length.
    for (size_t i = 5; i < words;) {
        const u32* w = code + i;
        const u32 count = w[0] >> 16;
        if (count == 0 || i + count > words) {
            break;
        }
        switch (w[0] & 0xffff) {
        case OpDecorate:
            if (count >= 4 && w[2] == ArrayStride) {
                strides[w[1]] = w[3];
            }
            break;
        case OpMemberDecorate:
            if (count >= 5 && w[3] == Offset) {
                offsets[(u64{w[1]} << 32) | w[2]] = w[4];
            }
            break;
        case OpTypeStruct:
            structs[w[1]].assign(w + 2, w + count);
            break;
        case OpTypePointer:
            if (count >= 4) {
                pointers[w[1]] = {w[2], w[3]};
            }
            break;
        case OpTypeArray:
        case OpTypeRuntimeArray:
            arrays.insert(w[1]);
            break;
        case OpVariable:
            if (count >= 4 && w[3] == PushConstant) {
                pushed.push_back(w[1]);
            }
            break;
        }
        i += count;
    }
    const auto offset = [&](u32 type, u32 member) {
        const auto found = offsets.find((u64{type} << 32) | member);
        return found != offsets.end() ? found->second : 0u;
    };
    std::vector<Table> tables;
    for (const u32 variable : pushed) {
        const auto block = pointers.find(variable);
        const auto members =
            block != pointers.end() ? structs.find(block->second.second) : structs.end();
        if (members == structs.end()) {
            continue;
        }
        for (u32 m = 0; m < members->second.size(); m++) {
            const auto pointer = pointers.find(members->second[m]);
            if (pointer == pointers.end() || pointer->second.first != PhysicalStorageBuffer) {
                continue;
            }
            const u32 push = offset(members->first, m);
            const auto pointee = structs.find(pointer->second.second);
            bool any = false;
            for (u32 k = 0; pointee != structs.end() && k < pointee->second.size(); k++) {
                const u32 type = pointee->second[k];
                if (const auto stride = strides.find(type);
                    arrays.contains(type) && stride != strides.end()) {
                    tables.push_back({push, offset(pointee->first, k), stride->second});
                    any = true;
                }
            }
            if (!any) {
                tables.push_back({push, 0, 0});
            }
        }
    }
    return tables;
}

const char* StageName(VkShaderStageFlagBits stage) {
    switch (stage) {
    case VK_SHADER_STAGE_VERTEX_BIT:
        return "vertex";
    case VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT:
        return "tessellation control";
    case VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT:
        return "tessellation evaluation";
    case VK_SHADER_STAGE_GEOMETRY_BIT:
        return "geometry";
    case VK_SHADER_STAGE_FRAGMENT_BIT:
        return "fragment";
    case VK_SHADER_STAGE_COMPUTE_BIT:
        return "compute";
    default:
        return "stage";
    }
}

// g_mutex held: the stages of a pipeline, each with its code's sum and size, and their record
// tables.
std::string DescribeStages(std::span<const VkPipelineShaderStageCreateInfo> stages,
                           std::vector<Table>& tables) {
    std::string described;
    for (const VkPipelineShaderStageCreateInfo& stage : stages) {
        Code code;
        if (const auto found = g_modules.find(stage.module); found != g_modules.end()) {
            code = found->second;
        } else if (const auto* inline_code =
                       static_cast<const VkShaderModuleCreateInfo*>(stage.pNext);
                   inline_code != nullptr &&
                   inline_code->sType == VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO) {
            code = {Sum(inline_code->pCode, inline_code->codeSize),
                    static_cast<u32>(inline_code->codeSize / sizeof(u32)),
                    Max ? Tables(inline_code->pCode, inline_code->codeSize) : std::vector<Table>{}};
        }
        for (const Table& table : code.tables) {
            // By lambda: MSVC STL 14.52 vectorizes a find by value, for 1, 2, 4 or 8 bytes only.
            if (std::ranges::none_of(tables, [&](const Table& kept) { return kept == table; })) {
                tables.push_back(table);
            }
        }
        described += fmt::format("{}{} {:016x} of {} words", described.empty() ? "" : ", ",
                                 StageName(stage.stage), code.sum, code.words);
    }
    return described;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateShaderModule(VkDevice device,
                                                  const VkShaderModuleCreateInfo* info,
                                                  const VkAllocationCallbacks* allocator,
                                                  VkShaderModule* module) {
    const VkResult result = g_create_module(device, info, allocator, module);
    if (result == VK_SUCCESS) {
        Code code{Sum(info->pCode, info->codeSize), static_cast<u32>(info->codeSize / sizeof(u32)),
                  Max ? Tables(info->pCode, info->codeSize) : std::vector<Table>{}};
        const std::scoped_lock lock{g_mutex};
        g_modules[*module] = std::move(code);
    }
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyShaderModule(VkDevice device, VkShaderModule module,
                                               const VkAllocationCallbacks* allocator) {
    {
        const std::scoped_lock lock{g_mutex};
        g_modules.erase(module);
    }
    g_destroy_module(device, module, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateGraphicsPipelines(VkDevice device, VkPipelineCache cache,
                                                       u32 count,
                                                       const VkGraphicsPipelineCreateInfo* infos,
                                                       const VkAllocationCallbacks* allocator,
                                                       VkPipeline* pipelines) {
    const VkResult result = g_create_graphics(device, cache, count, infos, allocator, pipelines);
    const std::scoped_lock lock{g_mutex};
    for (u32 i = 0; i < count; i++) {
        if (pipelines[i] != VK_NULL_HANDLE) {
            std::vector<Table> tables;
            g_pipelines[pipelines[i]] =
                DescribeStages({infos[i].pStages, infos[i].stageCount}, tables);
            g_tables[pipelines[i]] = std::move(tables);
        }
    }
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateComputePipelines(VkDevice device, VkPipelineCache cache,
                                                      u32 count,
                                                      const VkComputePipelineCreateInfo* infos,
                                                      const VkAllocationCallbacks* allocator,
                                                      VkPipeline* pipelines) {
    const VkResult result = g_create_compute(device, cache, count, infos, allocator, pipelines);
    const std::scoped_lock lock{g_mutex};
    for (u32 i = 0; i < count; i++) {
        if (pipelines[i] != VK_NULL_HANDLE) {
            std::vector<Table> tables;
            g_pipelines[pipelines[i]] = DescribeStages({&infos[i].stage, 1}, tables);
            g_tables[pipelines[i]] = std::move(tables);
        }
    }
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyPipeline(VkDevice device, VkPipeline pipeline,
                                           const VkAllocationCallbacks* allocator) {
    {
        const std::scoped_lock lock{g_mutex};
        g_pipelines.erase(pipeline);
        g_tables.erase(pipeline);
    }
    g_destroy_pipeline(device, pipeline, allocator);
}

VKAPI_ATTR void VKAPI_CALL BindPipeline(VkCommandBuffer cmd, VkPipelineBindPoint point,
                                        VkPipeline pipeline) {
    g_bind(cmd, point, pipeline);
    if (point == VK_PIPELINE_BIND_POINT_GRAPHICS || point == VK_PIPELINE_BIND_POINT_COMPUTE) {
        t_bound[point == VK_PIPELINE_BIND_POINT_COMPUTE ? 1 : 0] = pipeline;
    }
}

VKAPI_ATTR void VKAPI_CALL PushConstants(VkCommandBuffer cmd, VkPipelineLayout layout,
                                         VkShaderStageFlags stages, u32 offset, u32 size,
                                         const void* values) {
    g_push(cmd, layout, stages, offset, size, values);
    State& state = t_state[(stages & VK_SHADER_STAGE_COMPUTE_BIT) != 0 ? 1 : 0];
    if (offset < PushBytes) {
        const u32 bytes = std::min(size, PushBytes - offset);
        std::memcpy(state.push.data() + offset, values, bytes);
        state.push_bytes = std::max(state.push_bytes, offset + bytes);
    }
}

VKAPI_ATTR void VKAPI_CALL BindIndexBuffer(VkCommandBuffer cmd, VkBuffer buffer,
                                           VkDeviceSize offset, VkIndexType type) {
    g_bind_index(cmd, buffer, offset, type);
    t_state[0].index_buffer = buffer;
    t_state[0].index_offset = offset;
    t_state[0].index_type = type;
}

VKAPI_ATTR void VKAPI_CALL BindDescriptorSets(VkCommandBuffer cmd, VkPipelineBindPoint point,
                                              VkPipelineLayout layout, u32 first, u32 count,
                                              const VkDescriptorSet* sets, u32 dynamic_count,
                                              const u32* dynamic_offsets) {
    g_bind_sets(cmd, point, layout, first, count, sets, dynamic_count, dynamic_offsets);
    State& state = t_state[point == VK_PIPELINE_BIND_POINT_COMPUTE ? 1 : 0];
    for (u32 i = 0; i < count && first + i < state.sets.size(); i++) {
        state.sets[first + i] = sets[i];
    }
}

VKAPI_ATTR void VKAPI_CALL SetViewport(VkCommandBuffer cmd, u32 first, u32 count,
                                       const VkViewport* viewports) {
    g_viewport(cmd, first, count, viewports);
    if (first == 0 && count != 0) {
        t_state[0].viewport = viewports[0];
    }
}

VKAPI_ATTR void VKAPI_CALL SetScissor(VkCommandBuffer cmd, u32 first, u32 count,
                                      const VkRect2D* scissors) {
    g_scissor(cmd, first, count, scissors);
    if (first == 0 && count != 0) {
        t_state[0].scissor = scissors[0];
    }
}

VKAPI_ATTR void VKAPI_CALL BeginRendering(VkCommandBuffer cmd, const VkRenderingInfo* info) {
    g_begin_rendering(cmd, info);
    t_state[0].area = info->renderArea.extent;
    t_state[0].colors = info->colorAttachmentCount;
    t_state[0].depth =
        info->pDepthAttachment != nullptr && info->pDepthAttachment->imageView != VK_NULL_HANDLE;
}

VKAPI_ATTR void VKAPI_CALL SetCullMode(VkCommandBuffer cmd, VkCullModeFlags mode) {
    g_cull(cmd, mode);
    t_state[0].cull = mode;
}

VKAPI_ATTR void VKAPI_CALL SetDepthBias(VkCommandBuffer cmd, float constant, float clamp,
                                        float slope) {
    g_depth_bias(cmd, constant, clamp, slope);
    t_state[0].depth_bias = {constant, clamp, slope};
}

// The serial of the call the render thread records, after its reached mark; 0 when the call is
// not marked.
u32 Begin(VkCommandBuffer cmd, Kind kind, std::array<u64, 5> args, u32 draw = 0, u32 draws = 0) {
    if (!t_marking) {
        return 0;
    }
    const u32 bind = kind == Kind::Dispatch || kind == Kind::DispatchIndirect ? 1 : 0;
    u32 serial;
    {
        const std::scoped_lock lock{g_calls_mutex};
        serial = ++g_serial;
        if (serial == 0) {
            serial = ++g_serial;
        }
        Call& call = g_calls[serial % KeptCalls];
        call.serial = serial;
        call.frame = static_cast<u32>(DeviceLost::Frame());
        call.pass = DeviceLost::Current();
        call.kind = kind;
        call.pipeline = t_bound[bind];
        call.args = args;
        call.draw = draw;
        call.draws = draws;
        // Max keeps the state; the push constants past those pushed are left as an earlier call
        // had them.
        if (Max) {
            const State& state = t_state[bind];
            std::memcpy(call.state.push.data(), state.push.data(), state.push_bytes);
            call.state.push_bytes = state.push_bytes;
            call.state.index_buffer = state.index_buffer;
            call.state.index_offset = state.index_offset;
            call.state.index_type = state.index_type;
            call.state.sets = state.sets;
            call.state.viewport = state.viewport;
            call.state.scissor = state.scissor;
            call.state.area = state.area;
            call.state.colors = state.colors;
            call.state.depth = state.depth;
            call.state.cull = state.cull;
            call.state.depth_bias = state.depth_bias;
        }
    }
    g_write_mark(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_marks.buffer,
                 (serial % Slots) * sizeof(u32), serial);
    return serial;
}

void End(VkCommandBuffer cmd, u32 serial) {
    if (serial != 0) {
        g_write_mark(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_marks.buffer,
                     (Slots + serial % Slots) * sizeof(u32), serial);
    }
}

VKAPI_ATTR void VKAPI_CALL Draw(VkCommandBuffer cmd, u32 vertices, u32 instances, u32 first_vertex,
                                u32 first_instance) {
    const u32 serial =
        Begin(cmd, Kind::Draw, {vertices, instances, first_vertex, 0, first_instance});
    g_draw(cmd, vertices, instances, first_vertex, first_instance);
    End(cmd, serial);
}

VKAPI_ATTR void VKAPI_CALL DrawIndexed(VkCommandBuffer cmd, u32 indices, u32 instances,
                                       u32 first_index, s32 vertex_offset, u32 first_instance) {
    const u32 serial =
        Begin(cmd, Kind::DrawIndexed,
              {indices, instances, first_index, static_cast<u64>(vertex_offset), first_instance});
    g_draw_indexed(cmd, indices, instances, first_index, vertex_offset, first_instance);
    End(cmd, serial);
}

// A multi-draw goes to the GPU as one call per draw, each between marks of its own; no shader
// reads gl_DrawID, so the draws are the same.
template <typename Record>
void DrawEach(VkCommandBuffer cmd, Kind kind, VkBuffer buffer, VkDeviceSize offset, u32 count,
              u32 stride, Record record) {
    const u64 handle = reinterpret_cast<u64>(buffer);
    if (!t_marking || count <= 1 || !Max) {
        const u32 serial = Begin(cmd, kind, {handle, offset, count, stride, 0});
        record(offset, count);
        End(cmd, serial);
        return;
    }
    for (u32 i = 0; i < count; i++) {
        const VkDeviceSize at = offset + VkDeviceSize{i} * stride;
        const u32 serial = Begin(cmd, kind, {handle, at, 1, stride, 0}, i, count);
        record(at, 1);
        End(cmd, serial);
    }
}

VKAPI_ATTR void VKAPI_CALL DrawIndirect(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset,
                                        u32 count, u32 stride) {
    DrawEach(cmd, Kind::DrawIndirect, buffer, offset, count, stride,
             [&](VkDeviceSize at, u32 draws) { g_draw_indirect(cmd, buffer, at, draws, stride); });
}

VKAPI_ATTR void VKAPI_CALL DrawIndexedIndirect(VkCommandBuffer cmd, VkBuffer buffer,
                                               VkDeviceSize offset, u32 count, u32 stride) {
    DrawEach(cmd, Kind::DrawIndexedIndirect, buffer, offset, count, stride,
             [&](VkDeviceSize at, u32 draws) {
                 g_draw_indexed_indirect(cmd, buffer, at, draws, stride);
             });
}

VKAPI_ATTR void VKAPI_CALL Dispatch(VkCommandBuffer cmd, u32 x, u32 y, u32 z) {
    const u32 serial = Begin(cmd, Kind::Dispatch, {x, y, z, 0, 0});
    g_dispatch(cmd, x, y, z);
    End(cmd, serial);
}

VKAPI_ATTR void VKAPI_CALL DispatchIndirect(VkCommandBuffer cmd, VkBuffer buffer,
                                            VkDeviceSize offset) {
    const u32 serial =
        Begin(cmd, Kind::DispatchIndirect, {reinterpret_cast<u64>(buffer), offset, 0, 0, 0});
    g_dispatch_indirect(cmd, buffer, offset);
    End(cmd, serial);
}

// g_calls_mutex held: the serial among slots fewest calls before the newest recorded, 0 for none.
u32 Latest(u32 first_slot) {
    const auto* slots = reinterpret_cast<const volatile u32*>(g_marks.mapped) + first_slot;
    u32 latest = 0;
    u32 fewest = KeptCalls;
    for (u32 i = 0; i < Slots; i++) {
        const u32 serial = slots[i];
        const u32 back = g_serial - serial;
        if (serial != 0 && back < fewest) {
            fewest = back;
            latest = serial;
        }
    }
    return latest;
}

std::string Pipeline(VkPipeline pipeline) {
    const std::scoped_lock lock{g_mutex};
    const auto found = g_pipelines.find(pipeline);
    return found != g_pipelines.end() ? found->second : std::string{"no pipeline"};
}

std::string Describe(const Call& call) {
    std::string what;
    const u64 a = call.args[0];
    const u64 b = call.args[1];
    const u64 c = call.args[2];
    switch (call.kind) {
    case Kind::Draw:
        what = fmt::format("a draw of {} vertices, {} instances", a, b);
        break;
    case Kind::DrawIndexed:
        what = fmt::format("an indexed draw of {} indices from {}, {} instances", a, c, b);
        break;
    case Kind::DrawIndirect:
        what = call.draws != 0
                   ? fmt::format("indirect draw {} of {}, at {:#x} of buffer {:#x}", call.draw + 1,
                                 call.draws, b, a)
                   : fmt::format("{} indirect draws, the first at {:#x} of buffer {:#x}", c, b, a);
        break;
    case Kind::DrawIndexedIndirect:
        what = call.draws != 0
                   ? fmt::format("indexed indirect draw {} of {}, at {:#x} of buffer {:#x}",
                                 call.draw + 1, call.draws, b, a)
                   : fmt::format("{} indexed indirect draws, the first at {:#x} of buffer {:#x}", c,
                                 b, a);
        break;
    case Kind::Dispatch:
        what = fmt::format("a dispatch of {}x{}x{} groups", a, b, c);
        break;
    case Kind::DispatchIndirect:
        what = fmt::format("an indirect dispatch from {:#x} of buffer {:#x}", b, a);
        break;
    }
    return fmt::format("call {} of frame {} in the pass {}: {}; {}", call.serial, call.frame,
                       DeviceLost::Name(call.pass), what, Pipeline(call.pipeline));
}

// g_calls_mutex held: a kept call by its serial.
std::string Describe(u32 serial) {
    const Call& call = g_calls[serial % KeptCalls];
    if (serial == 0 || call.serial != serial) {
        return fmt::format("call {}, no longer kept", serial);
    }
    return Describe(call);
}

// Bytes as hexadecimal, a line of the report for each HexLineBytes of them.
void LogHex(std::string_view what, std::span<const u8> bytes) {
    if (bytes.empty()) {
        LOG_ERROR(Render_Vulkan, "GR2port catcher:     {}: none the CPU can read", what);
        return;
    }
    for (size_t at = 0; at < bytes.size(); at += HexLineBytes) {
        const auto line = bytes.subspan(at, std::min<size_t>(HexLineBytes, bytes.size() - at));
        LOG_ERROR(Render_Vulkan, "GR2port catcher:     {} +{:#05x}: {:02x}", what, at,
                  fmt::join(line, ""));
    }
}

template <typename T>
T Get(std::span<const u8> bytes, size_t offset) {
    T value{};
    if (offset + sizeof(T) <= bytes.size()) {
        std::memcpy(&value, bytes.data() + offset, sizeof(T));
    }
    return value;
}

// The lines of a call's state, its command as the CPU sees it and the blocks and records its push
// constants point at, for the report. blocks holds the blocks the report has shown, each once.
void Dump(const Call& call, std::vector<u64>& blocks) {
    const State& state = call.state;
    const bool compute = call.kind == Kind::Dispatch || call.kind == Kind::DispatchIndirect;
    const std::span<const u8> push{state.push.data(), state.push_bytes};
    LOG_ERROR(Render_Vulkan, "GR2port catcher:   call {}: {} bytes of push constants", call.serial,
              push.size());
    LogHex("push constants", push);
    if (!compute) {
        LOG_ERROR(Render_Vulkan,
                  "GR2port catcher:   call {}: rendering {}x{} with {} colour attachments{}, "
                  "viewport ({} {} {} {}, depths {} to {}), scissor ({} {} {} {}), cull {:#x}, "
                  "depth bias {} clamp {} slope {}",
                  call.serial, state.area.width, state.area.height, state.colors,
                  state.depth ? " and depth" : "", state.viewport.x, state.viewport.y,
                  state.viewport.width, state.viewport.height, state.viewport.minDepth,
                  state.viewport.maxDepth, state.scissor.offset.x, state.scissor.offset.y,
                  state.scissor.extent.width, state.scissor.extent.height, state.cull,
                  state.depth_bias[0], state.depth_bias[1], state.depth_bias[2]);
    }
    LOG_ERROR(
        Render_Vulkan, "GR2port catcher:   call {}: descriptor sets {:#x}", call.serial,
        fmt::join(std::span{reinterpret_cast<const u64*>(state.sets.data()), state.sets.size()},
                  " "));

    // The command, from the indirect buffer or the call's arguments.
    u64 first_instance = call.args[4];
    u64 first_index = call.args[2];
    u64 index_count = call.kind == Kind::DrawIndexed ? call.args[0] : 0;
    if (call.kind == Kind::DrawIndirect || call.kind == Kind::DrawIndexedIndirect ||
        call.kind == Kind::DispatchIndirect) {
        const auto [address, size] = DeviceLost::FindHandle(call.args[0]);
        const u64 at = address + call.args[1];
        const std::vector<u8> command = address != 0 ? DeviceLost::Read(at, 20) : std::vector<u8>{};
        if (command.size() < (call.kind == Kind::DispatchIndirect ? 12u : 16u)) {
            LOG_ERROR(Render_Vulkan,
                      "GR2port catcher:   call {}: its command at {:#x} is not in memory the CPU "
                      "reads ({})",
                      call.serial, at,
                      address != 0 ? DeviceLost::DescribeAddress(at) : "no buffer");
        } else if (call.kind == Kind::DrawIndexedIndirect && command.size() >= 20) {
            index_count = Get<u32>(command, 0);
            first_index = Get<u32>(command, 8);
            first_instance = Get<u32>(command, 16);
            LOG_ERROR(Render_Vulkan,
                      "GR2port catcher:   call {}: command: {} indices from {}, {} instances, "
                      "vertex offset {}, first instance {}",
                      call.serial, index_count, first_index, Get<u32>(command, 4),
                      Get<s32>(command, 12), first_instance);
        } else if (call.kind == Kind::DrawIndirect) {
            first_instance = Get<u32>(command, 12);
            LOG_ERROR(Render_Vulkan,
                      "GR2port catcher:   call {}: command: {} vertices from {}, {} instances, "
                      "first instance {}",
                      call.serial, Get<u32>(command, 0), Get<u32>(command, 8), Get<u32>(command, 4),
                      first_instance);
        } else {
            LOG_ERROR(Render_Vulkan, "GR2port catcher:   call {}: command: {}x{}x{} groups",
                      call.serial, Get<u32>(command, 0), Get<u32>(command, 4),
                      Get<u32>(command, 8));
        }
    }
    if (call.kind == Kind::DrawIndexed || call.kind == Kind::DrawIndexedIndirect) {
        const auto [address, size] =
            DeviceLost::FindHandle(reinterpret_cast<u64>(state.index_buffer));
        const u64 index_bytes = state.index_type == VK_INDEX_TYPE_UINT32      ? 4
                                : state.index_type == VK_INDEX_TYPE_UINT8_EXT ? 1
                                                                              : 2;
        const u64 held = size > state.index_offset ? (size - state.index_offset) / index_bytes : 0;
        LOG_ERROR(Render_Vulkan,
                  "GR2port catcher:   call {}: index buffer {:#x} ({}) from {:#x}, {} bytes an "
                  "index, {} indices in it; this draw reads {} to {}{}",
                  call.serial, address,
                  address != 0 ? DeviceLost::DescribeAddress(address) : "unknown",
                  state.index_offset, index_bytes, held, first_index, first_index + index_count,
                  first_index + index_count > held ? ", PAST ITS END" : "");
    }

    // The blocks the pipeline's push constants point at, and the record of the draw's first
    // instance in each block of records.
    std::vector<Table> tables;
    {
        const std::scoped_lock lock{g_mutex};
        if (const auto found = g_tables.find(call.pipeline); found != g_tables.end()) {
            tables = found->second;
        }
    }
    std::vector<u32> shown;
    for (const Table& table : tables) {
        const u64 address = Get<u64>(push, table.push);
        if (table.push + sizeof(u64) > push.size() || address == 0) {
            continue;
        }
        if (std::ranges::find(shown, table.push) == shown.end()) {
            shown.push_back(table.push);
            LOG_ERROR(Render_Vulkan,
                      "GR2port catcher:   call {}: push constant at {} points at {:#x}, {}",
                      call.serial, table.push, address, DeviceLost::DescribeAddress(address));
            if (std::ranges::find(blocks, address) == blocks.end()) {
                blocks.push_back(address);
                LogHex(fmt::format("block {:#x}", address), DeviceLost::Read(address, BlockBytes));
            }
        }
        if (table.stride != 0) {
            const u64 record = address + table.array + first_instance * table.stride;
            LOG_ERROR(Render_Vulkan,
                      "GR2port catcher:   call {}: record {} of the block's array at +{} ({} bytes "
                      "each) is at {:#x}, {}",
                      call.serial, first_instance, table.array, table.stride, record,
                      DeviceLost::DescribeAddress(record));
            LogHex(fmt::format("record {}", first_instance),
                   DeviceLost::Read(record, std::min<u64>(table.stride, RecordBytes)));
        }
    }
    // Other values of the push constants that lie in a buffer, as a shader may read them as
    // addresses of its own.
    for (u32 at = 0; at + sizeof(u64) <= push.size(); at += sizeof(u64)) {
        const u64 address = Get<u64>(push, at);
        if (std::ranges::find(shown, at) != shown.end() || address == 0) {
            continue;
        }
        std::vector<u8> bytes = DeviceLost::Read(address, BlockBytes);
        if (!bytes.empty()) {
            LOG_ERROR(Render_Vulkan,
                      "GR2port catcher:   call {}: push constant at {} holds {:#x}, {}",
                      call.serial, at, address, DeviceLost::DescribeAddress(address));
            if (std::ranges::find(blocks, address) == blocks.end()) {
                blocks.push_back(address);
                LogHex(fmt::format("block {:#x}", address), bytes);
            }
        }
    }
}

// Puts wrapper in the device's table in place of a function the device loaded.
template <typename F>
void Hook(F& entry, F wrapper, F& wrapped) {
    if (entry != nullptr) {
        wrapped = std::exchange(entry, wrapper);
    }
}

} // namespace

void Install(Device& device) {
    auto& dl = device.dispatch;
    g_bind = std::exchange(dl.vkCmdBindPipeline, BindPipeline);
    g_create_module = std::exchange(dl.vkCreateShaderModule, CreateShaderModule);
    g_destroy_module = std::exchange(dl.vkDestroyShaderModule, DestroyShaderModule);
    g_create_graphics = std::exchange(dl.vkCreateGraphicsPipelines, CreateGraphicsPipelines);
    g_create_compute = std::exchange(dl.vkCreateComputePipelines, CreateComputePipelines);
    g_destroy_pipeline = std::exchange(dl.vkDestroyPipeline, DestroyPipeline);
    if (!device.buffer_marker || dl.vkCmdWriteBufferMarkerAMD == nullptr) {
        return;
    }
    g_write_mark = dl.vkCmdWriteBufferMarkerAMD;
    g_draw = std::exchange(dl.vkCmdDraw, Draw);
    g_draw_indexed = std::exchange(dl.vkCmdDrawIndexed, DrawIndexed);
    g_draw_indirect = std::exchange(dl.vkCmdDrawIndirect, DrawIndirect);
    g_draw_indexed_indirect = std::exchange(dl.vkCmdDrawIndexedIndirect, DrawIndexedIndirect);
    g_dispatch = std::exchange(dl.vkCmdDispatch, Dispatch);
    g_dispatch_indirect = std::exchange(dl.vkCmdDispatchIndirect, DispatchIndirect);
    if (!Max) {
        return;
    }
    Hook(dl.vkCmdPushConstants, PushConstants, g_push);
    Hook(dl.vkCmdBindIndexBuffer, BindIndexBuffer, g_bind_index);
    Hook(dl.vkCmdBindDescriptorSets, BindDescriptorSets, g_bind_sets);
    Hook(dl.vkCmdSetViewport, SetViewport, g_viewport);
    Hook(dl.vkCmdSetScissor, SetScissor, g_scissor);
    Hook(dl.vkCmdBeginRendering, BeginRendering, g_begin_rendering);
    Hook(dl.vkCmdSetCullMode, SetCullMode, g_cull);
    Hook(dl.vkCmdSetDepthBias, SetDepthBias, g_depth_bias);
}

void Start(Memory& memory) {
    if (g_write_mark != nullptr) {
        g_marks = memory.CreateBuffer(2 * Slots * sizeof(u32),
                                      vk::BufferUsageFlagBits::eTransferDst, Placement::Readback);
        if (g_marks.mapped != nullptr) {
            std::memset(g_marks.mapped, 0, g_marks.size);
            g_calls = std::make_unique<Call[]>(KeptCalls);
            t_marking = true;
        }
    }
    LOG_INFO(Render_Vulkan, "GR2port catcher: {}",
             t_marking && Max ? "Max: the GPU marks each draw and dispatch as it reaches and "
                                "finishes it, each draw of a multi-draw apart"
             : t_marking
                 ? "Lite: the GPU marks each draw and dispatch as it reaches and finishes it"
             : g_write_mark != nullptr ? "no draw marks: their buffer failed"
                                       : "no draw marks: the device lacks VK_AMD_buffer_marker");
}

void DeviceGone() {
    {
        const std::scoped_lock lock{g_mutex};
        g_modules.clear();
        g_pipelines.clear();
        g_tables.clear();
    }
    t_marking = false;
    const std::scoped_lock lock{g_calls_mutex};
    g_marks = {};
}

std::string DescribeProgress() {
    const std::scoped_lock lock{g_calls_mutex};
    if (g_marks.mapped == nullptr) {
        return "no draw marks";
    }
    const u32 finished = Latest(Slots);
    const u32 reached = Latest(0);
    return fmt::format("draw marks: of {} calls recorded the GPU finished {}; it reached {}",
                       g_serial, finished != 0 ? Describe(finished) : "none",
                       reached != 0 ? Describe(reached) : "none");
}

void Report() {
    if (g_marks.mapped == nullptr) {
        LOG_ERROR(Render_Vulkan, "GR2port catcher: no draw marks in this run");
        return;
    }
    // The calls to show, copied out, so the dumps read the buffers without the calls' lock.
    std::vector<std::pair<std::string_view, Call>> calls;
    {
        const std::scoped_lock lock{g_calls_mutex};
        const u32 finished = Latest(Slots);
        const u32 reached = Latest(0);
        LOG_ERROR(Render_Vulkan,
                  "GR2port catcher: draw marks: of {} calls recorded the GPU finished call {} and "
                  "reached call {}",
                  g_serial, finished, reached);
        const auto keep = [&](std::string_view what, u32 serial) {
            const Call& call = g_calls[serial % KeptCalls];
            if (serial != 0 && call.serial == serial) {
                calls.emplace_back(what, call);
            } else {
                LOG_ERROR(Render_Vulkan, "GR2port catcher: {}: call {}, no longer kept", what,
                          serial);
            }
        };
        if (finished != 0) {
            keep("finished last", finished);
        }
        // The calls after the last one finished: the GPU began those up to the one it reached.
        const u32 begun = reached != 0 && reached - finished < KeptCalls ? reached - finished : 0;
        const u32 shown = std::min(g_serial - finished, std::min(begun, BegunCalls) + ShownCalls);
        for (u32 i = 1; i <= shown; i++) {
            const u32 serial = finished + i;
            keep(i <= begun ? "begun, not finished" : "not begun", serial);
        }
    }
    std::vector<u64> blocks;
    u32 dumped = 0;
    for (const auto& [what, call] : calls) {
        LOG_ERROR(Render_Vulkan, "GR2port catcher: {}: {}", what, Describe(call));
        if (Max && what != "not begun" && dumped < DumpedCalls) {
            dumped++;
            Dump(call, blocks);
        }
    }
    if (!Max) {
        return;
    }
    // The first call the GPU did not begin, in full, as the GPU may stop before a call it never
    // reaches when the one before goes wrong.
    for (const auto& [what, call] : calls) {
        if (what == "not begun") {
            Dump(call, blocks);
            break;
        }
    }
}

} // namespace Gr2Port::Catcher::Marks
