#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

if (( $# < 2 )); then
    echo "Usage: $0 GAME_DIRECTORY WORK_DIRECTORY [--link-only] [--checkpoint-app-content] [--trace-services] [--isolate-first-scene] [--interpret-startup-callback]" >&2
    echo "Set DEVKITPRO, DEVKITA64, SWITCH_ZYDIS and ZYDIS_SRC (if external)." >&2
    echo "Set GR2_GRR_AUDIO_ROOT to the previous GRR workspace's work directory to include its audio runtime." >&2
    exit 2
fi

game=$(realpath "$1")
mkdir -p "$2"
work=$(realpath "$2")
shift 2
link_only=0
trace_services=0
isolate_first_scene=0
checkpoint=()
for option in "$@"; do
    case $option in
        --link-only) link_only=1 ;;
        --trace-services) trace_services=1 ;;
        --isolate-first-scene) trace_services=1; isolate_first_scene=1 ;;
        --interpret-startup-callback) trace_services=1; checkpoint+=(-DGR2_INTERPRET_STARTUP_CALLBACK=1) ;;
        --checkpoint-app-content) checkpoint+=(-DGR2_CHECKPOINT_APP_CONTENT=1) ;;
        *) echo "Unknown option: $option" >&2; exit 2 ;;
    esac
done
if (( trace_services )); then
    checkpoint+=(-DGR2_TRACE_SERVICES=1)
    export GR2_AOT_STARTUP_TRACE=1
fi
if (( isolate_first_scene )); then
    : "${GR2_RENDERER_ARCHIVES:?--isolate-first-scene requires the Horizon renderer archives}"
    checkpoint+=(-DGR2_ISOLATE_FIRST_SCENE=1)
fi

cpu=$(realpath "$(dirname "$0")")
repo=$(realpath "$cpu/../..")
guest="$repo/third_party/cpu-runtime/src"
platform_sources="$repo/switch2/host"
usb="$repo/switch2/usb"
graphics="$repo/src/graphics/gr2port/switch2"
: "${DEVKITPRO:?Set DEVKITPRO to the Switch 2 SDK directory}"
: "${DEVKITA64:?Set DEVKITA64 to the Switch 2 devkitA64 directory}"
: "${SWITCH_ZYDIS:?Set SWITCH_ZYDIS to the AArch64 Zydis CMake build directory}"
compiler=${SWITCH_CC:-$DEVKITA64/bin/aarch64-none-elf-gcc}
linker=${SWITCH_CXX:-$DEVKITA64/bin/aarch64-none-elf-g++}
strip_bin=${SWITCH_STRIP:-$DEVKITA64/bin/aarch64-none-elf-strip}
objcopy_bin=${SWITCH_OBJCOPY:-$DEVKITA64/bin/aarch64-none-elf-objcopy}
elf2nro=${ELF2NRO:-$DEVKITPRO/tools/bin/elf2nro}
nacptool=${NACPTOOL:-$DEVKITPRO/tools/bin/nacptool}
ounce="$DEVKITPRO/libounce"
export PYTHONDONTWRITEBYTECODE=1
renderer_flags=()
renderer_libs=()
if [[ -n ${GR2_RENDERER_ARCHIVES:-} ]]; then
    renderer_flags=(-DGR2_HAVE_RENDERER)
    for lib in cpu_graphics_hooks renderer_core render_passes host_graphics upscaler; do
        renderer_libs+=("$GR2_RENDERER_ARCHIVES/libgr2_switch2_$lib.a")
    done
    for lib in ffx_portable ffx_fsr3_vk ffx_fsr3_host; do
        if [[ -f "$GR2_RENDERER_ARCHIVES/libgr2_$lib.a" ]]; then
            renderer_libs+=("$GR2_RENDERER_ARCHIVES/libgr2_$lib.a")
        fi
    done
    renderer_libs+=(-L"$DEVKITPRO/portlibs/switch2/lib" -lvulkan)
fi

