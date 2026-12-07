#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

src=$(cd "$(dirname "$0")" && pwd)
build=${1:?Pass an output directory}
: "${DEVKITPRO:?Set DEVKITPRO to the ounce-devkit installation}"
: "${GR2_MTP_OBJECTS_DIR:?Set GR2_MTP_OBJECTS_DIR to the GRR runtime bridge objects}"
mtp=$(cd "$GR2_MTP_OBJECTS_DIR" && pwd)
cxx=$DEVKITPRO/devkitA64/bin/aarch64-none-elf-g++
lib=$DEVKITPRO/libounce
vk=$DEVKITPRO/portlibs/switch2
arch=(-mcpu=cortex-a78c+crypto -mtp=soft -fPIE)

mkdir -p "$build"
cd "$build"
for stage in vert frag; do
  name=world_$stage
  glslang --target-env vulkan1.3 -o "$name.spv" "$src/../shaders/world.$stage"
  spirv-opt -O "$name.spv" -o "$name.spv"
  spirv-val --target-env vulkan1.3 "$name.spv"
  cmake -DSPIRV_FILE="$name.spv" -DHEADER_FILE="$name.h" -DSYMBOL="${name^^}" -P "$src/../shader_header.cmake"
done
"$cxx" "${arch[@]}" -std=gnu++23 -O2 -D__SWITCH__ -D__SWITCH2__ \
  -Wall -Wextra -Werror -Wno-missing-field-initializers \
  -I. -I"$src/../../.." -I"$vk/include" -c "$src/musicbox.cpp" -o musicbox.o
"$cxx" "${arch[@]}" -specs="$lib/switch.specs" musicbox.o \
  "$mtp"/{bridge,asset-usb,mtp-dataset,mtp-mtp,mtp-objdb,mtp-status,mtp-usb_transport}.o \
  -L"$vk/lib" -L"$lib/lib" -lvulkan -lounce -lm -o musicbox.elf
"$DEVKITPRO/tools/bin/nacptool" --create "GR2port Switch 2 World Pass" "GR2port" 0.1 musicbox.nacp
"$DEVKITPRO/tools/bin/elf2nro" musicbox.elf GR2port-Switch2-World-Musicbox.nro --nacp=musicbox.nacp
sha256sum GR2port-Switch2-World-Musicbox.nro
