// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#else
#include <unistd.h>
#endif

#include <fmt/format.h>

#include "common/logging/log.h"
#include "graphics/gr2port/device_lost.h"
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/settings.h"
#ifdef GR2_HORIZON_NATIVE
#include "graphics/gr2port/switch2/horizon-window.h"
#endif

// After vk_common.h, which sets the Vulkan header options.
#include <vk_mem_alloc.h>
#include <vulkan/vulkan_format_traits.hpp>

namespace Gr2Port {

namespace {

// Device-local memory the renderer leaves free for the driver.
constexpr u64 HeadroomBytes = 64_MB;
// A device-local heap at most this size beside the main one is the host-visible BAR window.
constexpr u64 MaxBarHeap = 512_MB;
// Small blocks keep the memory the allocator holds close to what the renderer uses.
#ifdef GR2_HORIZON_NATIVE
constexpr u64 BlockSize = 16_MB;
#else
constexpr u64 BlockSize = 32_MB;
#endif
// Device-local allocations at least this large are logged with the code that made them.
constexpr u64 LoggedBytes = 8_MB;
// The allocator makes a block in a heap while the heap's budget has room for it, and a block is
// at least this large and at least the allocation. Without the room every buffer and image gets
// device memory of its own, and a driver takes only a few thousand of those.
constexpr u64 LeastBlockRoom = 16_MB;

void LogLarge(const std::source_location& where, u64 bytes, std::string_view what) {
    if (bytes < LoggedBytes) {
        return;
    }
    LOG_INFO(Render_Vulkan, "GR2port memory: {:.1f} MB for {} at {}:{}",
             static_cast<double>(bytes) / (1 << 20), what,
             std::filesystem::path{where.file_name()}.filename().string(), where.line());
}

// The machine's RAM: on Windows the installed modules', which include what firmware keeps for an
// integrated GPU; elsewhere what the system manages. 0 when the system does not tell.
u64 InstalledRam() {
#ifdef GR2_HORIZON_NATIVE
    return gr2_horizon_memory_bytes();
#elif defined(_WIN32)
    ULONGLONG kilobytes = 0;
    if (GetPhysicallyInstalledSystemMemory(&kilobytes)) {
        return u64{kilobytes} << 10;
    }
    MEMORYSTATUSEX status{.dwLength = sizeof(MEMORYSTATUSEX)};
    return GlobalMemoryStatusEx(&status) ? status.ullTotalPhys : 0;
#elif defined(__APPLE__)
    u64 bytes = 0;
    size_t size = sizeof(bytes);
    return sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) == 0 ? bytes : 0;
#else
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long page_size = sysconf(_SC_PAGE_SIZE);
    return pages > 0 && page_size > 0 ? static_cast<u64>(pages) * static_cast<u64>(page_size) : 0;
#endif
}

// The bytes of an image's texels, a third more with mip levels.
u64 ImageBytes(const VkImageCreateInfo& info) {
    const vk::Format format = static_cast<vk::Format>(info.format);
    const std::array<u8, 3> block = vk::blockExtent(format);
    const u64 columns = (info.extent.width + block[0] - 1) / block[0];
    const u64 rows = (info.extent.height + block[1] - 1) / block[1];
    const u64 bytes = columns * rows * info.extent.depth * info.arrayLayers * vk::blockSize(format);
    return info.mipLevels > 1 ? bytes * 4 / 3 : bytes;
}

} // namespace

bool Memory::Create() {
    const VmaVulkanFunctions functions{
        .vkGetInstanceProcAddr = d.dispatch.vkGetInstanceProcAddr,
        .vkGetDeviceProcAddr = d.dispatch.vkGetDeviceProcAddr,
    };
    const VmaAllocatorCreateInfo info{
        .flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT |
                 (d.memory_budget ? VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT : 0u),
        .physicalDevice = d.gpu,
        .device = d.device,
        .preferredLargeHeapBlockSize = BlockSize,
        .pVulkanFunctions = &functions,
        .instance = d.instance,
        .vulkanApiVersion = VK_API_VERSION_1_3,
    };
    if (vmaCreateAllocator(&info, &allocator) != VK_SUCCESS) {
        LOG_ERROR(Render_Vulkan, "GR2port: no memory allocator");
        return false;
    }
    const vk::PhysicalDeviceProperties gpu = d.gpu.getProperties(d.dispatch);
    integrated = gpu.deviceType == vk::PhysicalDeviceType::eIntegratedGpu;
    allocation_limit = gpu.limits.maxMemoryAllocationCount;
    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(allocator, &properties);
    for (u32 i = 0; i < properties->memoryHeapCount; i++) {
        if (properties->memoryHeaps[i].size > properties->memoryHeaps[main_heap].size) {
            main_heap = i;
        }
    }
    for (u32 i = 0; integrated && i < properties->memoryTypeCount; i++) {
        if (properties->memoryTypes[i].heapIndex != main_heap) {
            side_types |= 1u << i;
        }
    }
    CapBudget(Settings::Get().graphics.texture_streaming_mb);
    return true;
}

