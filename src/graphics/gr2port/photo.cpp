// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

#include "common/debug_files.h"
#include "common/io_file.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "common/stb.h"
#include "graphics/gr2port/photo.h"
#include "graphics/gr2port/ui.h"

namespace Gr2Port::Photo {

namespace {

constexpr u32 NoSlot = ~0u;
constexpr u32 PixelBytes = 4;
// The encoder runs two game frames after the shot; the renderer is at most a few frames behind.
constexpr auto ReadWait = std::chrono::seconds(2);

// The render thread's copy in flight.
const Memory* g_memory = nullptr;
Buffer g_buffer;
u32 g_slot = NoSlot;
u64 g_frame = 0;
vk::Extent2D g_extent;

// The newest photo, in RGBA order, and the frame of the one the encoder took last.
std::mutex g_mutex;
std::condition_variable g_delivered_cv;
std::vector<u8> g_pixels;
vk::Extent2D g_size;
u64 g_delivered = 0;
u64 g_taken = 0;

// Writes a photo as pt_photo.png in the log folder, off the encoder's thread.
void SavePicture(std::vector<u8> pixels, vk::Extent2D extent) {
    std::thread([pixels = std::move(pixels), extent]() mutable {
        for (size_t i = 0; i < pixels.size(); i += PixelBytes) {
            pixels[i + 3] = 0xff;
        }
        std::vector<u8> png;
        stbi_write_png_to_func(
            [](void* context, void* data, int size) {
                auto* out = static_cast<std::vector<u8>*>(context);
                const auto* bytes = static_cast<const u8*>(data);
                out->insert(out->end(), bytes, bytes + size);
            },
            &png, static_cast<int>(extent.width), static_cast<int>(extent.height), PixelBytes,
            pixels.data(), static_cast<int>(extent.width * PixelBytes));
        const auto path = Common::FS::GetUserPath(Common::FS::PathType::LogDir) / "pt_photo.png";
        Common::FS::IOFile file{path, Common::FS::FileAccessMode::Create};
        if (file.IsOpen()) {
            file.WriteRaw<u8>(png.data(), png.size());
        }
    }).detach();
}

} // namespace

void Record(Memory& memory, vk::CommandBuffer cmd, const Scene::Header& header, u32 slot) {
    if (header.ui.photo == 0 || g_slot != NoSlot) {
        return;
    }
    const u32 target = header.ui.photo - 1;
    const vk::Extent2D extent = Ui::TargetExtent(target);
    const u64 bytes = u64{extent.width} * extent.height * PixelBytes;
    if (bytes == 0) {
        return;
    }
    if (g_buffer.size < bytes) {
        memory.Destroy(g_buffer);
        g_buffer =
            memory.CreateBuffer(bytes, vk::BufferUsageFlagBits::eTransferDst, Placement::Readback);
        if (g_buffer.mapped == nullptr) {
            LOG_ERROR(Render_Vulkan, "GR2port photo: no memory to read back {}x{}", extent.width,
                      extent.height);
            return;
        }
    }
    g_memory = &memory;
    Ui::CopyTarget(cmd, target, g_buffer.buffer);
    g_slot = slot;
    g_frame = header.frame;
    g_extent = extent;
}

void Collect(u32 slot) {
    if (g_slot != slot) {
        return;
    }
    g_slot = NoSlot;
    if (g_memory != nullptr) {
        g_memory->Invalidate(g_buffer);
    }
    {
        std::scoped_lock lock{g_mutex};
        g_pixels.assign(g_buffer.mapped,
                        g_buffer.mapped + u64{g_extent.width} * g_extent.height * PixelBytes);
        g_size = g_extent;
        g_delivered = g_frame;
    }
    g_delivered_cv.notify_all();
    LOG_INFO(Render_Vulkan, "GR2port photo: frame {} read back, {}x{}", g_frame, g_extent.width,
             g_extent.height);
}

void DeviceGone() {
    g_buffer = {};
    g_slot = NoSlot;
}

bool Read(std::vector<u8>& pixels, u32& width, u32& height, u32& pitch) {
    std::unique_lock lock{g_mutex};
    if (!g_delivered_cv.wait_for(lock, ReadWait, [] { return g_delivered > g_taken; })) {
        LOG_WARNING(Render_Vulkan, "GR2port photo: no photo drawn for the encoder");
        return false;
    }
    g_taken = g_delivered;
    if (Common::DebugFiles()) {
        SavePicture(g_pixels, g_size);
    }
    width = g_size.width;
    height = g_size.height;
    pitch = width * PixelBytes;
    pixels.resize(g_pixels.size());
    // The target holds R8G8B8A8; the game encodes B8G8R8A8.
    for (u64 i = 0; i < g_pixels.size(); i += PixelBytes) {
        pixels[i] = g_pixels[i + 2];
        pixels[i + 1] = g_pixels[i + 1];
        pixels[i + 2] = g_pixels[i];
        pixels[i + 3] = g_pixels[i + 3];
    }
    return true;
}

} // namespace Gr2Port::Photo

