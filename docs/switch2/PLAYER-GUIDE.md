# GR2port Switch 2 Player Guide

## Quick Setup

1. Place `GR2port-Switch2-Release.nro` (or `GR2port-Switch2-Dev.nro` for testing) on your SD card under `/switch/gr2port/`.
2. Ensure the dumped Gravity Rush 2 game files reside in `sdmc:/switch/gr2port/app0/`.
3. Press **Minus + R** (or open the GR2port Settings overlay) in-game to configure Graphics, Display, and System options.

## Power Profiles (Battery / AC / Dock)

Switch 2 automatically switches between three independent profiles:
- **Battery** (handheld unplugged)
- **Handheld AC** (handheld charging)
- **Dock** (docked / external display)

Both **Display** settings (Resolution, Render Scale, Upscaler, AA, Sharpening, FPS Limit, VRR) and **Graphics** quality settings (Shadows, Fog, AO, Bloom, Anisotropic Filtering, etc.) are saved per profile to `sdmc:/switch/gr2port/power-profiles.txt`.

## Upscalers & Render Scales

### Temporal & Spatial Upscalers
- **SGSR 2 (3-Pass)** *(default temporal)*: Qualcomm Snapdragon Game Super Resolution 2 3-pass variant. Balanced visual stability and reconstruction.
- **SGSR 2 (2-Pass)**: Official Qualcomm 2-pass fragment variant without YCoCg/activate intermediate passes; lighter GPU cost per frame.
- **Arm ASR**: Arm Accuracy Super Resolution 25.06 Vulkan temporal upscaler (uses FP16 when supported, otherwise clean FP32 fallback).
- **FSR 1 (EASU)** / **NIS** / **Bilinear**: Spatial upscalers compatible with the game's built-in AA.
- **Off**: Native scene rendering using the game's original AA.

### Render Scale Presets (at 1080p Output)
- **Native (100%)**: `1920x1080`
- **83% (`1.2x`)**: `1600x900`
- **75% (`1.333x`)**: `1440x810`
- **Quality (67% / `1.5x`)**: `1280x720`
- **Balanced (59% / `1.7x`)**: `1129x635`
- **Performance (50% / `2.0x`)**: `960x540`
- **Ultra Performance (33% / `3.0x`)**: `640x360`

### Frame Rate Cap & Display
- Supported limits: `30`, `40`, `45`, `60`, `90`, `120` FPS, or `Uncapped`.
- **120Hz + VRR**: Can be toggled in Display settings when connected to a compatible 120Hz/VRR panel.

## Language & Region Override

In **System Settings**:
- **Game Region**:
  - `Auto`: Uses the game's default region rule (picks `Asia` automatically when System Language is Traditional Chinese or Korean, and `E` for Simplified Chinese / others unless `args.txt` specifies otherwise).
  - Manual choices (`Asia`, `Europe / Asia`, `Japan`, `Americas`, `Region Free`): Explicitly overrides `-region` in `args.txt`. Use Simplified Chinese + `Asia` if you want Simplified Chinese subtitles alongside Asian PS4 button/region behavior.
- Changes to Language or Region require a restart.
