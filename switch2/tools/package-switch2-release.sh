#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

repo=$(realpath "$(dirname "$0")/../..")
work=${WORK_DIR:-$repo/work}
core_build=${GR2_CORE_BUILD_DIR:-$work/gr2-gpu/native-core}
stage=${STAGE_DIR:-$work/release-staging}
game=${GR2_GAME_DIR:-$work/game}

: "${DEVKITPRO:?Set DEVKITPRO to the Switch 2 SDK directory}"
: "${DEVKITA64:?Set DEVKITA64 to the Switch 2 devkitA64 directory}"
: "${SWITCH_ZYDIS:?Set SWITCH_ZYDIS to the AArch64 Zydis build directory}"
if [[ ${GR2_ALLOW_NO_AUDIO:-0} != 1 ]]; then
    : "${GR2_GRR_AUDIO_ROOT:?Set GR2_GRR_AUDIO_ROOT to the GRR audio runtime root (required for playable Switch 2 NROs; set GR2_ALLOW_NO_AUDIO=1 only for headless probe builds)}"
    if [[ ! -d "$GR2_GRR_AUDIO_ROOT/PS4Recomp/pkg/runtime/modules/libSceAudio3d" ]]; then
        echo "FAIL: GR2_GRR_AUDIO_ROOT=$GR2_GRR_AUDIO_ROOT is missing PS4Recomp/pkg/runtime/modules/libSceAudio3d" >&2
        exit 1
    fi
fi

git_sha=$(git -C "$repo" rev-parse --short=8 HEAD 2>/dev/null || echo "local")
build_id=${GR2_BUILD_ID:-$git_sha}
readelf_bin=${SWITCH_READELF:-$DEVKITA64/bin/aarch64-none-elf-readelf}

if [[ -d "$core_build" ]]; then
    echo "==> Building Switch 2 renderer libraries (GR2_SWITCH2_STRIP_PATHS=ON, GR2_BUILD_ID=$build_id)"
    cmake_args=(
        -S "$repo/src/graphics/gr2port/switch2"
        -B "$core_build"
        -DGR2_SWITCH2_STRIP_PATHS=ON
        -DGR2_BUILD_ID="$build_id"
    )
    [[ -z ${GR2_SWITCH2_GENERATED_INCLUDE:-} ]] || cmake_args+=(-DGR2_SWITCH2_GENERATED_INCLUDE="$GR2_SWITCH2_GENERATED_INCLUDE")
    [[ -z ${GR2_SWITCH2_PINNED_DEPS:-} ]] || cmake_args+=(-DGR2_SWITCH2_PINNED_DEPS="$GR2_SWITCH2_PINNED_DEPS")
    [[ -z ${GR2_SWITCH2_SPIRV_INCLUDE:-} ]] || cmake_args+=(-DGR2_SWITCH2_SPIRV_INCLUDE="$GR2_SWITCH2_SPIRV_INCLUDE")
    cmake "${cmake_args[@]}"
    cmake --build "$core_build" \
        --target gr2_ffx_fsr3_host gr2_ffx_fsr3_vk gr2_ffx_portable \
                 gr2_switch2_cpu_graphics_hooks gr2_switch2_renderer_core \
                 gr2_switch2_render_passes gr2_switch2_host_graphics gr2_switch2_upscaler \
        -j"$(nproc)"
    export GR2_RENDERER_ARCHIVES="$core_build"
fi

link_flag=(--link-only)
if [[ ${GR2_FULL_BUILD:-0} == 1 ]]; then
    link_flag=()
fi

echo "==> Building Release NRO (GR2_BUILD_DEV=0)"
GR2_BUILD_DEV=0 GR2_BUILD_ID="${build_id}-release" \
    bash "$repo/switch2/cpu/build-switch2.sh" "$game" "$work" "${link_flag[@]}" --trace-services

echo "==> Building Dev NRO (GR2_BUILD_DEV=1)"
GR2_BUILD_DEV=1 GR2_BUILD_ID="${build_id}-dev" \
    bash "$repo/switch2/cpu/build-switch2.sh" "$game" "$work" --link-only --trace-services

echo "==> Verifying Release ELF debug sections stripped"
rel_elf="$work/nro-release/gr2.elf"
rel_nro="$work/nro-release/gr2.nro"
dev_nro="$work/nro-dev/gr2.nro"
if [[ -x "$readelf_bin" ]]; then
    debug_secs=$("$readelf_bin" -S -W "$rel_elf" | grep -E '\.debug_' || true)
    if [[ -n "$debug_secs" ]]; then
        echo "FAIL: Release ELF still contains .debug_* sections:" >&2
        echo "$debug_secs" >&2
        exit 1
    fi
else
    python3 - "$rel_elf" <<'PY'
