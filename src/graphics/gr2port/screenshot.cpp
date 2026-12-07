// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "common/elf_info.h"
#include "common/io_file.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "common/stb.h"
#include "graphics/gr2port/menu_kit.h"
#include "graphics/gr2port/screenshot.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/ui.h"
#include "graphics/gr2port/upscaler.h"
#include "imgui/notifications_layer.h"

namespace Gr2Port::Screenshot {

namespace {

constexpr u32 NoSlot = ~0u;
constexpr u32 PixelBytes = 4;
constexpr float NoticeSeconds = 3.0f;
// The game's sound sys_camera_shutter, which its photo mode plays.
constexpr u32 ShutterSound = 0x040ff9f6;
// The table the game looks sounds up in, null until the game's main loop makes it.
constexpr VAddr SoundTable = 0x1f207a0;
// void FUN_014cd100(record, sound): the sound's record, with a negative bank for no such sound.
constexpr VAddr FindSoundFunction = 0x14cd100;
// int FUN_014e3370(volume, bank, index, categories, held): starts the sound unless held is set and
// returns its instance, or a negative number.
constexpr VAddr StartSoundFunction = 0x14e3370;
// int sceSndxInstanceSetCategoryFlags(instance, categories).
constexpr VAddr SetCategoriesFunction = 0x675cd0;
// The category of the game's menu sounds. The shutter's own category is silent on the title screen
// and held in the pause menu, and the menu sounds' category plays in both.
constexpr u32 MenuCategory = 0x8000;

struct SoundRecord {
    s32 bank;
    u32 unused;
    u64 data;
    u32 index;
    u32 categories;
    u64 tail;
};
static_assert(sizeof(SoundRecord) == 0x20);

using FindSound = void PS4_SYSV_ABI (*)(SoundRecord* record, u32 sound);
using StartSound = s32 PS4_SYSV_ABI (*)(float volume, s32 bank, u32 index, u32 categories, u8 held);
using SetCategories = s32 PS4_SYSV_ABI (*)(s32 instance, u32 categories);

std::atomic<bool> g_requested{false};
std::atomic<bool> g_shutter_ready{false};
std::atomic<bool> g_shutter{false};
// The render thread's copy in flight, and the screenshots taken in this run.
Buffer g_buffer;
u32 g_slot = NoSlot;
vk::Extent2D g_extent;
u64 g_taken = 0;

// Dev Wi-Fi lossless screenshot readback state (idle zero-copy / zero-lock fast path).
std::atomic<bool> g_has_frame{false};
std::atomic<bool> g_dev_pending{false};
std::atomic<u32> g_dev_slot{NoSlot};
Buffer g_dev_buffer;

struct DevState {
    std::mutex mutex;
    std::condition_variable cv;
    bool in_flight = false;
    bool pending_gpu = false;
    bool waiting_collect = false;
    bool completed = false;
    bool abandoned = false;
    std::string error_code;
    std::string error_msg;
    std::vector<u8> raw_pixels;
    DevMetadata meta;
    vk::Extent2D extent{};
    u32 slot = NoSlot;
};
DevState g_dev;

const char* QualityKey(Settings::UpscaleQuality q) {
    switch (q) {
    case Settings::UpscaleQuality::Native:
        return "native";
    case Settings::UpscaleQuality::Scale83:
        return "83";
    case Settings::UpscaleQuality::Scale75:
        return "75";
    case Settings::UpscaleQuality::Quality:
        return "quality";
    case Settings::UpscaleQuality::Balanced:
        return "balanced";
    case Settings::UpscaleQuality::Performance:
        return "performance";
    case Settings::UpscaleQuality::UltraPerformance:
        return "ultra";
    default:
        return "unknown";
    }
}

std::vector<u8> EncodeOpaquePng(std::vector<u8>& pixels, vk::Extent2D extent) {
    for (size_t i = 0; i + 3 < pixels.size(); i += PixelBytes) {
        pixels[i + 3] = 0xff;
    }
    std::vector<u8> png;
    stbi_write_png_to_func(
        [](void* context, void* data, int size) {
            if (!data || size <= 0) {
                return;
            }
            auto* out = static_cast<std::vector<u8>*>(context);
            const auto* bytes = static_cast<const u8*>(data);
            out->insert(out->end(), bytes, bytes + size);
        },
        &png, static_cast<int>(extent.width), static_cast<int>(extent.height), PixelBytes,
        pixels.data(), static_cast<int>(extent.width * PixelBytes));
    return png;
}

// The game's serial, the local time to the millisecond and the screenshot's number in this run.
std::filesystem::path NextPath() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() %
        1000;
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    const std::string name = fmt::format("{}_{:04}{:02}{:02}_{:02}{:02}{:02}_{:03}_game_{:06}.png",
                                         Common::ElfInfo::Instance().GameSerial(),
                                         local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                                         local.tm_hour, local.tm_min, local.tm_sec, ms, g_taken++);
    return Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "screenshots" / name;
}

// Writes the pixels as a PNG at path off the render thread, and shows it in a notice.
void Save(std::vector<u8> pixels, vk::Extent2D extent, std::filesystem::path path) {
    std::thread([pixels = std::move(pixels), extent, path = std::move(path)]() mutable {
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
        const std::string shown = Common::FS::PathToUTF8String(path);
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        Common::FS::IOFile file{path, Common::FS::FileAccessMode::Create};
        if (png.empty() || !file.IsOpen() ||
            file.WriteRaw<u8>(png.data(), png.size()) != png.size()) {
            LOG_ERROR(Render_Vulkan, "GR2port: the screenshot was not saved to {}", shown);
            return;
        }
        LOG_INFO(Render_Vulkan, "GR2port: saved a screenshot of {}x{} to {}", extent.width,
                 extent.height, shown);
#ifndef GR2_HORIZON_NATIVE
        if (Settings::Get().game.screenshot_popup) {
            shadNotifications::QueueNotification("Saved screenshot:\n" + shown, NoticeSeconds,
                                                 shadNotifications::position::BottomRight,
                                                 std::move(png));
        }
#endif
    }).detach();
}

} // namespace

