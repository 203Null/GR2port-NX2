# GR2port on Switch 2

The standalone world preview uses the upstream `SceneRing`, the original `world.vert` and
`world.frag` shaders, and the game's exported music box mesh and texture. It publishes a
`Scene::Header`, `Scene::Draw`, and indexed indirect command through the ring, draws the world
G-buffer, and presents the albedo through Horizon VI. It writes the original GPU readback and
validation log into the GRR OunceMTP directory before returning to USB in the same process.

## Build and preview

Configure the CMake project in this directory with an ounce-devkit AArch64 toolchain,
`DEVKITPRO`, and these cache variables.

| Variable | Input |
| --- | --- |
| `GR2_SWITCH2_GENERATED_INCLUDE` | The upstream `graphics/gr2port/shaders` and `graphics/host_shaders` generated headers |
| `GR2_SWITCH2_FMT_INCLUDE` | The include directory containing `fmt/base.h` |
| `GR2_SWITCH2_VMA_INCLUDE` | The directory containing `vk_mem_alloc.h` |
| `GR2_SWITCH2_MTP_OBJECTS_DIR` | The seven GRR OunceMTP transport/bridge objects used by the Switch 2 runtime |
| `GR2_SWITCH2_PINNED_DEPS` | Optional source root containing the original `sdl3`, `imgui`, `json`, `fmt`, `pugixml`, `xbyak`, and `magic_enum` pins |
| `GR2_SWITCH2_SPIRV_INCLUDE` | Optional directory containing SPIR-V-Headers, for the original upscaler |

Build target `gr2_switch2_native_preview` to generate the NRO, or target
`gr2_switch2_render_passes` to build the additional upstream world, character, UI, and
post-processing components used by the full render thread.
The optional targets `gr2_switch2_host_graphics` and `gr2_switch2_upscaler` add the original
settings and ImGui rendering sources and the SGSR2 path. The upscaler also uses the generated
`graphics/gr2_fsr3/shaders` headers.

Pack your exported OBJ and matching RGBA texture with
`python pack-musicbox.py mesh.obj diffuse.png gr2port-musicbox.gpu`.
Stage the result as `app0/gr2port-musicbox.gpu` through the GR2port MTP endpoint and launch
`GR2port-Switch2-World-Native.nro`. Collect `gr2port-switch2-world-native.log` and
`gr2port-musicbox-native.ppm` from the USB root.

## Connect the game runtime

After the AOT modules are loaded, register `gr2_install_gpu_writes` with the runtime's readable
and writable guest-memory map and GPU clocks. Install `gr2_install_frame_hooks` with a diagnostic
sink to observe the first actual frame. The live renderer can instead use
`gr2_start_world_capture` or `gr2_start_game_capture` with the original texture/mesh callbacks.
Call `gr2_renderer_open(report)` and check its result before enabling game capture and starting
guest draw threads. `gr2_renderer_attach` registers the game capture described above.
The guest readers and writers must stay valid across the draw thread, the renderer, and the texture
workers. Stop guest frame publication before calling `gr2_renderer_close()`. On Horizon, graphics
settings and caches use `sdmc:/switch/gr2port/userdata`.

For title and menus, run `prepare-ui-aot.py GENERATED_MAIN_DIRECTORY --apply` before compiling
the generated main executable with `GR2_AOT_UI_ITEM_WALK=1`. Link the CPU graphics hooks library
to provide the callbacks, then use `gr2_start_game_capture` to enable them. The instrumentation
keeps the generated indirect call and its guest return address.
