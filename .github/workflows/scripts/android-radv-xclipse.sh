#!/bin/sh
# SPDX-FileCopyrightText: Copyright 2026 GR2port
# SPDX-License-Identifier: GPL-2.0-or-later

# RADV for Samsung Xclipse, a port of Mesa's Vulkan driver for AMD GPUs to the Xclipse GPUs of
# Samsung's Exynos devices, which the app loads in place of the device's own (android-apk.sh's
# ANDROID_RADV): the driver alone, built with the NDK for arm64 by the project's own build.sh,
# for Android 14, the oldest the driver runs on.
#   android-radv-xclipse.sh SRC BUILD
# SRC: the project's source at the commit below; BUILD: the build's folder, which receives
# libvulkan_radeon.so and the project's notices beside it.
# ANDROID_NDK_HOME names the NDK. The build runs Meson, which fetches libdrm, zlib and Expat,
# Ninja, glslangValidator and Python with the mako and packaging modules.
#   RADV for Samsung Xclipse: cc87fdf71267dd0acc3b470920a6566a1a46f0be (1.9.0, Mesa 27.0.0-devel)
#   https://github.com/JimVulkan/radv-xclipse
set -e
SRC=$1
BUILD=$2
[ -f "$SRC/build.sh" ] && [ -f "$SRC/src/amd/vulkan/radv_physical_device.c" ] && [ -n "$BUILD" ] ||
    { echo "usage: $0 SRC BUILD" >&2; exit 1; }
[ -n "$ANDROID_NDK_HOME" ] || { echo "$0: ANDROID_NDK_HOME does not name the NDK" >&2; exit 1; }
mkdir -p "$BUILD"
BUILD=$(cd "$BUILD" && pwd)
# The project's script leaves the driver in its build folder, without its debug information, under
# the name a driver package has. An app's native libraries are named lib*.so.
BUILD_DIR=$BUILD sh "$SRC/build.sh" "$ANDROID_NDK_HOME"
cp "$BUILD/vulkan.radeon.so" "$BUILD/libvulkan_radeon.so"
cp "$SRC/android/NOTICE.txt" "$BUILD/NOTICE-radv-xclipse.txt"
