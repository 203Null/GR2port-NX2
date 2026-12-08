# GR2port Switch 2 Developer Guide

## Dev vs Release Builds

- **Dev (`GR2_BUILD_DEV=1`)**: Enables Wi-Fi debug console (TCP `:2828`), GDB stub (TCP `:2829`), UDP LAN discovery (`:2829`), lossless PNG screenshot capture over TCP, and USB MTP asset loading.
- **Release (`GR2_BUILD_DEV=0`)**: Disables Wi-Fi debug listeners and screenshot readback hooks, strips debug sections (`--strip-debug`), and maps local build paths (`-ffile-prefix-map` / `-fdebug-prefix-map`).

## Environment Variables for Building

Configure your shell (WSL/Linux with devkitPro AArch64 toolchain) before building:

```bash
export DEVKITPRO=/opt/devkitpro
export DEVKITA64=$DEVKITPRO/devkitA64
export SWITCH_ZYDIS=/path/to/zydis-aarch64-build
export GR2_NATIVE_HOST=/path/to/host-renderer-deps-root
export GR2_NATIVE_BIN=/path/to/host-shader-build-root
export GR2_GRR_AUDIO_ROOT=/path/to/grr-audio-root   # required for playable builds (Audio3d/AudioOut/NGS2/ATRAC9)
```

### Compiling Shaders

When `.comp` / `.frag` shaders in `src/graphics/gr2port/shaders/` change, regenerate SPIR-V headers into `work/gr2-gpu/renderer-include/graphics/gr2port/shaders/`:
- `velocity.comp` -> `velocity_comp.h`
- `sgsr2_2pass_convert.frag` -> `sgsr2_2pass_convert_frag.h`
- `sgsr2_2pass_upscale.frag` -> `sgsr2_2pass_upscale_frag.h`
- `sgsr2_2pass_upscale.frag -DSRGB` -> `sgsr2_2pass_upscale_srgb_frag.h`

### Building & Packaging

```bash
./switch2/tools/package-switch2-release.sh
```

Outputs staged artifacts under `work/release-staging/`:
- `GR2port-Switch2-Release.nro`
- `GR2port-Switch2-Dev.nro`
- `tools/gr2-wifi-debug.py`
- `docs/PLAYER-GUIDE.md`, `docs/DEVELOPER-GUIDE.md`
- `SHA256SUMS.txt`, `RELEASE-MANIFEST.json`

`package-switch2-release.sh` automatically verifies:
1. `aarch64-none-elf-readelf -S work/nro-release/gr2.elf` contains zero `.debug_*` sections.
2. `strings work/release-staging/GR2port-Switch2-Release.nro` contains no local user/repo host paths.
3. Both Release and Dev NROs include the `GR2_HAVE_GRR_AUDIO` audio runtime (`Horizon audio`, not the stub-only fallback).

## Dev Wi-Fi Debug & Lossless Screenshot Client

### Discovery & Commands
```bash
python3 switch2/tools/gr2-wifi-debug.py discover
python3 switch2/tools/gr2-wifi-debug.py cmd <SWITCH_IP> info
python3 switch2/tools/gr2-wifi-debug.py cmd <SWITCH_IP> perf
python3 switch2/tools/gr2-wifi-debug.py upscaler <SWITCH_IP> sgsr2_2pass 75
python3 switch2/tools/gr2-wifi-debug.py upscaler <SWITCH_IP> fsr3 quality
```

### Lossless PNG Screenshot Wire Protocol (TCP `:2828`)
Sending `screenshot\n` captures the post-upscale, post-game-UI `header.ui.picture` target before any Fork HUD/settings overlays, encodes an uncompressed/lossless RGBA->RGB+opaque-alpha PNG off the render thread, and replies:
- Success:
  ```
  OK {"bytes":1234567,"frame_id":42,"build_id":"...","upscaler":"sgsr2_2pass","requested_upscaler":"sgsr2_2pass","fallback_reason":"","quality":"75","render_width":1440,"render_height":810,"output_width":1920,"output_height":1080,"antialiasing":"temporal","sharpening":20}\n<exact `bytes` raw PNG bytes>
  ```
- Failure:
  `ERR <code> <message>\n` (`busy`, `no_frame`, `timeout`, `readback_failed`, `unsupported`).

Use the PC client to atomically save `<out>.png` + `<out>.json`:
```bash
python3 switch2/tools/gr2-wifi-debug.py screenshot <SWITCH_IP> --out captures/shot_sgsr2_2p.png
```