if (( ! link_only )); then
    python3 "$cpu/generate-aot.py" --game "$game" --work "$work"
    if (( ${#renderer_flags[@]} )); then
        python3 "$graphics/prepare-ui-aot.py" "$work/build/gen" --apply
        export GR2_AOT_UI_ITEM_WALK=1
    fi
    if [[ ${GR2_AOT_STARTUP_TRACE:-0} == 1 ]]; then
        python3 "$cpu/prepare-startup-aot.py" "$work/build/gen" --apply
    fi
    bash "$cpu/build-aot.sh" "$work/build/gen" "$work/tools/deps/include" "$work/target"
fi
python3 "$cpu/prepare-image.py" --game "$game" --out "$work/gr2-boot.bin"

dev_build=${GR2_BUILD_DEV:-1}
if (( dev_build )); then
    out="$work/nro-dev"
else
    out="$work/nro-release"
fi
mkdir -p "$out"
git_sha=$(git -C "$repo" rev-parse --short=8 HEAD 2>/dev/null || echo "local")
if [[ -n ${GR2_BUILD_ID:-} ]]; then
    build_id="$GR2_BUILD_ID"
elif (( dev_build )); then
    build_id="${git_sha}-dev"
else
    build_id="${git_sha}-release"
fi
prefix_map_flags=(
    "-ffile-prefix-map=$repo=."
    "-fdebug-prefix-map=$repo=."
    "-ffile-prefix-map=$work=work"
    "-fdebug-prefix-map=$work=work"
    "-ffile-prefix-map=$DEVKITPRO=devkitpro"
    "-fdebug-prefix-map=$DEVKITPRO=devkitpro"
    "-ffile-prefix-map=$DEVKITA64=devkita64"
    "-fdebug-prefix-map=$DEVKITA64=devkita64"
)
flags=(-mcpu=cortex-a78c+crypto -mtp=soft -fPIE -O2 -std=gnu11 -ffp-contract=off -fno-strict-aliasing
       -D__SWITCH__ -D__SWITCH2__ -D_GNU_SOURCE -DHAVE_GUEST_CPU=1 -DGR2_FULL_AOT -DGR2_BUILD_DEV="$dev_build"
       -DGR2_BUILD_ID="\"$build_id\""
       -DGR2_HAVE_DIRECT -DGR2_HAVE_FLEX -DGR2_HAVE_APP0 -DGR2_HAVE_PAD -D__builtin_elementwise_sqrt=__builtin_sqrtf
       -D_setjmp=setjmp -D_longjmp=longjmp -DGR2_HAVE_HEAP_BUDGET -DGR2_HAVE_GNM_STATE -DGR2_HAVE_NATIVE_CRASH
       "${prefix_map_flags[@]}" "${checkpoint[@]}" "${renderer_flags[@]}"
       -I"$ounce/include" -I"$cpu/compat" -I"$guest" -I"$work/tools/deps/include"
       -I"$platform_sources" -I"$graphics" -I"$usb" -I"$usb/ouncemtp")
ffmpeg_libs=()
if [[ -f "$DEVKITPRO/portlibs/switch/lib/libavcodec.a" ]]; then
    flags+=(-DGR2_HAVE_FFMPEG=1 -I"$repo/switch2/media")
    ffmpeg_libs=(-L"$DEVKITPRO/portlibs/switch/lib" -lavformat -lavcodec -lswscale -lswresample -lavutil -ldav1d -lbz2 -lz)
fi
audio_sources=()
audio_flags=()
if [[ -n ${GR2_GRR_AUDIO_ROOT:-} ]]; then
    grr_audio=$(realpath "$GR2_GRR_AUDIO_ROOT")
    grr_runtime="$grr_audio/PS4Recomp/pkg/runtime"
    audio3d="$grr_runtime/modules/libSceAudio3d"
    if [[ ! -d "$audio3d" ]]; then
        echo "FAIL: GR2_GRR_AUDIO_ROOT=$grr_audio is missing $audio3d" >&2
        exit 1
    fi
    prefix_map_flags+=("-ffile-prefix-map=$grr_audio=grr-audio" "-fdebug-prefix-map=$grr_audio=grr-audio")
    flags+=("-ffile-prefix-map=$grr_audio=grr-audio" "-fdebug-prefix-map=$grr_audio=grr-audio")
    audioout="$grr_runtime/modules/libSceAudioOut"
    ngs2="$grr_runtime/modules/libSceNgs2"
    atrac9="$grr_audio/PS4Recomp/3rdparty/libatrac9/C/src"
    grr_horizon="$grr_audio/switch2-aot-runtime"
    flags+=(-DGR2_HAVE_GRR_AUDIO)
    audio_flags=(-DGR_AUDIO_RUNTIME -include "$cpu/grr-audio/gr_context.h"
                 -I"$cpu/grr-audio" -I"$grr_runtime/core"
                 -I"$audio3d" -I"$audioout" -I"$ngs2" -I"$atrac9" -I"$grr_horizon")
    audio_sources=("$cpu/grr-audio/import-audio.c" "$cpu/grr-audio/import-ngs2.c" "$audio3d/ps4_audio3d.c"
                   "$audio3d/ps4_audio3d_mix.c" "$audioout/ps4_audioout.c"
                   "$audioout/ps4_audioout_mastering.c" "$grr_horizon/audioout-switch.c"
                   "$grr_horizon/atrac9-reset.c" "$atrac9/"*.c)
else
    echo "WARNING: GR2_GRR_AUDIO_ROOT is not set — building WITHOUT Audio3d/AudioOut/NGS2 runtime; the resulting NRO will fail during game audio init!" >&2
fi
objects=()
compile() {
    local input=$1
    shift
    local name=${input##*/}
    local output="$out/${name%.*}.o"
    "$compiler" "${flags[@]}" "$@" -c "$input" -o "$output"
    objects+=("$output")
}

compile "$guest/cpu/cpu.c" -D_exit=gr2_guest_cpu_stop
for source in decode interp interp_vec interp_x87 jit_arm64 record native; do
    compile "$guest/cpu/$source.c"
done
compile "$guest/cpu/hostcall.S"
compile "$guest/cpu/recomp.c" -Daccess=gr2_static_access -Ddlopen=gr2_static_dlopen \
    -Ddlsym=gr2_static_dlsym -Ddlerror=gr2_static_dlerror -include "$cpu/static-diagnostics.h"
for source in "${audio_sources[@]}"; do
    compile "$source" "${audio_flags[@]}"
done
if (( ${#audio_sources[@]} )); then
    bash "$cpu/grr-audio/prepare-ngs2.sh" "$ngs2/ps4_ngs2.cpp" "$out/ps4_ngs2.cpp"
    "$linker" -mcpu=cortex-a78c+crypto -mtp=soft -fPIE -O2 -std=c++20 \
        -D__SWITCH__ -D__SWITCH2__ -DGR_NGS2_RUNTIME=1 "${prefix_map_flags[@]}" "${audio_flags[@]}" \
        -c "$out/ps4_ngs2.cpp" -o "$out/ps4_ngs2.o"
    objects+=("$out/ps4_ngs2.o")
fi
for source in boot-entry boot-probe image-loader sync-mutex sync-sema sync-event sync-rwlock sync-thread sync-thread-attr app-content-base \
              system-service offline-user fiber guest-va import-files import-pad import-rtc import-savedata import-avplayer ounce-compat wifi-debug; do
    compile "$cpu/$source.c"
done
if (( ${#ffmpeg_libs[@]} )); then
    compile "$repo/switch2/media/gr2_movie.c" -I"$DEVKITPRO/portlibs/switch/include"
fi
compile "$cpu/import-image.c" -I"$repo/externals/stb"
freetype_flags=()
freetype_libs=()
if [[ -n ${grr_audio:-} && -f "$grr_audio/build-freetype-switch/libfreetype.a" ]]; then
    freetype_flags=(-I"$grr_audio/freetype-2.15.0/include" -I"$grr_audio/build-freetype-switch/include")
    freetype_libs=("$grr_audio/build-freetype-switch/libfreetype.a")
    compile "$cpu/import-font.c" "${freetype_flags[@]}"
fi
for source in direct gr2_direct gr2_app0 gr2_archive native-crash; do
    compile "$platform_sources/$source.c"
done
compile "$platform_sources/pad/gr2_pad.c"
compile "$platform_sources/pad/ps4_pad_motion.c"
compile "$cpu/fiber-switch.S"
compile "$platform_sources/heap-budget.c"
compile "$graphics/gnm-state.c"
"$linker" -mcpu=cortex-a78c+crypto -mtp=soft -fPIE -O2 -std=c++20 \
    "${prefix_map_flags[@]}" -I"$repo/src" -c "$cpu/import-stdio.cpp" -o "$out/import-stdio.o"
objects+=("$out/import-stdio.o")
"$linker" -mcpu=cortex-a78c+crypto -mtp=soft -fPIE -O2 -std=c++20 \
    "${prefix_map_flags[@]}" -c "$cpu/import-json2.cpp" -o "$out/import-json2.o"
objects+=("$out/import-json2.o")
if (( ${#renderer_flags[@]} )); then
    "$linker" -mcpu=cortex-a78c+crypto -mtp=soft -fPIE -O2 -std=c++20 -D__SWITCH__ -D__SWITCH2__ -DHAVE_GUEST_CPU=1 \
        "${prefix_map_flags[@]}" -I"$repo/src" -I"$guest" -c "$cpu/renderer-guest.cpp" -o "$out/renderer-guest.o"
    objects+=("$out/renderer-guest.o")
else
    compile "$graphics/frame-hook.c"
fi
if (( dev_build )); then
    compile "$usb/bridge.c"
    compile "$usb/asset-usb.c"
    for source in dataset mtp objdb status usb_transport; do
        compile "$usb/ouncemtp/$source.c"
    done
fi

"$linker" -mcpu=cortex-a78c+crypto -mtp=soft -fPIE -Wl,--stub-group-size=33554432 -Wl,--wrap=abort -Wl,--wrap=_exit -Wl,--wrap=_Exit -Wl,--wrap=exit -Wl,--wrap=svcBreak -Wl,-Map,"$out/gr2.map" \
    -specs="$ounce/switch.specs" "${objects[@]}" \
    -Wl,--start-group "$work/target/"{eboot,libc,libSceFios2,libSceJobManager,libSceNpToolkit,libSceSecure}.o \
    "$SWITCH_ZYDIS/libZydis.a" "$SWITCH_ZYDIS/zycore/libZycore.a" \
    "${renderer_libs[@]}" "${freetype_libs[@]}" "${ffmpeg_libs[@]}" -L"$ounce/lib" -lounce -lounce_core -lm -Wl,--end-group -o "$out/gr2.elf"
if (( ! dev_build )); then
    if [[ -x "$strip_bin" ]]; then
        "$strip_bin" --strip-debug "$out/gr2.elf"
    else
        "$objcopy_bin" --strip-debug "$out/gr2.elf"
    fi
fi
if (( dev_build )); then
    app_title="Gravity Rush 2 (Dev)"
else
    app_title="Gravity Rush 2"
fi
"$nacptool" --create "$app_title" "junminlee2004 & Team Alua" "1.11" "$out/gr2.nacp"
nro_assets=(--nacp="$out/gr2.nacp")
game_icon="$out/gr2-game-icon.jpg"
rm -f "$game_icon"
src_icon=""
for candidate in "$game/sce_sys/icon0.png" "$(dirname "$(readlink -f "$game/sysdata")")/sce_sys/icon0.png"; do
    if [[ -f "$candidate" ]]; then
        src_icon="$candidate"
        break
    fi
done
if [[ -n "$src_icon" ]]; then
    python3 - "$src_icon" "$game_icon" <<'PY' || true
import sys
src, dst = sys.argv[1], sys.argv[2]
try:
    from PIL import Image
    im = Image.open(src).convert("RGB").resize((256, 256), Image.Resampling.LANCZOS)
    im.save(dst, "JPEG", quality=92)
except Exception:
    sys.exit(1)
PY
    if [[ ! -f "$game_icon" ]] && command -v ffmpeg >/dev/null 2>&1; then
        ffmpeg -y -loglevel error -i "$src_icon" -vf "scale=256:256" -frames:v 1 -q:v 2 "$game_icon" || rm -f "$game_icon"
    elif [[ ! -f "$game_icon" ]] && command -v ffmpeg.exe >/dev/null 2>&1 && command -v wslpath >/dev/null 2>&1; then
        src_win=$(wslpath -w "$(readlink -f "$src_icon")")
        dst_win=$(wslpath -w "$game_icon")
        ffmpeg.exe -y -loglevel error -i "$src_win" -vf "scale=256:256" -frames:v 1 -q:v 2 "$dst_win" || rm -f "$game_icon"
    fi
fi
if [[ -f "$game_icon" ]]; then
    nro_assets+=(--icon="$game_icon")
fi
"$elf2nro" "$out/gr2.elf" "$out/gr2.nro" "${nro_assets[@]}"
if (( dev_build )); then
    mkdir -p "$work/nro"
    cp -f "$out/gr2.nro" "$work/nro/gr2.nro"
    cp -f "$out/gr2.elf" "$work/nro/gr2.elf"
    cp -f "$out/gr2.nacp" "$work/nro/gr2.nacp"
fi
sha256sum "$out/gr2.nro" "$work/gr2-boot.bin"