#ifdef GR2_HORIZON_NATIVE
extern "C" bool gr2_photo_read_pixels(void* dst, uint32_t dst_size, uint32_t expected_pitch,
                                      uint32_t expected_height, uint16_t pixel_format) {
    if (dst == nullptr || dst_size == 0 || expected_pitch == 0 || expected_height == 0) {
        LOG_WARNING(Render_Vulkan,
                    "GR2port photo: gr2_photo_read_pixels invalid args size={} pitch={} h={}",
                    dst_size, expected_pitch, expected_height);
        return false;
    }
    std::vector<u8> pixels;
    u32 width = 0, height = 0, pitch = 0;
    if (!Gr2Port::Photo::Read(pixels, width, height, pitch)) {
        LOG_WARNING(Render_Vulkan, "GR2port photo: gr2_photo_read_pixels Photo::Read returned false");
        return false;
    }
    const u32 rows = std::min(height, expected_height);
    if (u64{rows} * expected_pitch > dst_size) {
        LOG_WARNING(Render_Vulkan,
                    "GR2port photo: gr2_photo_read_pixels dst too small rows={} pitch={} size={}",
                    rows, expected_pitch, dst_size);
        return false;
    }
    auto* dst_bytes = static_cast<u8*>(dst);
    if (pixel_format == 10u) {
        // Packed Y8U8Y8V8 (2 bytes per pixel).
        if (expected_pitch < width * 2u) {
            return false;
        }
        auto clamp_u8 = [](int v) -> u8 { return static_cast<u8>(std::clamp(v, 0, 255)); };
        for (u32 y = 0; y < rows; ++y) {
            const u8* src_row = pixels.data() + u64{y} * pitch;
            u8* dst_row = dst_bytes + u64{y} * expected_pitch;
            for (u32 x = 0; x + 1 < width; x += 2) {
                const int b0 = src_row[x * 4 + 0];
                const int g0 = src_row[x * 4 + 1];
                const int r0 = src_row[x * 4 + 2];
                const int b1 = src_row[(x + 1) * 4 + 0];
                const int g1 = src_row[(x + 1) * 4 + 1];
                const int r1 = src_row[(x + 1) * 4 + 2];
                const int y0 = ((66 * r0 + 129 * g0 + 25 * b0 + 128) >> 8) + 16;
                const int y1 = ((66 * r1 + 129 * g1 + 25 * b1 + 128) >> 8) + 16;
                const int r = (r0 + r1) >> 1;
                const int g = (g0 + g1) >> 1;
                const int b = (b0 + b1) >> 1;
                const int u = ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128;
                const int v = ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128;
                dst_row[x * 2 + 0] = clamp_u8(y0);
                dst_row[x * 2 + 1] = clamp_u8(u);
                dst_row[x * 2 + 2] = clamp_u8(y1);
                dst_row[x * 2 + 3] = clamp_u8(v);
            }
        }
    } else {
        if (expected_pitch < pitch) {
            return false;
        }
        if (pixel_format == 0u) {
            // Photo::Read outputs B8G8R8A8; swap back if caller requested R8G8B8A8.
            for (u64 i = 0; i + 3 < pixels.size(); i += 4) {
                std::swap(pixels[i], pixels[i + 2]);
            }
        }
        if (expected_pitch == pitch) {
            std::memcpy(dst_bytes, pixels.data(), u64{rows} * pitch);
        } else {
            for (u32 y = 0; y < rows; ++y) {
                std::memcpy(dst_bytes + u64{y} * expected_pitch, pixels.data() + u64{y} * pitch,
                            pitch);
            }
        }
    }
    const u64 mid = (u64{rows / 2} * pitch) + u64{width / 2} * 4u;
    if (mid + 3 < pixels.size()) {
        LOG_INFO(Render_Vulkan,
                 "GR2port photo: gr2_photo_read_pixels {}x{} fmt={} pitch={}/{} center={:02x}{:02x}{:02x}",
                 width, rows, pixel_format, pitch, expected_pitch, pixels[mid], pixels[mid + 1],
                 pixels[mid + 2]);
    }
    return true;
}
#endif
