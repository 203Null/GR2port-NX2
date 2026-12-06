// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.junminlee2004.gr2port;

import android.app.Activity;
import android.content.Context;
import android.os.Bundle;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.view.ContextThemeWrapper;
import android.view.ViewGroup;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import org.libsdl.app.GR2portJoystickHandler;
import org.libsdl.app.SDLActivity;

// SDL's activity, which starts GR2port at libmain.so's SDL_main.
public class GR2portActivity extends SDLActivity {
    // Recompiled mode's generator in the APK: the tree packed, and a hash of all of it and of its
    // programs, which are native libraries of the APK, the only files an app may run. Each has a
    // link of the name the generator starts it by in the unpacked tree's toolchain/bin.
    private static final String GENERATOR = "recompiler.zip";
    private static final String GENERATOR_DIGEST = "recompiler.txt";
    private static final String[][] PROGRAMS = {
        {"clang", "libgr2port-llvm.so"},
        {"ld.lld", "libgr2port-llvm.so"},
        {"python3", "libgr2port-python.so"},
        {"scan", "libgr2port-scan.so"},
        {"recompile", "libgr2port-recompile.so"},
    };

    // The window of a build of the recompiled libraries, while one runs.
    private volatile Recompile recompile;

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
    // holds the game and userdata, code loads only from the internal one, the internal cache
    // holds what a build of the recompiled libraries works on, and the native libraries' folder
    // holds Turnip and libadrenotools' hooks.
    static void nameFolders(Activity activity) {
        try {
            Os.setenv("GR2PORT_APP_DIR", activity.getExternalFilesDir(null).getAbsolutePath(),
                true);
            Os.setenv("GR2PORT_CODE_DIR", activity.getFilesDir().getAbsolutePath(), true);
            Os.setenv("GR2PORT_CACHE_DIR", activity.getCacheDir().getAbsolutePath(), true);
            Os.setenv("GR2PORT_NATIVE_DIR", activity.getApplicationInfo().nativeLibraryDir, true);
        } catch (ErrnoException e) {
            Log.e("GR2port", "The folders could not be named", e);
        }
    }

    // The folders, the generator's hash when the APK holds one, by which GR2port tells whether
    // the recompiled libraries are this generator's, and the joystick handler, before SDL starts.
    // The launcher named the folders already when it ran first.
    @Override
    public void loadLibraries() {
        nameFolders(this);
        try (InputStream in = getAssets().open(GENERATOR_DIGEST)) {
            Os.setenv("GR2PORT_GENERATOR", new String(read(in), StandardCharsets.UTF_8), true);
        } catch (IOException | ErrnoException e) {
            Log.i("GR2port", "This app holds no generator of the recompiled libraries");
        }
        GR2portJoystickHandler.install();
        super.loadLibraries();
    }

    private static byte[] read(InputStream in) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        copy(in, bytes);
        return bytes.toByteArray();
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buffer = new byte[1 << 16];
        for (int count; (count = in.read(buffer)) > 0;) {
            out.write(buffer, 0, count);
        }
    }

    private static void delete(File file) {
        File[] inside = file.listFiles();
        if (inside != null) {
            for (File each : inside) {
                delete(each);
            }
        }
        file.delete();
    }

    // For libmain.so's build of the recompiled libraries, from its thread: the generator's tree
    // in the app's storage, unpacked from the APK unless the tree there is this APK's, which its
    // digest.txt, written last, tells. The links to the programs are made each time: an update of
    // the app moves its native libraries. Returns whether the tree is there.
    boolean unpackGenerator() {
        File tree = new File(getFilesDir(), "recompiler");
        File stamp = new File(tree, "digest.txt");
        try {
            byte[] digest;
            try (InputStream in = getAssets().open(GENERATOR_DIGEST)) {
                digest = read(in);
            }
            boolean unpacked = false;
            if (stamp.isFile()) {
                try (InputStream in = new FileInputStream(stamp)) {
                    unpacked = Arrays.equals(read(in), digest);
                }
            }
            if (!unpacked) {
                delete(tree);
                try (ZipInputStream zip = new ZipInputStream(getAssets().open(GENERATOR))) {
                    for (ZipEntry entry; (entry = zip.getNextEntry()) != null;) {
                        File file = new File(tree, entry.getName());
                        if (entry.isDirectory()) {
                            file.mkdirs();
                            continue;
                        }
                        file.getParentFile().mkdirs();
                        try (OutputStream out = new FileOutputStream(file)) {
                            copy(zip, out);
                        }
                    }
                }
            }
            File bin = new File(tree, "toolchain/bin");
            bin.mkdirs();
            for (String[] program : PROGRAMS) {
                File link = new File(bin, program[0]);
                link.delete();
                Os.symlink(getApplicationInfo().nativeLibraryDir + "/" + program[1],
                    link.getPath());
            }
            if (!unpacked) {
                try (OutputStream out = new FileOutputStream(stamp)) {
                    out.write(digest);
                }
            }
            return true;
        } catch (IOException | ErrnoException e) {
            Log.e("GR2port", "The generator could not be unpacked", e);
            return false;
        }
    }

    // The build's window, for libmain.so, which calls these from its thread: shown over the game's
    // surface with what is built, then with each step and its bar's length, of 1000 or below 0
    // for none yet; whether the player pressed its Cancel; and gone.
    void recompileShow(final byte[] title) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (recompile != null || mLayout == null) {
                    return;
                }
                Context context = new ContextThemeWrapper(GR2portActivity.this,
                    getResources().getIdentifier("Launcher", "style", getPackageName()));
                recompile = new Recompile(context, new String(title, StandardCharsets.UTF_8));
                mLayout.addView(recompile, new ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            }
        });
    }

    void recompileUpdate(final byte[] text, final int value) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (recompile != null) {
                    recompile.update(new String(text, StandardCharsets.UTF_8), value);
                }
            }
        });
    }

    boolean recompileCancelled() {
        Recompile window = recompile;
        return window != null && window.cancelled();
    }

    void recompileHide() {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (recompile != null) {
                    mLayout.removeView(recompile);
                    recompile = null;
                }
            }
        });
    }
}