void Memory::CapBudget(u64 megabytes) {
    // GR2PORT_VRAM_MB in the environment, which tests set, replaces the setting.
    const char* forced = std::getenv("GR2PORT_VRAM_MB");
    if (forced != nullptr) {
        megabytes = std::strtoull(forced, nullptr, 10);
    }
#ifdef GR2_HORIZON_NATIVE
    if (forced == nullptr && megabytes == 2048) {
        megabytes = 2304;
    }
#endif
    u64 budget = ~u64{0};
    if (megabytes != 0) {
        budget = megabytes << 20;
    } else if (integrated) {
        budget = Settings::RamShare(InstalledRam());
    }
#ifdef GR2_HORIZON_NATIVE
    if (forced == nullptr) {
        // Leave headroom while using the +512 MiB moved from VideoShared to Horizon normal heap.
        budget = std::min<u64>(budget, 2304ULL << 20);
    }
#endif
    if (budget == forced_budget) {
        return;
    }
    forced_budget = budget;
    if (megabytes != 0) {
        LOG_INFO(Render_Vulkan, "GR2port memory: device-local budget capped at {} MB",
                 forced_budget >> 20);
    } else if (integrated) {
        LOG_INFO(Render_Vulkan,
                 "GR2port memory: an integrated GPU draws from every heap, at most {} MB of the "
                 "{} MB of RAM",
                 forced_budget >> 20, InstalledRam() >> 20);
    } else {
        LOG_INFO(Render_Vulkan, "GR2port memory: device-local budget capped at {} MB",
                 forced_budget >> 20);
    }
}

Buffer Memory::CreateBuffer(u64 size, vk::BufferUsageFlags usage, Placement placement,
                            std::source_location where) {
    const VkBufferCreateInfo buffer_info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage =
            static_cast<VkBufferUsageFlags>(usage | vk::BufferUsageFlagBits::eShaderDeviceAddress),
    };
    VmaAllocationCreateInfo allocation_info{.usage = VMA_MEMORY_USAGE_AUTO};
    if (placement == Placement::Staging) {
        allocation_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        allocation_info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                VMA_ALLOCATION_CREATE_MAPPED_BIT;
        allocation_info.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    } else if (placement == Placement::Upload) {
        allocation_info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                VMA_ALLOCATION_CREATE_MAPPED_BIT;
        allocation_info.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    } else if (placement == Placement::Readback) {
        allocation_info.flags =
            VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        // PanVK on a Mali's kbase driver has no memory both cached and coherent: the reads then
        // come uncached.
        allocation_info.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        allocation_info.preferredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    }
    allocation_info.memoryTypeBits = TypesWithRoom(size);
#ifdef GR2_HORIZON_NATIVE
    const bool trace = placement == Placement::Device && size >= 96_MB;
    if (trace) {
        LOG_INFO(Render_Vulkan, "Horizon buffer starts allocation: {} bytes, usage {:#x}, types {:#x}",
                 size, buffer_info.usage, allocation_info.memoryTypeBits);
    }
#endif
    Buffer buffer{.size = size};
    VkBuffer handle = VK_NULL_HANDLE;
    VmaAllocationInfo result{};
    VkResult made = vmaCreateBuffer(allocator, &buffer_info, &allocation_info, &handle,
                                    &buffer.allocation, &result);
    if (made != VK_SUCCESS && allocation_info.memoryTypeBits != 0) {
        // No memory type of a heap with room takes this buffer.
        allocation_info.memoryTypeBits = 0;
        made = vmaCreateBuffer(allocator, &buffer_info, &allocation_info, &handle,
                               &buffer.allocation, &result);
    }
    if (made != VK_SUCCESS) {
        LogFailure(made);
        LOG_ERROR(Render_Vulkan, "GR2port: no memory for a buffer of {} bytes", size);
        return {};
    }
    buffer.buffer = handle;
