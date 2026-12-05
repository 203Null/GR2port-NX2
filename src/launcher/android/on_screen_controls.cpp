// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The game's side of Android's on screen controls (android/src/.../OnScreenControls.java): the
// layer over the game reads its settings here, writes what its panel and its layout's editor
// change, and sends the pad it draws as the player's touches leave it.

#include <algorithm>
#include <cstdint>
#include <string>
#include <SDL3/SDL_events.h>
#include <jni.h>
#include <nlohmann/json.hpp>

#include "common/logging/log.h"
#include "common/types.h"
#include "graphics/gr2port/settings.h"
#include "input/input_handler.h"

namespace {

using json = nlohmann::json;
using Gr2Port::Settings::OnScreen;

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
