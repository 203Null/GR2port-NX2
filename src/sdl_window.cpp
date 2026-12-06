// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstdint>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <cmrc/cmrc.hpp>
#include <stb_image.h>

#include "common/assert.h"
#include "common/elf_info.h"
#include "common/io_file.h"
#include "common/logging/formatter.h"
#include "common/scope_exit.h"
#include "core/debug_state.h"
#include "core/devtools/layer.h"
#include "core/emulator_settings.h"
#include "core/game_check/arrival_hang.h"
#include "core/libraries/kernel/time.h"
#include "core/libraries/pad/pad.h"
#include "core/libraries/system/userservice.h"
#include "core/prompt_packs/prompt_packs.h"
#include "imgui/renderer/imgui_core.h"
#include "input/controller.h"
#include "input/input_handler.h"
#include "input/input_mouse.h"
#include "input/light_bar.h"
#include "sdl_window.h"

#include "graphics/gr2port/episode_menu.h"
#include "graphics/gr2port/screenshot.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/window.h"

#include <core/emulator_settings.h>
#include "core/libraries/keyboard/keyboard.h"
#include "core/libraries/mouse/sdl_mouse.h"

CMRC_DECLARE(res);

namespace Frontend {

using namespace Libraries::Pad;

static OrbisPadButtonDataOffset SDLGamepadToOrbisButton(u8 button) {
    using OPBDO = OrbisPadButtonDataOffset;

    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        return OPBDO::Down;
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        return OPBDO::Up;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        return OPBDO::Left;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        return OPBDO::Right;
    case SDL_GAMEPAD_BUTTON_SOUTH:
        return OPBDO::Cross;
    case SDL_GAMEPAD_BUTTON_NORTH:
        return OPBDO::Triangle;
    case SDL_GAMEPAD_BUTTON_WEST:
        return OPBDO::Square;
    case SDL_GAMEPAD_BUTTON_EAST:
        return OPBDO::Circle;
    case SDL_GAMEPAD_BUTTON_START:
        return OPBDO::Options;
    case SDL_GAMEPAD_BUTTON_TOUCHPAD:
        return OPBDO::TouchPad;
    case SDL_GAMEPAD_BUTTON_BACK:
        return OPBDO::TouchPad;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        return OPBDO::L1;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
        return OPBDO::R1;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK:
        return OPBDO::L3;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK:
        return OPBDO::R3;
    default:
        return OPBDO::None;
    }
}

static Uint32 SDLCALL PollController(void* userdata, SDL_TimerID timer_id, Uint32 interval) {
    auto* controller = reinterpret_cast<Input::GameController*>(userdata);
    controller->PollState();
    return interval;
}

static Uint32 SDLCALL PollControllerLightColour(void* userdata, SDL_TimerID timer_id,
                                                Uint32 interval) {
    auto* controller = reinterpret_cast<Input::GameController*>(userdata);
    controller->PollLightColour();
    return interval;
}

WindowSDL::WindowSDL(Input::GameControllers* controllers_) : controllers{*controllers_} {
    if (!SDL_SetHint(SDL_HINT_APP_NAME, "GR2port")) {
        UNREACHABLE_MSG("Failed to set SDL window hint: {}", SDL_GetError());
    }
#ifdef __ANDROID__
    // Touches stay touches and a mouse stays a mouse: the touchscreen is the game's touchpad
    // (OnTouchscreen), and a mouse SDL made of its touches would turn the camera.
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
    // The sound device takes the game's own period of 256 frames instead of SDL's 20 ms, of which
    // SDL keeps two queued: on the Retroid Pocket 6, 30 ms less delay.
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "256");
    // The game stays in landscape on a phone held upright: without the hint SDL lets a window
    // that can be resized turn with the device.
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#endif
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        UNREACHABLE_MSG("Failed to initialize SDL video subsystem: {}", SDL_GetError());
    }
    // On macOS, the future Intel compatibility environment does not include camera frameworks.
    // Just skip initializing it entirely, no point in splitting old vs new OS versions here.
#ifndef __APPLE__
    if (!SDL_Init(SDL_INIT_CAMERA)) {
        LOG_ERROR(Input, "Failed to initialize SDL camera subsystem: {}", SDL_GetError());
    }
