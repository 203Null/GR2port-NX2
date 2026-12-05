// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The game's side of Android's on screen controls (android/src/.../OnScreenControls.java): the
// layer over the game reads its settings here, writes what its panel and its layout's editor
// change, sends the pad as the player's touches leave it, and has the game draw that pad from the
// sprites it makes of it.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>
#include <SDL3/SDL_events.h>
#include <imgui.h>
#include <jni.h>
#include <nlohmann/json.hpp>

#include "common/logging/log.h"
#include "common/types.h"
#include "graphics/gr2port/imgui_relay.h"
#include "graphics/gr2port/settings.h"
#include "imgui/imgui_layer.h"
#include "imgui/imgui_texture.h"
#include "input/input_handler.h"

namespace {

using json = nlohmann::json;
using Gr2Port::Settings::OnScreen;

// A sprite that shows: its corners in the window's pixels and in the sheet, 0 to 1 across it.
struct Sprite {
    ImVec2 from;
    ImVec2 to;
    ImVec2 sheet_from;
    ImVec2 sheet_to;
};

// The controls in the game's own picture, over it and under ImGui's windows: the frame's last
// rendering draws them with those, so they put nothing on the screen between two frames.
class Picture final : public ImGui::Layer {
public:
    void Draw() override;

    bool ShouldKeepDrawing() override {
        return false;
    }
};

Picture g_picture;
std::mutex g_mutex;
// Under g_mutex. The sheet the sprites that show are of, and its size; the sheet the next ones
// are of, once has_next says there is one (none ends the picture); the sheets replaced since the
// layer's last frame and those replaced before it.
ImGui::Texture* g_sheet = nullptr;
ImVec2 g_sheet_size;
ImGui::Texture* g_next = nullptr;
ImVec2 g_next_size;
bool g_has_next = false;
std::vector<ImGui::Texture*> g_replaced;
std::vector<ImGui::Texture*> g_ending;
std::vector<Sprite> g_sprites;
float g_alpha = 0.0f;
// The size of the layer the sprites' places are in, which covers the window.
ImVec2 g_layer_size;
bool g_added = false;

void Picture::Draw() {
    std::scoped_lock lock{g_mutex};
    // A replaced sheet ends once a frame without it is captured: the renderer draws the latest
    // frame, so none with it from then on.
    for (ImGui::Texture* const sheet : g_ending) {
        Gr2Port::ImGuiRelay::Forget(sheet);
        delete sheet;
    }
    g_ending.clear();
    g_ending.swap(g_replaced);
    if (g_sheet == nullptr || g_sprites.empty() || g_alpha <= 0.0f) {
        return;
    }
    ImVec2 from{0.0f, 0.0f};
    ImVec2 to = g_layer_size;
    if (!Gr2Port::ImGuiRelay::ToCanvas(from.x, from.y) ||
        !Gr2Port::ImGuiRelay::ToCanvas(to.x, to.y)) {
        return;
    }
    const ImVec2 pixel{(to.x - from.x) / g_layer_size.x, (to.y - from.y) / g_layer_size.y};
    ImDrawList* const list = ImGui::GetBackgroundDrawList();
    // The whole window: the canvas leaves out the sides of one that is wider than it.
    list->PushClipRect(from, to);
    const ImU32 colour = IM_COL32(255, 255, 255, std::lround(std::min(g_alpha, 1.0f) * 255.0f));
    for (const Sprite& sprite : g_sprites) {
        list->AddImage(g_sheet,
                       {from.x + sprite.from.x * pixel.x, from.y + sprite.from.y * pixel.y},
                       {from.x + sprite.to.x * pixel.x, from.y + sprite.to.y * pixel.y},
                       sprite.sheet_from, sprite.sheet_to, colour);
    }
    list->PopClipRect();
}

jbyteArray Bytes(JNIEnv* env, const std::string& text) {
    jbyteArray bytes = env->NewByteArray(static_cast<jsize>(text.size()));
    env->SetByteArrayRegion(bytes, 0, static_cast<jsize>(text.size()),
                            reinterpret_cast<const jbyte*>(text.data()));
    return bytes;
}

} // namespace

// The settings as UTF-8 JSON, or null when they could not be read.
extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_junminlee2004_gr2port_OnScreenControls_nativeSettings(JNIEnv* env, jclass) {
    try {
        const OnScreen screen = Gr2Port::Settings::Get().on_screen;
        return Bytes(env, json{{"on", screen.on},
                               {"size", screen.size},
                               {"opacity", screen.opacity},
                               {"hide_after", screen.hide_after},
                               {"layout", screen.layout}}
                              .dump());
    } catch (const std::exception& e) {
        LOG_ERROR(Frontend, "GR2port on screen controls: {}", e.what());
        return nullptr;
    }
}

