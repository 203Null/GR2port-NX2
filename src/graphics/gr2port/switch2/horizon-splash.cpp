// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>

#include <stb_image.h>

#include "common/logging/log.h"
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/splash.h"
#include "graphics/gr2port/swapchain.h"
#include "graphics/gr2port/switch2/team-alua-splash-png.h"
#include "graphics/gr2port/window.h"

namespace Gr2Port::Splash {

namespace {

void Barrier(const Device& d, vk::CommandBuffer cmd, vk::Image image, vk::ImageLayout from,
             vk::ImageLayout to, vk::AccessFlags2 src_access, vk::AccessFlags2 dst_access) {
    const vk::ImageMemoryBarrier2 barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllTransfer,
        .srcAccessMask = src_access,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllTransfer,
        .dstAccessMask = dst_access,
        .oldLayout = from,
        .newLayout = to,
        .image = image,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier},
                         d.dispatch);
}

vk::Rect2D Fit(vk::Extent2D picture, vk::Extent2D window) {
    const float scale = std::min(static_cast<float>(window.width) / picture.width,
                                 static_cast<float>(window.height) / picture.height);
    const u32 width = std::max(1u, static_cast<u32>(picture.width * scale));
    const u32 height = std::max(1u, static_cast<u32>(picture.height * scale));
    return {{(static_cast<s32>(window.width) - static_cast<s32>(width)) / 2,
             (static_cast<s32>(window.height) - static_cast<s32>(height)) / 2},
            {width, height}};
}

} // namespace

