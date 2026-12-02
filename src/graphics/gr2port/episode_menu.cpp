// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <mutex>
#include <utility>
#include <vector>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>

#include "common/logging/log.h"
#include "core/game_check/game_patches.h"
#include "core/libraries/pad/pad.h"
#include "input/controller.h"

#include "graphics/gr2port/capture.h"
#include "graphics/gr2port/episode_menu.h"
#include "graphics/gr2port/hooks.h"

namespace Gr2Port::EpisodeMenu {

namespace {

using Libraries::Pad::OrbisPadButtonDataOffset;

// int FUN_015121f0(lua_State*): the scripts' debug print, which Print+DebugPrint Fixes hands them.
constexpr Hooks::Entry DebugPrint{0x15121f0, 6, Hooks::FramePrologue};

// The select shows while the debug print wrote within the last RecentFrames frames and the
// player's controls did not run within them.
constexpr u64 RecentFrames = 4;
std::atomic<u64> g_printed{0};
std::atomic<u64> g_controlled{0};

struct Key {
    SDL_Keycode key;
    OrbisPadButtonDataOffset button;
};

constexpr std::array Keys{
    Key{SDLK_UP, OrbisPadButtonDataOffset::Up},
    Key{SDLK_W, OrbisPadButtonDataOffset::Up},
    Key{SDLK_DOWN, OrbisPadButtonDataOffset::Down},
    Key{SDLK_S, OrbisPadButtonDataOffset::Down},
    Key{SDLK_RIGHT, OrbisPadButtonDataOffset::Right},
    Key{SDLK_D, OrbisPadButtonDataOffset::Right},
    Key{SDLK_RETURN, OrbisPadButtonDataOffset::Right},
    Key{SDLK_KP_ENTER, OrbisPadButtonDataOffset::Right},
    Key{SDLK_SPACE, OrbisPadButtonDataOffset::Right},
    Key{SDLK_LEFT, OrbisPadButtonDataOffset::Left},
    Key{SDLK_A, OrbisPadButtonDataOffset::Left},
    Key{SDLK_BACKSPACE, OrbisPadButtonDataOffset::Left},
    Key{SDLK_ESCAPE, OrbisPadButtonDataOffset::Left},
    Key{SDLK_PAGEUP, OrbisPadButtonDataOffset::L1},
    Key{SDLK_Q, OrbisPadButtonDataOffset::L1},
    Key{SDLK_PAGEDOWN, OrbisPadButtonDataOffset::R1},
    Key{SDLK_E, OrbisPadButtonDataOffset::R1},
};

// A mouse button's input, apart from the keys' codes.
constexpr u32 MouseInput = 0x80000000;

// The select reads its buttons once a frame: a wheel step holds its button PulseMs, then leaves it
// up PulseMs, so that each step lasts two frames or more at 30 frames a second.
constexpr u32 PulseMs = 70;
constexpr size_t MostSteps = 10;

std::mutex g_mutex;
// The keys and mouse buttons the select took, each with the pad button it holds.
std::vector<std::pair<u32, OrbisPadButtonDataOffset>> g_held;
std::deque<OrbisPadButtonDataOffset> g_steps;
Input::GameController* g_step_controller = nullptr;
OrbisPadButtonDataOffset g_step_button = OrbisPadButtonDataOffset::None;
bool g_stepping = false;

void PS4_SYSV_ABI OnDebugPrint(u32, const Hooks::Registers*, u64) {
    g_printed.store(Capture::Frames(), std::memory_order_relaxed);
}

bool Showing() {
    const u64 frame = Capture::Frames();
    const u64 printed = g_printed.load(std::memory_order_relaxed);
    return printed != 0 && frame <= printed + RecentFrames &&
           g_controlled.load(std::memory_order_relaxed) + RecentFrames < frame;
}

bool Holds(OrbisPadButtonDataOffset button) {
    return std::ranges::any_of(g_held,
                               [button](const auto& held) { return held.second == button; });
}

// Under g_mutex.
void Release(Input::GameController* controller, OrbisPadButtonDataOffset button) {
    if (!Holds(button) && g_step_button != button) {
        controller->Button(button, false);
    }
}

Uint32 SDLCALL Step(void*, SDL_TimerID, Uint32) {
    std::scoped_lock lock{g_mutex};
    if (g_step_button != OrbisPadButtonDataOffset::None) {
        const OrbisPadButtonDataOffset button = std::exchange(g_step_button, {});
        Release(g_step_controller, button);
        return PulseMs;
    }
    if (g_steps.empty()) {
        g_stepping = false;
        return 0;
    }
    g_step_button = g_steps.front();
    g_steps.pop_front();
    g_step_controller->Button(g_step_button, true);
    return PulseMs;
}

void AddStep(Input::GameController* controller, OrbisPadButtonDataOffset button) {
    std::scoped_lock lock{g_mutex};
    if (g_steps.size() < MostSteps) {
        g_steps.push_back(button);
    }
    g_step_controller = controller;
    if (!g_stepping) {
        g_stepping = SDL_AddTimer(1, Step, nullptr) != 0;
    }
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    if (!GamePatches::IsEnabled(GamePatches::EpisodeSelectPatch, {}, false)) {
        return;
    }
    if (!Hooks::Hooked(
            Hooks::ObserveEntry(module_base, DebugPrint, c, capacity, &OnDebugPrint, 0))) {
        LOG_ERROR(Render_Vulkan,
                  "GR2port: the debug print is not the expected code, so the episode select "
                  "takes no keys or mouse buttons");
    }
}

void OnPlayerControls() {
    g_controlled.store(Capture::Frames(), std::memory_order_relaxed);
}

bool OnInput(const SDL_Event& event, Input::GameController* controller) {
    u32 input = 0;
    OrbisPadButtonDataOffset button = OrbisPadButtonDataOffset::None;
    bool down = false;
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        const auto key =
            std::ranges::find_if(Keys, [&event](const Key& k) { return k.key == event.key.key; });
        if (key == Keys.end()) {
            return false;
        }
        input = event.key.key;
        button = key->button;
        down = event.key.down;
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (event.button.button != SDL_BUTTON_LEFT && event.button.button != SDL_BUTTON_RIGHT) {
            return false;
        }
        input = MouseInput | event.button.button;
        button = event.button.button == SDL_BUTTON_LEFT ? OrbisPadButtonDataOffset::Right
                                                        : OrbisPadButtonDataOffset::Left;
        down = event.button.down;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (event.wheel.y == 0.0f || !Showing()) {
            return false;
        }
        AddStep(controller, event.wheel.y > 0.0f ? OrbisPadButtonDataOffset::Up
                                                 : OrbisPadButtonDataOffset::Down);
        return true;
    default:
        return false;
    }
    std::scoped_lock lock{g_mutex};
    const auto taken =
        std::ranges::find_if(g_held, [input](const auto& held) { return held.first == input; });
    if (!down) {
        if (taken == g_held.end()) {
            return false;
        }
        g_held.erase(taken);
        Release(controller, button);
        return true;
    }
    // A key's repeats are taken with its first press.
    if (taken != g_held.end()) {
        return true;
    }
    if (!Showing()) {
        return false;
    }
    g_held.emplace_back(input, button);
    controller->Button(button, true);
    return true;
}

} // namespace Gr2Port::EpisodeMenu