#endif
    SDL_InitSubSystem(SDL_INIT_AUDIO);

    // GR2port: the game is played in one window, which the renderer shows when it starts.
    window = Gr2Port::Window::Open();
    if (window == nullptr) {
        UNREACHABLE_MSG("Failed to create window handle: {}", SDL_GetError());
    }

    SDL_SetWindowMinimumSize(window, 640, 360);
    SDL_GetWindowSizeInPixels(window, &width, &height);

    SDL_InitSubSystem(SDL_INIT_GAMEPAD);
#ifdef __ANDROID__
    // The device's own motion sensors, for a pad without them.
    SDL_InitSubSystem(SDL_INIT_SENSOR);
#endif

    // input handler init-s
    Input::ControllerOutput::LinkJoystickAxes();
    Input::ParseInputConfig(std::string(Common::ElfInfo::Instance().GameSerial()));
    Input::SetMouseDpi(static_cast<float>(Gr2Port::Settings::Get().mouse.dpi) / 100.0f);

    // Apply the mouse mode requested by mouse_default_mode in the input config.
    const auto default_mouse_mode = Input::GetMouseMode();
    if (default_mouse_mode == Input::MouseMode::Joystick ||
        default_mouse_mode == Input::MouseMode::Gyro) {
        SDL_SetWindowRelativeMouseMode(this->GetSDLWindow(), true);
    }

    if (EmulatorSettings.IsBackgroundControllerInput()) {
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    }
}

WindowSDL::~WindowSDL() = default;

void WindowSDL::SetIcon(std::span<const u8> png_data) {
    if (png_data.empty()) {
        LOG_WARNING(Core, "No window icon data available, using default icon.");
        SetDefaultWindowIcon(window);
        return;
    }
    SetWindowIcon(window, std::vector<u8>(png_data.begin(), png_data.end()));
}

