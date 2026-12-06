#!/bin/sh
# SPDX-FileCopyrightText: Copyright 2026 GR2port
# SPDX-License-Identifier: GPL-2.0-or-later

# The Android app from an Android build: SDL's Java glue (externals/sdl3) and GR2port's activities
# (android/), compiled with javac and d8, the app's icon (android/res), the launcher's art
# (src/resources/launcher) and the native libraries without their debug information:
# the build's libmain.so and libadrenotools' hooks, Turnip when ANDROID_TURNIP names its
# libvulkan_freedreno.so, PanVK when ANDROID_PANVK names its libvulkan_panfrost.so and RADV for
# Samsung Xclipse when ANDROID_RADV names its libvulkan_radeon.so. A debug
# APK, signed with the debug key of ~/.android/debug.keystore,
# which is made when missing.
#   android-apk.sh BUILD APK     BUILD: the Android build's folder, APK: the file to make
# ANDROID_HOME names the SDK (platforms;android-35, build-tools;35.0.1), ANDROID_NDK_HOME the NDK
# and JAVA_HOME a JDK.
# A release APK instead, which is not debuggable, when ANDROID_KEYSTORE names the keystore that
# signs it, with ANDROID_KEYSTORE_PASSWORD, ANDROID_KEY_ALIAS and ANDROID_KEY_PASSWORD: a device
# installs an APK over the app only when the same key signed both, so every release takes the
# one key. ANDROID_VERSION_CODE, a number that grows from one release to the next, with
# ANDROID_VERSION_NAME, the version the device shows, replaces the manifest's two.
# With recompiled mode's generator, which makes the game's libraries on the device from the
# player's game as the Mac's app does, when ANDROID_LLVM names an Android build of clang and lld
# (android-llvm.sh's BUILD) and ANDROID_PYTHON python.org's Python for Android (the prefix folder
# of its package): a device has neither. Its programs go among the native libraries, the only
# files an app may run, and its tree, with clang's headers, what Android gives a library to
# compile and link with and Python's library, into the asset recompiler.zip, with a hash of all
# of it in recompiler.txt.
set -e
BUILD=$1
APK=$2
[ -f "$BUILD/libmain.so" ] && [ -n "$APK" ] || { echo "usage: $0 BUILD APK" >&2; exit 1; }
for v in ANDROID_HOME ANDROID_NDK_HOME JAVA_HOME; do
    eval "[ -n \"\$$v\" ]" || { echo "$0: $v is not set" >&2; exit 1; }
