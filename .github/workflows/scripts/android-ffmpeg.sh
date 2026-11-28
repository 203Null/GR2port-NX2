#!/bin/sh
# SPDX-FileCopyrightText: Copyright 2026 GR2port
# SPDX-License-Identifier: GPL-2.0-or-later

# FFmpeg for an Android build, which ffmpeg-core has none of (GR2PORT_ANDROID_FFMPEG): static,
# position-independent arm64 libraries for API 30, built with the NDK's clang, with the components
# of ffmpeg-core's prebuilts (its ffmpeg.patch) less dshow, a Windows capture device. Hidden
# visibility: FFmpeg's arm64 assembly reaches C tables PC-relative, which a shared library
# (libmain.so) allows only for symbols it does not export.
#   android-ffmpeg.sh SRC PREFIX
# SRC: an extracted ffmpeg-7.1.1, the version of ffmpeg-core's prebuilts; PREFIX: where it
# installs, with the build in PREFIX.build. ANDROID_NDK_HOME names the NDK.
set -e
SRC=$1
PREFIX=$2
[ -x "$SRC/configure" ] && [ -n "$PREFIX" ] || { echo "usage: $0 SRC PREFIX" >&2; exit 1; }
[ -n "$ANDROID_NDK_HOME" ] || { echo "$0: ANDROID_NDK_HOME does not name the NDK" >&2; exit 1; }
TC=$(echo "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin)
[ -x "$TC/clang" ] || { echo "$0: $ANDROID_NDK_HOME has no LLVM toolchain" >&2; exit 1; }
mkdir -p "$PREFIX.build"
cd "$PREFIX.build"
"$SRC/configure" --prefix="$PREFIX" \
    --target-os=android --arch=aarch64 --enable-cross-compile \
    --cc="$TC/aarch64-linux-android30-clang" --cxx="$TC/aarch64-linux-android30-clang++" \
    --ar="$TC/llvm-ar" --nm="$TC/llvm-nm" --ranlib="$TC/llvm-ranlib" --strip="$TC/llvm-strip" \
    --enable-pic --enable-static --disable-shared --disable-doc --disable-programs \
    --extra-cflags=-fvisibility=hidden \
    --enable-runtime-cpudetect --disable-autodetect --disable-everything \
    --enable-decoder=aac,aac_latm,atrac3,atrac3p,atrac9,mp3,pcm_s16le,pcm_s8 \
    --enable-decoder=mov,h264,mpeg4,mpeg2video,mjpeg,mjpegb,hevc \
    --enable-encoder=pcm_s16le,ffv1,mpeg4,ljpeg,mjpeg \
    --enable-muxer=avi \
    --enable-demuxer=h265,h264,m4v,mp3,mpegvideo,mpegps,mjpeg,mov,avi \
    --enable-demuxer=aac,pmp,oma,pcm_s16le,pcm_s8,wav \
    --enable-parser=h264,mpeg4video,mpegaudio,mpegvideo,mjpeg,aac,aac_latm \
    --enable-protocol=file --enable-bsf=mjpeg2jpeg
make -j"$(getconf _NPROCESSORS_ONLN)"
make install
