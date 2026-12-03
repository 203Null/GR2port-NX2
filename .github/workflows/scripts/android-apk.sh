#!/bin/sh
# SPDX-FileCopyrightText: Copyright 2026 GR2port
# SPDX-License-Identifier: GPL-2.0-or-later

# The Android app from an Android build: SDL's Java glue (externals/sdl3) and GR2port's activities
# (android/), compiled with javac and d8, the app's icon (android/res), the launcher's art
# (src/resources/launcher) and the native libraries without their debug information:
# the build's libmain.so and libadrenotools' hooks, Turnip when ANDROID_TURNIP names its
# libvulkan_freedreno.so and PanVK when ANDROID_PANVK names its libvulkan_panfrost.so. A debug
# APK, signed with the debug key of ~/.android/debug.keystore,
# which is made when missing.
#   android-apk.sh BUILD APK     BUILD: the Android build's folder, APK: the file to make
# ANDROID_HOME names the SDK (platforms;android-35, build-tools;35.0.1), ANDROID_NDK_HOME the NDK
# and JAVA_HOME a JDK.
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
"$TOOLS/aapt2" link --manifest "$TREE/android/AndroidManifest.xml" -I "$PLATFORM" --debug-mode \
    -A "$WORK/assets" -o "$WORK/unaligned.apk" "$WORK/res.zip"
HOOKS=$BUILD/adrenotools/src/hook
for lib in "$BUILD/libmain.so" "$HOOKS/libhook_impl.so" "$HOOKS/libmain_hook.so" \
    ${ANDROID_TURNIP:+"$ANDROID_TURNIP"} ${ANDROID_PANVK:+"$ANDROID_PANVK"}; do
    "$STRIP" --strip-debug -o "$WORK/lib/arm64-v8a/$(basename "$lib")" "$lib"
done
(cd "$WORK/dex" && zip -q "$WORK/unaligned.apk" classes.dex)
(cd "$WORK" && zip -q unaligned.apk lib/arm64-v8a/*.so)
"$TOOLS/zipalign" -f -P 16 4 "$WORK/unaligned.apk" "$WORK/aligned.apk"

if [ ! -f "$KEYSTORE" ]; then
    mkdir -p "$(dirname "$KEYSTORE")"
    "$JAVA_HOME/bin/keytool" -genkeypair -keystore "$KEYSTORE" -storepass android \
        -keypass android -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 \
        -dname "CN=Android Debug,O=Android,C=US"
fi
"$TOOLS/apksigner" sign --ks "$KEYSTORE" --ks-pass pass:android --key-pass pass:android \
    --ks-key-alias androiddebugkey --out "$APK" "$WORK/aligned.apk"
"$TOOLS/apksigner" verify "$APK"
