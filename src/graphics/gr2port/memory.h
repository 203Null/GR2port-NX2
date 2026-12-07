// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <mutex>
#include <source_location>
#include <span>
#include <string>
#include <unordered_map>

#include "graphics/gr2port/device.h"

VK_DEFINE_HANDLE(VmaAllocator)
VK_DEFINE_HANDLE(VmaAllocation)

namespace Gr2Port {

struct Buffer {
    vk::Buffer buffer;
    VmaAllocation allocation = nullptr;
    /// The CPU's view of a host-visible buffer, else null.
    u8* mapped = nullptr;
    vk::DeviceAddress address = 0;
    u64 size = 0;
};

struct Image {
    vk::Image image;
    vk::ImageView view;
    VmaAllocation allocation = nullptr;
    vk::Format format = vk::Format::eUndefined;
    vk::Extent2D extent;
    /// The bytes of its memory.
    u64 size = 0;
};

enum class Placement {
    // Device-local memory the CPU never touches.
    Device,
    // Host-visible, coherent memory the CPU writes in order and the GPU reads.
    Upload,
    // As Upload, in system memory: copies and load-time shaders read it once.
    Staging,
    // Host-cached memory the GPU writes and the CPU reads.
    Readback,
};

/// The renderer's GPU memory, allocated with its own allocator on its own device.
class Memory {
public:
    explicit Memory(const Device& device) : d{device} {}

    /// The Texture Streaming setting caps the budget at that many MB, as a smaller GPU's;
    /// GR2PORT_VRAM_MB in the environment overrides it. Without either, an integrated GPU's budget
    /// is its share of RAM (Settings::RamShare).
    bool Create();

    /// The memory the GPU draws from: its device-local heaps, or every heap of an integrated GPU,
    /// whose memory is all RAM. The process's use and budget, and the renderer's own use, as of the
    /// last Refresh.
    struct Budget {
        u64 usage;
        u64 budget;
        u64 own;
        u64 vma_used = 0;
        u64 vma_free = 0;
    };
    /// Render thread: caps the budget as the Texture Streaming setting of megabytes does, from
    /// the next Refresh on.
    void CapBudget(u64 megabytes);
    /// Render thread, once per frame: reads the budget again.
    void Refresh(u64 frame);
    Budget DeviceBudget() const {
        return device_budget;
    }
    /// Whether bytes more device-local memory leave the process a headroom under its budget;
    /// if so, they count as used until the next Refresh.
    bool Reserve(u64 bytes);
    /// The device-local memory Reserve leaves free for the driver.
    u64 Headroom() const;

    /// A buffer the GPU reads by device address as well as by binding.
    Buffer CreateBuffer(u64 size, vk::BufferUsageFlags usage, Placement placement,
                        std::source_location where = std::source_location::current());
    void Destroy(Buffer& buffer);
    void Invalidate(const Buffer& buffer) const;

    /// A 2D image with layers layers of levels mip levels, and a view of all of it (an array view
    /// when there are several layers). A mutable-format image names the formats of its views in
    /// view_formats, which lets a driver keep it compressed.
    Image CreateImage(vk::Format format, vk::Extent2D extent, vk::ImageUsageFlags usage,
                      vk::ImageAspectFlags aspect, u32 layers = 1, u32 levels = 1,
                      vk::ImageCreateFlags flags = {},
                      std::span<const vk::Format> view_formats = {},
                      std::source_location where = std::source_location::current());
    /// A 3D image of one mip level, and a 3D view of it.
    Image CreateVolume(vk::Format format, vk::Extent3D extent, vk::ImageUsageFlags usage,
                       std::source_location where = std::source_location::current());
    /// A sampled 2D image with levels mip levels, which copies fill and read, and a view of all
    /// of it with mapping. A cube has six layers and a cube view. A dedicated image has memory
    /// of its own, which its destroy returns to the device.
    Image CreateTexture(vk::Format format, vk::Extent2D extent, u32 levels,
                        vk::ComponentMapping mapping, bool cube = false, bool dedicated = false);
    void Destroy(Image& image);

    /// After the device is lost, with no buffer or image being made: destroys every buffer and
    /// image made here and not destroyed, with its view, and then the allocator. The driver keeps
    /// what each holds when its device is destroyed with it alive.
    void DestroyAll();

private:
    struct Live {
        vk::Buffer buffer;
        vk::Image image;
        vk::ImageView view;
    };
    /// Notes a buffer or image made, by its allocation, for DestroyAll.
    void Track(VmaAllocation allocation, const Live& made);
    /// The memory types an allocation of bytes may take, or 0 for any: an integrated GPU's
    /// heaps beside its largest are left out while their budgets lack the room.
    u32 TypesWithRoom(u64 bytes);
    /// Creates image_info's image, in memory of its own if dedicated; false without memory.
    bool AllocateImage(const VkImageCreateInfo& image_info, bool dedicated, Image& image);
    /// Logs once what a failed allocation returned, and the heaps and allocations then.
    void LogFailure(VkResult result);
    /// Each heap's size, memory types, use, budget and allocations, for the log.
    std::string HeapList() const;

    const Device& d;
    VmaAllocator allocator = nullptr;
    u64 forced_budget = ~u64{0};
    bool integrated = false;
    /// The largest heap, and the memory types of an integrated GPU's other heaps.
    u32 main_heap = 0;
    u32 side_types = 0;
    u32 allocation_limit = 0;
    Budget device_budget{};
    u64 reserved = 0;
    bool logged_full = false;
    std::atomic<bool> logged_failure = false;
    /// The buffers and images made and not destroyed.
    std::mutex live_mutex;
    std::unordered_map<VmaAllocation, Live> live;
};

} // namespace Gr2Port
