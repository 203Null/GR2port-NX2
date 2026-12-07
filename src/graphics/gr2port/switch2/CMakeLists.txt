cmake_minimum_required(VERSION 3.20)

# SPDX-License-Identifier: GPL-2.0-or-later
project(GR2portSwitch2Graphics LANGUAGES C CXX)

get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
set(GR2_SWITCH2_GENERATED_INCLUDE "" CACHE PATH "Contains graphics/gr2port/shaders and graphics/host_shaders headers")
set(GR2_SWITCH2_FMT_INCLUDE "${repo}/externals/fmt/include" CACHE PATH "fmt include directory")
set(GR2_SWITCH2_VMA_INCLUDE "${repo}/externals/vma/include" CACHE PATH "VulkanMemoryAllocator include directory")
set(GR2_SWITCH2_MTP_OBJECTS_DIR "" CACHE PATH "GRR OunceMTP bridge objects for runnable NROs")
set(GR2_SWITCH2_PINNED_DEPS "" CACHE PATH "GR2port's pinned SDL3, ImGui, JSON and fmt sources")
set(GR2_SWITCH2_SPIRV_INCLUDE "" CACHE PATH "SPIR-V headers used by the upstream upscaler")
option(GR2_SWITCH2_STRIP_PATHS "Strip local source and build paths via prefix maps" ON)
set(GR2_BUILD_ID "switch2-local" CACHE STRING "Build identifier reported by Switch 2 telemetry")