import struct, sys
data = open(sys.argv[1], "rb").read()
assert data[:4] == b"\x7fELF" and data[4] == 2
e_shoff, = struct.unpack_from("<Q", data, 40)
e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", data, 58)
shstr_off, shstr_size = struct.unpack_from("<QQ", data, e_shoff + e_shstrndx * e_shentsize + 24)
shstr = data[shstr_off : shstr_off + shstr_size]
bad = []
for i in range(e_shnum):
    sh_name, = struct.unpack_from("<I", data, e_shoff + i * e_shentsize)
    end = shstr.find(b"\x00", sh_name)
    name = shstr[sh_name:end].decode("ascii", "replace")
    if name.startswith(".debug"):
        bad.append(name)
if bad:
    raise SystemExit(f"FAIL: Release ELF still contains debug sections: {bad}")
print(f"Verified ELF64 ({e_shnum} sections): 0 .debug_* sections")
PY
fi

echo "==> Verifying Release NRO contains no leaked local host paths"
leak_pattern="/Users/|/mnt/[a-zA-Z]/Users/|C:\\\\Users\\\\|${repo//\//\\/}|${work//\//\\/}"
local_user=$(id -un 2>/dev/null || true)
if [[ -n "$local_user" && "$local_user" != "davem" ]]; then
    leak_pattern+="|/home/${local_user}/"
fi
leak_hits=$(strings "$rel_nro" | grep -E -n "$leak_pattern" || true)
if [[ -n "$leak_hits" ]]; then
    echo "FAIL: Release NRO leaked local host paths:" >&2
    echo "$leak_hits" | head -n 20 >&2
    exit 1
fi
echo "Verified Release NRO strings: 0 local host path leaks"

if [[ ${GR2_ALLOW_NO_AUDIO:-0} != 1 ]]; then
    echo "==> Verifying Release and Dev NROs include GR2_HAVE_GRR_AUDIO audio runtime"
    python3 - "$rel_nro" "$dev_nro" <<'PY'
import sys
from pathlib import Path

for nro in sys.argv[1:]:
    data = Path(nro).read_bytes()
    has_grr = b"Horizon audio %s" in data
    has_stub = b"Original Audio3d initialized" in data
    if not has_grr or has_stub:
        raise SystemExit(
            f"FAIL: {nro} is missing GR2_HAVE_GRR_AUDIO runtime "
            f"(has_grr={has_grr}, has_stub_fallback={has_stub})"
        )
    print(f"Verified audio runtime in {nro}")
PY
fi

echo "==> Staging artifacts into $stage"
rm -rf "$stage"
mkdir -p "$stage/tools" "$stage/docs"
cp -f "$rel_nro" "$stage/GR2port-Switch2-Release.nro"
cp -f "$dev_nro" "$stage/GR2port-Switch2-Dev.nro"
cp -f "$repo/switch2/tools/gr2-wifi-debug.py" "$stage/tools/gr2-wifi-debug.py"
chmod +x "$stage/tools/gr2-wifi-debug.py"
cp -f "$repo/docs/switch2/PLAYER-GUIDE.md" "$stage/docs/PLAYER-GUIDE.md"
cp -f "$repo/docs/switch2/DEVELOPER-GUIDE.md" "$stage/docs/DEVELOPER-GUIDE.md"

(
    cd "$stage"
    sha256sum GR2port-Switch2-Release.nro GR2port-Switch2-Dev.nro \
              tools/gr2-wifi-debug.py docs/PLAYER-GUIDE.md docs/DEVELOPER-GUIDE.md \
              > SHA256SUMS.txt
)

python3 - "$stage" "$build_id" "$git_sha" <<'PY'
import hashlib
import json
import os
import sys
from datetime import datetime, timezone
from pathlib import Path

stage = Path(sys.argv[1])
build_id = sys.argv[2]
git_sha = sys.argv[3]

artifacts = []
for rel in [
    "GR2port-Switch2-Release.nro",
    "GR2port-Switch2-Dev.nro",
    "tools/gr2-wifi-debug.py",
    "docs/PLAYER-GUIDE.md",
    "docs/DEVELOPER-GUIDE.md",
]:
    p = stage / rel
    data = p.read_bytes()
    artifacts.append({
        "path": rel,
        "bytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
    })

manifest = {
    "build_id": build_id,
    "git_commit": git_sha,
    "generated_utc": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
    "checks": {
        "release_elf_debug_stripped": True,
        "release_nro_no_host_path_leaks": True,
        "release_nro_has_audio_runtime": os.environ.get("GR2_ALLOW_NO_AUDIO", "0") != "1",
    },
    "artifacts": artifacts,
}
(stage / "RELEASE-MANIFEST.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
PY

echo "Packaged release artifacts in $stage:"
cat "$stage/SHA256SUMS.txt"
