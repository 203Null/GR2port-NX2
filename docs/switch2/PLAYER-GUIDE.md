# GR2port Switch 2 Player Guide

This guide walks first-time players through preparing your own decrypted PS4 copy of *Gravity Rush 2* (**v1.11**), copying it to your microSD card, and launching **GR2Port-NX2** on Nintendo Switch 2.

No PC scripts, Python tools, source code downloads, `devkitPro`, Switch 2 SDK, `Zydis`, or compilers are required to play with the prebuilt Release NRO — the NRO automatically prepares its boot image (`gr2-boot.bin`) on Switch 2 during first launch. Building from source and developer tooling are covered separately in [DEVELOPER-GUIDE.md](DEVELOPER-GUIDE.md).

---

## Requirements

- **Nintendo Switch 2** with Homebrew Menu access capable of **full-memory mode** (title takeover; Applet Mode does not have enough memory).
- **microSD card** formatted as **exFAT** (recommended, because the base game archives exceed 4 GiB) with enough free space for the game archives, save data, and pipeline cache (~20 GiB recommended).
- **Your own decrypted PS4 dump** of *Gravity Rush 2* (**base game + v1.11 update**). Any game region (`Asia`, `Europe`, `USA`, `Japan`) is supported, **but update v1.11 is mandatory**.

---

## Step 1: Download the Release NRO

1. From **GR2Port-NX2**'s **Releases** page, download **`GR2port-Switch2-Release.nro`**.
   - *(Use `GR2port-Switch2-Dev.nro` only if you specifically need Wi-Fi developer console/debugging features.)*

---

## Step 2: Prepare Your *Gravity Rush 2* Game Data (v1.11)

Extract/decrypt your base game and your **v1.11 update**, then merge the **v1.11 update files over the base game files** into one `app0` folder.

Make sure your merged `app0` folder contains **both**:
1. **The 6 PS4 executable/module binaries** used at first boot to generate `gr2-boot.bin`:
   - `eboot.bin` — **from the v1.11 update**
   - `sce_module/libc.prx` — from the base game
   - `sce_module/libSceFios2.prx` — from the base game
   - `sce_module/libSceJobManager.prx` — from the base game
   - `sce_module/libSceNpToolkit.prx` — from the base game
   - `sysdata/libSceSecure.prx` — from the base game
2. **All remaining merged `app0` game assets** required to actually play (`args.txt`, the four `Gravite2_*.psarc` archives — base `Chunk0`/`Chunk1` and v1.11 `Patch_Chunk0`/`Patch_Chunk1` — `sce_sys/` including `param.sfo` and `npbind.dat`, `mp4/`, etc.):

```text
<your-merged-app0>/
├── eboot.bin                       # v1.11 update executable (needed for gr2-boot.bin)
├── args.txt                        # Game launch arguments
├── Gravite2_Chunk0.psarc           # Base game archives (.psarc)
├── Gravite2_Chunk1.psarc
├── Gravite2_Patch_Chunk0.psarc     # v1.11 patch archives (.psarc)
├── Gravite2_Patch_Chunk1.psarc
├── mp4/                            # Pre-rendered cutscene movies
├── sce_module/
│   ├── libc.prx                    # Needed for gr2-boot.bin
│   ├── libSceFios2.prx             # Needed for gr2-boot.bin
│   ├── libSceJobManager.prx        # Needed for gr2-boot.bin
│   └── libSceNpToolkit.prx         # Needed for gr2-boot.bin
├── sce_sys/
│   ├── param.sfo                   # Game metadata
│   ├── npbind.dat                  # Trophy pack binding
│   └── ...
├── sysdata/
│   └── libSceSecure.prx            # Needed for gr2-boot.bin
└── ...                             # All remaining base + v1.11 folders/files
```

---

## Step 3: Copy Files to Your Switch 2 SD Card

Create `/switch/gr2port/` on your microSD card, place `GR2port-Switch2-Release.nro` inside it, and copy your merged `app0` folder to `/switch/gr2port/app0/`.

