// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_video.h>
#include <imgui.h>

#include "common/alignment.h"
#include "common/logging/log.h"
#include "graphics/gr2port/imgui_relay.h"
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/scene.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/shaders/imgui_relay_frag.h"
#include "graphics/gr2port/shaders/imgui_relay_hdr_frag.h"
#include "graphics/gr2port/shaders/imgui_relay_vert.h"
#include "graphics/gr2port/textures.h"
#include "graphics/gr2port/window.h"
#include "imgui/imgui_texture.h"
#ifdef GR2_HORIZON_NATIVE
#include <cstdio>
#include <ctime>
#include <sys/stat.h>
#include <stb_image.h>
#endif

namespace Gr2Port::ImGuiRelay {

namespace {

static_assert(sizeof(ImDrawIdx) == sizeof(u32));
static_assert(sizeof(ImDrawVert) == 5 * sizeof(u32));

// Textures go by address, ImGui's own (the font atlas) with the top bit set.
constexpr u64 OwnTexture = u64{1} << 63;
constexpr u32 PixelBytes = 4;

// A texture's pixels as they were last written.
struct Pixels {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> bytes;
    // Counts the times the texture is made; the renderer uploads a new one whole.
    u32 generation = 0;
    // The region written since the renderer's last upload: left, top, right, bottom.
    bool dirty = false;
    std::array<u32, 4> region{};
};

struct Command {
    u32 texture;
    u32 index_count;
    u32 first_index;
    u32 vertex_offset;
    ImVec4 clip;
};

// One ImGui frame: its draw lists one after another, in the canvas's coordinates.
struct Snapshot {
    ImVec2 position;
    ImVec2 size;
    std::vector<ImDrawVert> vertices;
    std::vector<ImDrawIdx> indices;
    std::vector<Command> commands;
};

std::mutex g_mutex;
// Under g_mutex: the textures by key, their pixels, the textures gone since the renderer's last
// update, and the latest frame.
std::unordered_map<u64, u32> g_textures;
std::unordered_map<u32, Pixels> g_pixels;
std::vector<u32> g_gone;
u32 g_next_texture = 1;
Snapshot g_latest;
bool g_fresh = false;
// Present thread.
Snapshot g_capturing;

// For the main thread's events: where ImGui's canvas shows, once it does. A pixel of the window
// is left + x * scale for x in the canvas's coordinates.
std::atomic<float> g_view_left{0.0f};
std::atomic<float> g_view_top{0.0f};
std::atomic<float> g_view_scale{0.0f};
// The mouse's last position over the window, in its coordinates, while it is there.
std::atomic<bool> g_mouse_inside{false};
std::atomic<float> g_mouse_x{0.0f};
std::atomic<float> g_mouse_y{0.0f};

// Render thread.
struct Resident {
    Image image;
    u32 handle = 0;
    u32 generation = 0;
    bool ready = false;
};

// Freed once the frame is done.
struct Retired {
    u64 frame;
    Image image;
    u32 handle;
    Buffer buffer;
};

// A frame's vertices, then its indices.
struct Slot {
    Buffer buffer;
    u64 frame = 0;
    u64 indices = 0;
};

// More than the renderer's frames in flight, so the frame's slot is free.
constexpr u32 Slots = 3;
constexpr u64 SlotBytes = 1_MB;
constexpr vk::BufferUsageFlags SlotUsage =
    vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eIndexBuffer;

struct Push {
    vk::DeviceAddress vertices;
    std::array<float, 2> scale;
    std::array<float, 2> translate;
    u32 texture;
    // The HDR window's paper white in units of 10000 nits.
    float white;
};
static_assert(sizeof(Push) == 32);

// Colour over the target by alpha, and alpha accumulated.
constexpr vk::PipelineColorBlendAttachmentState Blend{
    .blendEnable = true,
    .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
    .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
    .colorBlendOp = vk::BlendOp::eAdd,
    .srcAlphaBlendFactor = vk::BlendFactor::eOne,
    .dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
    .alphaBlendOp = vk::BlendOp::eAdd,
    .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
};

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
Pipeline g_pipeline;
// With an HDR window, its paper white in units of 10000 nits, else 0.
float g_hdr_white = 0.0f;
std::unordered_map<u32, Resident> g_resident;
std::vector<u32> g_free_handles;
std::vector<Retired> g_retired;
std::vector<u32> g_retiring;
std::array<Slot, Slots> g_slots;
Snapshot g_drawn;
// The slot of the frame's vertices, when it has commands.
Slot* g_slot = nullptr;
bool g_logged_drawing = false;
bool g_logged_full = false;

u64 KeyOf(const ImGui::Texture* texture) {
    return reinterpret_cast<std::uintptr_t>(texture);
}

u64 KeyOf(const ImTextureData& texture) {
    return OwnTexture | reinterpret_cast<std::uintptr_t>(&texture);
}

// Under g_mutex.
void ForgetKey(u64 key) {
    const auto it = g_textures.find(key);
    if (it == g_textures.end()) {
        return;
    }
    g_pixels.erase(it->second);
    g_gone.push_back(it->second);
    g_textures.erase(it);
}

// Under g_mutex: the pixels of a texture made, or made again.
Pixels& Make(u64 key, u32 width, u32 height) {
    const auto [it, inserted] = g_textures.try_emplace(key, g_next_texture);
    if (inserted) {
        g_next_texture++;
    }
    Pixels& pixels = g_pixels[it->second];
    pixels.width = width;
    pixels.height = height;
    pixels.generation++;
    pixels.dirty = false;
    return pixels;
}

// The ID of ImGui's own textures: draws name those by their data, so one ID serves them all.
ImGui::Texture g_own_texture;

// Under g_mutex: copies what one of ImGui's own textures asks of the backend.
void TakeOwnTexture(const ImTextureData* texture) {
    const u64 key = KeyOf(*texture);
    if (texture->Status == ImTextureStatus_WantDestroy) {
        ForgetKey(key);
        return;
    }
    if (texture->Format != ImTextureFormat_RGBA32 || texture->Pixels == nullptr) {
        return;
    }
    if (texture->Status == ImTextureStatus_WantCreate) {
        Pixels& pixels =
            Make(key, static_cast<u32>(texture->Width), static_cast<u32>(texture->Height));
        pixels.bytes.assign(texture->Pixels, texture->Pixels + texture->GetSizeInBytes());
        return;
    }
    const auto it = g_textures.find(key);
    if (texture->Status != ImTextureStatus_WantUpdates || it == g_textures.end()) {
        return;
    }
    Pixels& pixels = g_pixels[it->second];
    const u32 left = texture->UpdateRect.x;
    const u32 top = texture->UpdateRect.y;
    const u32 right = left + texture->UpdateRect.w;
    const u32 bottom = top + texture->UpdateRect.h;
    if (right <= left || bottom <= top || right > pixels.width || bottom > pixels.height) {
        return;
    }
    for (u32 row = top; row < bottom; row++) {
        const size_t offset = (size_t{row} * pixels.width + left) * PixelBytes;
        std::memcpy(pixels.bytes.data() + offset, texture->Pixels + offset,
                    size_t{right - left} * PixelBytes);
    }
    if (!pixels.dirty) {
        pixels.region = {left, top, right, bottom};
        pixels.dirty = true;
    } else {
        pixels.region = {std::min(pixels.region[0], left), std::min(pixels.region[1], top),
                         std::max(pixels.region[2], right), std::max(pixels.region[3], bottom)};
    }
}

// Under g_mutex: takes ImGui's requests for its own textures and tells it they are done, as a
// renderer backend does. A texture ends once no frame in flight draws it.
void TakeOwnTextures(ImDrawData& draw_data) {
    if (draw_data.Textures == nullptr) {
        return;
    }
    for (ImTextureData* texture : *draw_data.Textures) {
        TakeOwnTexture(texture);
        if (texture->Status == ImTextureStatus_WantCreate) {
            texture->SetTexID(&g_own_texture);
            texture->SetStatus(ImTextureStatus_OK);
        } else if (texture->Status == ImTextureStatus_WantUpdates) {
            texture->SetStatus(ImTextureStatus_OK);
        } else if (texture->Status == ImTextureStatus_WantDestroy && texture->UnusedFrames > 0) {
            texture->SetTexID(ImTextureID_Invalid);
            texture->SetStatus(ImTextureStatus_Destroyed);
        }
    }
}

// Under g_mutex: the texture a draw samples, or 0 for one GR2port does not have.
u32 TextureOf(const ImTextureRef& ref) {
    const u64 key = ref._TexData != nullptr ? KeyOf(*ref._TexData) : KeyOf(ref._TexID);
    const auto it = g_textures.find(key);
    return it != g_textures.end() ? it->second : 0;
}

// Under g_mutex: brings the renderer's copy of a texture up to its pixels.
void Upload(vk::CommandBuffer cmd, u64 frame, u32 texture, Pixels& pixels) {
    const auto& dl = g_device->dispatch;
    Resident& resident = g_resident[texture];
    const bool whole = !resident.image.image || resident.generation != pixels.generation;
    if (!whole && !pixels.dirty) {
        return;
    }
    if (whole) {
        if (resident.image.image) {
            g_retired.push_back(
                {.frame = frame, .image = resident.image, .handle = resident.handle});
            resident = {};
        }
        Image image;
        if (!g_free_handles.empty()) {
            image = g_memory->CreateTexture(vk::Format::eR8G8B8A8Unorm,
                                            {pixels.width, pixels.height}, 1, {});
        }
        if (!image.image) {
            if (!g_logged_full) {
                LOG_WARNING(Render_Vulkan,
                            "GR2port: an ImGui texture of {}x{} has no handle or no memory",
                            pixels.width, pixels.height);
                g_logged_full = true;
            }
            g_resident.erase(texture);
            return;
        }
        resident.image = image;
        resident.handle = g_free_handles.back();
        g_free_handles.pop_back();
        resident.generation = pixels.generation;
        Textures::SetExternal(resident.handle, image.view);
    }
    const std::array<u32, 4> region =
        whole ? std::array<u32, 4>{0, 0, pixels.width, pixels.height} : pixels.region;
    const u32 width = region[2] - region[0];
    const u32 height = region[3] - region[1];
    Buffer staging =
        g_memory->CreateBuffer(u64{width} * height * PixelBytes,
                               vk::BufferUsageFlagBits::eTransferSrc, Placement::Staging);
    if (staging.mapped == nullptr) {
        g_memory->Destroy(staging);
        // A new image stays unsampled, and is made again next frame.
        if (whole) {
            resident.generation = 0;
        }
        return;
    }
    for (u32 row = 0; row < height; row++) {
        const size_t source = (size_t{region[1] + row} * pixels.width + region[0]) * PixelBytes;
        std::memcpy(staging.mapped + size_t{row} * width * PixelBytes, pixels.bytes.data() + source,
                    size_t{width} * PixelBytes);
    }
    vk::ImageMemoryBarrier2 barrier{
        .srcStageMask =
            whole ? vk::PipelineStageFlagBits2::eNone : vk::PipelineStageFlagBits2::eFragmentShader,
        .srcAccessMask = vk::AccessFlagBits2::eNone,
        .dstStageMask = vk::PipelineStageFlagBits2::eCopy,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .oldLayout = whole ? vk::ImageLayout::eUndefined : vk::ImageLayout::eShaderReadOnlyOptimal,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .image = resident.image.image,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier}, dl);
    const vk::BufferImageCopy copy{
        .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .imageOffset = {static_cast<s32>(region[0]), static_cast<s32>(region[1]), 0},
        .imageExtent = {width, height, 1},
    };
    cmd.copyBufferToImage(staging.buffer, resident.image.image,
                          vk::ImageLayout::eTransferDstOptimal, copy, dl);
    barrier.srcStageMask = vk::PipelineStageFlagBits2::eCopy;
    barrier.srcAccessMask = vk::AccessFlagBits2::eTransferWrite;
    barrier.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
    barrier.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
    barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
    barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier}, dl);
    g_retired.push_back({.frame = frame, .handle = 0, .buffer = staging});
    resident.ready = true;
    pixels.dirty = false;
}

} // namespace

void Capture(ImDrawData& draw_data) {
    Snapshot& snapshot = g_capturing;
    snapshot.position = draw_data.DisplayPos;
    snapshot.size = draw_data.DisplaySize;
    snapshot.vertices.clear();
    snapshot.indices.clear();
    snapshot.commands.clear();
    std::scoped_lock lock{g_mutex};
    TakeOwnTextures(draw_data);
    for (const ImDrawList* list : draw_data.CmdLists) {
        const u32 vertex_base = static_cast<u32>(snapshot.vertices.size());
        const u32 index_base = static_cast<u32>(snapshot.indices.size());
        snapshot.vertices.insert(snapshot.vertices.end(), list->VtxBuffer.begin(),
                                 list->VtxBuffer.end());
        snapshot.indices.insert(snapshot.indices.end(), list->IdxBuffer.begin(),
                                list->IdxBuffer.end());
        for (const ImDrawCmd& draw : list->CmdBuffer) {
            const u32 texture = TextureOf(draw.TexRef);
            if (draw.UserCallback != nullptr || draw.ElemCount == 0 || texture == 0) {
                continue;
            }
            snapshot.commands.push_back({
                .texture = texture,
                .index_count = draw.ElemCount,
                .first_index = index_base + draw.IdxOffset,
                .vertex_offset = vertex_base + draw.VtxOffset,
                .clip = draw.ClipRect,
            });
        }
    }
    std::swap(g_capturing, g_latest);
    g_fresh = true;
}

void KeepPixels(const ImGui::Texture* texture, const void* pixels, u32 width, u32 height) {
    if (texture == nullptr || pixels == nullptr || width == 0 || height == 0) {
        return;
    }
    const auto* const bytes = static_cast<const u8*>(pixels);
    std::vector<u8> copy(bytes, bytes + size_t{width} * height * PixelBytes);
    std::scoped_lock lock{g_mutex};
    Make(KeyOf(texture), width, height).bytes = std::move(copy);
}

void Forget(const ImGui::Texture* texture) {
    std::scoped_lock lock{g_mutex};
    ForgetKey(KeyOf(texture));
}

