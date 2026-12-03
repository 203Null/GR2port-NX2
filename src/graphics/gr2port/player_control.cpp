// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <cmath>

#include "common/logging/log.h"
#include "input/game_functions.h"
#include "input/light_bar.h"

#include "graphics/gr2port/episode_menu.h"
#include "graphics/gr2port/hooks.h"
#include "graphics/gr2port/player_control.h"
#include "graphics/gr2port/settings.h"

namespace Gr2Port::PlayerControl {

namespace {

// void FUN_008f6430(controls, ...): the player's controls, once a frame.
constexpr Hooks::Entry Controls{0x8f6430, 6, Hooks::FramePrologue};

// The Controls option's control type, an int, 0 to 4 for Type A to Type E.
constexpr VAddr ControlType = 0x1f2cab8;

// The player's gravity style in the controls, a u32: 0 Normal, 1 Lunar, 2 Jupiter. The controls
// write a change to + 0x5548 and move it here in the same frame, setting + 0x5548 to 3.
constexpr u64 StyleOffset = 0x5540;

// The health bar's values, which the player's frame (FUN_008ffab0) writes: the most health and the
// health, ints, and the share of the most below which the bar sounds its alarm (FUN_016fa770).
constexpr VAddr MostHealth = 0x1ec24dc;
constexpr VAddr AlarmShare = 0x1ec24e0;
constexpr VAddr Health = 0x1ec24e4;

// The Controller Sensitivity sliders' values, floats from 0 to 2 with 1 by default: the sliders'
// places, 0 to 100, times 0.02.
constexpr VAddr CameraSensitivity = 0x1f2cac8;
constexpr VAddr MotionSensitivity = 0x1f2cacc;

// void FUN_0130ddb0(system): hands the game the values of the System pages' rows as a page
// closes. Each page fills its rows from the game's values as it opens (FUN_0130ebd0).
constexpr Hooks::Entry KeepValues{0x130ddb0, 6, Hooks::FramePrologueR14};

VAddr g_base = 0;
std::atomic<u32> g_kept_type{0};
// The sensitivities of the settings, in percent of the game's default.
std::atomic<u32> g_camera{100};
std::atomic<u32> g_motion{100};

float& GameValue(VAddr address) {
    return *reinterpret_cast<float*>(g_base + address - Hooks::CodeBase);
}

u32 Percent(float value) {
    return static_cast<u32>(std::lround(std::clamp(value, 0.0f, 2.0f) * 50.0f)) * 2;
}

// Whether the health is as low as the health bar's alarm takes it. The health is 0 from the
// game's start until the player's first frame, so a health of 0 counts as unknown.
bool LowHealth() {
    const s32 most = *reinterpret_cast<const s32*>(g_base + MostHealth - Hooks::CodeBase);
    const s32 health = *reinterpret_cast<const s32*>(g_base + Health - Hooks::CodeBase);
    return health > 0 && most > 0 &&
           static_cast<float>(health) / static_cast<float>(most) < GameValue(AlarmShare);
}

void PS4_SYSV_ABI OnControls(u32, const Hooks::Registers* registers, u64) {
    EpisodeMenu::OnPlayerControls();
    // A save's options and the game's defaults replace the sensitivities as they load: the
    // settings' come back each frame.
    GameValue(CameraSensitivity) = static_cast<float>(g_camera.load()) / 100.0f;
    GameValue(MotionSensitivity) = static_cast<float>(g_motion.load()) / 100.0f;
    const u32 type = *reinterpret_cast<const u32*>(g_base + ControlType - Hooks::CodeBase);
    const u32 style = *reinterpret_cast<const u32*>(registers->rdi + StyleOffset);
    if (type >= Input::GameFunctions::TypeCount || style > 2) {
        return;
    }
    Input::GameFunctions::SetGameState(type, static_cast<Input::GameFunctions::Style>(style));
    Input::LightBar::SetPlayer(static_cast<Input::GameFunctions::Style>(style), LowHealth());
    if (g_kept_type.exchange(type) != type) {
        Settings::Values values = Settings::Get();
        values.mouse.control_type = type;
        Settings::Set(values);
    }
}

// The sensitivities the player picked on the System pages become the settings'.
void PS4_SYSV_ABI OnKeepValues(u32, const Hooks::Arguments*, u64) {
    const u32 camera = Percent(GameValue(CameraSensitivity));
    const u32 motion = Percent(GameValue(MotionSensitivity));
    const bool camera_changed = g_camera.exchange(camera) != camera;
    const bool motion_changed = g_motion.exchange(motion) != motion;
    if (camera_changed || motion_changed) {
        Settings::Update([camera, motion](Settings::Values& values) {
            values.mouse.camera_sensitivity = camera;
            values.mouse.motion_sensitivity = motion;
        });
    }
}

} // namespace

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const Settings::Mouse mouse = Settings::Get().mouse;
    g_kept_type.store(mouse.control_type);
    g_camera.store(mouse.camera_sensitivity);
    g_motion.store(mouse.motion_sensitivity);
    Input::GameFunctions::SetControlType(mouse.control_type);
    const Hooks::Result result =
        Hooks::ObserveEntry(module_base, Controls, c, capacity, &OnControls, 0);
    if (!Hooks::Hooked(result)) {
        LOG_ERROR(Render_Vulkan, "GR2port: the player's controls are not the expected code");
        return false;
    }
    if (!Hooks::Hooked(
            Hooks::ObserveReturn(module_base, KeepValues, c, capacity, &OnKeepValues, 0))) {
        LOG_ERROR(Render_Vulkan, "GR2port: the System pages' values are not the expected code");
        return false;
    }
    return true;
}

} // namespace Gr2Port::PlayerControl
