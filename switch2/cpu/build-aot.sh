#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
if (( $# != 3 )); then
    echo "Usage: $0 GENERATED_C_DIR ZYDIS_INCLUDE_DIR OUT_DIR" >&2
    exit 2
fi

source_dir=$(realpath "$1")
zydis_include=$(realpath "$2")
mkdir -p "$3"
out_dir=$(realpath "$3")
repo=$(realpath "$(dirname "$0")/../..")
guest="$repo/third_party/cpu-runtime/src"
: "${DEVKITA64:?Set DEVKITA64 to the Switch 2 devkitA64 directory}"
compiler=${SWITCH_CC:-$DEVKITA64/bin/aarch64-none-elf-gcc}
bin="$DEVKITA64/bin/aarch64-none-elf"
jobs=${JOBS:-4}

export compiler guest zydis_include source_dir
compile() {
    local input=$1 output=$2
    local -a trace_flags=()
    if [[ ${GR2_AOT_UI_ITEM_WALK:-0} == 1 && $input == "$source_dir/"* && $input != "$source_dir/modules/"* ]]; then
        trace_flags+=(-DGR2_AOT_UI_ITEM_WALK=1)
    fi
    if [[ ${GR2_AOT_STARTUP_TRACE:-0} == 1 ]]; then
        trace_flags+=(-DGR2_AOT_STARTUP_TRACE=1)
    fi
    "$compiler" "${trace_flags[@]}" -mcpu=cortex-a78c+crypto -mtp=soft -fPIE -O2 -fno-math-errno -std=gnu11 \
        -ffp-contract=off -fno-strict-aliasing -fvisibility=hidden -w \
        -D__SWITCH__ -D__SWITCH2__ -DHAVE_GUEST_CPU=1 -D_setjmp=setjmp -D_longjmp=longjmp \
        -I"$guest" -I"$zydis_include" -c "$input" -o "$output"
}
export -f compile

shopt -s nullglob
for module in eboot libc libSceFios2 libSceJobManager libSceNpToolkit libSceSecure; do
    dir=$source_dir
    [[ $module == eboot ]] || dir="$source_dir/modules/$module"
    sources=("$dir"/recomp*.c)
    if (( ${#sources[@]} == 0 )); then
        echo "No generated C for $module in $dir" >&2
        exit 1
    fi
    objects="$out_dir/$module"
    mkdir -p "$objects"
    printf '%s\0' "${sources[@]}" | xargs -0 -P "$jobs" -n 1 bash -c \
        'name=${1##*/}; compile "$1" "$0/${name%.c}.o"' "$objects"
    linked="$out_dir/$module.raw.o"
    inputs=()
    for source in "${sources[@]}"; do
        name=${source##*/}
        inputs+=("$objects/${name%.c}.o")
    done
    "$bin-ld" -r --unique=.text '--unique=.text.*' "${inputs[@]}" -o "$linked"
    # Recompiler-private symbols recur across independent ELF images. Localize them
    # after resolving intra-image references so every module can be linked together.
    rename=(--redefine-sym "guest_recomp_init=gr2_${module}_init")
    exports=(--keep-global-symbol "gr2_${module}_init")
    case $module in
        eboot|libc|libSceJobManager)
            rename+=(--redefine-sym "guest_recomp_find=gr2_${module}_find")
            exports+=(--keep-global-symbol "gr2_${module}_find")
            ;;
    esac
    "$bin-objcopy" "${rename[@]}" "${exports[@]}" "$linked" "$out_dir/$module.o"
    rm "$linked"
    "$bin-nm" -g --defined-only "$out_dir/$module.o"
done
