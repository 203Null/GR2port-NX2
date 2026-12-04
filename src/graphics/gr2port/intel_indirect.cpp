// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <utility>

#include "common/logging/log.h"
#include "graphics/gr2port/intel_indirect.h"
#include "graphics/gr2port/memory.h"

namespace Gr2Port::IntelIndirect {

namespace {

// The driver takes a call's entries in parts of at most Limit and writes the queue out before a
// part that would take it to Limit or more. Safe entries fit its block.
constexpr u32 Limit = 1364;
constexpr u32 Safe = 1360;
// The zero-vertex draws that take a queue of Safe entries to Limit.
constexpr u32 Pad = Limit - Safe;
// The indirect dispatches a command buffer may record between two renderings: a rendering that
// leaves more than Safe - Room queued is padded to Limit before it ends. The particles record 2.
constexpr u32 Room = 64;

PFN_vkBeginCommandBuffer g_begin = nullptr;
PFN_vkCmdBeginRendering g_begin_rendering = nullptr;
PFN_vkCmdEndRendering g_end_rendering = nullptr;
PFN_vkCmdDrawIndirect g_draw = nullptr;
PFN_vkCmdDrawIndexedIndirect g_draw_indexed = nullptr;
PFN_vkCmdDispatchIndirect g_dispatch = nullptr;

Buffer g_pad;

// A command buffer's entries in the driver's queue, and whether its rendering has an indirect
// draw, so that a zero-vertex draw may go there.
struct Queue {
    u32 queued = 0;
    bool drawn = false;

    void Add(u32 entries) {
        queued = queued + entries >= Limit ? entries : queued + entries;
    }
};

std::mutex g_mutex;
std::unordered_map<VkCommandBuffer, Queue> g_queues;

VKAPI_ATTR VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer cmd,
                                                  const VkCommandBufferBeginInfo* info) {
    {
        const std::scoped_lock lock{g_mutex};
        g_queues[cmd] = {};
    }
    return g_begin(cmd, info);
}

VKAPI_ATTR void VKAPI_CALL BeginRendering(VkCommandBuffer cmd, const VkRenderingInfo* info) {
    {
        const std::scoped_lock lock{g_mutex};
        g_queues[cmd].drawn = false;
    }
    g_begin_rendering(cmd, info);
}

// A rendering that has an indirect draw and leaves more than Safe - Room queued ends with the
// zero-vertex draws that take the queue to Limit, so that the driver writes it out there.
VKAPI_ATTR void VKAPI_CALL EndRendering(VkCommandBuffer cmd) {
    {
        const std::scoped_lock lock{g_mutex};
        Queue& queue = g_queues[cmd];
        if (queue.drawn && queue.queued > Safe - Room && queue.queued <= Safe) {
            const u32 pad = Limit - queue.queued;
            g_draw(cmd, g_pad.buffer, 0, pad, sizeof(VkDrawIndirectCommand));
            queue.Add(pad);
        }
    }
    g_end_rendering(cmd);
}

// Records count draws from offset through draw, in calls that never leave 1361 to 1363 entries
// queued: a call that would goes as the draws that fill the queue to Safe, then Pad zero-vertex
// draws, before which the driver writes those Safe out, then the rest.
template <typename Draw>
void Guard(VkCommandBuffer cmd, VkDeviceSize offset, u32 count, u32 stride, Draw draw) {
    const std::scoped_lock lock{g_mutex};
    Queue& queue = g_queues[cmd];
    queue.drawn = true;
    while (count > 0) {
        u32 part = std::min(count, Safe);
        if (queue.queued <= Safe && queue.queued + part > Safe && queue.queued + part < Limit) {
            part = Safe - queue.queued;
            if (part == 0) {
                g_draw(cmd, g_pad.buffer, 0, Pad, sizeof(VkDrawIndirectCommand));
                queue.Add(Pad);
                continue;
            }
        }
        draw(offset, part);
        queue.Add(part);
        offset += VkDeviceSize{part} * stride;
        count -= part;
    }
}

VKAPI_ATTR void VKAPI_CALL DrawIndirect(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset,
                                        u32 count, u32 stride) {
    Guard(cmd, offset, count, stride, [&](VkDeviceSize at, u32 draws) {
        g_draw(cmd, buffer, at, draws, stride);
    });
}

VKAPI_ATTR void VKAPI_CALL DrawIndexedIndirect(VkCommandBuffer cmd, VkBuffer buffer,
                                               VkDeviceSize offset, u32 count, u32 stride) {
    Guard(cmd, offset, count, stride, [&](VkDeviceSize at, u32 draws) {
        g_draw_indexed(cmd, buffer, at, draws, stride);
    });
}

// An indirect dispatch is one entry in the queue.
VKAPI_ATTR void VKAPI_CALL DispatchIndirect(VkCommandBuffer cmd, VkBuffer buffer,
                                            VkDeviceSize offset) {
    {
        const std::scoped_lock lock{g_mutex};
        g_queues[cmd].Add(1);
    }
    g_dispatch(cmd, buffer, offset);
}

} // namespace

void Install(Device& device) {
    if (device.driver_id != vk::DriverId::eIntelProprietaryWindows) {
        return;
    }
    auto& dl = device.dispatch;
    g_begin = std::exchange(dl.vkBeginCommandBuffer, BeginCommandBuffer);
    g_begin_rendering = std::exchange(dl.vkCmdBeginRendering, BeginRendering);
    g_end_rendering = std::exchange(dl.vkCmdEndRendering, EndRendering);
    g_draw = std::exchange(dl.vkCmdDrawIndirect, DrawIndirect);
    g_draw_indexed = std::exchange(dl.vkCmdDrawIndexedIndirect, DrawIndexedIndirect);
    g_dispatch = std::exchange(dl.vkCmdDispatchIndirect, DispatchIndirect);
    LOG_INFO(Render_Vulkan, "GR2port: Intel's Windows driver: indirect draws and dispatches are "
                            "recorded so that its queue of them holds at most {} when it writes it "
                            "out",
             Safe);
}

bool Start(Memory& memory) {
    if (g_draw == nullptr) {
        return true;
    }
    g_pad = memory.CreateBuffer((Pad + Room) * sizeof(VkDrawIndirectCommand),
                                vk::BufferUsageFlagBits::eIndirectBuffer, Placement::Upload);
    if (g_pad.mapped == nullptr) {
        return false;
    }
    std::memset(g_pad.mapped, 0, g_pad.size);
    return true;
}

} // namespace Gr2Port::IntelIndirect