void Install() {
    g_shutter_ready.store(true, std::memory_order_relaxed);
}

void Request() {
    g_requested.store(true, std::memory_order_relaxed);
    g_shutter.store(g_shutter_ready.load(std::memory_order_relaxed), std::memory_order_relaxed);
}

void PlayShutter() {
    if (!g_shutter.load(std::memory_order_relaxed) ||
        !g_shutter.exchange(false, std::memory_order_relaxed) ||
        MenuKit::Read<u64>(MenuKit::Game(SoundTable)) == 0) {
        return;
    }
    SoundRecord sound{};
    MenuKit::Call<FindSound>(FindSoundFunction)(&sound, ShutterSound);
    if (sound.bank < 0) {
        return;
    }
    const s32 instance = MenuKit::Call<StartSound>(StartSoundFunction)(
        1.0f, sound.bank, sound.index, sound.categories, 0);
    if (instance >= 0) {
        MenuKit::Call<SetCategories>(SetCategoriesFunction)(instance, MenuCategory);
    }
}

void Record(Memory& memory, vk::CommandBuffer cmd, const Scene::Header& header, u32 slot,
            vk::Extent2D render_extent) {
    const vk::Extent2D extent = Ui::TargetExtent(header.ui.picture);
    const u64 bytes = u64{extent.width} * extent.height * PixelBytes;
    if (extent.width > 0 && extent.height > 0) {
        g_has_frame.store(true, std::memory_order_release);
    }

    if (g_dev_pending.exchange(false, std::memory_order_acq_rel)) {
        std::lock_guard lock(g_dev.mutex);
        if (g_dev.pending_gpu && !g_dev.abandoned) {
            if (bytes == 0) {
                g_dev.pending_gpu = false;
                g_dev.error_code = "no_frame";
                g_dev.error_msg = "picture target extent is empty";
                g_dev.completed = true;
                g_dev.cv.notify_all();
            } else {
                if (g_dev_buffer.size < bytes) {
                    memory.Destroy(g_dev_buffer);
                    g_dev_buffer = memory.CreateBuffer(
                        bytes, vk::BufferUsageFlagBits::eTransferDst, Placement::Readback);
                }
                if (g_dev_buffer.mapped == nullptr) {
                    g_dev.pending_gpu = false;
                    g_dev.error_code = "readback_failed";
                    g_dev.error_msg = "no memory to read back screenshot";
                    g_dev.completed = true;
                    g_dev.cv.notify_all();
                } else {
                    const vk::Extent2D ren =
                        (render_extent.width > 0 && render_extent.height > 0) ? render_extent
                                                                              : extent;
                    const Settings::Graphics gfx = Settings::Get().graphics;
                    const char* aa = Upscaler::IsTemporal() ? "temporal"
                                                            : (gfx.antialiasing ? "taa" : "off");
                    Ui::CopyTarget(cmd, header.ui.picture, g_dev_buffer.buffer);
                    g_dev.pending_gpu = false;
                    g_dev.waiting_collect = true;
                    g_dev.slot = slot;
                    g_dev.extent = extent;
                    g_dev.meta = {
                        .frame_id = header.frame,
                        .render_width = ren.width,
                        .render_height = ren.height,
                        .output_width = extent.width,
                        .output_height = extent.height,
                        .active_upscaler = Upscaler::ActiveKey(),
                        .requested_upscaler = Upscaler::RequestedKey(),
                        .fallback_reason = Upscaler::FallbackReason(),
                        .quality = QualityKey(gfx.upscale_quality),
                        .antialiasing = aa,
                        .sharpening = gfx.upscale_sharpening,
                    };
                    g_dev_slot.store(slot, std::memory_order_release);
                }
            }
        } else if (g_dev.abandoned) {
            g_dev.pending_gpu = false;
            g_dev.in_flight = false;
        }
    }

    if (g_slot != NoSlot) {
        return;
    }
    if (bytes == 0 || !g_requested.exchange(false, std::memory_order_relaxed)) {
        return;
    }
    if (g_buffer.size < bytes) {
        memory.Destroy(g_buffer);
        g_buffer =
            memory.CreateBuffer(bytes, vk::BufferUsageFlagBits::eTransferDst, Placement::Readback);
        if (g_buffer.mapped == nullptr) {
            LOG_ERROR(Render_Vulkan, "GR2port: no memory to read back a screenshot of {}x{}",
                      extent.width, extent.height);
            return;
        }
    }
    Ui::CopyTarget(cmd, header.ui.picture, g_buffer.buffer);
    g_slot = slot;
    g_extent = extent;
}

