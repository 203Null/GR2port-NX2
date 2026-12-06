#!/bin/sh
# SPDX-FileCopyrightText: Copyright 2026 GR2port
# SPDX-License-Identifier: GPL-2.0-or-later

# Turnip, Mesa's Vulkan driver for Adreno GPUs, which the app loads in place of the device's own
# (android-apk.sh's ANDROID_TURNIP): the driver alone, built with the NDK for arm64 and for KGSL,
# the kernel driver of a device that came with Qualcomm's, with the patches of android/turnip.
#   android-turnip.sh SRC BUILD
# SRC: Mesa's source at the commit below, which gets the patches it does not have yet; BUILD: the
# build's folder, which receives libvulkan_freedreno.so and Mesa's license beside it.
# ANDROID_NDK_HOME names the NDK. The build runs Meson, Ninja, flex, bison and Python with the
# mako, packaging and yaml modules.
#   Mesa: fe8e268fa378c2fde8f1109e710fccda15566139 (27.0.0-devel)
#   https://gitlab.freedesktop.org/mesa/mesa/-/archive/COMMIT/mesa-COMMIT.tar.gz
set -e
SRC=$1
BUILD=$2
[ -f "$SRC/src/freedreno/vulkan/tu_knl_kgsl.cc" ] && [ -n "$BUILD" ] ||
    { echo "usage: $0 SRC BUILD" >&2; exit 1; }
[ -n "$ANDROID_NDK_HOME" ] || { echo "$0: ANDROID_NDK_HOME does not name the NDK" >&2; exit 1; }
TC=$(echo "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin)
[ -x "$TC/clang" ] || { echo "$0: $ANDROID_NDK_HOME has no LLVM toolchain" >&2; exit 1; }
TREE=$(cd "$(dirname "$0")/../../.." && pwd)
for patch in "$TREE"/android/turnip/*.patch; do
    # One that reverses cleanly is in already.
    if ! patch -d "$SRC" -p1 -R -f -s --dry-run < "$patch" > /dev/null 2>&1; then
        patch -d "$SRC" -p1 < "$patch"
    fi
done
mkdir -p "$BUILD"
# Android 13's level: the driver is loaded by the app, on any device the app runs on.
cat > "$BUILD/android-aarch64.cross" <<EOF
[binaries]
ar = '$TC/llvm-ar'
c = ['$TC/aarch64-linux-android33-clang']
cpp = ['$TC/aarch64-linux-android33-clang++', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables']
c_ld = 'lld'
cpp_ld = 'lld'
strip = '$TC/llvm-strip'
pkg-config = ['/usr/bin/false']

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'

[built-in options]
cpp_link_args = ['-static-libstdc++']
EOF
[ -f "$BUILD/build.ninja" ] || meson setup "$BUILD" "$SRC" \
    --cross-file "$BUILD/android-aarch64.cross" --wrap-mode nodownload \
    -Dbuildtype=release -Db_ndebug=true \
    -Dplatforms=android -Dplatform-sdk-version=33 -Dandroid-stub=true -Dandroid-strict=false \
    -Dandroid-libbacktrace=disabled -Dandroid-libperfetto=disabled \
    -Dgallium-drivers= -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl \
    -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Degl=disabled -Dglx=disabled \
    -Dgbm=disabled -Dllvm=disabled -Dvalgrind=disabled -Dlibunwind=disabled \
    -Dlmsensors=disabled -Dbuild-tests=false -Dhtml-docs=disabled -Dxmlconfig=disabled \
    -Dzstd=disabled -Dexpat=disabled -Dvulkan-layers= -Dvideo-codecs= -Dtools=
ninja -C "$BUILD" src/freedreno/vulkan/libvulkan_freedreno.so
cp "$BUILD/src/freedreno/vulkan/libvulkan_freedreno.so" "$BUILD/"
cp "$SRC/docs/license.rst" "$BUILD/LICENSE-mesa.rst"
