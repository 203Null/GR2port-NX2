// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <atomic>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_timer.h>

#include "common/logging/log.h"
#include "input/controller.h"
#include "input/light_bar.h"

namespace Input::LightBar {

namespace {

/// By gravity style: Normal, Lunar, Jupiter.
constexpr std::array<Colour, 3> StyleColours{{{255, 200, 90}, {90, 170, 255}, {255, 72, 0}}};
constexpr Colour Red{255, 0, 0};
constexpr Colour Dark{0, 0, 0};

constexpr Uint32 TickMs = 100;
/// A flash is red for three ticks, then dark for three.
constexpr u32 FlashTicks = 3;
/// The player's frames stop in pauses, menus and loads, and the flashing stops with them.
constexpr u64 FrameGapMs = 250;

std::atomic<u32> g_style{0};
std::atomic<bool> g_low_health{false};
/// SDL's time of the player's last frame, 0 before the first.
std::atomic<u64> g_frame_ms{0};
std::atomic<bool> g_stopped{false};
/// The timer thread's count of the ticks spent flashing.
u32 g_flash_tick = 0;

Uint32 SDLCALL Tick(void* controller, SDL_TimerID, Uint32 interval) {
    if (g_stopped.load(std::memory_order_relaxed)) {
        return 0;
    }
    const u64 frame_ms = g_frame_ms.load(std::memory_order_relaxed);
    if (frame_ms == 0) {
        return interval;
    }
    Colour colour = StyleColours[g_style.load(std::memory_order_relaxed)];
    if (g_low_health.load(std::memory_order_relaxed) && SDL_GetTicks() < frame_ms + FrameGapMs) {
        colour = g_flash_tick++ / FlashTicks % 2 == 0 ? Red : Dark;
    } else {
        g_flash_tick = 0;
    }
    // Each tick writes the colour: SDL sends it only when it differs from the pad's last colour or
    // 5 seconds have passed, so a reconnected or reset pad takes it back within a tick.
    static_cast<GameController*>(controller)->SetLightBarRGB(colour);
    return interval;
}

} // namespace

void SetPlayer(GameFunctions::Style style, bool low_health) {
    g_style.store(static_cast<u32>(style), std::memory_order_relaxed);
    g_low_health.store(low_health, std::memory_order_relaxed);
    g_frame_ms.store(SDL_GetTicks(), std::memory_order_relaxed);
}

void Start(GameController* controller) {
    if (SDL_AddTimer(TickMs, Tick, controller) == 0) {
        LOG_ERROR(Input, "The light bar timer failed: {}", SDL_GetError());
    }
}

void Stop() {
    g_stopped.store(true, std::memory_order_relaxed);
}

} // namespace Input::LightBar
