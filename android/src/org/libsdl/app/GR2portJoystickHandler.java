// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

package org.libsdl.app;

import android.view.InputDevice;
import android.view.MotionEvent;

// SDL's joystick handler with only the device's lookup under the handler's lock, as upstream SDL
// handles motion events now. SDL's own handleMotionEvent holds that lock while it hands the axes to
// the native side, which takes SDL's joystick lock; SDL's thread holds the joystick lock when it
// calls pollInputDevices, every 3 seconds, which waits for the handler's lock. A stick moved at
// that moment froze the game.
public class GR2portJoystickHandler extends SDLJoystickHandler {
    // Before SDL starts: SDL makes its own handler only when none is set.
    public static void install() {
        if (!(SDLControllerManager.mJoystickHandler instanceof GR2portJoystickHandler)) {
            SDLControllerManager.mJoystickHandler = new GR2portJoystickHandler();
        }
    }

    private synchronized SDLJoystick lookUp(int device_id) {
        return getJoystick(device_id);
    }

    // SDL's handleMotionEvent, without its lock. A joystick's axes and hats stay as they are once
    // pollInputDevices has listed it.
    @Override
    boolean handleMotionEvent(MotionEvent event) {
        int actionPointerIndex = event.getActionIndex();
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_MOVE) {
            SDLJoystick joystick = lookUp(event.getDeviceId());
            if (joystick != null) {
                for (int i = 0; i < joystick.axes.size(); i++) {
                    InputDevice.MotionRange range = joystick.axes.get(i);
                    // The value normalized to -1...1.
                    float value = (event.getAxisValue(range.getAxis(), actionPointerIndex)
                                   - range.getMin()) / range.getRange() * 2.0f - 1.0f;
                    SDLControllerManager.onNativeJoy(joystick.device_id, i, value);
                }
                for (int i = 0; i < joystick.hats.size() / 2; i++) {
                    int hatX = Math.round(
                        event.getAxisValue(joystick.hats.get(2 * i).getAxis(), actionPointerIndex));
                    int hatY = Math.round(event.getAxisValue(
                        joystick.hats.get(2 * i + 1).getAxis(), actionPointerIndex));
                    SDLControllerManager.onNativeHat(joystick.device_id, i, hatX, hatY);
                }
            }
        }
        return true;
    }
}