const SDL_Event* ForImGui(const SDL_Event* event, SDL_Event& copy) {
    // Set again below while the mouse moves over the window.
    if (event->type == SDL_EVENT_MOUSE_MOTION || event->type == SDL_EVENT_WINDOW_MOUSE_LEAVE) {
        g_mouse_inside.store(false, std::memory_order_relaxed);
    }
    const float scale = g_view_scale.load(std::memory_order_relaxed);
    SDL_Window* const window = scale > 0.0f ? SDL_GetWindowFromEvent(event) : nullptr;
    if (window == nullptr) {
        return event;
    }
    // Window coordinates to the window's pixels, then to the canvas's coordinates.
    float density = SDL_GetWindowPixelDensity(window);
    if (density <= 0.0f) {
        density = 1.0f;
    }
    const float left = g_view_left.load(std::memory_order_relaxed);
    const float top = g_view_top.load(std::memory_order_relaxed);
    const auto to_canvas = [&](float& x, float& y) {
        x = (x * density - left) / scale;
        y = (y * density - top) / scale;
    };
    copy = *event;
    switch (event->type) {
    case SDL_EVENT_MOUSE_MOTION:
        g_mouse_x.store(event->motion.x, std::memory_order_relaxed);
        g_mouse_y.store(event->motion.y, std::memory_order_relaxed);
        g_mouse_inside.store(true, std::memory_order_relaxed);
        to_canvas(copy.motion.x, copy.motion.y);
        return &copy;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        to_canvas(copy.button.x, copy.button.y);
        return &copy;
    case SDL_EVENT_MOUSE_WHEEL:
        to_canvas(copy.wheel.mouse_x, copy.wheel.mouse_y);
        return &copy;
    default:
        return event;
    }
}

bool ToCanvas(float& x, float& y) {
    const float scale = g_view_scale.load(std::memory_order_relaxed);
    if (scale <= 0.0f) {
        return false;
    }
    x = (x - g_view_left.load(std::memory_order_relaxed)) / scale;
    y = (y - g_view_top.load(std::memory_order_relaxed)) / scale;
    return true;
}

bool WarpBack() {
    if (!g_mouse_inside.load(std::memory_order_relaxed)) {
        return false;
    }
    SDL_Window* const window = SDL_GetWindowFromID(Window::Id());
    if (window == nullptr) {
        return false;
    }
    // The same position comes back as the same game window position, so the cursor stays idle.
    SDL_WarpMouseInWindow(window, g_mouse_x.load(std::memory_order_relaxed),
                          g_mouse_y.load(std::memory_order_relaxed));
    return true;
}

bool Start(const Device& device, Memory& memory) {
    g_device = &device;
    g_memory = &memory;
    for (u32 i = Scene::MaxImGuiTextures; i > 0; i--) {
        g_free_handles.push_back(Scene::ImGuiHandles + i - 1);
    }
    for (Slot& slot : g_slots) {
        slot.buffer = memory.CreateBuffer(SlotBytes, SlotUsage, Placement::Upload);
        if (slot.buffer.mapped == nullptr) {
            return false;
        }
    }
    return true;
}

void DeviceGone() {
    g_pipeline = {};
    g_resident.clear();
    g_retired.clear();
    g_free_handles.clear();
    g_slots = {};
}

bool Resize(vk::Format window_format, float hdr_white) {
    DestroyPipeline(*g_device, g_pipeline);
    g_hdr_white = hdr_white;
    const std::array sets{Textures::SetLayout()};
    g_pipeline = CreateGraphicsPipeline(
        *g_device, {
                       .vertex = IMGUI_RELAY_VERT,
                       .fragment = hdr_white > 0.0f ? std::span<const u32>{IMGUI_RELAY_HDR_FRAG}
                                                    : std::span<const u32>{IMGUI_RELAY_FRAG},
                       .color = window_format,
                       .blend = &Blend,
                       .push_constant_bytes = sizeof(Push),
                       .set_layouts = sets,
                   });
    return static_cast<bool>(g_pipeline.pipeline);
}

void Update(vk::CommandBuffer cmd, u64 frame, u64 completed) {
    std::erase_if(g_retired, [completed](Retired& retired) {
        if (retired.frame > completed) {
            return false;
        }
        g_memory->Destroy(retired.image);
        g_memory->Destroy(retired.buffer);
        if (retired.handle != 0) {
            g_free_handles.push_back(retired.handle);
        }
        return true;
    });
    g_slot = nullptr;
    {
        std::scoped_lock lock{g_mutex};
        if (g_fresh) {
            std::swap(g_latest, g_drawn);
            g_fresh = false;
        }
        g_retiring.swap(g_gone);
        for (const Command& command : g_drawn.commands) {
            const auto pixels = g_pixels.find(command.texture);
            if (pixels != g_pixels.end()) {
                Upload(cmd, frame, command.texture, pixels->second);
            }
        }
    }
    for (const u32 texture : g_retiring) {
        const auto it = g_resident.find(texture);
        if (it != g_resident.end()) {
            g_retired.push_back(
                {.frame = frame, .image = it->second.image, .handle = it->second.handle});
            g_resident.erase(it);
        }
    }
    g_retiring.clear();
    Slot& slot = g_slots[frame % Slots];
    if (g_drawn.commands.empty() || !g_pipeline.pipeline || slot.frame > completed) {
        return;
    }
    const u64 vertex_bytes = g_drawn.vertices.size() * sizeof(ImDrawVert);
    const u64 indices = Common::AlignUp(vertex_bytes, 16);
    const u64 bytes = indices + g_drawn.indices.size() * sizeof(ImDrawIdx);
    if (slot.buffer.size < bytes) {
        g_memory->Destroy(slot.buffer);
        slot.buffer = g_memory->CreateBuffer(std::bit_ceil(bytes), SlotUsage, Placement::Upload);
        if (slot.buffer.mapped == nullptr) {
            g_memory->Destroy(slot.buffer);
            return;
        }
    }
    std::memcpy(slot.buffer.mapped, g_drawn.vertices.data(), vertex_bytes);
    std::memcpy(slot.buffer.mapped + indices, g_drawn.indices.data(),
                g_drawn.indices.size() * sizeof(ImDrawIdx));
    slot.frame = frame;
    slot.indices = indices;
    g_slot = &slot;
    if (!g_logged_drawing) {
        LOG_INFO(Render_Vulkan, "GR2port: drawing ImGui's windows");
        g_logged_drawing = true;
    }
}

void Record(vk::CommandBuffer cmd, vk::Extent2D extent) {
    const Snapshot& drawn = g_drawn;
    if (drawn.size.x <= 0.0f || drawn.size.y <= 0.0f || extent.width == 0 || extent.height == 0) {
        return;
    }
    const float width = static_cast<float>(extent.width);
    const float height = static_cast<float>(extent.height);
    // ImGui's canvas scaled to fit the window, centred: a pixel is left + x * scale.
    const float scale = std::min(width / drawn.size.x, height / drawn.size.y);
    const float left = (width - drawn.size.x * scale) * 0.5f - drawn.position.x * scale;
    const float top = (height - drawn.size.y * scale) * 0.5f - drawn.position.y * scale;
    g_view_left.store(left, std::memory_order_relaxed);
    g_view_top.store(top, std::memory_order_relaxed);
    g_view_scale.store(scale, std::memory_order_relaxed);
    if (g_slot == nullptr) {
        return;
    }
    const auto& dl = g_device->dispatch;
    Push push{
        .vertices = g_slot->buffer.address,
        .scale = {2.0f * scale / width, 2.0f * scale / height},
        .translate = {2.0f * left / width - 1.0f, 2.0f * top / height - 1.0f},
        .white = g_hdr_white,
    };
    const vk::DescriptorSet set = Textures::Set();
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_pipeline.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_pipeline.layout, 0, set, {}, dl);
    cmd.bindIndexBuffer(g_slot->buffer.buffer, g_slot->indices, vk::IndexType::eUint32, dl);
    cmd.setViewport(0, vk::Viewport{.width = width, .height = height, .maxDepth = 1.0f}, dl);
    for (const Command& command : drawn.commands) {
        const auto resident = g_resident.find(command.texture);
        if (resident == g_resident.end() || !resident->second.ready) {
            continue;
        }
        const float x0 = std::clamp(std::floor(left + command.clip.x * scale), 0.0f, width);
        const float y0 = std::clamp(std::floor(top + command.clip.y * scale), 0.0f, height);
        const float x1 = std::clamp(std::ceil(left + command.clip.z * scale), 0.0f, width);
        const float y1 = std::clamp(std::ceil(top + command.clip.w * scale), 0.0f, height);
        if (x1 <= x0 || y1 <= y0) {
            continue;
        }
        const vk::Rect2D scissor{{static_cast<s32>(x0), static_cast<s32>(y0)},
                                 {static_cast<u32>(x1 - x0), static_cast<u32>(y1 - y0)}};
        push.texture = resident->second.handle;
        cmd.pushConstants(g_pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(push),
                          &push, dl);
        cmd.setScissor(0, scissor, dl);
        cmd.drawIndexed(command.index_count, 1, command.first_index,
                        static_cast<s32>(command.vertex_offset), 0, dl);
    }
}

#ifdef GR2_HORIZON_NATIVE
// 0=Off, 1=Simple, 2=Full, 3=Detailed
std::atomic<int> g_horizon_hud_mode{1};

constexpr size_t kFpsHistCap = 120;
float g_fps_hist[kFpsHistCap]{};
size_t g_fps_hist_head = 0;
size_t g_fps_hist_count = 0;

constexpr size_t kFtHistCap = 512;
float g_ft_hist[kFtHistCap]{};
size_t g_ft_hist_head = 0;
size_t g_ft_hist_count = 0;

void RecordHorizonFps(float fps) {
    g_fps_hist[g_fps_hist_head] = std::clamp(fps, 0.0f, 240.0f);
    g_fps_hist_head = (g_fps_hist_head + 1) % kFpsHistCap;
    if (g_fps_hist_count < kFpsHistCap) {
        ++g_fps_hist_count;
    }
}

void RecordHorizonFrameMs(float ms) {
    g_ft_hist[g_ft_hist_head] = std::clamp(ms, 0.1f, 500.0f);
    g_ft_hist_head = (g_ft_hist_head + 1) % kFtHistCap;
    if (g_ft_hist_count < kFtHistCap) {
        ++g_ft_hist_count;
    }
}

void ClearHorizonHud() {
    {
        std::scoped_lock lock{g_mutex};
        g_latest.vertices.clear();
        g_latest.indices.clear();
        g_latest.commands.clear();
        g_fresh = false;
    }
    g_drawn.vertices.clear();
    g_drawn.indices.clear();
    g_drawn.commands.clear();
    g_slot = nullptr;
}

extern "C" const char* gr2_wifi_debug_status(void) __attribute__((weak));
extern "C" const char* gr2_wifi_clocks_status(void) __attribute__((weak));
extern "C" const char* gr2_wifi_perf_status(void) __attribute__((weak));
extern "C" const char* gr2_wifi_cpu_perf_status(void) __attribute__((weak));

static const char* HudTexQualityText(u32 q, ImVec4& col) {
    if (q <= 2) {
        col = ImVec4(0.42f, 0.92f, 0.62f, 1.0f);
        return "4096px [HD]";
    }
    if (q == 3) {
        col = ImVec4(0.62f, 0.92f, 0.56f, 1.0f);
        return "2048px [High]";
    }
    if (q == 4) {
        col = ImVec4(0.88f, 0.90f, 0.45f, 1.0f);
        return "1024px [Med]";
    }
    if (q == 5) {
        col = ImVec4(0.98f, 0.72f, 0.34f, 1.0f);
        return "512px [Low!]";
    }
    if (q == 6) {
        col = ImVec4(0.98f, 0.52f, 0.32f, 1.0f);
        return "256px [VLow!]";
    }
    if (q == 7) {
        col = ImVec4(0.98f, 0.40f, 0.40f, 1.0f);
        return "128px [Min!]";
    }
    col = ImVec4(1.00f, 0.28f, 0.32f, 1.0f);
    return "64px [CRUSHED!]";
}

static const char* HudUpscalerLabel(u32 output_w, u32 output_h, u32 actual_render_w,
                                    u32 actual_render_h, int upscaler_int,
                                    int quality_int, bool aa) {
    static char buf[80];
    const auto u = static_cast<Gr2Port::Settings::Upscaler>(upscaler_int);
    const auto q_enum = static_cast<Gr2Port::Settings::UpscaleQuality>(quality_int);
    const char* up = aa ? "TAA" : "NoAA";
    switch (u) {
    case Gr2Port::Settings::Upscaler::Fsr1: up = "FSR1"; break;
    case Gr2Port::Settings::Upscaler::Nis: up = "NIS"; break;
    case Gr2Port::Settings::Upscaler::Sgsr2: up = "SGSR2-3P"; break;
    case Gr2Port::Settings::Upscaler::Sgsr2TwoPass: up = "SGSR2-2P"; break;
    case Gr2Port::Settings::Upscaler::Bilinear: up = "Bilinear"; break;
    case Gr2Port::Settings::Upscaler::Fsr3: up = "FSR3"; break;
    case Gr2Port::Settings::Upscaler::Fsr4: up = "FSR4"; break;
    case Gr2Port::Settings::Upscaler::Dlss: up = "DLSS"; break;
    case Gr2Port::Settings::Upscaler::Xess: up = "XeSS"; break;
    default: break;
    }
    const unsigned rw = actual_render_w > 0 ? actual_render_w : output_w;
    const unsigned rh = actual_render_h > 0 ? actual_render_h : output_h;
    if (u == Gr2Port::Settings::Upscaler::Off) {
        std::snprintf(buf, sizeof(buf), "%up %s", rh, up);
        return buf;
    }
    const char* q = "";
    switch (q_enum) {
    case Gr2Port::Settings::UpscaleQuality::Native: q = " Native"; break;
    case Gr2Port::Settings::UpscaleQuality::Scale83: q = " 83%"; break;
    case Gr2Port::Settings::UpscaleQuality::Scale75: q = " 75%"; break;
    case Gr2Port::Settings::UpscaleQuality::Quality: q = " Q"; break;
    case Gr2Port::Settings::UpscaleQuality::Balanced: q = " B"; break;
    case Gr2Port::Settings::UpscaleQuality::Performance: q = " P"; break;
    case Gr2Port::Settings::UpscaleQuality::UltraPerformance: q = " U"; break;
    default: break;
    }
    const bool spatial = (u == Gr2Port::Settings::Upscaler::Fsr1 ||
                          u == Gr2Port::Settings::Upscaler::Nis ||
                          u == Gr2Port::Settings::Upscaler::Bilinear);
    const char* aa_tag = (spatial && aa) ? "+TAA" : "";
    (void)rw;
    std::snprintf(buf, sizeof(buf), "%up->%up %s%s%s", rh, static_cast<unsigned>(output_h), up, q,
                  aa_tag);
    return buf;
}