#ifdef GR2_HORIZON_NATIVE
    if (trace) {
        LOG_INFO(Render_Vulkan,
                 "Horizon buffer: VMA create/memory allocate/bind result {}, type {}, offset {}, "
                 "size {}, mapped {}",
                 static_cast<int>(made), result.memoryType, result.offset, result.size,
                 result.pMappedData != nullptr);
        const auto requirements = d.device.getBufferMemoryRequirements(handle, d.dispatch);
        LOG_INFO(Render_Vulkan,
                 "Horizon buffer: memory requirements size {}, alignment {}, types {:#x}",
                 requirements.size, requirements.alignment, requirements.memoryTypeBits);
    }
#endif
    if (placement == Placement::Device) {
        LogLarge(where, result.size, "a buffer");
    }
    buffer.mapped = static_cast<u8*>(result.pMappedData);
    buffer.address = d.device.getBufferAddress({.buffer = buffer.buffer}, d.dispatch);
#ifdef GR2_HORIZON_NATIVE
    if (trace) {
        LOG_INFO(Render_Vulkan, "Horizon buffer: Vulkan device address {:#x}", buffer.address);
    }
#endif
    DeviceLost::AddBuffer(buffer.address, size, where, buffer.mapped,
                          reinterpret_cast<u64>(static_cast<VkBuffer>(buffer.buffer)));
    Track(buffer.allocation, {.buffer = buffer.buffer});
#ifdef GR2_HORIZON_NATIVE
    if (trace) {
        LOG_INFO(Render_Vulkan, "Horizon buffer: address tracking registration complete");
    }
#endif
    return buffer;
}