// Stores the settings and writes them to config.json.
extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_junminlee2004_gr2port_OnScreenControls_nativeChange(JNIEnv* env, jclass, jboolean on,
                                                                   jint size, jint opacity,
                                                                   jint hide_after,
                                                                   jbyteArray layout) {
    try {
        std::string text(static_cast<size_t>(env->GetArrayLength(layout)), '\0');
        env->GetByteArrayRegion(layout, 0, static_cast<jsize>(text.size()),
                                reinterpret_cast<jbyte*>(text.data()));
        const auto within = [](jint value, u32 low, u32 high) {
            return std::clamp(static_cast<u32>(std::max(value, 0)), low, high);
        };
        const bool saved = Gr2Port::Settings::Update([&](Gr2Port::Settings::Values& values) {
            OnScreen& screen = values.on_screen;
            screen.on = on == JNI_TRUE;
            screen.size = within(size, Gr2Port::Settings::OnScreenSizeLow,
                                 Gr2Port::Settings::OnScreenSizeHigh);
            screen.opacity = within(opacity, Gr2Port::Settings::OnScreenOpacityLow, 100);
            screen.hide_after = within(hide_after, 0, Gr2Port::Settings::OnScreenHideHigh);
            screen.layout = text;
        });
        return saved ? JNI_TRUE : JNI_FALSE;
    } catch (const std::exception& e) {
        LOG_ERROR(Frontend, "GR2port on screen controls: {}", e.what());
        return JNI_FALSE;
    }
}

// The pad as it now is, for the main thread (WindowSDL::WaitEvent): the buttons held, and the
// sticks a byte each from the left stick's x, 128 at rest.
extern "C" JNIEXPORT void JNICALL Java_io_github_junminlee2004_gr2port_OnScreenControls_nativePad(
    JNIEnv*, jclass, jint buttons, jint sticks) {
    SDL_Event event{};
    event.user.type = SDL_EVENT_ON_SCREEN_PAD;
    event.user.code = buttons;
    event.user.data1 =
        reinterpret_cast<void*>(static_cast<std::uintptr_t>(static_cast<u32>(sticks)));
    SDL_PushEvent(&event);
}

// The sheet the sprites shown next are of: width * height pixels, a row after another from the
// top, each an int of Android's (alpha, red, green, blue from its top byte). No pixels end the
// picture.
extern "C" JNIEXPORT void JNICALL Java_io_github_junminlee2004_gr2port_OnScreenControls_nativeSheet(
    JNIEnv* env, jclass, jintArray pixels, jint width, jint height) {
    ImGui::Texture* sheet = nullptr;
    if (pixels != nullptr && width > 0 && height > 0 &&
        env->GetArrayLength(pixels) == width * height) {
        std::vector<u32> colours(static_cast<size_t>(width) * height);
        env->GetIntArrayRegion(pixels, 0, width * height, reinterpret_cast<jint*>(colours.data()));
        // To the renderer's bytes, which start with red.
        for (u32& colour : colours) {
            colour = (colour & 0xFF00FF00) | (colour >> 16 & 0xFF) | (colour & 0xFF) << 16;
        }
        sheet = new ImGui::Texture;
        Gr2Port::ImGuiRelay::KeepPixels(sheet, colours.data(), static_cast<u32>(width),
                                        static_cast<u32>(height));
    }
    std::scoped_lock lock{g_mutex};
    // A sheet that no sprites were shown of.
    if (g_next != nullptr) {
        g_replaced.push_back(g_next);
    }
    g_next = sheet;
    g_next_size = {static_cast<float>(width), static_cast<float>(height)};
    g_has_next = true;
    if (!g_added) {
        ImGui::Layer::AddLayer(&g_picture);
        g_added = true;
    }
}

// What the game draws from now on, as opaque as alpha: count sprites of the latest sheet, six
// numbers each, in pixels: where the sprite is in the sheet (left, top, width and height) and
// where its left top corner goes in the layer over the game, which is width by height.
extern "C" JNIEXPORT void JNICALL Java_io_github_junminlee2004_gr2port_OnScreenControls_nativeShow(
    JNIEnv* env, jclass, jintArray sprites, jint count, jfloat alpha, jint width, jint height) {
    std::vector<jint> values;
    if (sprites != nullptr && count > 0 && env->GetArrayLength(sprites) >= count * 6) {
        values.resize(static_cast<size_t>(count) * 6);
        env->GetIntArrayRegion(sprites, 0, count * 6, values.data());
    }
    std::scoped_lock lock{g_mutex};
    if (g_has_next) {
        if (g_sheet != nullptr) {
            g_replaced.push_back(g_sheet);
        }
        g_sheet = g_next;
        g_sheet_size = g_next_size;
        g_next = nullptr;
        g_has_next = false;
    }
    g_sprites.clear();
    g_alpha = alpha;
    g_layer_size = {static_cast<float>(width), static_cast<float>(height)};
    if (g_sheet == nullptr || width <= 0 || height <= 0) {
        return;
    }
    for (size_t i = 0; i + 6 <= values.size(); i += 6) {
        const ImVec2 in_sheet{static_cast<float>(values[i]), static_cast<float>(values[i + 1])};
        const ImVec2 size{static_cast<float>(values[i + 2]), static_cast<float>(values[i + 3])};
        const ImVec2 at{static_cast<float>(values[i + 4]), static_cast<float>(values[i + 5])};
        g_sprites.push_back({
            .from = at,
            .to = {at.x + size.x, at.y + size.y},
            .sheet_from = {in_sheet.x / g_sheet_size.x, in_sheet.y / g_sheet_size.y},
            .sheet_to = {(in_sheet.x + size.x) / g_sheet_size.x,
                         (in_sheet.y + size.y) / g_sheet_size.y},
        });
    }
}