struct SaveIconCacheEntry {
    bool loaded = false;
    bool ok = false;
    char dir[32]{};
    ImGui::Texture tex{};
};

static SaveIconCacheEntry g_save_icon_cache[16]{};
static bool g_save_fallback_loaded = false;
static bool g_save_fallback_ok = false;
static ImGui::Texture g_save_fallback_tex{};

static ImTextureID EnsureFallbackSaveIcon() {
    if (!g_save_fallback_loaded) {
        g_save_fallback_loaded = true;
        bool loaded_from_game = false;
        if (gr2_savedialog_read_icon != nullptr) {
            static std::vector<u8> icon_raw;
            icon_raw.resize(512u * 1024u);
            size_t got = 0;
            if (gr2_savedialog_read_icon(nullptr, icon_raw.data(), icon_raw.size(), &got) &&
                got > 0) {
                int w = 0, h = 0, comp = 0;
                stbi_uc* pixels = stbi_load_from_memory(icon_raw.data(), static_cast<int>(got), &w,
                                                        &h, &comp, 4);
                if (pixels != nullptr && w > 0 && h > 0) {
                    KeepPixels(&g_save_fallback_tex, pixels, static_cast<u32>(w),
                               static_cast<u32>(h));
                    stbi_image_free(pixels);
                    g_save_fallback_ok = true;
                    loaded_from_game = true;
                } else if (pixels != nullptr) {
                    stbi_image_free(pixels);
                }
            }
        }
        if (!loaded_from_game && !g_save_fallback_ok) {
            // Game /app0 may not be mounted on initial UI frame; provide a neutral non-copyrighted
            // fallback until game icon0.png becomes readable.
            constexpr u32 W = 128;
            constexpr u32 H = 128;
            std::vector<u8> proc(u64{W} * H * 4u);
            for (u32 y = 0; y < H; ++y) {
                for (u32 x = 0; x < W; ++x) {
                    const bool border = (x < 3 || x >= W - 3 || y < 3 || y >= H - 3);
                    const u8 r = border ? 110 : static_cast<u8>(26 + (y * 24) / H);
                    const u8 g = border ? 148 : static_cast<u8>(34 + (y * 36) / H);
                    const u8 b = border ? 200 : static_cast<u8>(52 + (y * 54) / H);
                    const u64 p = (u64{y} * W + x) * 4u;
                    proc[p + 0] = r;
                    proc[p + 1] = g;
                    proc[p + 2] = b;
                    proc[p + 3] = 255;
                }
            }
            KeepPixels(&g_save_fallback_tex, proc.data(), W, H);
            g_save_fallback_ok = true;
        }
    }
    return g_save_fallback_ok ? static_cast<ImTextureID>(&g_save_fallback_tex) : ImTextureID_Invalid;
}

static ImTextureID GetSaveSlotTexture(const char* dir_name, int slot_idx) {
    if (!dir_name || !dir_name[0] || slot_idx < 0 || slot_idx >= 16) {
        return EnsureFallbackSaveIcon();
    }
    SaveIconCacheEntry& entry = g_save_icon_cache[slot_idx];
    if (entry.loaded && std::strncmp(entry.dir, dir_name, sizeof(entry.dir)) == 0) {
        return entry.ok ? static_cast<ImTextureID>(&entry.tex) : EnsureFallbackSaveIcon();
    }
    entry.loaded = true;
    entry.ok = false;
    std::snprintf(entry.dir, sizeof(entry.dir), "%s", dir_name);
    if (gr2_savedialog_read_icon != nullptr) {
        static std::vector<u8> icon_raw;
        icon_raw.resize(512u * 1024u);
        size_t got = 0;
        if (gr2_savedialog_read_icon(dir_name, icon_raw.data(), icon_raw.size(), &got) && got > 0) {
            int w = 0, h = 0, comp = 0;
            stbi_uc* pixels = stbi_load_from_memory(icon_raw.data(), static_cast<int>(got), &w, &h,
                                                    &comp, 4);
            if (pixels != nullptr && w > 0 && h > 0) {
                KeepPixels(&entry.tex, pixels, static_cast<u32>(w), static_cast<u32>(h));
                stbi_image_free(pixels);
                entry.ok = true;
            } else if (pixels != nullptr) {
                stbi_image_free(pixels);
            }
        }
    }
    return entry.ok ? static_cast<ImTextureID>(&entry.tex) : EnsureFallbackSaveIcon();
}

static void ResetSaveIconCache() {
    g_save_fallback_loaded = false;
    for (auto& e : g_save_icon_cache) {
        e.loaded = false;
    }
}

static void FormatPs4DateTime(int64_t mtime, char* dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (mtime <= 0) return;
    const std::time_t t = static_cast<std::time_t>(mtime);
    std::tm tm_val{};
    if (localtime_r(&t, &tm_val) != nullptr) {
        std::snprintf(dst, cap, "%d/%d/%04d  %02d:%02d", tm_val.tm_mday, tm_val.tm_mon + 1,
                      tm_val.tm_year + 1900, tm_val.tm_hour, tm_val.tm_min);
    }
}

static void FormatSaveSize(uint64_t size_bytes, char* dst, size_t cap) {
    if (!dst || cap == 0) return;
    if (size_bytes >= (1024ULL * 1024ULL)) {
        std::snprintf(dst, cap, "%.2f MB",
                      static_cast<double>(size_bytes) / (1024.0 * 1024.0));
    } else if (size_bytes >= 1024ULL) {
        std::snprintf(dst, cap, "%.1f KB", static_cast<double>(size_bytes) / 1024.0);
    } else {
        std::snprintf(dst, cap, "%llu B", static_cast<unsigned long long>(size_bytes));
    }
}

static void DrawPs4ButtonBadge(ImDrawList* dl, ImVec2 center, float radius, int kind) {
    const float stroke = std::max(1.5f, radius * 0.16f);
    if (kind == 0) {
        // Cross (dark circle + blue-lavender X)
        dl->AddCircleFilled(center, radius, IM_COL32(20, 24, 34, 245), 28);
        dl->AddCircle(center, radius, IM_COL32(124, 152, 248, 225), 28, std::max(1.2f, stroke * 0.85f));
        const float d = radius * 0.44f;
        const ImU32 xcol = IM_COL32(138, 168, 255, 255);
        dl->AddLine(ImVec2(center.x - d, center.y - d), ImVec2(center.x + d, center.y + d), xcol,
                    stroke);
        dl->AddLine(ImVec2(center.x + d, center.y - d), ImVec2(center.x - d, center.y + d), xcol,
                    stroke);
    } else {
        // Circle (dark circle + coral-red O)
        dl->AddCircleFilled(center, radius, IM_COL32(28, 20, 22, 245), 28);
        dl->AddCircle(center, radius, IM_COL32(236, 114, 92, 225), 28, std::max(1.2f, stroke * 0.85f));
        dl->AddCircle(center, radius * 0.48f, IM_COL32(246, 126, 102, 255), 24, stroke);
    }
}

static void DrawKvRow(float row_w, const char* label, const ImVec4& label_col,
                      const char* val_str, const ImVec4& val_col) {
    const float x0 = ImGui::GetCursorPosX();
    const float y0 = ImGui::GetCursorPosY();
    const float lw = ImGui::CalcTextSize(label).x;
    const float vw = ImGui::CalcTextSize(val_str).x;
    ImGui::TextColored(label_col, "%s", label);
    ImGui::SetCursorPos(ImVec2(std::max(x0 + lw + 10.0f, x0 + row_w - vw), y0));
    ImGui::TextColored(val_col, "%s", val_str);
}

static void DrawBarMetricRow(float row_w, const char* label, const ImVec4& col,
                             const char* val_str, double frac, ImU32 bar_col) {
    DrawKvRow(row_w, label, col, val_str, ImVec4(0.92f, 0.94f, 0.97f, 1.0f));
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float fill_w = static_cast<float>(std::clamp(frac, 0.0, 1.0)) * row_w;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(pos.x, pos.y - 1.0f), ImVec2(pos.x + row_w, pos.y + 1.0f),
                      IM_COL32(60, 66, 78, 120));
    if (fill_w > 1.0f) {
        dl->AddRectFilled(ImVec2(pos.x, pos.y - 1.0f), ImVec2(pos.x + fill_w, pos.y + 1.0f),
                          bar_col);
    }
    ImGui::Dummy(ImVec2(row_w, 2.5f));
}