void Show(const Device& d, Memory& memory, Swapchain& swapchain, vk::CommandPool pool,
          vk::CommandBuffer cmd, vk::Fence done, vk::Semaphore acquired) {
    const Window::Size window = Window::PixelSize();
    if (window.width == 0 || window.height == 0 || !swapchain.Create(window.width, window.height)) {
        LOG_INFO(Render_Vulkan, "GR2port Horizon splash: swapchain not ready");
        return;
    }

    int width = 0;
    int height = 0;
    stbi_uc* const pixels = stbi_load_from_memory(
        kTeamAluaSplashPng, static_cast<int>(sizeof(kTeamAluaSplashPng)), &width, &height, nullptr,
        4);
    if (pixels == nullptr || width <= 0 || height <= 0) {
        if (pixels != nullptr) {
            stbi_image_free(pixels);
        }
        LOG_WARNING(Render_Vulkan, "GR2port Horizon splash: failed to decode Team Alua PNG");
        return;
    }

    const vk::Extent2D pic_extent{static_cast<u32>(width), static_cast<u32>(height)};
    const u64 bytes = u64{pic_extent.width} * pic_extent.height * 4;
    Buffer staging =
        memory.CreateBuffer(bytes, vk::BufferUsageFlagBits::eTransferSrc, Placement::Upload);
    Image picture = memory.CreateImage(
        vk::Format::eR8G8B8A8Unorm, pic_extent,
        vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eTransferSrc,
        vk::ImageAspectFlagBits::eColor);
    if (staging.mapped != nullptr && picture.image) {
        std::memcpy(staging.mapped, pixels, bytes);
    }
    stbi_image_free(pixels);

    const auto& dl = d.dispatch;
    if (staging.mapped != nullptr && picture.image) {
        u32 index = 0;
        if (swapchain.Acquire(acquired, index)) {
            const vk::Extent2D extent = swapchain.Extent();
            const vk::Image target = swapchain.Image(index);
            const vk::ImageSubresourceLayers layers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
            (void)d.device.resetCommandPool(pool, {}, dl);
            (void)cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}, dl);

            Barrier(d, cmd, picture.image, vk::ImageLayout::eUndefined,
                    vk::ImageLayout::eTransferDstOptimal, vk::AccessFlagBits2::eNone,
                    vk::AccessFlagBits2::eTransferWrite);
            const vk::BufferImageCopy copy{
                .imageSubresource = layers,
                .imageExtent = {pic_extent.width, pic_extent.height, 1},
            };
            cmd.copyBufferToImage(staging.buffer, picture.image,
                                  vk::ImageLayout::eTransferDstOptimal, copy, dl);
            Barrier(d, cmd, picture.image, vk::ImageLayout::eTransferDstOptimal,
                    vk::ImageLayout::eTransferSrcOptimal, vk::AccessFlagBits2::eTransferWrite,
                    vk::AccessFlagBits2::eTransferRead);

            Barrier(d, cmd, target, vk::ImageLayout::eUndefined,
                    vk::ImageLayout::eTransferDstOptimal, vk::AccessFlagBits2::eNone,
                    vk::AccessFlagBits2::eTransferWrite);
            const vk::ClearColorValue black{std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f}};
            const vk::ImageSubresourceRange all{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
            cmd.clearColorImage(target, vk::ImageLayout::eTransferDstOptimal, black, all, dl);
            Barrier(d, cmd, target, vk::ImageLayout::eTransferDstOptimal,
                    vk::ImageLayout::eTransferDstOptimal, vk::AccessFlagBits2::eTransferWrite,
                    vk::AccessFlagBits2::eTransferWrite);

            const vk::Rect2D fit = Fit(pic_extent, extent);
            const vk::ImageBlit blit{
                .srcSubresource = layers,
                .srcOffsets = std::array<vk::Offset3D, 2>{{
                    {0, 0, 0},
                    {static_cast<s32>(pic_extent.width), static_cast<s32>(pic_extent.height), 1},
                }},
                .dstSubresource = layers,
                .dstOffsets = std::array<vk::Offset3D, 2>{{
                    {fit.offset.x, fit.offset.y, 0},
                    {fit.offset.x + static_cast<s32>(fit.extent.width),
                     fit.offset.y + static_cast<s32>(fit.extent.height), 1},
                }},
            };
            cmd.blitImage(picture.image, vk::ImageLayout::eTransferSrcOptimal, target,
                          vk::ImageLayout::eTransferDstOptimal, blit, vk::Filter::eLinear, dl);
            Barrier(d, cmd, target, vk::ImageLayout::eTransferDstOptimal,
                    vk::ImageLayout::ePresentSrcKHR, vk::AccessFlagBits2::eTransferWrite,
                    vk::AccessFlagBits2::eNone);
            (void)cmd.end(dl);

            (void)d.device.resetFences(done, dl);
            const vk::SemaphoreSubmitInfo wait{
                .semaphore = acquired,
                .stageMask = vk::PipelineStageFlagBits2::eAllTransfer,
            };
            const vk::SemaphoreSubmitInfo signal{
                .semaphore = swapchain.Rendered(index),
                .stageMask = vk::PipelineStageFlagBits2::eAllTransfer,
            };
            const vk::CommandBufferSubmitInfo cmd_info{.commandBuffer = cmd};
            const vk::SubmitInfo2 submit{
                .waitSemaphoreInfoCount = 1,
                .pWaitSemaphoreInfos = &wait,
                .commandBufferInfoCount = 1,
                .pCommandBufferInfos = &cmd_info,
                .signalSemaphoreInfoCount = 1,
                .pSignalSemaphoreInfos = &signal,
            };
            if (d.queue.submit2(submit, done, dl) == vk::Result::eSuccess) {
                (void)d.device.waitForFences(done, true, UINT64_MAX, dl);
                swapchain.Present(index);
            } else {
                (void)d.device.waitIdle(dl);
            }
            (void)d.device.waitIdle(dl);
            LOG_INFO(Render_Vulkan, "GR2port Horizon splash: presented {}x{} onto {}x{}",
                     pic_extent.width, pic_extent.height, extent.width, extent.height);
        }
    }

    memory.Destroy(picture);
    memory.Destroy(staging);
}

void End() {
}

} // namespace Gr2Port::Splash