#ifdef __ANDROID__
namespace {

// Main thread: the fingers that hold the touchpad's two touches (0 where none does), and the
// finger that is ImGui's mouse (0 while none is down).
std::array<SDL_FingerID, 2> g_touchpad_fingers{};
SDL_FingerID g_mouse_finger = 0;

// ImGui's mouse from the finger that went down while no other was, as SDL would make it: a move
// to the finger, and the left button as it goes down or up. Returns whether ImGui takes the event.
bool FingerToImGui(const SDL_TouchFingerEvent& finger) {
    SDL_Window* const window = SDL_GetWindowFromID(finger.windowID);
    int width = 0;
    int height = 0;
    if (window == nullptr || !SDL_GetWindowSize(window, &width, &height)) {
        return false;
    }
    const float x = std::clamp(finger.x, 0.0f, 1.0f) * static_cast<float>(width);
    const float y = std::clamp(finger.y, 0.0f, 1.0f) * static_cast<float>(height);
    bool taken = false;
    if (finger.type != SDL_EVENT_FINGER_UP && finger.type != SDL_EVENT_FINGER_CANCELED) {
        SDL_Event motion{};
        motion.motion.type = SDL_EVENT_MOUSE_MOTION;
        motion.motion.timestamp = finger.timestamp;
        motion.motion.windowID = finger.windowID;
        motion.motion.which = SDL_TOUCH_MOUSEID;
        motion.motion.x = x;
        motion.motion.y = y;
        taken = ImGui::Core::ProcessEvent(&motion);
    }
    if (finger.type != SDL_EVENT_FINGER_MOTION) {
        SDL_Event button{};
        button.button.type = finger.type == SDL_EVENT_FINGER_DOWN ? SDL_EVENT_MOUSE_BUTTON_DOWN
                                                                  : SDL_EVENT_MOUSE_BUTTON_UP;
        button.button.timestamp = finger.timestamp;
        button.button.windowID = finger.windowID;
        button.button.which = SDL_TOUCH_MOUSEID;
        button.button.button = SDL_BUTTON_LEFT;
        button.button.down = finger.type == SDL_EVENT_FINGER_DOWN;
        button.button.clicks = 1;
        button.button.x = x;
        button.button.y = y;
        taken = ImGui::Core::ProcessEvent(&button);
    }
    return taken;
}

// The touchscreen's first two fingers each hold one of the touchpad's two touches while they are
// down, so that the game's own flick, tap and hold detection sees real touches. A finger that
// lands where ImGui takes the mouse is the menu's alone.
void OnTouchscreen(const SDL_TouchFingerEvent& finger, Input::GameController* pad) {
    bool on_menu = false;
    if (finger.type == SDL_EVENT_FINGER_DOWN && g_mouse_finger == 0) {
        g_mouse_finger = finger.fingerID;
    }
    if (finger.fingerID == g_mouse_finger) {
        on_menu = FingerToImGui(finger);
    }
    const bool down =
        finger.type == SDL_EVENT_FINGER_DOWN || finger.type == SDL_EVENT_FINGER_MOTION;
    if (!down && finger.fingerID == g_mouse_finger) {
        g_mouse_finger = 0;
    }
    auto slot = std::ranges::find(g_touchpad_fingers, finger.fingerID);
    if (finger.type == SDL_EVENT_FINGER_DOWN && !on_menu && slot == g_touchpad_fingers.end()) {
        slot = std::ranges::find(g_touchpad_fingers, SDL_FingerID{0});
        if (slot != g_touchpad_fingers.end()) {
            *slot = finger.fingerID;
        }
    }
    if (slot == g_touchpad_fingers.end()) {
        return;
    }
    pad->SetTouchpadState(static_cast<int>(slot - g_touchpad_fingers.begin()), down,
                          std::clamp(finger.x, 0.0f, 1.0f), std::clamp(finger.y, 0.0f, 1.0f));
    if (!down) {
        *slot = 0;
    }
}

// The on screen controls' pad as the event says it now is (OnScreenControls.java): player 1's
// buttons that changed, the triggers with theirs, and the sticks that moved. Its Share button takes
// a screenshot, as a PlayStation's does.
void OnScreenPad(const SDL_UserEvent& event, Input::GameController* pad) {
    using Libraries::Pad::OrbisPadButtonDataOffset;
    constexpr u32 Share = 0x1000000;
    constexpr u32 RestSticks = 0x80808080;
    static u32 held = 0;
    static u32 sticks = RestSticks;
    const u32 buttons = static_cast<u32>(event.code);
    const u32 changed = buttons ^ held;
    held = buttons;
    for (u32 bits = changed & ~Share; bits != 0; bits &= bits - 1) {
        const auto button = static_cast<OrbisPadButtonDataOffset>(bits & (~bits + 1));
        const bool down = (buttons & static_cast<u32>(button)) != 0;
        if (button == OrbisPadButtonDataOffset::L2) {
            pad->Axis(Input::Axis::TriggerLeft, down ? 255 : 0, false);
        } else if (button == OrbisPadButtonDataOffset::R2) {
            pad->Axis(Input::Axis::TriggerRight, down ? 255 : 0, false);
        }
        pad->Button(button, down);
    }
    if ((changed & buttons & Share) != 0) {
        Gr2Port::Screenshot::Request();
    }
    const u32 moved = static_cast<u32>(reinterpret_cast<std::uintptr_t>(event.data1));
    for (u32 axis = 0; axis < 4; axis++) {
        const u32 value = (moved >> (8 * axis)) & 0xff;
        if (value != ((sticks >> (8 * axis)) & 0xff)) {
            pad->Axis(static_cast<Input::Axis>(axis), static_cast<int>(value), false);
        }
    }
    sticks = moved;
}

} // Anonymous namespace
#endif

