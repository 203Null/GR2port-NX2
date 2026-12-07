#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

src=$(cd "$(dirname "$0")" && pwd)
build=${1:?Pass an output directory}
: "${DEVKITPRO:?Set DEVKITPRO to the ounce-devkit installation}"
tool=$DEVKITPRO/devkitA64/bin/aarch64-none-elf
lib=$DEVKITPRO/libounce
vk=$DEVKITPRO/portlibs/switch2
arch=(-mcpu=cortex-a78c+crypto -mtp=soft -fPIE)
flags=()
objects=()
nro=GR2port-Switch2-GPU-dispatch.nro
if [[ -n ${GR2_MTP_OBJECTS_DIR:-} ]]; then
  mtp=$(cd "$GR2_MTP_OBJECTS_DIR" && pwd)
  flags=(-DGR2_USB_IN_PROCESS=1 -DGR2_MATURE_MTP=1)
  objects=("$mtp"/{bridge,asset-usb,mtp-dataset,mtp-mtp,mtp-objdb,mtp-status,mtp-usb_transport}.o)
  nro=GR2port-Switch2-GPU-dispatch-MTP.nro
fi

mkdir -p "$build"
cd "$build"
glslang --target-env vulkan1.3 -o merged_draws.spv "$src/../shaders/merged_draws.comp"
spirv-opt -O merged_draws.spv -o merged_draws.spv
spirv-val --target-env vulkan1.3 merged_draws.spv
cmake -DSPIRV_FILE=merged_draws.spv -DHEADER_FILE=merged_draws_comp.h \
  -DSYMBOL=MERGED_DRAWS_COMP -P "$src/../shader_header.cmake"
"$tool-gcc" "${arch[@]}" -O2 -D__SWITCH__ -D__SWITCH2__ "${flags[@]}" -Wall -Wextra -Werror \
  -I. -I"$lib/include" -I"$vk/include" -c "$src/dispatch.c" -o dispatch.o
"$tool-g++" "${arch[@]}" -specs="$lib/switch.specs" dispatch.o "${objects[@]}" \
  -L"$vk/lib" -L"$lib/lib" -lvulkan -lounce -lm -o dispatch.elf
"$DEVKITPRO/tools/bin/nacptool" --create "GR2port Switch 2 GPU dispatch" "GR2port" 0.3 dispatch.nacp
"$DEVKITPRO/tools/bin/elf2nro" dispatch.elf "$nro" --nacp=dispatch.nacp
sha256sum "$nro"