void Collect(u32 slot) {
    if (g_dev_slot.load(std::memory_order_acquire) == slot) {
        std::lock_guard lock(g_dev.mutex);
        if (g_dev.waiting_collect && g_dev.slot == slot) {
            g_dev.waiting_collect = false;
            g_dev.slot = NoSlot;
            g_dev_slot.store(NoSlot, std::memory_order_release);
            if (g_dev.abandoned) {
                g_dev.in_flight = false;
            } else {
                const u64 bytes = u64{g_dev.extent.width} * g_dev.extent.height * PixelBytes;
                if (g_dev_buffer.mapped == nullptr || bytes == 0) {
                    g_dev.error_code = "readback_failed";
                    g_dev.error_msg = "mapped readback buffer unavailable";
                } else {
                    g_dev.raw_pixels.assign(g_dev_buffer.mapped, g_dev_buffer.mapped + bytes);
                }
                g_dev.completed = true;
            }
            g_dev.cv.notify_all();
        }
    }

    if (g_slot != slot) {
        return;
    }
    g_slot = NoSlot;
    Save(std::vector<u8>(g_buffer.mapped,
                         g_buffer.mapped + u64{g_extent.width} * g_extent.height * PixelBytes),
         g_extent, NextPath());
}

void DeviceGone() {
    g_buffer = {};
    g_slot = NoSlot;
}

DevCaptureResult CaptureSilent(u32 timeout_ms) {
    DevCaptureResult out{};
    if (!g_has_frame.load(std::memory_order_acquire)) {
        out.error_code = "no_frame";
        out.error_msg = "renderer has not produced a frame yet";
        return out;
    }
    std::vector<u8> pixels;
    vk::Extent2D extent{};
    {
        std::unique_lock lock(g_dev.mutex);
        if (g_dev.in_flight) {
            out.error_code = "busy";
            out.error_msg = "another screenshot capture is already in progress";
            return out;
        }
        g_dev.in_flight = true;
        g_dev.pending_gpu = true;
        g_dev.waiting_collect = false;
        g_dev.completed = false;
        g_dev.abandoned = false;
        g_dev.error_code.clear();
        g_dev.error_msg.clear();
        g_dev.raw_pixels.clear();
        g_dev.meta = {};
        g_dev.extent = vk::Extent2D{};
        g_dev.slot = NoSlot;
        g_dev_pending.store(true, std::memory_order_release);

        const auto limit = std::chrono::milliseconds(timeout_ms > 0 ? timeout_ms : 5000u);
        if (!g_dev.cv.wait_for(lock, limit, [] { return g_dev.completed; })) {
            g_dev_pending.store(false, std::memory_order_release);
            if (!g_dev.waiting_collect) {
                g_dev.pending_gpu = false;
                g_dev.in_flight = false;
            } else {
                g_dev.abandoned = true;
            }
            out.error_code = "timeout";
            out.error_msg = "timed out waiting for frame readback";
            return out;
        }
        pixels = std::move(g_dev.raw_pixels);
        out.meta = std::move(g_dev.meta);
        extent = g_dev.extent;
        out.error_code = std::move(g_dev.error_code);
        out.error_msg = std::move(g_dev.error_msg);
        g_dev.in_flight = false;
    }
    if (!out.error_code.empty()) {
        return out;
    }
    out.png_bytes = EncodeOpaquePng(pixels, extent);
    if (out.png_bytes.empty()) {
        out.error_code = "readback_failed";
        out.error_msg = "PNG encoding produced no bytes";
    }
    return out;
}

} // namespace Gr2Port::Screenshot