std::string Memory::HeapList() const {
    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(allocator, &properties);
    std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
    vmaGetHeapBudgets(allocator, budgets.data());
    std::string list;
    for (u32 i = 0; i < properties->memoryHeapCount; i++) {
        const VkMemoryHeap& heap = properties->memoryHeaps[i];
        std::string types;
        for (u32 type = 0; type < properties->memoryTypeCount; type++) {
            if (properties->memoryTypes[type].heapIndex == i) {
                types +=
                    fmt::format(" {}:{:#x}", type, properties->memoryTypes[type].propertyFlags);
            }
        }
        list += fmt::format(
            "{}heap {} of {} MB ({}memory types and flags{}): {} of a {} MB budget in use, {} "
            "allocations",
            i == 0 ? "" : "; ", i, heap.size >> 20,
            (heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0 ? "device-local, " : "", types,
            budgets[i].usage >> 20, budgets[i].budget >> 20, budgets[i].statistics.blockCount);
    }
    return list;
}

u32 Memory::TypesWithRoom(u64 bytes) {
    if (side_types == 0) {
        return 0;
    }
    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(allocator, &properties);
    std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
    vmaGetHeapBudgets(allocator, budgets.data());
    u32 full = 0;
    for (u32 i = 0; i < properties->memoryTypeCount; i++) {
        const VmaBudget& heap = budgets[properties->memoryTypes[i].heapIndex];
        if ((side_types >> i & 1) != 0 &&
            heap.usage + std::max(bytes * 2, LeastBlockRoom) > heap.budget) {
            full |= 1u << i;
        }
    }
    return full == 0 ? 0 : ~full;
}

void Memory::LogFailure(VkResult result) {
    if (logged_failure.exchange(true)) {
        return;
    }
    LOG_ERROR(Render_Vulkan,
              "GR2port memory: an allocation failed with {}; {}; the driver takes {} allocations",
              vk::to_string(static_cast<vk::Result>(result)), HeapList(), allocation_limit);
}

void Memory::Refresh(u64 frame) {
    vmaSetCurrentFrameIndex(allocator, static_cast<u32>(frame));
    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(allocator, &properties);
    std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
    vmaGetHeapBudgets(allocator, budgets.data());
    device_budget = {};
    const VmaBudget& main = budgets[main_heap];
    for (u32 i = 0; i < properties->memoryHeapCount; i++) {
        const VkMemoryHeap& heap = properties->memoryHeaps[i];
        if (!integrated && (heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) == 0) {
            continue;
        }
        // NVIDIA's driver counts the BAR heap's allocations in the main heap's usage as well:
        // when the main heap's usage covers this allocator's blocks in both, the BAR heap is
        // left out so it counts once.
        if (!integrated && i != main_heap && heap.size <= MaxBarHeap &&
            main.usage >= main.statistics.blockBytes + budgets[i].statistics.blockBytes) {
            device_budget.own += budgets[i].statistics.blockBytes;
            device_budget.vma_used += budgets[i].statistics.allocationBytes;
            continue;
        }
        device_budget.usage += budgets[i].usage;
        device_budget.budget += budgets[i].budget;
        device_budget.own += budgets[i].statistics.blockBytes;
        device_budget.vma_used += budgets[i].statistics.allocationBytes;
    }
    device_budget.vma_free =
        device_budget.own > device_budget.vma_used ? (device_budget.own - device_budget.vma_used) : 0;
    device_budget.budget = std::min(device_budget.budget, forced_budget);
    reserved = 0;
}

u64 Memory::Headroom() const {
    return HeadroomBytes;
}

bool Memory::Reserve(u64 bytes) {
    if (device_budget.usage + reserved + bytes + Headroom() > device_budget.budget) {
        if (!logged_full) {
            logged_full = true;
            LOG_WARNING(Render_Vulkan,
                        "GR2port: device memory is {} of {} MB; uploads wait for room",
                        device_budget.usage >> 20, device_budget.budget >> 20);
        }
        return false;
    }
    reserved += bytes;
    return true;
}

void Memory::Destroy(Buffer& buffer) {
    if (buffer.allocation != nullptr) {
        DeviceLost::RemoveBuffer(buffer.address);
        std::scoped_lock lock{live_mutex};
        live.erase(buffer.allocation);
        vmaDestroyBuffer(allocator, buffer.buffer, buffer.allocation);
    }
    buffer = {};
}

Image Memory::CreateImage(vk::Format format, vk::Extent2D extent, vk::ImageUsageFlags usage,
                          vk::ImageAspectFlags aspect, u32 layers, u32 levels,
                          vk::ImageCreateFlags flags, std::span<const vk::Format> view_formats,
                          std::source_location where) {
    const VkImageFormatListCreateInfo format_list{
        .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
        .viewFormatCount = static_cast<u32>(view_formats.size()),
        .pViewFormats = reinterpret_cast<const VkFormat*>(view_formats.data()),
    };
    const VkImageCreateInfo image_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = view_formats.empty() ? nullptr : &format_list,
        .flags = static_cast<VkImageCreateFlags>(flags),
        .imageType = VK_IMAGE_TYPE_2D,
        .format = static_cast<VkFormat>(format),
        .extent = {extent.width, extent.height, 1},
        .mipLevels = levels,
        .arrayLayers = layers,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = static_cast<VkImageUsageFlags>(usage),
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    Image image{.format = format, .extent = extent};
    if (!AllocateImage(image_info, true, image)) {
        LOG_ERROR(Render_Vulkan, "GR2port: no memory for a {}x{} {} image", extent.width,
                  extent.height, vk::to_string(format));
        return {};
    }
    LogLarge(where, image.size,
             fmt::format("a {}x{} {} image", extent.width, extent.height, vk::to_string(format)));
    const vk::ImageViewCreateInfo view_info{
        .image = image.image,
        .viewType = layers > 1 ? vk::ImageViewType::e2DArray : vk::ImageViewType::e2D,
        .format = format,
        .subresourceRange = {aspect, 0, levels, 0, layers},
    };
    const auto [result, view] = d.device.createImageView(view_info, nullptr, d.dispatch);
    if (result != vk::Result::eSuccess || !view) {
        LOG_ERROR(Render_Vulkan, "GR2port: could not create a {}x{} {} image view: {}",
                  extent.width, extent.height, vk::to_string(format), vk::to_string(result));
        Destroy(image);
        return {};
    }
    image.view = view;
    Track(image.allocation, {.image = image.image, .view = image.view});
    return image;
}

Image Memory::CreateVolume(vk::Format format, vk::Extent3D extent, vk::ImageUsageFlags usage,
                           std::source_location where) {
    const VkImageCreateInfo image_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_3D,
        .format = static_cast<VkFormat>(format),
        .extent = {extent.width, extent.height, extent.depth},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = static_cast<VkImageUsageFlags>(usage),
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    Image image{.format = format, .extent = {extent.width, extent.height}};
    if (!AllocateImage(image_info, true, image)) {
        LOG_ERROR(Render_Vulkan, "GR2port: no memory for a {}x{}x{} {} volume", extent.width,
                  extent.height, extent.depth, vk::to_string(format));
        return {};
    }
    LogLarge(where, image.size,
             fmt::format("a {}x{}x{} {} volume", extent.width, extent.height, extent.depth,
                         vk::to_string(format)));
    const vk::ImageViewCreateInfo view_info{
        .image = image.image,
        .viewType = vk::ImageViewType::e3D,
        .format = format,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
    image.view = d.device.createImageView(view_info, nullptr, d.dispatch).value;
    Track(image.allocation, {.image = image.image, .view = image.view});
    return image;
}

Image Memory::CreateTexture(vk::Format format, vk::Extent2D extent, u32 levels,
                            vk::ComponentMapping mapping, bool cube, bool dedicated) {
    const u32 layers = cube ? 6 : 1;
    const VkImageCreateInfo image_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : VkImageCreateFlags{0},
        .imageType = VK_IMAGE_TYPE_2D,
        .format = static_cast<VkFormat>(format),
        .extent = {extent.width, extent.height, 1},
        .mipLevels = levels,
        .arrayLayers = layers,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    // Thousands of small textures share the allocator's blocks.
    Image image{.format = format, .extent = extent};
    if (!AllocateImage(image_info, dedicated, image)) {
        return {};
    }
    const vk::ImageViewCreateInfo view_info{
        .image = image.image,
        .viewType = cube ? vk::ImageViewType::eCube : vk::ImageViewType::e2D,
        .format = format,
        .components = mapping,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, levels, 0, layers},
    };
    image.view = d.device.createImageView(view_info, nullptr, d.dispatch).value;
    Track(image.allocation, {.image = image.image, .view = image.view});
    return image;
}

bool Memory::AllocateImage(const VkImageCreateInfo& image_info, bool dedicated, Image& image) {
    VmaAllocationCreateInfo allocation_info{
        .flags = dedicated ? VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT : 0u,
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
        .memoryTypeBits = TypesWithRoom(ImageBytes(image_info)),
    };
    VkImage handle = VK_NULL_HANDLE;
    VmaAllocationInfo result{};
    VkResult made = vmaCreateImage(allocator, &image_info, &allocation_info, &handle,
                                   &image.allocation, &result);
    if (made != VK_SUCCESS && allocation_info.memoryTypeBits != 0) {
        // No memory type of a heap with room takes this image.
        allocation_info.memoryTypeBits = 0;
        made = vmaCreateImage(allocator, &image_info, &allocation_info, &handle, &image.allocation,
                              &result);
    }
    if (made != VK_SUCCESS) {
        LogFailure(made);
        return false;
    }
    image.image = handle;
    image.size = result.size;
    return true;
}

void Memory::Destroy(Image& image) {
    if (image.view) {
        d.device.destroyImageView(image.view, nullptr, d.dispatch);
    }
    if (image.allocation != nullptr) {
        std::scoped_lock lock{live_mutex};
        live.erase(image.allocation);
        vmaDestroyImage(allocator, image.image, image.allocation);
    }
    image = {};
}

void Memory::Track(VmaAllocation allocation, const Live& made) {
    std::scoped_lock lock{live_mutex};
    live.emplace(allocation, made);
}

void Memory::DestroyAll() {
    std::scoped_lock lock{live_mutex};
    for (const auto& [allocation, made] : live) {
        if (made.view) {
            d.device.destroyImageView(made.view, nullptr, d.dispatch);
        }
        if (made.image) {
            vmaDestroyImage(allocator, made.image, allocation);
        } else {
            vmaDestroyBuffer(allocator, made.buffer, allocation);
        }
    }
    live.clear();
    vmaDestroyAllocator(allocator);
    allocator = nullptr;
}

void Memory::Invalidate(const Buffer& buffer) const {
    if (allocator != nullptr && buffer.allocation != nullptr) {
        vmaInvalidateAllocation(allocator, buffer.allocation, 0, VK_WHOLE_SIZE);
    }
}

} // namespace Gr2Port