void WindowSDL::WaitEvent() {
    // Called on main thread
    SDL_Event event;

#ifdef __ANDROID__
    // On Android SDL's wait never sleeps: each pass pumps the events, which posts the wake its
    // wait then takes, and the thread spins a whole core. A poll with a millisecond's sleep when
    // there is nothing to take keeps the pads and the touchscreen within a millisecond.
    if (!SDL_PollEvent(&event)) {
        SDL_Delay(1);
        return;
    }
#else
    if (!SDL_WaitEvent(&event)) {
        return;
    }
#endif

    PromptPacks::OnInput(event);
    if (Libraries::Mouse::PushSDLEvent(event) || Libraries::Keyboard::PushSDLEvent(event)) {
        return;
    }

    if (ImGui::Core::ProcessEvent(&event)) {
        return;
    }

    switch (event.type) {
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_MAXIMIZED:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
        OnResize();
        break;
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_EXPOSED:
        is_shown = event.type == SDL_EVENT_WINDOW_EXPOSED;
        OnResize();
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        Gr2Port::Window::OnFocusGained();
        break;
    case SDL_EVENT_MOUSE_MOTION:
        Input::OnMouseMotion(event.motion.xrel, event.motion.yrel);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_MOUSE_WHEEL_OFF:
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        OnKeyboardMouseInput(&event);
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
    case SDL_EVENT_GAMEPAD_REMOVED:
        controllers.TryOpenSDLControllers();
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
    case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
    case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
    case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
    case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
        OnGamepadEvent(&event);
        break;
#ifdef __ANDROID__
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
        OnTouchscreen(event.tfinger, controllers[0]);
        break;
    case SDL_EVENT_SENSOR_UPDATE:
        controllers.OnDeviceSensor(event.sensor);
        break;
    case SDL_EVENT_ON_SCREEN_PAD:
        OnScreenPad(event.user, controllers[0]);
        break;
#endif
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
    case SDL_EVENT_QUIT:
        is_open = false;
        break;
    case SDL_EVENT_QUIT_DIALOG:
        Overlay::ToggleQuitWindow();
        break;
    case SDL_EVENT_BAD_DUMP:
        Gr2Port::GameCheck::ArrivalHang::Tell(window);
        is_open = false;
        break;
    case SDL_EVENT_TOGGLE_FULLSCREEN: {
        // GR2port: the display settings choose the fullscreen mode.
        Gr2Port::Window::ToggleFullscreen();
        break;
    }
    case SDL_EVENT_TOGGLE_PAUSE:
        if (DebugState.IsGuestThreadsPaused()) {
            LOG_INFO(Frontend, "Game Resumed");
            DebugState.ResumeGuestThreads();
        } else {
            LOG_INFO(Frontend, "Game Paused");
            DebugState.PauseGuestThreads();
        }
        break;
    case SDL_EVENT_TOGGLE_SIMPLE_FPS:
        Overlay::ToggleSimpleFps();
        break;
    case SDL_EVENT_RELOAD_INPUTS:
        Input::ParseInputConfig(std::string(Common::ElfInfo::Instance().GameSerial()));
        break;
    case SDL_EVENT_MOUSE_TO_TOUCHPAD_SWIPE: {
        // GR2port: swipes take the left button and a free cursor, so the mouse stops turning the
        // camera while they are on.
        const bool swipe = !Input::IsTouchpadSwipeEnabled();
        Input::EnableTouchpadSwipe(swipe);
        Input::SetMouseMode(swipe ? Input::MouseMode::Off : Input::MouseMode::Joystick);
        SDL_SetWindowRelativeMouseMode(this->GetSDLWindow(), !swipe);
        break;
    }
    default:
        break;
    }
}

void WindowSDL::InitTimers() {
    for (int i = 0; i < 4; ++i) {
        SDL_AddTimer(4, &PollController, controllers[i]);
    }
    SDL_AddTimer(33, Input::MousePolling, (void*)controllers[0]);
    Input::LightBar::Start(controllers[0]);
}

void WindowSDL::RequestKeyboard() {
    if (keyboard_grab == 0) {
        SDL_RunOnMainThread(
            [](void* userdata) { SDL_StartTextInput(static_cast<SDL_Window*>(userdata)); }, window,
            true);
    }
    keyboard_grab++;
}

void WindowSDL::ReleaseKeyboard() {
    ASSERT(keyboard_grab > 0);
    keyboard_grab--;
    if (keyboard_grab == 0) {
        SDL_RunOnMainThread(
            [](void* userdata) { SDL_StopTextInput(static_cast<SDL_Window*>(userdata)); }, window,
            true);
    }
}

void WindowSDL::OnResize() {
    SDL_GetWindowSizeInPixels(window, &width, &height);
}

Uint32 wheelOffCallback(void* og_event, Uint32 timer_id, Uint32 interval) {
    SDL_Event off_event = *(SDL_Event*)og_event;
    off_event.type = SDL_EVENT_MOUSE_WHEEL_OFF;
    SDL_PushEvent(&off_event);
    delete (SDL_Event*)og_event;
    return 0;
}