void RenderHorizonHud(const HorizonHudInfo& info) {
    if (info.swapchain_w == 0 || info.swapchain_h == 0) {
        return;
    }
    static ImGuiContext* g_hud_ctx = nullptr;
    static bool g_hud_using_ttf = false;
    static ImFont* g_hud_font_small = nullptr;
    static ImFont* g_hud_font_hero = nullptr;
    static ImFont* g_menu_font = nullptr;
    static ImFont* g_ps4_sub_font = nullptr;
    static ImFont* g_ps4_body_font = nullptr;
    static ImFont* g_ps4_title_font = nullptr;
    static bool g_has_nintendo_ext_font = false;
    static bool g_prev_dialog_open = false;
    if (info.dialog_open && !g_prev_dialog_open) {
        ResetSaveIconCache();
    }
    g_prev_dialog_open = info.dialog_open;

    if (g_hud_ctx == nullptr) {
        g_hud_ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(g_hud_ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        const void* std_font = nullptr;
        size_t std_size = 0;
        if (gr2_horizon_get_shared_font(0, &std_font, &std_size) && std_font != nullptr &&
            std_size > 0) {
            auto add_merged = [&](float sz, bool merge_cjk) -> ImFont* {
                ImFontConfig cfg;
                cfg.FontDataOwnedByAtlas = false;
                ImFont* f = io.Fonts->AddFontFromMemoryTTF(const_cast<void*>(std_font),
                                                           static_cast<int>(std_size), sz, &cfg);
                if (merge_cjk && f != nullptr) {
                    for (int extra_type : {5, 1, 3}) {
                        const void* fdata = nullptr;
                        size_t fsize = 0;
                        if (gr2_horizon_get_shared_font(extra_type, &fdata, &fsize) &&
                            fdata != nullptr && fsize > 0) {
                            if (extra_type == 5) {
                                g_has_nintendo_ext_font = true;
                            }
                            ImFontConfig merge_cfg;
                            merge_cfg.FontDataOwnedByAtlas = false;
                            merge_cfg.MergeMode = true;
                            io.Fonts->AddFontFromMemoryTTF(const_cast<void*>(fdata),
                                                           static_cast<int>(fsize), sz, &merge_cfg);
                        }
                    }
                }
                return f;
            };
            g_hud_font_small = add_merged(15.5f, false);
            g_hud_font_hero = add_merged(32.0f, false);
            g_menu_font = add_merged(20.0f, true);
            g_ps4_sub_font = add_merged(26.0f, true);
            g_ps4_body_font = add_merged(34.0f, true);
            g_ps4_title_font = add_merged(62.0f, true);
            io.FontDefault = g_hud_font_small;
            g_hud_using_ttf = (g_hud_font_small != nullptr);
        } else {
            io.Fonts->AddFontDefault();
            g_hud_font_small = nullptr;
            g_hud_font_hero = nullptr;
            g_menu_font = nullptr;
            g_ps4_sub_font = nullptr;
            g_ps4_body_font = nullptr;
            g_ps4_title_font = nullptr;
            g_hud_using_ttf = false;
        }
        ImGui::StyleColorsDark();
    }
    ImGui::SetCurrentContext(g_hud_ctx);
    ImGuiIO& io = ImGui::GetIO();
    const float win_w = static_cast<float>(info.swapchain_w);
    const float win_h = static_cast<float>(info.swapchain_h);
    const float s1080 = std::max(0.55f, win_h / 1080.0f);
    const float hud_scale =
        g_hud_using_ttf ? (info.swapchain_h >= 1000 ? 1.0f : 0.90f)
                        : (info.swapchain_h >= 1000 ? 1.25f : 1.05f);
    const float menu_scale =
        g_hud_using_ttf ? (info.swapchain_h >= 1000 ? 1.0f : 0.90f)
                        : (info.swapchain_h >= 1000 ? 1.5f : 1.25f);
    io.DisplaySize = ImVec2(win_w, win_h);
    io.DeltaTime = std::clamp(static_cast<float>(info.frame_ms * 0.001), 0.001f, 0.25f);
    ImGui::NewFrame();

    constexpr ImGuiWindowFlags hud_flags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove;

    if (info.hud_mode > 0) {
        const float card_w = info.swapchain_h >= 1000 ? 356.0f : 316.0f;
        const float hud_x = (gr2_horizon_hud_position() == 1)
                                ? std::max(14.0f, win_w - card_w - 14.0f)
                                : 14.0f;
        ImGui::SetNextWindowPos(ImVec2(hud_x, 14.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(card_w, 0.0f), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.055f, 0.068f, 0.098f, 0.68f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.76f, 0.85f, 1.0f, 0.18f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 11.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 9.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 3.0f));
        if (ImGui::Begin("##GR2HorizonHud", nullptr, hud_flags)) {
            if (g_hud_font_small != nullptr) {
                ImGui::PushFont(g_hud_font_small);
            }
            ImGui::SetWindowFontScale(hud_scale);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 win_pos = ImGui::GetWindowPos();
            const ImVec2 win_sz = ImGui::GetWindowSize();
            dl->AddLine(ImVec2(win_pos.x + 12.0f, win_pos.y + 1.0f),
                        ImVec2(win_pos.x + win_sz.x - 12.0f, win_pos.y + 1.0f),
                        IM_COL32(255, 255, 255, 42), 1.0f);

            const float row_w = ImGui::GetContentRegionAvail().x;
            const ImVec4 c_muted(0.68f, 0.74f, 0.84f, 0.92f);
            const ImVec4 c_bright(0.96f, 0.98f, 1.0f, 1.0f);

            const double cap_ms =
                info.fps_cap > 0 ? (1000.0 / static_cast<double>(info.fps_cap)) : 0.0;
            const char* bound_str = "CPU";
            ImU32 bound_bg = IM_COL32(245, 165, 65, 48);
            ImVec4 bound_col(1.0f, 0.74f, 0.38f, 1.0f);
            if (info.fps_cap > 0 && info.frame_ms >= cap_ms - 1.5 &&
                info.gpu_ms < cap_ms - 2.0 && info.render_ms < cap_ms - 2.0) {
                bound_str = "CAP";
                bound_bg = IM_COL32(72, 214, 138, 45);
                bound_col = ImVec4(0.42f, 0.94f, 0.64f, 1.0f);
            } else if (info.gpu_ms >= info.frame_ms * 0.80 || info.wait_ms >= 3.0) {
                bound_str = "GPU";
                bound_bg = IM_COL32(240, 120, 200, 48);
                bound_col = ImVec4(0.98f, 0.58f, 0.84f, 1.0f);
            } else if (info.render_ms >= info.frame_ms * 0.65) {
                bound_str = "RDR";
                bound_bg = IM_COL32(95, 200, 255, 45);
                bound_col = ImVec4(0.48f, 0.88f, 1.0f, 1.0f);
            }

            // Power state badge text + color.
            char pwr_badge[20];
            ImU32 pwr_bg = IM_COL32(72, 205, 132, 52);
            ImU32 pwr_txt = IM_COL32(138, 248, 184, 255);
            if (info.power_state == 2) {
                std::snprintf(pwr_badge, sizeof(pwr_badge), "DOCK");
                pwr_bg = IM_COL32(138, 132, 255, 58);
                pwr_txt = IM_COL32(194, 190, 255, 255);
            } else if (info.power_state == 1) {
                std::snprintf(pwr_badge, sizeof(pwr_badge), "AC %u%%",
                              static_cast<unsigned>(info.battery_pct));
                pwr_bg = IM_COL32(72, 200, 250, 56);
                pwr_txt = IM_COL32(142, 232, 255, 255);
            } else {
                std::snprintf(pwr_badge, sizeof(pwr_badge), "BAT %u%%",
                              static_cast<unsigned>(info.battery_pct));
                if (info.battery_pct <= 25u) {
                    pwr_bg = IM_COL32(242, 108, 92, 62);
                    pwr_txt = IM_COL32(255, 168, 152, 255);
                }
            }

            // Modern Hero row: large FPS left + bottleneck badge, ms + power pill right.
            const float hero_x = ImGui::GetCursorPosX();
            const float hero_y = ImGui::GetCursorPosY();
            if (g_hud_font_hero != nullptr) {
                ImGui::PushFont(g_hud_font_hero);
            } else {
                ImGui::SetWindowFontScale(hud_scale * 1.8f);
            }
            char fps_big[16];
            std::snprintf(fps_big, sizeof(fps_big), "%.0f", std::max(0.0, info.fps));
            const ImVec2 fps_sz = ImGui::CalcTextSize(fps_big);
            ImGui::TextColored(c_bright, "%s", fps_big);
            if (g_hud_font_hero != nullptr) {
                ImGui::PopFont();
            } else {
                ImGui::SetWindowFontScale(hud_scale);
            }
            const float small_line_h = ImGui::GetTextLineHeight();
            const float baseline_y = hero_y + std::max(0.0f, fps_sz.y - small_line_h - 3.0f);
            ImGui::SetCursorPos(ImVec2(hero_x + fps_sz.x + 5.0f, baseline_y));
            ImGui::TextColored(c_muted, "fps");

            const float fps_unit_w = ImGui::CalcTextSize("fps").x;
            const ImVec2 badge_p = ImGui::GetCursorScreenPos();
            const ImVec2 b_sz = ImGui::CalcTextSize(bound_str);
            const ImVec2 b_min(win_pos.x + hero_x + fps_sz.x + fps_unit_w + 12.0f,
                               win_pos.y + baseline_y - 1.0f);
            const ImVec2 b_max(b_min.x + b_sz.x + 10.0f, b_min.y + small_line_h + 2.0f);
            (void)badge_p;
            dl->AddRectFilled(b_min, b_max, bound_bg, 5.0f);
            dl->AddText(ImVec2(b_min.x + 5.0f, b_min.y + 1.0f),
                        ImGui::ColorConvertFloat4ToU32(bound_col), bound_str);

            // Power badge far right + frame ms just left of power badge.
            const ImVec2 pwr_sz = ImGui::CalcTextSize(pwr_badge);
            const float pwr_pill_w = pwr_sz.x + 12.0f;
            const ImVec2 pwr_min(win_pos.x + hero_x + row_w - pwr_pill_w,
                                 win_pos.y + baseline_y - 1.0f);
            const ImVec2 pwr_max(win_pos.x + hero_x + row_w,
                                 pwr_min.y + small_line_h + 2.0f);
            dl->AddRectFilled(pwr_min, pwr_max, pwr_bg, 5.0f);
            dl->AddText(ImVec2(pwr_min.x + 6.0f, pwr_min.y + 1.0f), pwr_txt, pwr_badge);

            char ms_str[24];
            std::snprintf(ms_str, sizeof(ms_str), "%.1fms", info.frame_ms);
            const float ms_w = ImGui::CalcTextSize(ms_str).x;
            ImGui::SetCursorPos(
                ImVec2(std::max(hero_x + fps_sz.x + 68.0f, hero_x + row_w - pwr_pill_w - ms_w - 8.0f),
                       baseline_y));
            ImGui::TextColored(c_bright, "%s", ms_str);
            ImGui::SetCursorPos(ImVec2(hero_x, hero_y + fps_sz.y + 3.0f));

            // Translucent frame-time bar chart.
            const float graph_h =
                (info.hud_mode == 1) ? (info.swapchain_h >= 1000 ? 24.0f : 19.0f)
                                     : (info.swapchain_h >= 1000 ? 34.0f : 27.0f);
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            const ImVec2 p1(p0.x + row_w, p0.y + graph_h);
            ImGui::Dummy(ImVec2(row_w, graph_h));
            dl->AddRectFilled(p0, p1, IM_COL32(10, 14, 24, 110), 6.0f);
            dl->AddRect(p0, p1, IM_COL32(180, 200, 235, 28), 6.0f);
            const float max_bar_ms = 50.0f;
            for (float ref_ms : {16.67f, 33.33f}) {
                const float ref_y = p1.y - (ref_ms / max_bar_ms) * (graph_h - 4.0f);
                dl->AddLine(ImVec2(p0.x + 2.0f, ref_y), ImVec2(p1.x - 2.0f, ref_y),
                            IM_COL32(160, 180, 215, 46), 1.0f);
            }
            if (g_ft_hist_count > 0) {
                const size_t bars = std::min(kFpsHistCap, g_ft_hist_count);
                const size_t start_idx = (g_ft_hist_head + kFtHistCap - bars) % kFtHistCap;
                const float inner_w = row_w - 4.0f;
                const float slot_w = inner_w / static_cast<float>(kFpsHistCap);
                const float bar_w = std::max(1.0f, slot_w - 0.8f);
                for (size_t i = 0; i < bars; ++i) {
                    const float ms = g_ft_hist[(start_idx + i) % kFtHistCap];
                    const float norm = std::clamp(ms / max_bar_ms, 0.06f, 1.0f);
                    const float x = p0.x + 2.0f + static_cast<float>(kFpsHistCap - bars + i) * slot_w;
                    const float y = p1.y - 2.0f - norm * (graph_h - 4.0f);
                    ImU32 bcol = IM_COL32(124, 186, 255, 225);
                    if (ms >= 38.0f) bcol = IM_COL32(246, 114, 118, 240);
                    else if (ms >= 24.0f) bcol = IM_COL32(248, 188, 78, 240);
                    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + bar_w, p1.y - 2.0f), bcol, 1.0f);
                }
            }

            if (info.hud_mode >= 2 && g_ft_hist_count > 4) {
                std::array<float, kFtHistCap> sorted{};
                const size_t n = g_ft_hist_count;
                const size_t s0 = (g_ft_hist_head + kFtHistCap - n) % kFtHistCap;
                for (size_t i = 0; i < n; ++i) {
                    sorted[i] = g_ft_hist[(s0 + i) % kFtHistCap];
                }
                std::sort(sorted.begin(), sorted.begin() + n);
                const float ms_1 = sorted[std::min(n - 1, (n * 99) / 100)];
                const float ms_01 = sorted[std::min(n - 1, (n * 999) / 1000)];
                const float ms_max = sorted[n - 1];
                auto draw_pct = [&](const char* lbl, float ms_v) {
                    char rhs[36];
                    const float f_v = 1000.0f / std::max(0.1f, ms_v);
                    std::snprintf(rhs, sizeof(rhs), "%3.0f fps  %5.1f ms", f_v, ms_v);
                    DrawKvRow(row_w, lbl, c_muted, rhs, c_bright);
                };
                draw_pct("1% low", ms_1);
                draw_pct("0.1% low", ms_01);
                draw_pct("longest", ms_max);
            }

            // Live Actual vs Cap clocks + Temp (highlights when OS/unplug clamps clocks below cap!).
            const ImVec4 c_clk_ok(0.96f, 0.90f, 0.58f, 1.0f);
            const ImVec4 c_clk_clamp(1.0f, 0.62f, 0.24f, 1.0f);
            const ImVec4 c_clk_throt(1.0f, 0.34f, 0.34f, 1.0f);

            const bool cpu_clamped = (info.cpu_cap_mhz > 0 && info.cpu_mhz > 0 &&
                                      info.cpu_mhz + 40u < info.cpu_cap_mhz);
            char cpu_val[48];
            if (info.cpu_cap_mhz == 0) {
                std::snprintf(cpu_val, sizeof(cpu_val), "%u (Auto) | EMC %u",
                              static_cast<unsigned>(info.cpu_mhz),
                              static_cast<unsigned>(info.emc_mhz));
            } else {
                std::snprintf(cpu_val, sizeof(cpu_val), "%u/%u%s | EMC %u",
                              static_cast<unsigned>(info.cpu_mhz),
                              static_cast<unsigned>(info.cpu_cap_mhz),
                              cpu_clamped ? "!" : "",
                              static_cast<unsigned>(info.emc_mhz));
            }
            DrawKvRow(row_w, "CPU / EMC", c_muted, cpu_val,
                      info.thermal_throttled ? c_clk_throt : (cpu_clamped ? c_clk_clamp : c_clk_ok));

            const bool gpu_clamped = (info.gpu_cap_mhz > 0 && info.gpu_mhz > 0 &&
                                      info.gpu_mhz + 40u < info.gpu_cap_mhz);
            char gpu_val[48];
            if (info.gpu_cap_mhz == 0) {
                std::snprintf(gpu_val, sizeof(gpu_val), "%u (Auto) | %.1fC",
                              static_cast<unsigned>(info.gpu_mhz), info.soc_temp_c);
            } else {
                std::snprintf(gpu_val, sizeof(gpu_val), "%u/%u%s | %.1fC%s",
                              static_cast<unsigned>(info.gpu_mhz),
                              static_cast<unsigned>(info.gpu_cap_mhz),
                              gpu_clamped ? "!" : "",
                              info.soc_temp_c, info.thermal_throttled ? " HOT!" : "");
            }
            DrawKvRow(row_w, "GPU / SoC", c_muted, gpu_val,
                      info.thermal_throttled ? c_clk_throt : (gpu_clamped ? c_clk_clamp : c_clk_ok));

            char mode_val[76];
            const char* mode_lbl = HudUpscalerLabel(
                info.swapchain_w, info.swapchain_h, info.render_w, info.render_h,
                info.upscaler, info.upscale_quality, info.antialiasing);
            if (info.fps_cap == 0) {
                std::snprintf(mode_val, sizeof(mode_val), "%s | Uncap", mode_lbl);
            } else {
                std::snprintf(mode_val, sizeof(mode_val), "%s | %u", mode_lbl,
                              static_cast<unsigned>(info.fps_cap));
            }
            const ImVec4 mode_col = ImVec4(0.70f, 0.94f, 0.80f, 1.0f);
            DrawKvRow(row_w, "Res", c_muted, mode_val, mode_col);

            ImVec4 tex_col;
            const char* tex_desc = HudTexQualityText(info.tex_quality, tex_col);
            char tex_val[48];
            std::snprintf(tex_val, sizeof(tex_val), "%s (Q%u, %lluMB)", tex_desc,
                          static_cast<unsigned>(info.tex_quality),
                          static_cast<unsigned long long>(info.vram_tex_mb));
            DrawKvRow(row_w, "Tex", c_muted, tex_val, tex_col);

            if (info.hud_mode == 1) {
                ImGui::TextColored(c_muted, "- & +: Details   - & A: Menu");
            } else {
                char gpu_pipe_val[48];
                std::snprintf(gpu_pipe_val, sizeof(gpu_pipe_val), "GPU %.1f | Rdr %.1f | Cap %.1fms",
                              info.gpu_ms, info.render_ms, info.capture_ms);
                DrawKvRow(row_w, "Pipe", c_muted, gpu_pipe_val, c_bright);

                char ram_val[32];
                std::snprintf(ram_val, sizeof(ram_val), "%.2f / %.2f GB",
                              static_cast<double>(info.ram_used_mb) / 1024.0,
                              static_cast<double>(info.ram_total_mb) / 1024.0);
                DrawKvRow(row_w, "RAM", c_muted, ram_val, c_bright);

                char vram_val[40];
                std::snprintf(vram_val, sizeof(vram_val), "%.2f / %.2f / %.2f GB",
                              static_cast<double>(info.vram_own_mb) / 1024.0,
                              static_cast<double>(info.vram_proc_mb) / 1024.0,
                              static_cast<double>(info.vram_budget_mb) / 1024.0);
                DrawKvRow(row_w, "VRAM", c_muted, vram_val, c_bright);

                const double denom =
                    static_cast<double>(std::max<u64>(1, info.vram_budget_mb));
                const u64 accounted_mb = info.vram_tex_mb + info.vram_mesh_mb + info.vram_idx_mb;
                const u64 targets_mb =
                    info.vram_own_mb > accounted_mb ? (info.vram_own_mb - accounted_mb) : 0;
                const u64 driver_mb = info.vram_proc_mb > info.vram_own_mb
                                          ? (info.vram_proc_mb - info.vram_own_mb)
                                          : 0;
                const ImVec2 sp0 = ImGui::GetCursorScreenPos();
                const float bar_h = 5.0f;
                ImGui::Dummy(ImVec2(row_w, bar_h + 2.0f));
                dl->AddRectFilled(sp0, ImVec2(sp0.x + row_w, sp0.y + bar_h),
                                  IM_COL32(45, 50, 60, 175), 2.5f);
                float sx = sp0.x;
                auto push_seg = [&](u64 mb, ImU32 col) {
                    const float w =
                        static_cast<float>(std::clamp(static_cast<double>(mb) / denom, 0.0, 1.0)) *
                        row_w;
                    if (w >= 1.0f && sx < sp0.x + row_w) {
                        const float x2 = std::min(sp0.x + row_w, sx + w);
                        dl->AddRectFilled(ImVec2(sx, sp0.y), ImVec2(x2, sp0.y + bar_h), col);
                        sx = x2;
                    }
                };
                push_seg(info.vram_tex_mb, IM_COL32(105, 165, 255, 245));
                push_seg(info.vram_mesh_mb, IM_COL32(178, 130, 255, 245));
                push_seg(info.vram_idx_mb, IM_COL32(242, 162, 85, 245));
                push_seg(targets_mb, IM_COL32(108, 212, 148, 245));
                push_seg(driver_mb, IM_COL32(235, 118, 148, 245));

                if (info.hud_mode == 2) {
                    ImGui::TextColored(c_muted, "- & +: Breakdown   - & A: Menu");
                } else {
                    const u64 vram_free_mb = info.vram_budget_mb > info.vram_proc_mb
                                                 ? (info.vram_budget_mb - info.vram_proc_mb)
                                                 : 0;
                    char vbuf[40];
                    char tlabel[32];
                    std::snprintf(tlabel, sizeof(tlabel), "streamed tex (Q%u)",
                                  static_cast<unsigned>(info.tex_quality));
                    std::snprintf(vbuf, sizeof(vbuf), "%llu MB",
                                  static_cast<unsigned long long>(info.vram_tex_mb));
                    DrawBarMetricRow(row_w, tlabel, ImVec4(0.45f, 0.72f, 1.0f, 1.0f), vbuf,
                                     static_cast<double>(info.vram_tex_mb) / denom,
                                     IM_COL32(105, 165, 255, 245));

                    std::snprintf(vbuf, sizeof(vbuf), "%llu MB",
                                  static_cast<unsigned long long>(info.vram_mesh_mb));
                    DrawBarMetricRow(row_w, "geometry meshes", ImVec4(0.75f, 0.56f, 1.0f, 1.0f),
                                     vbuf, static_cast<double>(info.vram_mesh_mb) / denom,
                                     IM_COL32(178, 130, 255, 245));

                    std::snprintf(vbuf, sizeof(vbuf), "%llu MB",
                                  static_cast<unsigned long long>(info.vram_idx_mb));
                    DrawBarMetricRow(row_w, "shared index pool", ImVec4(0.95f, 0.66f, 0.36f, 1.0f),
                                     vbuf, static_cast<double>(info.vram_idx_mb) / denom,
                                     IM_COL32(242, 162, 85, 245));

                    std::snprintf(vbuf, sizeof(vbuf), "%llu MB",
                                  static_cast<unsigned long long>(targets_mb));
                    DrawBarMetricRow(row_w, "render targets", ImVec4(0.46f, 0.86f, 0.62f, 1.0f),
                                     vbuf, static_cast<double>(targets_mb) / denom,
                                     IM_COL32(108, 212, 148, 245));

                    std::snprintf(vbuf, sizeof(vbuf), "%llu MB",
                                  static_cast<unsigned long long>(driver_mb));
                    DrawBarMetricRow(row_w, "driver / shared", ImVec4(0.94f, 0.50f, 0.62f, 1.0f),
                                     vbuf, static_cast<double>(driver_mb) / denom,
                                     IM_COL32(235, 118, 148, 245));

                    std::snprintf(vbuf, sizeof(vbuf), "%llu MB",
                                  static_cast<unsigned long long>(vram_free_mb));
                    DrawBarMetricRow(row_w, "vram headroom", c_muted, vbuf,
                                     static_cast<double>(vram_free_mb) / denom,
                                     IM_COL32(140, 150, 168, 200));

                    const double gpu_denom = std::max(1.0, info.gpu_ms);
                    std::snprintf(vbuf, sizeof(vbuf), "%.2f ms", info.gpu_shadows_ms);
                    DrawBarMetricRow(row_w, "gpu shadows/skin", ImVec4(0.94f, 0.82f, 0.45f, 1.0f),
                                     vbuf, info.gpu_shadows_ms / gpu_denom,
                                     IM_COL32(240, 208, 115, 245));

                    std::snprintf(vbuf, sizeof(vbuf), "%.2f ms", info.gpu_world_ms);
                    DrawBarMetricRow(row_w, "gpu world/surf", ImVec4(0.48f, 0.84f, 0.96f, 1.0f),
                                     vbuf, info.gpu_world_ms / gpu_denom,
                                     IM_COL32(122, 214, 245, 245));

                    std::snprintf(vbuf, sizeof(vbuf), "%.2f ms", info.gpu_light_ms);
                    DrawBarMetricRow(row_w, "gpu light/fwd", ImVec4(0.98f, 0.60f, 0.46f, 1.0f),
                                     vbuf, info.gpu_light_ms / gpu_denom,
                                     IM_COL32(250, 152, 118, 245));

                    std::snprintf(vbuf, sizeof(vbuf), "%.2f ms", info.gpu_post_ms);
                    DrawBarMetricRow(row_w, "gpu post/upscale", ImVec4(0.68f, 0.88f, 0.52f, 1.0f),
                                     vbuf, info.gpu_post_ms / gpu_denom,
                                     IM_COL32(174, 224, 132, 245));

                    std::snprintf(vbuf, sizeof(vbuf), "%.1f MB/s (hit %.0f%%)", info.sd_mbps,
                                  info.sd_hit_pct);
                    DrawKvRow(row_w, "SD stream", c_muted, vbuf,
                              ImVec4(0.62f, 0.88f, 0.98f, 1.0f));

                    std::snprintf(vbuf, sizeof(vbuf), "3D:%u UI:%u | %u/%u", info.scene_draws,
                                  info.ui_draws, static_cast<unsigned>(info.mesh_count),
                                  static_cast<unsigned>(info.tex_count));
                    DrawKvRow(row_w, "draws / res", c_muted, vbuf, c_muted);
                }
            }
            if (g_hud_font_small != nullptr) {
                ImGui::PopFont();
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(4);
        ImGui::PopStyleColor(2);
    }

    if (info.dialog_open && gr2_savedialog_get_snapshot != nullptr) {
        Gr2SaveDialogSnap snap{};
        if (gr2_savedialog_get_snapshot(&snap) && snap.open) {
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(win_w, win_h), ImGuiCond_Always);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            if (ImGui::Begin("##GR2SaveDataDialog", nullptr,
                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs |
                                 ImGuiWindowFlags_NoScrollbar)) {
                ImDrawList* dl = ImGui::GetWindowDrawList();
                const float header_h = 135.0f * s1080;
                const float footer_y = 945.0f * s1080;
                const ImU32 line_col = IM_COL32(62, 64, 70, 255);

                // Top header title & hairline divider.
                ImFont* title_font =
                    g_ps4_title_font ? g_ps4_title_font : (g_menu_font ? g_menu_font : ImGui::GetFont());
                const float title_sz = 62.0f * s1080;
                const char* heading = snap.heading[0] ? snap.heading : "Save Data";
                dl->AddText(title_font, title_sz,
                            ImVec2(110.0f * s1080, header_h - title_sz - 12.0f * s1080),
                            IM_COL32(246, 248, 252, 255), heading);
                dl->AddLine(ImVec2(0.0f, header_h), ImVec2(win_w, header_h), line_col, 1.0f);

                // Bottom hairline divider & pure PS4 footer icons/labels.
                dl->AddLine(ImVec2(0.0f, footer_y), ImVec2(win_w, footer_y), line_col, 1.0f);
                ImFont* body_font =
                    g_ps4_body_font ? g_ps4_body_font : (g_menu_font ? g_menu_font : ImGui::GetFont());
                ImFont* sub_font = g_ps4_sub_font ? g_ps4_sub_font : body_font;
                const float body_sz = 34.0f * s1080;
                const float sub_sz = 26.0f * s1080;
                const float msg_sz = 36.0f * s1080;
                const float footer_sz = 28.0f * s1080;

                if (snap.mode != 0) {
                    const float badge_r = 14.0f * s1080;
                    const float fy = footer_y + 28.0f * s1080;
                    float fx = 124.0f * s1080;
                    DrawPs4ButtonBadge(dl, ImVec2(fx, fy), badge_r, 0);
                    fx += badge_r + 12.0f * s1080;
                    const char* enter_lbl = "Enter";
                    dl->AddText(sub_font, footer_sz, ImVec2(fx, fy - footer_sz * 0.50f),
                                IM_COL32(226, 230, 238, 255), enter_lbl);
                    fx += (sub_font ? sub_font->CalcTextSizeA(footer_sz, FLT_MAX, 0.0f, enter_lbl).x
                                    : 82.0f * s1080) +
                          48.0f * s1080;
                    if (snap.allow_back) {
                        DrawPs4ButtonBadge(dl, ImVec2(fx, fy), badge_r, 1);
                        fx += badge_r + 12.0f * s1080;
                        const char* back_lbl = "Back";
                        dl->AddText(sub_font, footer_sz, ImVec2(fx, fy - footer_sz * 0.50f),
                                    IM_COL32(226, 230, 238, 255), back_lbl);
                    }
                }

                if (snap.mode == 0) {
                    // Seamless black PS4 transition frame between dialog pages.
                } else if (snap.mode == 1) {
                    const float list_w = std::min(1366.0f * s1080, win_w - 120.0f * s1080);
                    const float list_x = (win_w - list_w) * 0.5f;
                    const float row_h = 148.0f * s1080;
                    const int vis_rows = 5;
                    const float list_h = static_cast<float>(vis_rows) * row_h;
                    const float list_top = header_h + ((footer_y - header_h) - list_h) * 0.5f;
                    const float list_bottom = list_top + list_h;
                    const float thumb_w = 228.0f * s1080;
                    const float thumb_h = 128.0f * s1080;

                    if (snap.item_count <= 0) {
                        const char* empty_msg =
                            snap.message[0] ? snap.message : "No saved data available.";
                        const ImVec2 msz =
                            body_font->CalcTextSizeA(msg_sz, win_w * 0.72f, 0.0f, empty_msg);
                        dl->AddText(body_font, msg_sz,
                                    ImVec2((win_w - msz.x) * 0.5f,
                                           header_h + (footer_y - header_h - msz.y) * 0.5f),
                                    IM_COL32(236, 240, 246, 255), empty_msg, nullptr,
                                    win_w * 0.72f);
                    } else {
                        static int s_scroll_top = 0;
                        const int sel_idx = std::clamp(snap.selected, 0, snap.item_count - 1);
                        if (sel_idx < s_scroll_top) {
                            s_scroll_top = sel_idx;
                        } else if (sel_idx >= s_scroll_top + vis_rows) {
                            s_scroll_top = sel_idx - vis_rows + 1;
                        }
                        if (s_scroll_top + vis_rows > snap.item_count) {
                            s_scroll_top = std::max(0, snap.item_count - vis_rows);
                        }

                        dl->PushClipRect(ImVec2(list_x - 8.0f * s1080, list_top - 6.0f * s1080),
                                         ImVec2(list_x + list_w + 8.0f * s1080,
                                                list_bottom + 6.0f * s1080),
                                         true);
                        for (int i = s_scroll_top;
                             i < snap.item_count && i < s_scroll_top + vis_rows; ++i) {
                            const Gr2SaveDialogItemSnap& it = snap.items[i];
                            const bool sel = (i == sel_idx);
                            const float ry0 = list_top + static_cast<float>(i - s_scroll_top) * row_h;
                            const float ry1 = ry0 + row_h;
                            const float thumb_x0 = list_x + 15.0f * s1080;
                            const float thumb_y0 = ry0 + (row_h - thumb_h) * 0.5f;
                            const float thumb_x1 = thumb_x0 + thumb_w;
                            const float thumb_y1 = thumb_y0 + thumb_h;
                            const float tx = thumb_x1 + 24.0f * s1080;

                            if (it.is_new) {
                                dl->AddRectFilled(ImVec2(thumb_x0, thumb_y0),
                                                  ImVec2(thumb_x1, thumb_y1),
                                                  IM_COL32(58, 60, 66, 255));
                                const float cx = (thumb_x0 + thumb_x1) * 0.5f;
                                const float cy = (thumb_y0 + thumb_y1) * 0.5f;
                                const float arm = 29.0f * s1080;
                                const float half_t = 5.5f * s1080;
                                dl->AddRectFilled(ImVec2(cx - arm, cy - half_t),
                                                  ImVec2(cx + arm, cy + half_t),
                                                  IM_COL32(246, 248, 252, 255));
                                dl->AddRectFilled(ImVec2(cx - half_t, cy - arm),
                                                  ImVec2(cx + half_t, cy + arm),
                                                  IM_COL32(246, 248, 252, 255));
                                const char* new_lbl = it.title[0] ? it.title : "Create new file";
                                dl->AddText(body_font, body_sz,
                                            ImVec2(tx, ry0 + (row_h - body_sz) * 0.5f),
                                            IM_COL32(238, 240, 246, 255), new_lbl);
                            } else {
                                const ImTextureID tex = GetSaveSlotTexture(it.dir_name, i);
                                if (tex != ImTextureID_Invalid) {
                                    dl->AddImage(tex, ImVec2(thumb_x0, thumb_y0),
                                                 ImVec2(thumb_x1, thumb_y1));
                                } else {
                                    dl->AddRectFilled(ImVec2(thumb_x0, thumb_y0),
                                                      ImVec2(thumb_x1, thumb_y1),
                                                      IM_COL32(34, 38, 46, 255));
                                }
                                const float text_clip_r = list_x + list_w - 16.0f * s1080;
                                dl->PushClipRect(ImVec2(tx, ry0), ImVec2(text_clip_r, ry1), true);
                                const char* t_line = it.title[0] ? it.title : it.dir_name;
                                dl->AddText(body_font, body_sz, ImVec2(tx, thumb_y0 + 8.0f * s1080),
                                            IM_COL32(238, 240, 244, 255), t_line);

                                char sub_line[160] = "";
                                if (it.subtitle[0]) {
                                    std::snprintf(sub_line, sizeof(sub_line), "%s", it.subtitle);
                                } else if (it.detail[0]) {
                                    size_t dn = 0;
                                    while (dn + 1 < sizeof(sub_line) && it.detail[dn] != '\0' &&
                                           it.detail[dn] != '\r' && it.detail[dn] != '\n') {
                                        sub_line[dn] = it.detail[dn];
                                        ++dn;
                                    }
                                    sub_line[dn] = '\0';
                                }
                                if (sub_line[0]) {
                                    dl->AddText(sub_font, sub_sz,
                                                ImVec2(tx, thumb_y0 + 54.0f * s1080),
                                                IM_COL32(158, 162, 170, 255), sub_line);
                                }

                                char dt_buf[48] = "";
                                char sz_buf[32] = "";
                                char meta_line[96] = "";
                                FormatPs4DateTime(it.mtime, dt_buf, sizeof(dt_buf));
                                FormatSaveSize(it.size_bytes, sz_buf, sizeof(sz_buf));
                                if (dt_buf[0] && sz_buf[0]) {
                                    std::snprintf(meta_line, sizeof(meta_line), "%s   %s", dt_buf,
                                                  sz_buf);
                                } else if (dt_buf[0]) {
                                    std::snprintf(meta_line, sizeof(meta_line), "%s", dt_buf);
                                } else {
                                    std::snprintf(meta_line, sizeof(meta_line), "%s", sz_buf);
                                }
                                if (meta_line[0]) {
                                    dl->AddText(sub_font, sub_sz,
                                                ImVec2(tx, thumb_y0 + 88.0f * s1080),
                                                IM_COL32(148, 152, 160, 255), meta_line);
                                }
                                dl->PopClipRect();
                            }

                            if (sel) {
                                dl->AddRect(ImVec2(list_x, ry0 + 1.0f * s1080),
                                            ImVec2(list_x + list_w, ry1 - 1.0f * s1080),
                                            IM_COL32(255, 255, 255, 255), 0.0f, 0, 4.0f * s1080);
                            } else {
                                dl->AddLine(ImVec2(tx, ry1 - 1.0f),
                                            ImVec2(list_x + list_w, ry1 - 1.0f),
                                            IM_COL32(46, 48, 54, 230), 1.0f);
                            }
                        }
                        dl->PopClipRect();

                        // Right-side minimalist PS4 vertical scrollbar.
                        const float sb_x0 = list_x + list_w + 22.0f * s1080;
                        const float sb_w = 5.0f * s1080;
                        dl->AddRectFilled(ImVec2(sb_x0, list_top),
                                          ImVec2(sb_x0 + sb_w, list_bottom),
                                          IM_COL32(48, 50, 56, 200));
                        const float track_h = list_bottom - list_top;
                        const float ratio = std::min(1.0f, static_cast<float>(vis_rows) /
                                                               static_cast<float>(snap.item_count));
                        const float thumb_bar_h = std::max(36.0f * s1080, track_h * ratio);
                        const float max_scroll = static_cast<float>(
                            std::max(1, snap.item_count - vis_rows));
                        const float scroll_frac =
                            snap.item_count > vis_rows
                                ? (static_cast<float>(s_scroll_top) / max_scroll)
                                : 0.0f;
                        const float thumb_top = list_top + (track_h - thumb_bar_h) * scroll_frac;
                        dl->AddRectFilled(ImVec2(sb_x0, thumb_top),
                                          ImVec2(sb_x0 + sb_w, thumb_top + thumb_bar_h),
                                          IM_COL32(216, 220, 228, 245));
                    }
                } else if (snap.mode == 5) {
                    const ImVec2 msz =
                        body_font->CalcTextSizeA(msg_sz, win_w * 0.72f, 0.0f, snap.message);
                    dl->AddText(body_font, msg_sz,
                                ImVec2((win_w - msz.x) * 0.5f, win_h * 0.44f),
                                IM_COL32(236, 240, 246, 255), snap.message, nullptr, win_w * 0.72f);
                    const float bar_w = std::min(1040.0f * s1080, win_w * 0.60f);
                    const float bar_h = 10.0f * s1080;
                    const float bx0 = (win_w - bar_w) * 0.5f;
                    const float by0 = win_h * 0.54f;
                    dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx0 + bar_w, by0 + bar_h),
                                      IM_COL32(48, 52, 62, 230));
                    const float pfrac = std::clamp(static_cast<float>(snap.progress) / 100.0f,
                                                   0.0f, 1.0f);
                    if (pfrac > 0.0f) {
                        dl->AddRectFilled(ImVec2(bx0, by0),
                                          ImVec2(bx0 + bar_w * pfrac, by0 + bar_h),
                                          IM_COL32(242, 246, 252, 255));
                    }
                } else {
                    // Top centered slot summary card (matches PS4 Load / Overwrite confirm).
                    const bool has_preview = (snap.item_count > 0 && !snap.items[0].is_new);
                    const float card_y = 230.0f * s1080;
                    const float thumb_w = 228.0f * s1080;
                    const float thumb_h = 128.0f * s1080;
                    if (has_preview) {
                        const Gr2SaveDialogItemSnap& it = snap.items[0];
                        const float card_w = std::min(1328.0f * s1080, win_w - 140.0f * s1080);
                        const float card_x = (win_w - card_w) * 0.5f;
                        const ImTextureID tex = GetSaveSlotTexture(it.dir_name, 0);
                        if (tex != ImTextureID_Invalid) {
                            dl->AddImage(tex, ImVec2(card_x, card_y),
                                         ImVec2(card_x + thumb_w, card_y + thumb_h));
                        } else {
                            dl->AddRectFilled(ImVec2(card_x, card_y),
                                              ImVec2(card_x + thumb_w, card_y + thumb_h),
                                              IM_COL32(34, 38, 46, 255));
                        }
                        const float tx = card_x + thumb_w + 24.0f * s1080;
                        const char* t_line = it.title[0] ? it.title : it.dir_name;
                        dl->AddText(body_font, body_sz, ImVec2(tx, card_y + 8.0f * s1080),
                                    IM_COL32(240, 244, 248, 255), t_line);

                        char dt_buf[48] = "";
                        char sz_buf[32] = "";
                        char meta_line[96] = "";
                        FormatPs4DateTime(it.mtime, dt_buf, sizeof(dt_buf));
                        FormatSaveSize(it.size_bytes, sz_buf, sizeof(sz_buf));
                        if (dt_buf[0] && sz_buf[0]) {
                            std::snprintf(meta_line, sizeof(meta_line), "%s   %s", dt_buf, sz_buf);
                        } else {
                            std::snprintf(meta_line, sizeof(meta_line), "%s%s", dt_buf, sz_buf);
                        }
                        if (meta_line[0]) {
                            dl->AddText(sub_font, sub_sz, ImVec2(tx, card_y + 54.0f * s1080),
                                        IM_COL32(158, 162, 170, 255), meta_line);
                        }
                        if (it.subtitle[0]) {
                            dl->AddText(sub_font, sub_sz, ImVec2(tx, card_y + 88.0f * s1080),
                                        IM_COL32(158, 162, 170, 255), it.subtitle);
                        }
                        dl->AddLine(ImVec2(tx, card_y + thumb_h + 8.0f * s1080),
                                    ImVec2(card_x + card_w, card_y + thumb_h + 8.0f * s1080),
                                    IM_COL32(58, 62, 70, 230), 1.0f);
                    }

                    const float btn_w = 392.0f * s1080;
                    const float btn_h = 73.0f * s1080;
                    const float btn_gap = 60.0f * s1080;
                    const float by0 = 818.0f * s1080;

                    // Horizontally & vertically centered message between preview/header and buttons/footer.
                    const float area_top =
                        has_preview ? (card_y + thumb_h + 8.0f * s1080) : header_h;
                    const float area_bot = (snap.button_mode != 0) ? by0 : footer_y;
                    const ImVec2 msz =
                        body_font->CalcTextSizeA(msg_sz, win_w * 0.72f, 0.0f, snap.message);
                    const float msg_y = area_top + std::max(0.0f, (area_bot - area_top - msz.y) * 0.5f);
                    dl->AddText(body_font, msg_sz,
                                ImVec2((win_w - msz.x) * 0.5f, msg_y),
                                IM_COL32(236, 240, 246, 255), snap.message, nullptr,
                                win_w * 0.72f);

                    // Wide flat PS4 action buttons centered at bottom.
                    auto draw_ps4_btn = [&](float bx0, const char* lbl, bool sel_btn) {
                        dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx0 + btn_w, by0 + btn_h),
                                          IM_COL32(18, 20, 24, 255));
                        if (sel_btn) {
                            dl->AddRect(ImVec2(bx0, by0), ImVec2(bx0 + btn_w, by0 + btn_h),
                                        IM_COL32(255, 255, 255, 255), 0.0f, 0, 4.0f * s1080);
                        } else {
                            dl->AddRect(ImVec2(bx0, by0), ImVec2(bx0 + btn_w, by0 + btn_h),
                                        IM_COL32(82, 86, 94, 230), 0.0f, 0, 1.5f * s1080);
                        }
                        const ImVec2 lsz = body_font->CalcTextSizeA(body_sz, FLT_MAX, 0.0f, lbl);
                        dl->AddText(body_font, body_sz,
                                    ImVec2(bx0 + (btn_w - lsz.x) * 0.5f,
                                           by0 + (btn_h - lsz.y) * 0.5f),
                                    IM_COL32(242, 245, 250, 255), lbl);
                    };
                    if (snap.button_mode == 1) {
                        draw_ps4_btn((win_w - btn_w) * 0.5f, "OK", true);
                    } else if (snap.button_mode == 2) {
                        const float left_x = (win_w - (btn_w * 2.0f + btn_gap)) * 0.5f;
                        draw_ps4_btn(left_x, "No", snap.selected == 0);
                        draw_ps4_btn(left_x + btn_w + btn_gap, "Yes", snap.selected != 0);
                    } else if (snap.button_mode == 3) {
                        const float left_x = (win_w - (btn_w * 2.0f + btn_gap)) * 0.5f;
                        draw_ps4_btn(left_x, "OK", snap.selected == 0);
                        draw_ps4_btn(left_x + btn_w + btn_gap, "Cancel", snap.selected != 0);
                    }
                }
            }
            ImGui::End();
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor();
        }
    }

    if (!info.dialog_open && info.settings_menu_open && gr2_settings_menu_get_snapshot != nullptr) {
        Gr2SettingsMenuSnap msnap{};
        if (gr2_settings_menu_get_snapshot(&msnap) && msnap.open) {
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(win_w, win_h), ImGuiCond_Always);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.84f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            if (ImGui::Begin("##GR2SettingsMenu", nullptr,
                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs |
                                 ImGuiWindowFlags_NoScrollbar)) {
                ImDrawList* dl = ImGui::GetWindowDrawList();
                ImFont* title_font =
                    g_ps4_title_font ? g_ps4_title_font : (g_menu_font ? g_menu_font : ImGui::GetFont());
                ImFont* body_font =
                    g_ps4_body_font ? g_ps4_body_font : (g_menu_font ? g_menu_font : ImGui::GetFont());
                ImFont* sub_font = g_ps4_sub_font ? g_ps4_sub_font : body_font;
                const float title_sz = 48.0f * s1080;
                const float tab_sz = 27.0f * s1080;
                const float body_sz = 26.0f * s1080;
                const float sub_sz = 21.0f * s1080;
                const float badge_sz = 17.5f * s1080;
                const float footer_sz = 24.0f * s1080;
                const ImU32 line_col = IM_COL32(62, 64, 70, 230);

                // Top header strip: title left, clocks telemetry right, centered tab bar below.
                const float header_h = 148.0f * s1080;
                const float hdr_margin = 92.0f * s1080;
                const float title_y = 22.0f * s1080;
                const char* hdr_title = "Settings";
                dl->AddText(title_font, title_sz, ImVec2(hdr_margin, title_y),
                            IM_COL32(246, 248, 252, 255), hdr_title);
                const float title_w = title_font->CalcTextSizeA(title_sz, FLT_MAX, 0.0f, hdr_title).x;
                if (msnap.restart_required) {
                    dl->AddText(sub_font, sub_sz,
                                ImVec2(hdr_margin + title_w + 22.0f * s1080, title_y + 18.0f * s1080),
                                IM_COL32(255, 192, 86, 255), "[Restart to apply]");
                } else if (msnap.has_changes) {
                    dl->AddText(sub_font, sub_sz,
                                ImVec2(hdr_margin + title_w + 22.0f * s1080, title_y + 18.0f * s1080),
                                IM_COL32(255, 214, 108, 255), "[Modified]");
                }

                char stat_r[72];
                const char* pst = msnap.power_state == 2 ? "DOCK"
                                : (msnap.power_state == 1 ? "AC" : "BAT");
                std::snprintf(stat_r, sizeof(stat_r), "%s %u%%   |   CPU %u MHz   |   GPU %u MHz", pst,
                              static_cast<unsigned>(msnap.battery_pct),
                              static_cast<unsigned>(msnap.cpu_cur_mhz),
                              static_cast<unsigned>(msnap.gpu_cur_mhz));
                const float stat_w = sub_font->CalcTextSizeA(sub_sz, FLT_MAX, 0.0f, stat_r).x;
                dl->AddText(sub_font, sub_sz,
                            ImVec2(win_w - hdr_margin - stat_w, title_y + 16.0f * s1080),
                            IM_COL32(168, 174, 184, 240), stat_r);
                const char* wifi_st = gr2_wifi_debug_status ? gr2_wifi_debug_status() : "";
                if (wifi_st != nullptr && wifi_st[0] != '\0') {
                    const float wifi_sz = 19.0f * s1080;
                    const float wifi_w =
                        sub_font->CalcTextSizeA(wifi_sz, FLT_MAX, 0.0f, wifi_st).x;
                    dl->AddText(sub_font, wifi_sz,
                                ImVec2(win_w - hdr_margin - wifi_w, title_y + 42.0f * s1080),
                                IM_COL32(142, 198, 250, 235), wifi_st);
                }

                // Switch native NintendoExtended PUA button glyphs (PlSharedFontType_NintendoExt).
                static constexpr const char* kSwBtnA = "\xEE\x83\xA0";
                static constexpr const char* kSwBtnB = "\xEE\x83\xA1";
                static constexpr const char* kSwBtnL = "\xEE\x83\xA4";
                static constexpr const char* kSwBtnR = "\xEE\x83\xA5";
                static constexpr const char* kSwBtnZL = "\xEE\x83\xA6";
                static constexpr const char* kSwBtnZR = "\xEE\x83\xA7";
                static constexpr const char* kSwBtnDpad = "\xEE\x83\xAA";
                static constexpr const char* kSwBtnPlus = "\xEE\x83\xAF";
                const float icon_sz = 28.0f * s1080;

                // Horizontally centered top tabs: [L]  Performance  Graphics  World & Photo  Extras  System  [R]
                static constexpr const char* kTabNames[5] = {
                    "Performance", "Graphics", "World & Photo", "Extras", "System",
                };
                const float tab_w = 178.0f * s1080;
                const float tab_gap = 18.0f * s1080;
                const float bump_w = 46.0f * s1080;
                const float strip_w = bump_w * 2.0f + tab_w * 5.0f + tab_gap * 6.0f;
                const float strip_x0 = (win_w - strip_w) * 0.5f;
                const float tab_y_top = header_h - 52.0f * s1080;
                const float tab_mid_y = tab_y_top + 22.0f * s1080;

                auto draw_bumper = [&](float bx, const char* sw_glyph, const char* fallback_lbl) {
                    if (g_has_nintendo_ext_font) {
                        const ImVec2 lsz = sub_font->CalcTextSizeA(icon_sz, FLT_MAX, 0.0f, sw_glyph);
                        dl->AddText(sub_font, icon_sz,
                                    ImVec2(bx + (bump_w - lsz.x) * 0.5f, tab_mid_y - lsz.y * 0.52f),
                                    IM_COL32(226, 232, 242, 250), sw_glyph);
                        return;
                    }
                    const float bh = 28.0f * s1080;
                    const float by = tab_mid_y - bh * 0.5f;
                    dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bump_w, by + bh),
                                      IM_COL32(28, 30, 36, 225), 5.0f * s1080);
                    dl->AddRect(ImVec2(bx, by), ImVec2(bx + bump_w, by + bh),
                                IM_COL32(104, 110, 122, 200), 5.0f * s1080, 0, 1.2f * s1080);
                    const ImVec2 lsz = sub_font->CalcTextSizeA(badge_sz, FLT_MAX, 0.0f, fallback_lbl);
                    dl->AddText(sub_font, badge_sz,
                                ImVec2(bx + (bump_w - lsz.x) * 0.5f, tab_mid_y - lsz.y * 0.52f),
                                IM_COL32(214, 220, 232, 245), fallback_lbl);
                };
                draw_bumper(strip_x0, kSwBtnL, "L");
                for (int t = 0; t < 5; ++t) {
                    const float tx0 =
                        strip_x0 + bump_w + tab_gap + static_cast<float>(t) * (tab_w + tab_gap);
                    const bool active_t = (msnap.active_tab == t);
                    const ImVec2 tsz = body_font->CalcTextSizeA(tab_sz, FLT_MAX, 0.0f, kTabNames[t]);
                    dl->AddText(body_font, tab_sz,
                                ImVec2(tx0 + (tab_w - tsz.x) * 0.5f, tab_mid_y - tsz.y * 0.54f),
                                active_t ? IM_COL32(250, 252, 255, 255)
                                         : IM_COL32(142, 148, 158, 220),
                                kTabNames[t]);
                    if (active_t) {
                        dl->AddRectFilled(ImVec2(tx0 + 14.0f * s1080, header_h - 3.5f * s1080),
                                          ImVec2(tx0 + tab_w - 14.0f * s1080, header_h),
                                          IM_COL32(255, 255, 255, 255));
                    }
                }
                draw_bumper(strip_x0 + strip_w - bump_w, kSwBtnR, "R");
                dl->AddLine(ImVec2(0.0f, header_h), ImVec2(win_w, header_h), line_col, 1.0f);

                // Bottom footer strip with centered native Switch button hints.
                const float footer_y = 956.0f * s1080;
                dl->AddLine(ImVec2(0.0f, footer_y), ImVec2(win_w, footer_y), line_col, 1.0f);
                {
                    const float fy = footer_y + (win_h - footer_y) * 0.44f;
                    if (g_has_nintendo_ext_font) {
                        char hint_line[256];
                        const char* chg_btn = msnap.ab_swapped ? kSwBtnA : kSwBtnB;
                        const char* can_btn = msnap.ab_swapped ? kSwBtnB : kSwBtnA;
                        std::snprintf(hint_line, sizeof(hint_line),
                                      "%s / %s  Tab     %s / %s  Profile     %s  Adjust     %s  Apply     %s  Change     %s  Cancel",
                                      kSwBtnL, kSwBtnR, kSwBtnZL, kSwBtnZR, kSwBtnDpad, kSwBtnPlus,
                                      chg_btn, can_btn);
                        const float fhint_sz = 25.0f * s1080;
                        const ImVec2 hsz =
                            sub_font->CalcTextSizeA(fhint_sz, FLT_MAX, 0.0f, hint_line);
                        dl->AddText(sub_font, fhint_sz,
                                    ImVec2((win_w - hsz.x) * 0.5f, fy - hsz.y * 0.50f),
                                    IM_COL32(216, 222, 232, 245), hint_line);
                    } else {
                        const float badge_r = 12.5f * s1080;
                        const float gap_item = 38.0f * s1080;
                        const char* seg1 = "L/R  Tab      ZL/ZR  Profile      D-Pad  Adjust      +  Apply";
                        const char* chg_lbl = "Change";
                        const char* can_lbl = "Cancel";
                        const float s1_w = sub_font->CalcTextSizeA(footer_sz, FLT_MAX, 0.0f, seg1).x;
                        const float chg_w =
                            sub_font->CalcTextSizeA(footer_sz, FLT_MAX, 0.0f, chg_lbl).x;
                        const float can_w =
                            sub_font->CalcTextSizeA(footer_sz, FLT_MAX, 0.0f, can_lbl).x;
                        const float total_fw = s1_w + gap_item +
                                               (badge_r * 2.0f + 10.0f * s1080 + chg_w) +
                                               gap_item + (badge_r * 2.0f + 10.0f * s1080 + can_w);
                        float fx = (win_w - total_fw) * 0.5f;
                        dl->AddText(sub_font, footer_sz, ImVec2(fx, fy - footer_sz * 0.50f),
                                    IM_COL32(198, 204, 214, 240), seg1);
                        fx += s1_w + gap_item;
                        DrawPs4ButtonBadge(dl, ImVec2(fx + badge_r, fy), badge_r,
                                           msnap.ab_swapped ? 1 : 0);
                        fx += badge_r * 2.0f + 10.0f * s1080;
                        dl->AddText(sub_font, footer_sz, ImVec2(fx, fy - footer_sz * 0.50f),
                                    IM_COL32(226, 230, 238, 255), chg_lbl);
                        fx += chg_w + gap_item;
                        DrawPs4ButtonBadge(dl, ImVec2(fx + badge_r, fy), badge_r,
                                           msnap.ab_swapped ? 0 : 1);
                        fx += badge_r * 2.0f + 10.0f * s1080;
                        dl->AddText(sub_font, footer_sz, ImVec2(fx, fy - footer_sz * 0.50f),
                                    IM_COL32(226, 230, 238, 255), can_lbl);
                    }
                }

                // Centered main column geometry.
                const float col_w = std::min(1180.0f * s1080, win_w - 160.0f * s1080);
                const float col_x = (win_w - col_w) * 0.5f;

                // Centered Apply / Cancel action buttons at bottom above footer.
                const float btn_w = 276.0f * s1080;
                const float btn_h = 54.0f * s1080;
                const float btn_gap = 44.0f * s1080;
                const float btn_y = footer_y - btn_h - 18.0f * s1080;
                const bool act_row = (msnap.selected == msnap.count - 1);
                auto draw_action_btn = [&](float bx0, const char* lbl, bool sel_btn) {
                    dl->AddRectFilled(ImVec2(bx0, btn_y), ImVec2(bx0 + btn_w, btn_y + btn_h),
                                      sel_btn ? IM_COL32(34, 38, 46, 245) : IM_COL32(18, 20, 24, 225));
                    dl->AddRect(ImVec2(bx0, btn_y), ImVec2(bx0 + btn_w, btn_y + btn_h),
                                sel_btn ? IM_COL32(255, 255, 255, 255)
                                        : IM_COL32(82, 86, 94, 215),
                                0.0f, 0, sel_btn ? 3.5f * s1080 : 1.5f * s1080);
                    const ImVec2 lsz = body_font->CalcTextSizeA(body_sz, FLT_MAX, 0.0f, lbl);
                    dl->AddText(body_font, body_sz,
                                ImVec2(bx0 + (btn_w - lsz.x) * 0.5f,
                                       btn_y + (btn_h - lsz.y) * 0.52f),
                                sel_btn ? IM_COL32(255, 255, 255, 255)
                                        : IM_COL32(210, 216, 226, 235),
                                lbl);
                };
                const float btns_x0 = (win_w - (btn_w * 2.0f + btn_gap)) * 0.5f;
                draw_action_btn(btns_x0, "Apply", act_row && msnap.action_col == 0);
                draw_action_btn(btns_x0 + btn_w + btn_gap, "Cancel",
                                act_row && msnap.action_col == 1);

                // Centered 1-line description footer right above the action buttons.
                const float desc_y = btn_y - 42.0f * s1080;
                const char* info_txt = "Use Up/Down to select an option, Left/Right to adjust.";
                if (msnap.selected >= 0 && msnap.selected < msnap.count &&
                    msnap.rows[msnap.selected].desc[0] != '\0') {
                    info_txt = msnap.rows[msnap.selected].desc;
                }
                char desc_buf[180];
                std::snprintf(desc_buf, sizeof(desc_buf), "i   %s", info_txt);
                const ImVec2 dsz = sub_font->CalcTextSizeA(sub_sz, col_w, 0.0f, desc_buf);
                dl->AddText(sub_font, sub_sz,
                            ImVec2(col_x + std::max(0.0f, (col_w - dsz.x) * 0.5f), desc_y),
                            IM_COL32(186, 198, 216, 240), desc_buf, nullptr, col_w);

                // Locate pinned Power Profile bar (if any) and collect scrollable option rows.
                int prof_idx = -1;
                std::array<int, 24> opt_indices{};
                int opt_count = 0;
                int sel_opt_pos = -1;
                for (int32_t i = 0; i < msnap.count && i < 24; ++i) {
                    const Gr2SettingsMenuRow& row = msnap.rows[i];
                    if (row.is_action) {
                        continue;
                    }
                    if (row.is_profile_bar != 0) {
                        prof_idx = i;
                        continue;
                    }
                    if (i == msnap.selected) {
                        sel_opt_pos = opt_count;
                    }
                    opt_indices[opt_count++] = i;
                }

                float list_top = header_h + 24.0f * s1080;
                if (prof_idx >= 0) {
                    const bool prof_sel = (prof_idx == msnap.selected);
                    const float prof_y = header_h + 22.0f * s1080;
                    const float prof_h = 62.0f * s1080;
                    const float tile_w = 226.0f * s1080;
                    const float tile_h = 46.0f * s1080;
                    const float tile_gap = 18.0f * s1080;
                    const float zl_w = 54.0f * s1080;
                    const float group_w = zl_w * 2.0f + tile_w * 3.0f + tile_gap * 4.0f;
                    const float gx0 = (win_w - group_w) * 0.5f;
                    const float mid_y = prof_y + prof_h * 0.5f;

                    dl->AddRectFilled(ImVec2(col_x, prof_y), ImVec2(col_x + col_w, prof_y + prof_h),
                                      prof_sel ? IM_COL32(255, 255, 255, 20)
                                               : IM_COL32(18, 20, 24, 185));
                    dl->AddRect(ImVec2(col_x, prof_y), ImVec2(col_x + col_w, prof_y + prof_h),
                                prof_sel ? IM_COL32(255, 255, 255, 250) : line_col, 0.0f, 0,
                                prof_sel ? 3.0f * s1080 : 1.0f);

                    auto draw_trig = [&](float tx, const char* sw_glyph, const char* fallback_lbl) {
                        if (g_has_nintendo_ext_font) {
                            const ImVec2 lsz =
                                sub_font->CalcTextSizeA(icon_sz, FLT_MAX, 0.0f, sw_glyph);
                            dl->AddText(sub_font, icon_sz,
                                        ImVec2(tx + (zl_w - lsz.x) * 0.5f, mid_y - lsz.y * 0.52f),
                                        IM_COL32(226, 232, 242, 250), sw_glyph);
                            return;
                        }
                        const float th = 30.0f * s1080;
                        const float ty = mid_y - th * 0.5f;
                        dl->AddRectFilled(ImVec2(tx, ty), ImVec2(tx + zl_w, ty + th),
                                          IM_COL32(28, 30, 36, 225), 5.0f * s1080);
                        dl->AddRect(ImVec2(tx, ty), ImVec2(tx + zl_w, ty + th),
                                    IM_COL32(104, 110, 122, 200), 5.0f * s1080, 0, 1.2f * s1080);
                        const ImVec2 lsz =
                            sub_font->CalcTextSizeA(badge_sz, FLT_MAX, 0.0f, fallback_lbl);
                        dl->AddText(sub_font, badge_sz,
                                    ImVec2(tx + (zl_w - lsz.x) * 0.5f, mid_y - lsz.y * 0.52f),
                                    IM_COL32(214, 220, 232, 245), fallback_lbl);
                    };
                    draw_trig(gx0, kSwBtnZL, "ZL");
                    static constexpr const char* kProfLabels[3] = {
                        "Battery", "Handheld AC", "Docked",
                    };
                    for (int p = 0; p < 3; ++p) {
                        const float px0 =
                            gx0 + zl_w + tile_gap + static_cast<float>(p) * (tile_w + tile_gap);
                        const float py0 = mid_y - tile_h * 0.5f;
                        const bool ep_cur = (msnap.edit_profile == p);
                        const bool p_live = (msnap.power_state == p);
                        const bool p_dirty = msnap.profile_dirty[p];
                        dl->AddRectFilled(ImVec2(px0, py0), ImVec2(px0 + tile_w, py0 + tile_h),
                                          ep_cur ? IM_COL32(34, 38, 46, 240)
                                                 : IM_COL32(16, 18, 22, 210));
                        dl->AddRect(ImVec2(px0, py0), ImVec2(px0 + tile_w, py0 + tile_h),
                                    ep_cur ? IM_COL32(255, 255, 255, prof_sel ? 255 : 205)
                                           : IM_COL32(66, 70, 78, 195),
                                    0.0f, 0, ep_cur ? 2.5f * s1080 : 1.0f);
                        char pbuf[48];
                        std::snprintf(pbuf, sizeof(pbuf), "%s%s", kProfLabels[p],
                                      p_dirty ? " +" : "");
                        const ImVec2 tsz = sub_font->CalcTextSizeA(sub_sz, FLT_MAX, 0.0f, pbuf);
                        const float dot_space = p_live ? 16.0f * s1080 : 0.0f;
                        const float content_x = px0 + (tile_w - (tsz.x + dot_space)) * 0.5f;
                        if (p_live) {
                            dl->AddCircleFilled(ImVec2(content_x + 4.5f * s1080, mid_y),
                                                4.5f * s1080, IM_COL32(96, 228, 148, 255));
                        }
                        dl->AddText(sub_font, sub_sz,
                                    ImVec2(content_x + dot_space, mid_y - tsz.y * 0.52f),
                                    ep_cur ? IM_COL32(250, 252, 255, 255)
                                           : IM_COL32(166, 172, 182, 225),
                                    pbuf);
                    }
                    draw_trig(gx0 + group_w - zl_w, kSwBtnZR, "ZR");
                    list_top = prof_y + prof_h + 18.0f * s1080;
                }

                // Centered flat PS4 scrollable options list.
                const float list_bottom = desc_y - 16.0f * s1080;
                const float row_h = 64.0f * s1080;
                const int vis_rows =
                    std::max(1, static_cast<int>((list_bottom - list_top) / row_h));
                static int s_menu_scroll = 0;
                static int s_last_tab = -1;
                if (s_last_tab != msnap.active_tab) {
                    s_last_tab = msnap.active_tab;
                    s_menu_scroll = 0;
                }
                if (sel_opt_pos >= 0) {
                    if (sel_opt_pos < s_menu_scroll) {
                        s_menu_scroll = sel_opt_pos;
                    } else if (sel_opt_pos >= s_menu_scroll + vis_rows) {
                        s_menu_scroll = sel_opt_pos - vis_rows + 1;
                    }
                }
                if (s_menu_scroll + vis_rows > opt_count) {
                    s_menu_scroll = std::max(0, opt_count - vis_rows);
                }

                dl->PushClipRect(ImVec2(col_x - 6.0f * s1080, list_top - 4.0f * s1080),
                                 ImVec2(col_x + col_w + 6.0f * s1080, list_bottom + 4.0f * s1080),
                                 true);
                for (int k = s_menu_scroll; k < opt_count && k < s_menu_scroll + vis_rows; ++k) {
                    const Gr2SettingsMenuRow& row = msnap.rows[opt_indices[k]];
                    const bool sel = (opt_indices[k] == msnap.selected);
                    const bool disabled = (row.disabled != 0);
                    const float ry0 = list_top + static_cast<float>(k - s_menu_scroll) * row_h;
                    const float ry1 = ry0 + row_h;
                    const float mid_y = (ry0 + ry1) * 0.5f;

                    if (sel) {
                        dl->AddRectFilled(ImVec2(col_x, ry0 + 2.0f * s1080),
                                          ImVec2(col_x + col_w, ry1 - 2.0f * s1080),
                                          IM_COL32(255, 255, 255, 22));
                        dl->AddRect(ImVec2(col_x, ry0 + 2.0f * s1080),
                                    ImVec2(col_x + col_w, ry1 - 2.0f * s1080),
                                    IM_COL32(255, 255, 255, 255), 0.0f, 0, 3.5f * s1080);
                    } else {
                        dl->AddLine(ImVec2(col_x + 12.0f * s1080, ry1 - 1.0f),
                                    ImVec2(col_x + col_w - 12.0f * s1080, ry1 - 1.0f),
                                    IM_COL32(46, 48, 54, 210), 1.0f);
                    }

                    char lbuf[64];
                    std::snprintf(lbuf, sizeof(lbuf), "%s%s", row.label, row.dirty ? " *" : "");
                    const ImU32 lbl_col = disabled ? IM_COL32(118, 124, 134, 215)
                                        : (sel     ? IM_COL32(252, 254, 255, 255)
                                                   : IM_COL32(226, 230, 238, 245));
                    const float lx = col_x + 26.0f * s1080;
                    const ImVec2 lsz = body_font->CalcTextSizeA(body_sz, FLT_MAX, 0.0f, lbuf);
                    dl->AddText(body_font, body_sz, ImVec2(lx, mid_y - lsz.y * 0.52f), lbl_col, lbuf);

                    if (row.badge[0] != '\0') {
                        ImU32 bborder = IM_COL32(118, 178, 224, 200);
                        ImU32 btext = IM_COL32(162, 214, 248, 240);
                        if (std::strcmp(row.badge, "High GPU") == 0 ||
                            std::strcmp(row.badge, "High RAM") == 0) {
                            bborder = IM_COL32(236, 132, 86, 220);
                            btext = IM_COL32(252, 168, 126, 255);
                        } else if (std::strcmp(row.badge, "OC") == 0) {
                            bborder = IM_COL32(236, 168, 72, 220);
                            btext = IM_COL32(252, 206, 122, 255);
                        } else if (std::strcmp(row.badge, "Live") == 0) {
                            bborder = IM_COL32(92, 212, 148, 210);
                            btext = IM_COL32(142, 242, 188, 245);
                        } else if (std::strcmp(row.badge, "Med") == 0) {
                            bborder = IM_COL32(226, 186, 92, 210);
                            btext = IM_COL32(246, 212, 124, 255);
                        } else if (std::strcmp(row.badge, "Low") == 0 ||
                                   std::strcmp(row.badge, "Free") == 0 ||
                                   std::strcmp(row.badge, "Fastest") == 0) {
                            bborder = IM_COL32(106, 208, 152, 205);
                            btext = IM_COL32(142, 234, 182, 245);
                        } else if (std::strcmp(row.badge, "Restart") == 0) {
                            bborder = IM_COL32(240, 176, 84, 220);
                            btext = IM_COL32(255, 200, 118, 255);
                        } else if (std::strcmp(row.badge, "Locked") == 0) {
                            bborder = IM_COL32(116, 122, 134, 185);
                            btext = IM_COL32(150, 156, 168, 225);
                        }
                        const float pad_x = 10.0f * s1080;
                        const float ph = 25.0f * s1080;
                        const ImVec2 bsz =
                            sub_font->CalcTextSizeA(badge_sz, FLT_MAX, 0.0f, row.badge);
                        const float px0 = lx + lsz.x + 16.0f * s1080;
                        const float pw = bsz.x + pad_x * 2.0f;
                        const float py0 = mid_y - ph * 0.5f;
                        dl->AddRectFilled(ImVec2(px0, py0), ImVec2(px0 + pw, py0 + ph),
                                          IM_COL32(16, 18, 22, 200), 4.0f * s1080);
                        dl->AddRect(ImVec2(px0, py0), ImVec2(px0 + pw, py0 + ph), bborder,
                                    4.0f * s1080, 0, 1.0f);
                        dl->AddText(sub_font, badge_sz,
                                    ImVec2(px0 + pad_x, mid_y - bsz.y * 0.52f), btext, row.badge);
                    }

                    char vdisp[72];
                    if (sel && !disabled) {
                        std::snprintf(vdisp, sizeof(vdisp), "<  %s  >", row.value);
                    } else {
                        std::snprintf(vdisp, sizeof(vdisp), "%s", row.value);
                    }
                    const ImVec2 vsz = body_font->CalcTextSizeA(body_sz, FLT_MAX, 0.0f, vdisp);
                    const ImU32 val_col = disabled   ? IM_COL32(126, 132, 142, 215)
                                        : (row.dirty ? IM_COL32(255, 214, 108, 255)
                                        : (sel       ? IM_COL32(255, 255, 255, 255)
                                                     : IM_COL32(190, 212, 232, 240)));
                    dl->AddText(body_font, body_sz,
                                ImVec2(col_x + col_w - 26.0f * s1080 - vsz.x, mid_y - vsz.y * 0.52f),
                                val_col, vdisp);
                }
                dl->PopClipRect();

                // Minimalist PS4 right-side scrollbar when options exceed visible rows.
                if (opt_count > vis_rows) {
                    const float sb_x0 = col_x + col_w + 22.0f * s1080;
                    const float sb_w = 5.0f * s1080;
                    const float track_h = static_cast<float>(vis_rows) * row_h;
                    dl->AddRectFilled(ImVec2(sb_x0, list_top),
                                      ImVec2(sb_x0 + sb_w, list_top + track_h),
                                      IM_COL32(48, 50, 56, 200));
                    const float ratio =
                        std::min(1.0f, static_cast<float>(vis_rows) / static_cast<float>(opt_count));
                    const float thumb_bar_h = std::max(36.0f * s1080, track_h * ratio);
                    const float max_scroll =
                        static_cast<float>(std::max(1, opt_count - vis_rows));
                    const float scroll_frac = static_cast<float>(s_menu_scroll) / max_scroll;
                    const float thumb_top = list_top + (track_h - thumb_bar_h) * scroll_frac;
                    dl->AddRectFilled(ImVec2(sb_x0, thumb_top),
                                      ImVec2(sb_x0 + sb_w, thumb_top + thumb_bar_h),
                                      IM_COL32(216, 220, 228, 245));
                }
            }
            ImGui::End();
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor();
        }
    }

    ImGui::Render();
    if (ImDrawData* draw_data = ImGui::GetDrawData(); draw_data != nullptr) {
        Capture(*draw_data);
    }
}
#endif

} // namespace Gr2Port::ImGuiRelay