if(NOT DEFINED ENV{DEVKITPRO} OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    message(FATAL_ERROR "Configure with an AArch64 Switch 2 devkit toolchain and DEVKITPRO")
endif()
set(devkit "$ENV{DEVKITPRO}")
foreach(required
        "${GR2_SWITCH2_GENERATED_INCLUDE}/graphics/gr2port/shaders/character_vert.h"
        "${GR2_SWITCH2_GENERATED_INCLUDE}/graphics/host_shaders/tiling_macro_128_comp.h"
        "${GR2_SWITCH2_FMT_INCLUDE}/fmt/base.h"
        "${GR2_SWITCH2_VMA_INCLUDE}/vk_mem_alloc.h")
    if(NOT EXISTS "${required}")
        message(FATAL_ERROR "Missing graphics build input ${required}")
    endif()
endforeach()

add_library(gr2_switch2_cpu_graphics_hooks STATIC frame-hook.c gnm-state.c gpu-writes.c ui-aot.c)
target_compile_features(gr2_switch2_cpu_graphics_hooks PRIVATE c_std_11)
target_compile_definitions(gr2_switch2_cpu_graphics_hooks PRIVATE HAVE_GUEST_CPU=1)
target_include_directories(gr2_switch2_cpu_graphics_hooks
    PUBLIC "${CMAKE_CURRENT_LIST_DIR}"
    PRIVATE "${repo}/third_party/cpu-runtime/src")

add_library(gr2_switch2_renderer_core STATIC
    frame-capture.cpp
    horizon-window.c
    horizon-renderer.cpp
    horizon-renderer-window.cpp
    horizon-splash.cpp
    "${repo}/src/common/stb.cpp"
    "${repo}/src/graphics/renderer_vulkan/vk_common.cpp"
    ../capture.cpp
    ../frame_graph_draws.cpp
    ../device.cpp
    ../intel_barriers.cpp
    ../intel_indirect.cpp
    ../intel_preemption.cpp
    ../memory.cpp
    ../merged_draws.cpp
    ../meshes.cpp
    ../pipeline.cpp
    ../renderer.cpp
    ../scene_ring.cpp
    ../start_error.cpp
    ../swapchain.cpp
    ../textures.cpp
    ../ui_capture.cpp
    ../ui_items.cpp
    ../ui_items_elements.cpp
    ../ui_items_passes.cpp
    ../ui_items_text.cpp
    ../world.cpp)

# Extra upstream passes needed when the host links the full Renderer thread. Keep their build
# separate from the standalone SceneRing preview, which starts only the selected world pass.
add_library(gr2_switch2_render_passes STATIC EXCLUDE_FROM_ALL
    ../character_glass.cpp
    ../contours.cpp
    ../deformers.cpp
    ../device_lost.cpp
    ../effects.cpp
    ../enemies.cpp
    ../fog.cpp
    ../glass.cpp
    ../look.cpp
    ../low_latency.cpp
    ../metaballs.cpp
    ../motion_blur.cpp
    ../particles.cpp
    ../pass_times.cpp
    ../point_lights.cpp
    ../self_translucent.cpp
    ../shadow_trace.cpp
    ../shadows.cpp
    ../ui.cpp
    ../vblank.cpp
    ../vegetation.cpp
    ../velocity.cpp
    ../water.cpp)
set(render_includes
    "${repo}/src"
    "${repo}/third_party/cpu-runtime/src"
    "${repo}/externals/stb"
    "${repo}/externals/vulkan-headers/include"
    "${GR2_SWITCH2_GENERATED_INCLUDE}"
    "${GR2_SWITCH2_FMT_INCLUDE}"
    "${GR2_SWITCH2_VMA_INCLUDE}"
    "${devkit}/libounce/include")
foreach(target gr2_switch2_renderer_core gr2_switch2_render_passes)
    target_compile_features(${target} PRIVATE cxx_std_23)
    target_compile_definitions(${target} PRIVATE GR2_HORIZON_NATIVE=1 HAVE_GUEST_CPU=1)
    target_include_directories(${target} PRIVATE ${render_includes})
endforeach()
target_link_libraries(gr2_switch2_renderer_core PUBLIC gr2_switch2_cpu_graphics_hooks)

foreach(target gr2_switch2_cpu_graphics_hooks gr2_switch2_renderer_core gr2_switch2_render_passes)
    target_compile_definitions(${target} PRIVATE __SWITCH__ __SWITCH2__ "GR2_BUILD_ID=\"${GR2_BUILD_ID}\"")
    target_compile_options(${target} PRIVATE -mcpu=cortex-a78c+crypto -mtp=soft -fPIE
        -ffunction-sections -fdata-sections)
endforeach()

set(GR2_PREFIX_MAP_FLAGS)
if(GR2_SWITCH2_STRIP_PATHS)
    list(APPEND GR2_PREFIX_MAP_FLAGS
        "-ffile-prefix-map=${repo}=."
        "-fdebug-prefix-map=${repo}=."
        "-ffile-prefix-map=${CMAKE_BINARY_DIR}=build"
        "-fdebug-prefix-map=${CMAKE_BINARY_DIR}=build"
        "-ffile-prefix-map=${devkit}=devkitpro"
        "-fdebug-prefix-map=${devkit}=devkitpro")
    if(GR2_SWITCH2_GENERATED_INCLUDE)
        list(APPEND GR2_PREFIX_MAP_FLAGS
            "-ffile-prefix-map=${GR2_SWITCH2_GENERATED_INCLUDE}=gen-include"
            "-fdebug-prefix-map=${GR2_SWITCH2_GENERATED_INCLUDE}=gen-include")
    endif()
    if(GR2_SWITCH2_PINNED_DEPS)
        list(APPEND GR2_PREFIX_MAP_FLAGS
            "-ffile-prefix-map=${GR2_SWITCH2_PINNED_DEPS}=deps"
            "-fdebug-prefix-map=${GR2_SWITCH2_PINNED_DEPS}=deps")
    endif()
    foreach(target gr2_switch2_cpu_graphics_hooks gr2_switch2_renderer_core gr2_switch2_render_passes)
        target_compile_options(${target} PRIVATE ${GR2_PREFIX_MAP_FLAGS})
    endforeach()
endif()

if(GR2_SWITCH2_PINNED_DEPS)
    set(deps "${GR2_SWITCH2_PINNED_DEPS}")
    file(READ "${repo}/src/resources/patches/GravityDaze2-Orbis.xml" upstream_patch_xml)
    configure_file(gr2-patch-xml.h.in gr2-patch-xml.h @ONLY)
    add_library(gr2_switch2_host_graphics STATIC EXCLUDE_FROM_ALL
        horizon-log.cpp
        horizon-patch-data.cpp
        horizon-thread.cpp
        ../catcher.cpp
        ../catcher_counts.cpp
        ../catcher_crash.cpp
        ../catcher_marks.cpp
        ../catcher_outside.cpp
        ../catcher_stacks.cpp
        ../catcher_system.cpp
        ../catcher_test.cpp
        ../frame_stats.cpp
        ../graphics_menu.cpp
        ../hud_items.cpp
        ../imgui_relay.cpp
        ../marker_fit.cpp
        ../movies.cpp
        ../photo.cpp
        ../photo_ui.cpp
        ../screenshot.cpp
        ../settings.cpp
        ../shadow_distance.cpp
        "${repo}/src/common/io_file.cpp"
        "${repo}/src/common/memory_patcher.cpp"
        "${repo}/src/common/path_util.cpp"
        "${repo}/src/core/game_check/game_patches.cpp"
        "${repo}/src/graphics/amdgpu/pixel_format.cpp"
        "${repo}/src/graphics/amdgpu/tiling.cpp"
        "${repo}/src/graphics/renderer_vulkan/liverpool_to_vk.cpp"
        "${deps}/fmt/src/format.cc"
        "${deps}/imgui/imgui.cpp"
        "${deps}/imgui/imgui_draw.cpp"
        "${deps}/imgui/imgui_tables.cpp"
        "${deps}/imgui/imgui_widgets.cpp"
        "${deps}/pugixml/src/pugixml.cpp")
    target_compile_features(gr2_switch2_host_graphics PRIVATE cxx_std_23)
    target_compile_definitions(gr2_switch2_host_graphics PRIVATE __SWITCH__ __SWITCH2__
        GR2_HORIZON_NATIVE=1 IMGUI_USER_CONFIG="imgui/imgui_config.h"
        IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS=1 "GR2_BUILD_ID=\"${GR2_BUILD_ID}\"")
    target_compile_options(gr2_switch2_host_graphics PRIVATE -mcpu=cortex-a78c+crypto
        -mtp=soft -fPIE -ffunction-sections -fdata-sections ${GR2_PREFIX_MAP_FLAGS})
    target_include_directories(gr2_switch2_host_graphics PRIVATE ${render_includes}
        "${CMAKE_CURRENT_BINARY_DIR}" "${deps}/json/include" "${deps}/imgui"
        "${deps}/sdl3/include" "${deps}/xbyak" "${deps}/pugixml/src"
        "${deps}/magic_enum/include")
endif()

if(GR2_SWITCH2_SPIRV_INCLUDE)
    set(fsr_vk_root "${repo}/third_party/fsr-vulkan")
    set(fsr_ffx_sdk "${fsr_vk_root}/upstream/ffx-1.1.4/sdk")

    add_library(gr2_ffx_fsr3_host STATIC EXCLUDE_FROM_ALL
        "${fsr_ffx_sdk}/src/shared/ffx_assert.cpp"
        "${fsr_ffx_sdk}/src/shared/ffx_message.cpp"
        "${fsr_ffx_sdk}/src/shared/ffx_object_management.cpp"
        "${fsr_ffx_sdk}/src/components/fsr3upscaler/ffx_fsr3upscaler.cpp")
    set_target_properties(gr2_ffx_fsr3_host PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
    target_compile_definitions(gr2_ffx_fsr3_host PRIVATE __SWITCH__ __SWITCH2__
        DISABLE_FFX_DEBUG_BREAK)
    target_include_directories(gr2_ffx_fsr3_host PRIVATE
        "${fsr_ffx_sdk}/include"
        "${fsr_ffx_sdk}/src/shared"
        "${fsr_ffx_sdk}/src/components")
    target_compile_options(gr2_ffx_fsr3_host PRIVATE -mcpu=cortex-a78c+crypto -mtp=soft
        -fPIE -ffunction-sections -fdata-sections -w
        -include "${fsr_vk_root}/src/ffx_1_1_4_portability.hpp" ${GR2_PREFIX_MAP_FLAGS})

    add_library(gr2_ffx_fsr3_vk STATIC EXCLUDE_FROM_ALL
        "${fsr_ffx_sdk}/src/backends/vk/ffx_vk.cpp"
        "${fsr_ffx_sdk}/src/backends/shared/ffx_shader_blobs.cpp"
        "${fsr_ffx_sdk}/src/backends/shared/blob_accessors/ffx_fsr3upscaler_shaderblobs.cpp"
        "${fsr_ffx_sdk}/src/shared/ffx_breadcrumbs_list.cpp")
    set_target_properties(gr2_ffx_fsr3_vk PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
    target_compile_definitions(gr2_ffx_fsr3_vk PRIVATE __SWITCH__ __SWITCH2__
        FFX_FSR3UPSCALER=1 DISABLE_FFX_DEBUG_BREAK)
    target_include_directories(gr2_ffx_fsr3_vk PRIVATE
        "${fsr_ffx_sdk}/include"
        "${fsr_ffx_sdk}/src/shared"
        "${fsr_ffx_sdk}/src/components"
        "${fsr_ffx_sdk}/src/backends/shared"
        "${fsr_ffx_sdk}/src/backends/shared/blob_accessors"
        "${fsr_vk_root}/generated/ffx-1.1.4/vk/fsr3upscaler"
        "${repo}/externals/vulkan-headers/include"
        "${devkit}/portlibs/switch2/include")
    target_compile_options(gr2_ffx_fsr3_vk PRIVATE -mcpu=cortex-a78c+crypto -mtp=soft
        -fPIE -ffunction-sections -fdata-sections -w
        -include "${fsr_vk_root}/src/ffx_1_1_4_portability.hpp" ${GR2_PREFIX_MAP_FLAGS})

    add_library(gr2_ffx_portable STATIC EXCLUDE_FROM_ALL
        "${fsr_vk_root}/src/ffx_vk_portable.c"
        "${fsr_vk_root}/src/ffx_vk_fsr3_portable.cpp")
    set_target_properties(gr2_ffx_portable PROPERTIES C_STANDARD 11)
    target_compile_definitions(gr2_ffx_portable PRIVATE __SWITCH__ __SWITCH2__
        FFX_VK_PORTABLE_HAS_FSR3_UPSCALER=1
        FFX_VK_PORTABLE_NO_FRAME_GENERATION=1
        DISABLE_FFX_DEBUG_BREAK)
    target_include_directories(gr2_ffx_portable PRIVATE
        "${fsr_vk_root}/include"
        "${fsr_ffx_sdk}/include"
        "${repo}/externals/vulkan-headers/include"
        "${devkit}/portlibs/switch2/include")
    target_compile_options(gr2_ffx_portable PRIVATE -mcpu=cortex-a78c+crypto -mtp=soft
        -fPIE -ffunction-sections -fdata-sections -w ${GR2_PREFIX_MAP_FLAGS})

    add_library(gr2_switch2_upscaler STATIC EXCLUDE_FROM_ALL
        ../upscaler.cpp
        ../sgsr2.cpp
        ../sgsr2_2pass.cpp
        ../frame_generation.cpp
        ../../gr2_fsr3/ffx_absent.cpp
        ../../gr2_fsr3/fsr4_assets.cpp)
    target_compile_features(gr2_switch2_upscaler PRIVATE cxx_std_23)
    target_compile_definitions(gr2_switch2_upscaler PRIVATE __SWITCH__ __SWITCH2__
        GR2_HORIZON_NATIVE=1 GR2_SWITCH2_HAVE_FSR3=1 "GR2_BUILD_ID=\"${GR2_BUILD_ID}\"")
    target_compile_options(gr2_switch2_upscaler PRIVATE -mcpu=cortex-a78c+crypto
        -mtp=soft -fPIE -ffunction-sections -fdata-sections ${GR2_PREFIX_MAP_FLAGS})
    target_include_directories(gr2_switch2_upscaler PRIVATE ${render_includes}
        "${GR2_SWITCH2_SPIRV_INCLUDE}"
        "${fsr_vk_root}/include")

    target_compile_definitions(gr2_switch2_renderer_core PRIVATE GR2_SWITCH2_HAVE_FSR3=1)
    if(TARGET gr2_switch2_host_graphics)
        target_compile_definitions(gr2_switch2_host_graphics PRIVATE GR2_SWITCH2_HAVE_FSR3=1)
    endif()
endif()

if(GR2_SWITCH2_MTP_OBJECTS_DIR)
    add_executable(gr2_switch2_native_preview musicbox.cpp)
    set_target_properties(gr2_switch2_native_preview PROPERTIES OUTPUT_NAME "GR2port-Switch2-World-Native" SUFFIX ".elf")
    target_compile_features(gr2_switch2_native_preview PRIVATE cxx_std_23)
    target_compile_definitions(gr2_switch2_native_preview PRIVATE __SWITCH__ __SWITCH2__ GR2_NATIVE_PRESENT=1)
    target_compile_options(gr2_switch2_native_preview PRIVATE -mcpu=cortex-a78c+crypto -mtp=soft -fPIE)
    target_compile_options(gr2_switch2_native_preview PRIVATE -Wall -Wextra -Werror -Wno-missing-field-initializers)
    target_include_directories(gr2_switch2_native_preview PRIVATE
        "${repo}/src" "${GR2_SWITCH2_GENERATED_INCLUDE}/graphics/gr2port/shaders"
        "${devkit}/portlibs/switch2/include")
    set(transport_objects)
    foreach(unit bridge asset-usb mtp-dataset mtp-mtp mtp-objdb mtp-status mtp-usb_transport)
        list(APPEND transport_objects "${GR2_SWITCH2_MTP_OBJECTS_DIR}/${unit}.o")
    endforeach()
    target_sources(gr2_switch2_native_preview PRIVATE ${transport_objects})
    target_link_options(gr2_switch2_native_preview PRIVATE
        -mcpu=cortex-a78c+crypto -mtp=soft -fPIE "-specs=${devkit}/libounce/switch.specs")
    target_link_directories(gr2_switch2_native_preview PRIVATE
        "${devkit}/portlibs/switch2/lib" "${devkit}/libounce/lib")
    target_link_libraries(gr2_switch2_native_preview PRIVATE gr2_switch2_renderer_core
        "${devkit}/portlibs/switch2/lib/libvulkan.a" "${devkit}/libounce/lib/libounce.a" m)
    set(nacp "${CMAKE_CURRENT_BINARY_DIR}/GR2port-Switch2-World-Native.nacp")
    set(nro "${CMAKE_CURRENT_BINARY_DIR}/GR2port-Switch2-World-Native.nro")
    add_custom_command(TARGET gr2_switch2_native_preview POST_BUILD
        COMMAND "${devkit}/tools/bin/nacptool" --create "GR2port Switch 2 World Pass" "GR2port" 0.1 "${nacp}"
        COMMAND "${devkit}/tools/bin/elf2nro" "$<TARGET_FILE:gr2_switch2_native_preview>" "${nro}" "--nacp=${nacp}"
        BYPRODUCTS "${nacp}" "${nro}"
        VERBATIM)
endif()