done
TREE=$(cd "$(dirname "$0")/../../.." && pwd)
TOOLS=$ANDROID_HOME/build-tools/35.0.1
PLATFORM=$ANDROID_HOME/platforms/android-35/android.jar
STRIP=$(echo "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin/llvm-strip)
KEYSTORE=$HOME/.android/debug.keystore
WORK=$(cd "$BUILD" && pwd)/apk
rm -rf "$WORK"
mkdir -p "$WORK/classes" "$WORK/dex" "$WORK/lib/arm64-v8a"

find "$TREE/externals/sdl3/android-project/app/src/main/java" "$TREE/android/src" -name '*.java' \
    > "$WORK/sources.txt"
"$JAVA_HOME/bin/javac" -source 8 -target 8 -bootclasspath "$PLATFORM" -encoding UTF-8 -nowarn \
    -Xlint:-options -d "$WORK/classes" @"$WORK/sources.txt"
find "$WORK/classes" -name '*.class' > "$WORK/classes.txt"
"$TOOLS/d8" --release --min-api 30 --lib "$PLATFORM" --output "$WORK/dex" @"$WORK/classes.txt"

"$TOOLS/aapt2" compile --dir "$TREE/android/res" -o "$WORK/res.zip"
mkdir -p "$WORK/assets/launcher"
cp "$TREE/src/resources/launcher/logo.png" "$TREE/src/resources/launcher/splash.jpg" \
    "$WORK/assets/launcher/"
if [ -n "$ANDROID_LLVM" ] && [ -n "$ANDROID_PYTHON" ]; then
    NDK_BIN=$(dirname "$STRIP")
    NDK_LLVM=$(dirname "$NDK_BIN")
    LIB=$WORK/lib/arm64-v8a
    GENERATOR=$WORK/recompiler
    # The programs: clang and lld in one, the generator's two from the Android build, and Python,
    # its library with the program of android/generator/python.c, which finds it beside itself.
    "$STRIP" -o "$LIB/libgr2port-llvm.so" "$ANDROID_LLVM/bin/llvm"
    "$STRIP" -o "$LIB/libgr2port-scan.so" "$BUILD/libgr2port-scan.so"
    "$STRIP" -o "$LIB/libgr2port-recompile.so" "$BUILD/libgr2port-recompile.so"
    PYTHON=$(basename "$(echo "$ANDROID_PYTHON"/lib/libpython3.*.so)" .so)
    cp "$ANDROID_PYTHON/lib/$PYTHON.so" "$LIB/"
    "$NDK_BIN/clang" --target=aarch64-linux-android30 -O2 -s "$TREE/android/generator/python.c" \
        -L "$ANDROID_PYTHON/lib" "-l${PYTHON#lib}" '-Wl,-rpath,$ORIGIN' \
        -o "$LIB/libgr2port-python.so"
    # The generator's tree, as the Mac's app holds it, with Zydis's headers alone: its sources are
    # in the programs.
    ZYDIS=$TREE/externals/zydis-4.1
    mkdir -p "$GENERATOR/src/core/recompiled" "$GENERATOR/third_party" \
        "$GENERATOR/externals/zydis-4.1/dependencies/zycore"
    cp "$TREE/src/core/recompiled/build-library.py" "$GENERATOR/src/core/recompiled/"
    cp -R "$TREE/src/core/recompiled/inputs" "$GENERATOR/src/core/recompiled/"
    cp -R "$TREE/third_party/recompiler" "$TREE/third_party/cpu-runtime" "$GENERATOR/third_party/"
    cp -R "$ZYDIS/LICENSE" "$ZYDIS/include" "$GENERATOR/externals/zydis-4.1/"
    cp -R "$ZYDIS/dependencies/zycore/LICENSE" "$ZYDIS/dependencies/zycore/include" \
        "$GENERATOR/externals/zydis-4.1/dependencies/zycore/"
    # clang's own headers and, from the NDK, the runtime library and the unwinder its links name.
    CLANG=$(echo "$ANDROID_LLVM"/lib/clang/*)
    RESOURCE=$GENERATOR/toolchain/lib/clang/$(basename "$CLANG")
    mkdir -p "$RESOURCE/lib/linux/aarch64"
    cp -R "$CLANG/include" "$RESOURCE/"
    cp "$NDK_LLVM"/lib/clang/*/lib/linux/libclang_rt.builtins-aarch64-android.a "$RESOURCE/lib/linux/"
    cp "$NDK_LLVM"/lib/clang/*/lib/linux/aarch64/libunwind.a "$RESOURCE/lib/linux/aarch64/"
    # Android's headers that the generated C includes, which the NDK's clang lists, and what a
    # library links with.
    SYSROOT=$GENERATOR/toolchain/sysroot
    echo '#include "recomp/rc.h"' > "$WORK/probe.c"
    "$NDK_BIN/clang" --target=aarch64-linux-android30 -D_GNU_SOURCE -DHAVE_GUEST_CPU=1 \
        -I "$TREE/third_party/cpu-runtime/src" -I "$ZYDIS/include" \
        -I "$ZYDIS/dependencies/zycore/include" -M "$WORK/probe.c" |
        tr ' \\' '\n\n' | grep '/sysroot/usr/include/' | sort -u > "$WORK/headers.txt"
    while read -r header; do
        to=$SYSROOT/usr/include/${header#*/sysroot/usr/include/}
        mkdir -p "$(dirname "$to")"
        cp "$header" "$to"
    done < "$WORK/headers.txt"
    mkdir -p "$SYSROOT/usr/lib/aarch64-linux-android/30"
    for file in crtbegin_so.o crtend_so.o libc.so libm.so libdl.so; do
        cp "$NDK_LLVM/sysroot/usr/lib/aarch64-linux-android/30/$file" \
            "$SYSROOT/usr/lib/aarch64-linux-android/30/"
    done
    # Python's library, without its tests, the modules whose libraries the APK lacks and the
    # parts no build uses.
    mkdir -p "$GENERATOR/toolchain/python/lib"
    cp -R "$ANDROID_PYTHON/lib/${PYTHON#lib}" "$GENERATOR/toolchain/python/lib/"
    STDLIB=$GENERATOR/toolchain/python/lib/${PYTHON#lib}
    for part in test idlelib ensurepip tkinter turtledemo pydoc_data sqlite3 curses dbm venv \
        site-packages; do
        rm -rf "${STDLIB:?}/$part"
    done
    rm -rf "$STDLIB"/config-* "$STDLIB"/lib-dynload/_test* "$STDLIB"/lib-dynload/xxlimited* \
        "$STDLIB"/lib-dynload/_ctypes_test* "$STDLIB"/lib-dynload/_xxtestfuzz* \
        "$STDLIB"/lib-dynload/_ssl* "$STDLIB"/lib-dynload/_hashlib* "$STDLIB"/lib-dynload/_sqlite3*
    find "$STDLIB" -name __pycache__ -type d -prune -exec rm -rf {} +
    # A hash of the tree and the programs: libraries that another generator made are made again.
    {
        (cd "$GENERATOR" && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 shasum -a 256)
        (cd "$LIB" && shasum -a 256 libgr2port-llvm.so libgr2port-python.so \
            libgr2port-recompile.so libgr2port-scan.so "$PYTHON.so")
    } | shasum -a 256 | cut -d ' ' -f 1 > "$WORK/assets/recompiler.txt"
    (cd "$GENERATOR" && zip -q -r -0 -X "$WORK/assets/recompiler.zip" .)
fi
# The licenses of the drivers and the compiler, where their builds left them (Python's is in its
# library).
mkdir -p "$WORK/assets/licenses"
for license in ${ANDROID_TURNIP:+"$(dirname "$ANDROID_TURNIP")/LICENSE-mesa.rst"} \
    ${ANDROID_PANVK:+"$(dirname "$ANDROID_PANVK")/NOTICE-panvk.md"} \
    ${ANDROID_RADV:+"$(dirname "$ANDROID_RADV")/NOTICE-radv-xclipse.txt"} \
    ${ANDROID_LLVM:+"$ANDROID_LLVM/LICENSE-llvm.txt"}; do
    [ ! -f "$license" ] || cp "$license" "$WORK/assets/licenses/"
done
DEBUG=--debug-mode
[ -z "$ANDROID_KEYSTORE" ] || DEBUG=
"$TOOLS/aapt2" link --manifest "$TREE/android/AndroidManifest.xml" -I "$PLATFORM" $DEBUG \
    ${ANDROID_VERSION_CODE:+--replace-version --version-code "$ANDROID_VERSION_CODE" \
        --version-name "$ANDROID_VERSION_NAME"} \
    -A "$WORK/assets" -o "$WORK/unaligned.apk" "$WORK/res.zip"
HOOKS=$BUILD/adrenotools/src/hook
for lib in "$BUILD/libmain.so" "$HOOKS/libhook_impl.so" "$HOOKS/libmain_hook.so" \
    ${ANDROID_TURNIP:+"$ANDROID_TURNIP"} ${ANDROID_PANVK:+"$ANDROID_PANVK"} \
    ${ANDROID_RADV:+"$ANDROID_RADV"}; do
    "$STRIP" --strip-debug -o "$WORK/lib/arm64-v8a/$(basename "$lib")" "$lib"
done
(cd "$WORK/dex" && zip -q "$WORK/unaligned.apk" classes.dex)
(cd "$WORK" && zip -q unaligned.apk lib/arm64-v8a/*.so)
"$TOOLS/zipalign" -f -P 16 4 "$WORK/unaligned.apk" "$WORK/aligned.apk"

if [ -n "$ANDROID_KEYSTORE" ]; then
    # The passwords from the environment, by name: a command line shows to the whole machine.
    "$TOOLS/apksigner" sign --ks "$ANDROID_KEYSTORE" --ks-pass env:ANDROID_KEYSTORE_PASSWORD \
        --key-pass env:ANDROID_KEY_PASSWORD --ks-key-alias "$ANDROID_KEY_ALIAS" --out "$APK" \
        "$WORK/aligned.apk"
else
    if [ ! -f "$KEYSTORE" ]; then
        mkdir -p "$(dirname "$KEYSTORE")"
        "$JAVA_HOME/bin/keytool" -genkeypair -keystore "$KEYSTORE" -storepass android \
            -keypass android -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 \
            -dname "CN=Android Debug,O=Android,C=US"
    fi
    "$TOOLS/apksigner" sign --ks "$KEYSTORE" --ks-pass pass:android --key-pass pass:android \
        --ks-key-alias androiddebugkey --out "$APK" "$WORK/aligned.apk"
fi
"$TOOLS/apksigner" verify "$APK"