```text
sdmc:/
└── switch/
    └── gr2port/
        ├── GR2port-Switch2-Release.nro    # Release NRO executable
        ├── app0/
        │   ├── eboot.bin
        │   ├── args.txt
        │   ├── Gravite2_Chunk0.psarc      # Or staged under app0/arc/{chunk0,chunk1,patch0,patch1}/
        │   ├── Gravite2_Chunk1.psarc
        │   ├── Gravite2_Patch_Chunk0.psarc
        │   ├── Gravite2_Patch_Chunk1.psarc
        │   ├── mp4/
        │   ├── sce_module/
        │   ├── sce_sys/
        │   ├── sysdata/
        │   └── gr2-boot.bin               # Auto-generated at sdmc:/switch/gr2port/app0/gr2-boot.bin on first launch
        ├── power-profiles.txt             # Created automatically when you change settings
        ├── world-extras.txt               # Created automatically when you change World/Extras settings
        ├── savedata/                      # Created automatically for PS4 saves
        └── userdata/                      # Created automatically for Vulkan pipeline cache
```

> [!NOTE]
> `Gravite2_Chunk0.psarc` and other game archives can be larger than 4 GiB. An **exFAT**-formatted microSD card lets you copy the `.psarc` files directly into `sdmc:/switch/gr2port/app0/` (or their matching `app0/arc/...` subdirectories). If you must use FAT32, the Switch 2 loader also supports `GR2PART1` split `.psarc` manifests created for 4 GiB-limited filesystems.

---

## Step 4: Launch on Switch 2 & Controls

1. Insert the microSD card into your Switch 2 and open the **Homebrew Menu using title takeover (full-memory mode)** — hold `R` while launching an installed game/title rather than opening Album / Applet Mode.
2. Select **`GR2port-Switch2-Release.nro`**.
   - On **first launch**, if `sdmc:/switch/gr2port/app0/gr2-boot.bin` is not present yet, the NRO automatically builds and saves it from the 6 binaries in `app0/`, caches it for future launches, compiles Vulkan shader pipelines into `userdata/`, and boots straight into the game.

### Switch 2 Shortcuts & Overlay Controls

| Shortcut | Action |
|---|---|
| **`Minus + A`** | Open or close the **5-tab Settings Menu** (`L` / `R` switches tabs, `ZL` / `ZR` switches power profile on Performance/Graphics, `+` applies and saves) |
| **`Minus + Plus`** | Toggle the live performance HUD overlay |
| **`L3 + ZR`** *(Photo Mode only)* | Toggle **Hide UI** while the camera is out |
| **Short tap `Minus`** or **touchscreen tap/hold** | DS4 touchpad click / swipe / Panther Mode hold |

### First-Boot Troubleshooting

If the game exits back to the Homebrew Menu on first launch, inspect **`sdmc:/gr2port-switch2-runtime.log`** on your SD card (look for `[BootImage]` lines):

| Log Message | What to Check |
|---|---|
| `cannot open sdmc:/switch/gr2port/app0/eboot.bin` | Verify `app0/` is directly at `sdmc:/switch/gr2port/app0/` (not nested like `app0/CUSAxxxxx/eboot.bin`). |
| `cannot open .../sce_module/libc.prx` *(or `libSceFios2.prx`, `libSceJobManager.prx`, `libSceNpToolkit.prx`)* | Ensure the 4 `sce_module/*.prx` files from your **base game** dump are inside `sdmc:/switch/gr2port/app0/sce_module/`. |
| `cannot open .../sysdata/libSceSecure.prx` | Ensure `libSceSecure.prx` from your **base game** dump is inside `sdmc:/switch/gr2port/app0/sysdata/`. |
| `expected PS4 SELF or ELF` or `encrypted/compressed SELF segment is unsupported` | One or more of the 6 binaries are still encrypted. Re-dump decrypted files from your PS4 and delete any broken `gr2-boot.bin`. |

---

## Settings Overview

Press **`Minus + A`** at any time to open the 5-tab overlay:

### Power Profiles (`Performance` & `Graphics` Tabs)

Switch 2 automatically swaps between three independent profiles when power state changes:
- **Handheld Battery** (unplugged)
- **Handheld AC** (handheld charging)
- **Docked** (external display)

