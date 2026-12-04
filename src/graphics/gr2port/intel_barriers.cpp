// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <utility>
#include <vector>

#include "common/logging/log.h"
#include "graphics/gr2port/intel_barriers.h"

namespace Gr2Port::IntelBarriers {

namespace {

PFN_vkCmdPipelineBarrier2 g_barrier = nullptr;

// stages with the Vulkan 1.0 stages that cover its synchronization2 stages. The low 32 bits of a
// synchronization2 mask are Vulkan 1.0 bits already.
VkPipelineStageFlags2 Stages(VkPipelineStageFlags2 stages) {
    if (stages & (VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_RESOLVE_BIT |
                  VK_PIPELINE_STAGE_2_BLIT_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT)) {
        stages |= VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    }
    if (stages &
        (VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT)) {
        stages |= VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
    }
    if (stages & VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT) {
        stages |= VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                  VK_PIPELINE_STAGE_2_TESSELLATION_CONTROL_SHADER_BIT |
                  VK_PIPELINE_STAGE_2_TESSELLATION_EVALUATION_SHADER_BIT |
                  VK_PIPELINE_STAGE_2_GEOMETRY_SHADER_BIT;
    }
    return stages;
}

// access with the Vulkan 1.0 accesses that cover its synchronization2 accesses.
VkAccessFlags2 Access(VkAccessFlags2 access) {
    if (access & (VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT)) {
        access |= VK_ACCESS_2_SHADER_READ_BIT;
    }
    if (access & VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT) {
        access |= VK_ACCESS_2_SHADER_WRITE_BIT;
    }
    return access;
}

template <typename Barrier>
std::vector<Barrier> Widen(const Barrier* barriers, u32 count) {
    std::vector<Barrier> widened(barriers, barriers + count);
    for (Barrier& barrier : widened) {
        barrier.srcStageMask = Stages(barrier.srcStageMask);
        barrier.dstStageMask = Stages(barrier.dstStageMask);
        barrier.srcAccessMask = Access(barrier.srcAccessMask);
        barrier.dstAccessMask = Access(barrier.dstAccessMask);
    }
    return widened;
}

VKAPI_ATTR void VKAPI_CALL PipelineBarrier2(VkCommandBuffer cmd, const VkDependencyInfo* info) {
    const auto memory = Widen(info->pMemoryBarriers, info->memoryBarrierCount);
    const auto buffers = Widen(info->pBufferMemoryBarriers, info->bufferMemoryBarrierCount);
    const auto images = Widen(info->pImageMemoryBarriers, info->imageMemoryBarrierCount);
    VkDependencyInfo widened = *info;
    widened.pMemoryBarriers = memory.data();
    widened.pBufferMemoryBarriers = buffers.data();
    widened.pImageMemoryBarriers = images.data();
    g_barrier(cmd, &widened);
}

} // namespace

void Install(Device& device) {
    if (device.driver_id != vk::DriverId::eIntelProprietaryWindows) {
        return;
    }
    g_barrier = std::exchange(device.dispatch.vkCmdPipelineBarrier2, PipelineBarrier2);
    LOG_INFO(Render_Vulkan, "GR2port: Intel's Windows driver: each barrier also names the Vulkan "
                            "1.0 stages and accesses of its synchronization2 bits");
}

} // namespace Gr2Port::IntelBarriers
