// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <SDL3/SDL_gamepad.h>

#include "common/types.h"

namespace Libraries::AudioOut {
struct PortOut;
}

/// Plays the pad speaker port on a DualShock 4 or DualSense on Bluetooth, which has no audio
/// device on PC: the sound goes into the pad's own HID output reports.
namespace Input::PadSpeaker {

/// Opens a stream to a Sony pad on Bluetooth. Other pads get none.
void Attach(SDL_Gamepad* pad);
/// Closes the pad's stream, before SDL closes the pad.
void Detach(SDL_Gamepad* pad);

/// Sends a pad speaker port's buffer to its user's wireless pad. Returns false when the port
/// plays on its own audio device instead.
bool Output(const Libraries::AudioOut::PortOut& port);

/// SDL_RumbleGamepad and SDL_SetGamepadLED. A DualShock 4 that plays sound takes them in its
/// stream's reports, since SDL's reports turn its speaker off.
bool Rumble(SDL_Gamepad* pad, u16 low, u16 high, u32 duration_ms);
bool SetLed(SDL_Gamepad* pad, u8 r, u8 g, u8 b);

} // namespace Input::PadSpeaker
