#!/bin/sh
# SPDX-FileCopyrightText: Copyright 2026 GR2port
# SPDX-License-Identifier: GPL-2.0-or-later

# clang and lld for an Android device (arm64, API 30), one program built with the NDK: the compiler
# of recompiled mode's generator there, which android-apk.sh puts in the APK (ANDROID_LLVM). Only
# the AArch64 target, linked to nothing but Android's own libraries.
#   android-llvm.sh SRC BUILD
# SRC: an extracted llvm-project release (its llvm, clang, lld, cmake, third-party and libc folders
# and libunwind/include); BUILD: the build's folder, which receives bin/llvm, lib/clang/N/include
# and LLVM's license. ANDROID_NDK_HOME names the NDK. LLVM_NATIVE_TOOL_DIR, when set, names the
# folder of the same release's llvm-tblgen and clang-tblgen for this machine, which a cross build
# runs; without it the build makes them first.
set -e
SRC=$1
BUILD=$2
[ -f "$SRC/llvm/CMakeLists.txt" ] && [ -n "$BUILD" ] || { echo "usage: $0 SRC BUILD" >&2; exit 1; }
[ -n "$ANDROID_NDK_HOME" ] || { echo "$0: ANDROID_NDK_HOME does not name the NDK" >&2; exit 1; }
# The other programs that LLVM can put in the one: none of them is used.
OFF=
for tool in LLVM_LIPO LLVM_DEBUGINFOD LLVM_SYMBOLIZER LLVM_OBJDUMP LLVM_DEBUGINFOD_FIND LLVM_RC \
    LLVM_READTAPI LLVM_DWP LLVM_CGDATA LLVM_NM LLVM_ML LLVM_AR LLVM_SIZE DSYMUTIL LLVM_READOBJ \
    LLVM_LIBTOOL_DARWIN LLVM_CXXFILT LLVM_IFS SANCOV LLVM_OBJCOPY LLVM_GSYMUTIL LLVM_MT; do
    OFF="$OFF -DLLVM_TOOL_${tool}_BUILD=OFF"
done
# The NDK's flags add debug information, a stack protector and fortified calls: a compiler that
# reads only the generator's C runs without them, and its build stays small.
FLAGS="-g0 -fno-stack-protector -U_FORTIFY_SOURCE"
# LLVM_APPEND_VC_REV: SRC may lie in another project's checkout, whose commit LLVM would put in
# the programs' version as its own, and the same compiler would differ from one build to the next.
# shellcheck disable=SC2086
cmake -G Ninja -S "$SRC/llvm" -B "$BUILD" \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30 -DANDROID_STL=c++_static \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS="$FLAGS" -DCMAKE_CXX_FLAGS="$FLAGS" \
    -DLLVM_ENABLE_PROJECTS="clang;lld" -DLLVM_TARGETS_TO_BUILD=AArch64 \
    -DLLVM_HOST_TRIPLE=aarch64-linux-android30 \
    -DLLVM_DEFAULT_TARGET_TRIPLE=aarch64-linux-android30 \
    ${LLVM_NATIVE_TOOL_DIR:+-DLLVM_NATIVE_TOOL_DIR="$LLVM_NATIVE_TOOL_DIR"} \
    -DLLVM_TOOL_LLVM_DRIVER_BUILD=ON $OFF -DLLVM_APPEND_VC_REV=OFF \
    -DCLANG_TOOL_CLANG_SCAN_DEPS_BUILD=OFF -DCLANG_TOOL_CLANG_INSTALLAPI_BUILD=OFF \
    -DCLANG_ENABLE_STATIC_ANALYZER=OFF -DCLANG_PLUGIN_SUPPORT=OFF \
    -DCLANG_DEFAULT_LINKER=lld -DCLANG_DEFAULT_RTLIB=compiler-rt \
    -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF \
    -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_ENABLE_LIBPFM=OFF -DLLVM_ENABLE_BINDINGS=OFF \
    -DLLVM_ENABLE_PLUGINS=OFF -DLLVM_ENABLE_PIC=ON \
    -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF \
    -DLLVM_INCLUDE_DOCS=OFF -DCLANG_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_DOCS=OFF
cmake --build "$BUILD" --target llvm-driver clang-resource-headers
cp "$SRC/llvm/LICENSE.TXT" "$BUILD/LICENSE-llvm.txt"
