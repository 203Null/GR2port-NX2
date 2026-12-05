// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.junminlee2004.gr2port;

import android.app.Activity;
import android.os.Bundle;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import org.libsdl.app.GR2portJoystickHandler;
import org.libsdl.app.SDLActivity;

// SDL's activity, which starts GR2port at libmain.so's SDL_main.
public class GR2portActivity extends SDLActivity {
    // SDL3 is linked into libmain.so, so that is the one library to load.
    @Override
    protected String[] getLibraries() {
        return new String[] {"main"};
    }

    // The on screen controls, over the game's surface. Without the libraries SDL shows what is
    // wrong in place of the game.
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (!mBrokenLibraries && mLayout != null && mSurface != null) {
            OnScreenControls.attach(this, mLayout, mSurface, mSurface);
        }
    }

    // Names GR2port's folders, which it reads as libmain.so loads: the app's external files folder
    // holds the game and userdata, code loads only from the internal one, and the native
    // libraries' folder holds Turnip and libadrenotools' hooks.
    static void nameFolders(Activity activity) {
        try {
            Os.setenv("GR2PORT_APP_DIR", activity.getExternalFilesDir(null).getAbsolutePath(),
                true);
            Os.setenv("GR2PORT_CODE_DIR", activity.getFilesDir().getAbsolutePath(), true);
            Os.setenv("GR2PORT_NATIVE_DIR", activity.getApplicationInfo().nativeLibraryDir, true);
        } catch (ErrnoException e) {
            Log.e("GR2port", "The folders could not be named", e);
        }
    }

    // The folders and the joystick handler, before SDL starts. The launcher named the folders
    // already when it ran first.
    @Override
    public void loadLibraries() {
        nameFolders(this);
        GR2portJoystickHandler.install();
        super.loadLibraries();
    }
}