#ifdef GR2_HORIZON_NATIVE
extern "C" void gr2_horizon_hud_toggle(void) {
    const int cur = Gr2Port::ImGuiRelay::g_horizon_hud_mode.load(std::memory_order_relaxed);
    Gr2Port::ImGuiRelay::g_horizon_hud_mode.store((cur + 1) % 4, std::memory_order_relaxed);
}

extern "C" bool gr2_horizon_hud_visible(void) {
    return Gr2Port::ImGuiRelay::g_horizon_hud_mode.load(std::memory_order_relaxed) > 0;
}

extern "C" int gr2_horizon_hud_mode(void) {
    return Gr2Port::ImGuiRelay::g_horizon_hud_mode.load(std::memory_order_relaxed);
}

extern "C" void gr2_horizon_hud_set_mode(int mode) {
    if (mode < 0) mode = 0;
    if (mode > 3) mode = 3;
    Gr2Port::ImGuiRelay::g_horizon_hud_mode.store(mode, std::memory_order_relaxed);
}

namespace {
constexpr const char* kHudPosPath = "sdmc:/switch/gr2port/hud-pos.txt";
std::atomic<int> g_horizon_hud_pos{-1};
} // namespace

extern "C" int gr2_horizon_hud_position(void) {
    int v = g_horizon_hud_pos.load(std::memory_order_acquire);
    if (v >= 0) {
        return v;
    }
    int loaded = 0;
    if (FILE* f = std::fopen(kHudPosPath, "rb")) {
        char buf[16]{};
        if (std::fread(buf, 1, sizeof(buf) - 1, f) > 0 && buf[0] == '1') {
            loaded = 1;
        }
        std::fclose(f);
    }
    g_horizon_hud_pos.store(loaded, std::memory_order_release);
    return loaded;
}

extern "C" void gr2_horizon_hud_set_position(int pos) {
    pos = (pos == 1) ? 1 : 0;
    g_horizon_hud_pos.store(pos, std::memory_order_release);
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/gr2port", 0777);
    if (FILE* f = std::fopen(kHudPosPath, "wb")) {
        std::fputs(pos == 1 ? "1\n" : "0\n", f);
        std::fclose(f);
    }
}
#endif