void WindowSDL::OnKeyboardMouseInput(const SDL_Event* event) {
    using Libraries::Pad::OrbisPadButtonDataOffset;

    if (Gr2Port::EpisodeMenu::OnInput(*event, controllers[0])) {
        return;
    }

    // Touchpad swipe emulation intercepts left-button (touchscreen) presses on the first pad,
    // independent of the mouse mode. Everything else passes through.
    if (Input::IsTouchpadSwipeEnabled() &&
        (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN || event->type == SDL_EVENT_MOUSE_BUTTON_UP) &&
        event->button.button == SDL_BUTTON_LEFT) {
        if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            Input::TouchpadSwipeOnFingerDown(controllers[0], event->button.x, event->button.y);
        } else {
            Input::TouchpadSwipeOnFingerUp(controllers[0], event->button.x, event->button.y);
        }
        return;
    }

    // get the event's id, if it's keyup or keydown
    const bool input_down = event->type == SDL_EVENT_KEY_DOWN ||
                            event->type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                            event->type == SDL_EVENT_MOUSE_WHEEL;
    Input::InputEvent input_event = Input::InputBinding::GetInputEventFromSDLEvent(*event);

    // if it's a wheel event, make a timer that turns it off after a set time
    if (event->type == SDL_EVENT_MOUSE_WHEEL) {
        const SDL_Event* copy = new SDL_Event(*event);
        SDL_AddTimer(33, wheelOffCallback, (void*)copy);
    }

    // add/remove it from the list
    bool inputs_changed = Input::UpdatePressedKeys(input_event);

    // update bindings
    if (inputs_changed) {
        Input::ActivateOutputsFromInputs();
    }
}

void WindowSDL::OnGamepadEvent(const SDL_Event* event) {
    bool input_down = event->type == SDL_EVENT_GAMEPAD_AXIS_MOTION ||
                      event->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    Input::InputEvent input_event = Input::InputBinding::GetInputEventFromSDLEvent(*event);

    // the touchpad button shouldn't be rebound to anything else,
    // as it would break the entire touchpad handling
    // You can still bind other things to it though
    if (event->gbutton.button == SDL_GAMEPAD_BUTTON_TOUCHPAD) {
        controllers[controllers.GetGamepadIndexFromJoystickId(event->gbutton.which)]->Button(
            OrbisPadButtonDataOffset::TouchPad, input_down);
        return;
    }

    u8 gamepad;

    switch (event->type) {
    case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
        switch ((SDL_SensorType)event->gsensor.sensor) {
        case SDL_SENSOR_GYRO:
            gamepad = controllers.GetGamepadIndexFromJoystickId(event->gsensor.which);
            if (gamepad < 5) {
                controllers[gamepad]->UpdateSensorGyro(event->gsensor.data);
            }
            break;
        case SDL_SENSOR_ACCEL:
            gamepad = controllers.GetGamepadIndexFromJoystickId(event->gsensor.which);
            if (gamepad < 5) {
                controllers[gamepad]->UpdateAcceleration(event->gsensor.data);
            }
            break;
        default:
            break;
        }
        return;
    case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
    case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
    case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
        controllers[controllers.GetGamepadIndexFromJoystickId(event->gtouchpad.which)]
            ->SetTouchpadState(event->gtouchpad.finger,
                               event->type != SDL_EVENT_GAMEPAD_TOUCHPAD_UP, event->gtouchpad.x,
                               event->gtouchpad.y);
        return;
    default:
        break;
    }

    // add/remove it from the list
    bool inputs_changed = Input::UpdatePressedKeys(input_event);

    if (inputs_changed) {
        // update bindings
        Input::ActivateOutputsFromInputs();
    }
}

#ifndef __APPLE__
void SetWindowIcon(SDL_Window* window, const std::vector<u8>& png) {
    int imageWidth = 0;
    int imageHeight = 0;
    constexpr int numChannels = 4;
    unsigned char* imageData = stbi_load_from_memory(png.data(), png.size(), &imageWidth,
                                                     &imageHeight, nullptr, numChannels);
    if (imageData == nullptr) {
        LOG_ERROR(Core, "Failed to load window icon image: {}", stbi_failure_reason());
        return;
    }
    SCOPE_EXIT {
        stbi_image_free(imageData);
    };

    SDL_Surface* surface = SDL_CreateSurfaceFrom(imageWidth, imageHeight, SDL_PIXELFORMAT_RGBA32,
                                                 imageData, imageWidth * numChannels);
    if (surface == nullptr) {
        LOG_ERROR(Core, "Failed to create SDL surface for window icon: {}", SDL_GetError());
    }
    if (!SDL_SetWindowIcon(window, surface)) {
        LOG_ERROR(Core, "Failed to set SDL window icon: {}", SDL_GetError());
    }
    SDL_DestroySurface(surface);
}
#endif

void SetDefaultWindowIcon(SDL_Window* window) {
    const auto resource = cmrc::res::get_filesystem();
    const auto file = resource.open("src/resources/gr2port.png");
    const std::vector<u8> texData = std::vector<u8>(file.begin(), file.end());
    SetWindowIcon(window, texData);
}

} // namespace Frontend