Both display settings, graphics quality settings, and independent **CPU / GPU / EMC clock targets** are saved per profile to `sdmc:/switch/gr2port/power-profiles.txt`.

### Upscalers, Render Scales & Frame Rate (`Performance` Tab)

**Available Upscalers:**
- **`FSR 3.1`**: AMD FidelityFX Super Resolution 3.1 temporal upscaler.
- **`SGSR 2 (3-Pass)`**: Qualcomm Snapdragon Game Super Resolution 2 3-pass temporal variant.
- **`SGSR 2 (2-Pass)`**: Qualcomm 2-pass spatial/fragment variant; lighter per-frame GPU cost.
- **`FSR 1 (EASU)`**: AMD FidelityFX Super Resolution 1.0 spatial upscaler (pairs with native AA).
- **`NIS`**: NVIDIA Image Scaling spatial sharpener/upscaler.
- **`Off (Bilinear)`**: Native scene render scale with simple bilinear presentation and optional game AA.

**Render Scale Presets (relative to output resolution, e.g., `1080p`):**
- **`100% Native`** (`1920x1080`)
- **`83% Fine`** (`1600x900`)
- **`75% High`** (`1440x810`)
- **`67% Quality`** (`1280x720`)
- **`59% Balanced`** (`1129x635`)
- **`50% Perf`** (`960x540`)
- **`33% Ultra`** (`640x360`)

**Frame Rate Caps:** `30`, `40`, `60`, `90`, `120` FPS, or `Uncapped`.

### Other Tabs (`Graphics`, `World & Photo`, `Extras`, `System`)

- **`Graphics`**: Presets (`Battery Saver`, `Balanced`, `PS4 Original`, `Custom`), `Shadows` (`Off` to `Max`), `Volumetric Fog`, `Ambient Occlusion`, `Fog Shadows`, `Glass Refraction`, `Motion Blur`, `Bloom`, `Outlines` (`Off` / `Original` / `Comic`), `Decals`, `Heat Distortion`, `Particle Resolution` *(restart required)*, `Anisotropic Filter`, and `Texture Budget` (`768`–`3072 MB`).
- **`World & Photo`**: Photo Mode `Hide UI` *(live)*, individual HUD toggles (`Gravity & Special`, `Health Bar`, `Crosshair`, *live*), `Smoke & Dust FX` *(live)*, Character / Near Env / Far Env / Object Distance LOD scaling *(restart required; Far Env is capped at `200%` to avoid out-of-memory errors)*, `Extra Object Buffers`, and `Experimental Speedups` — saved to `sdmc:/switch/gr2port/world-extras.txt`.
- **`Extras`**: `Skip Intro`, `Crowd Density` (`Default`, `50%`, `25%`, `None`), `Shifter 1.0 Swap`, gameplay cheats, and costume/gesture/photo/Dusty Token/DLC unlocks *(restart required)*.
- **`System`**: **Game Language** and **Game Region** overrides (`Auto`, `Europe (E)`, `Americas (U)`, `Japan (J)`, `Asia`, `China / Free` — restart required), Switch/PS4 A/B button mapping, Confirm button (`Cross`/`Circle`), HUD position, and debug logging toggle.

---

## Optional: Pre-generating `gr2-boot.bin` on PC

If you prefer to validate or pre-build `gr2-boot.bin` on a PC beforehand instead of generating it on Switch 2 at first boot, download/clone the matching **GR2Port-NX2** source repository (so `third_party/recompiler/tools/recomp/ps4elf.py` is available alongside `switch2/cpu/prepare-image.py`), run from the repository root with Python 3, and copy the output file to `sdmc:/switch/gr2port/app0/gr2-boot.bin`:

**Windows (PowerShell):**
```powershell
py -3 .\switch2\cpu\prepare-image.py --game "D:\Games\GR2\app0" --out ".\gr2-boot.bin"
```

**Linux / WSL:**
```bash
python3 ./switch2/cpu/prepare-image.py --game "$HOME/Games/GR2/app0" --out "./gr2-boot.bin"
```

Expected output:
```text
gr2-boot.bin: 6 images, 32,342,016 image bytes, 85,421 relocations, 800 unique external imports
```
