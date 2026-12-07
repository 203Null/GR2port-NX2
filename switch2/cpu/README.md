# GR2 Switch 2 CPU bring-up

The local input used for this bring-up is Gravity Rush 2 EU CUSA04943 update 1.11. The input SELF, its upstream-parsed ELF and the separately available ELF all passed the 91 address/byte comparisons used by GR2port's `GameCheck::EbootFits`, including all three segment bounds. A read at a patch or hook address uses segment-relative RVA `address - 0x400000`. The verified frame entries are RVAs `0x102ec00` and `0x12147e0`.

## Local build

Provide `eboot.bin` from 1.11 and `sce_module/{libc,libSceFios2,libSceJobManager,libSceNpToolkit}.prx` and `sysdata/libSceSecure.prx` from the base game under one input tree. The upstream reader accepts unprotected segments in a SELF and plain x86-64 ELF. The original game files are opened read-only.

For the complete diagnostic NRO, set `DEVKITPRO` and `DEVKITA64` to the Switch 2 SDK paths, `ZYDIS_SRC` to pinned Zydis 4.1 and its Zycore submodule when outside the checkout, and `SWITCH_ZYDIS` to the build directory containing the SDK-targeted `libZydis.a` and `zycore/libZycore.a`. Run:

~~~~sh
bash switch2/cpu/build-switch2.sh "$GAME" "$WORK" --checkpoint-app-content
~~~~

The script creates `$WORK/nro/gr2.nro` and `$WORK/gr2-boot.bin`. The checkpoint option reproduces the main-entry test's controlled stop at the first AppContent module request. Omit it to continue with the implemented services. Use `--link-only` after independently generating and compiling all six AOT objects. On device, the probe expects the local `gr2-boot.bin` at `sdmc:/switch/gr2port/app0/gr2-boot.bin`. It can read the retail EU update's original `args.txt` alongside it. Keep generated source, image files and NROs in the local build directory.

For the native renderer build, set `GR2_RENDERER_ARCHIVES` to the AArch64 graphics archive directory built by `src/graphics/gr2port/switch2/CMakeLists.txt`. The build prepares the checked 1.11 UI instrumentation before compiling the game image and links the renderer with the SDK Vulkan library. Build with `--trace-services` to report the eboot's object, mutex, and subsystem initialization and stop at the first unsupported import. A `--link-only` run needs separately built AOT objects with the same observers. With `--isolate-first-scene`, the renderer initializes but discards captured scenes until original subsystem initialization returns to RVA `0x44760e`. Use that option to check for a startup failure without Vulkan scene allocation or submission.

`--interpret-startup-callback` leaves the original callback at RVA `0x33560` to the interpreter and installs instruction probes around its stack guard and descriptor traversal. The rest of the program uses the same AOT configuration.

Set `GR2_GRR_AUDIO_ROOT` to the earlier GRR workspace's `work` directory for the audio-enabled build. Its `PS4Recomp` checkout at `46d91a0a401afa1fbe67d7738522d0ac2023e09a` provides Audio3d, AudioOut, NGS2, and LibAtrac9. Its `switch2-aot-runtime` directory provides the existing 48 kHz stereo audout backend, with `audioout-switch.c` SHA-256 `ac7590803d933dbde025216e37dca1de7cdfa2a7a0868cbf706450faa71dfb8e`. The GR2 import adapters validate real guest addresses. The build applies the NGS2 context lifecycle patch to a generated copy with `patch`. GR2 uses its own guest CPU to call the game's allocator and free handlers.

To run the component tools individually:

```sh
python3 switch2/cpu/generate-aot.py --game "$GAME" --work "$WORK"
python3 switch2/cpu/prepare-image.py --game "$GAME" --out "$WORK/gr2-boot.bin"
python3 switch2/cpu/audit-imports.py --game "$GAME" --scan "$WORK/build/scan" --out "$WORK/audit"
bash switch2/cpu/build-aot.sh "$WORK/build/gen" "$WORK/tools/deps/include" "$WORK/target"
```

Set `ZYDIS_SRC` to a Zydis source tree with its Zycore submodule if the pinned GR2 dependencies are outside the checkout. Select the Switch 2 devkit with `DEVKITA64`. `generate-aot.py` uses runtime image bases and runs the upstream scanner and recompiler against the local executable. No generated game code or staged image is needed in source control.

The six full AArch64 objects can be combined with guest-cpu, libounce and a platform runner. When building upstream `recomp.c` for the static target, redirect its `access`, `dlopen`, `dlsym` and `dlerror` calls to the `gr2_static_*` equivalents in `boot-entry.c`. Include `static-diagnostics.h` for optional symbol logging, and compile against newlib with `-D_setjmp=setjmp -D_longjmp=longjmp`. Link `ounce-compat.c` for the target's lock-free 16-byte compare/exchange primitive. The input .text sections remain distinct after partial linking so the final GNU AArch64 linker can emit branch veneers. The full link was verified with `--stub-group-size=33554432`.

`boot-probe.c` maps guest code at real process addresses, installs PS4 TLS, calls original libc initializers, then enters the actual executable. It stops on a missing function and reports its NID, library, return address and arguments. `GR2_BOOT_PROBE` allows a small candidate assembled with selected main/libc AOT routines and interpreter fallback. `GR2_FULL_AOT` adds the verified graphics callbacks to the full build. For optional app0 I/O, compile `import-files.c` with the Switch 2 `gr2_app0` host service and define `GR2_HAVE_APP0` in the probe.

## Verified checkpoints

- On Switch 2, the original executable's function `0xcef0` returned 64 and executable entry `0xa0` bridged the first libc call using its actual GOT slot `0x1705e78`.
- On Switch 2, the six-image loader mapped 32,342,016 bytes and applied 85,421 relocations. Actual libc `_init_env` and both `atexit` calls returned, then PS4 mutex initialization advanced to the clock import.
- On PC, the real libc initializer registered the original heap callback table. The game requested 1,406 MiB of direct memory, aligned to 64 KiB, within its 4,608 MiB logical PS4 aperture. Horizon backing and subsequent graphics and gameplay are separate runtime milestones.
- The full AArch64 build ran on Switch 2 in Application mode. It registered 43,585 AOT functions, entered the original game main, opened the native Vulkan renderer, and registered three 1920×1080 guest VideoOut buffers. The renderer received an original frame packet and allocated its depth, motion and antialiasing images. Presentation of that packet is pending.
- A focused ARM64 headless run passed the object writes, mutex calls and startup TLS binding. It also started nine original background and file workers and opened the first Audio3d port.

GRR's path, archive, sync and memory services are implementation references. GRR's PS4Recomp runtime passes image offsets in its guest context. GR2's guest-cpu ABI dereferences real process pointers, so HLE wrappers need the GR2 pointer/range adapter. The field layouts and target allocation sizes must come from GR2's ELF and actual calls.
