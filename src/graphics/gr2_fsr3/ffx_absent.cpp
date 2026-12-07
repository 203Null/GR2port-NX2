// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The Android build leaves out the FidelityFX libraries and the FSR 4 provider: it offers no FSR
// and no frame generation (Settings::Offered). These stand in for the calls the upscaler and frame
// generation make into them, which then never run, and report each one as unsupported.

#include "graphics/renderer_vulkan/vk_common.h"

#include "graphics/gr2_fsr3/fsr4_lite_bridge.h"

#if !defined(GR2_HORIZON_NATIVE) || defined(GR2_SWITCH2_HAVE_FSR3)
#include <ffx_vk_fsr3_3_1_5_bridge.h>
#include <ffx_vk_portable.h>
#endif

namespace {

constexpr Gr2Fsr4Status Fsr4Unsupported{GR2_FSR4_STAGE_BACKEND, VK_ERROR_FEATURE_NOT_PRESENT, 0};

} // namespace

extern "C" {

#if !defined(GR2_HORIZON_NATIVE) || defined(GR2_SWITCH2_HAVE_FSR3)
#ifndef GR2_SWITCH2_HAVE_FSR3
FfxVkPortableResult ffxVkPortableQueryDeviceCapabilities(VkPhysicalDevice,
                                                         FfxVkPortableDeviceCapabilities*) {
    return FFX_VK_PORTABLE_ERROR_UNSUPPORTED;
}

uint64_t ffxVkPortableValidateUpscaleDispatchInfo(const FfxVkPortableUpscaleCreateInfo*,
                                                  const FfxVkPortableUpscaleDispatchInfo*) {
    return 0;
}

void ffxVkPortableSetFsr3PassModule(uint32_t, uint32_t, const uint32_t*, size_t) {}

VkBool32 ffxVkPortableUpscaleContextUsesPassModule(const FfxVkPortableUpscaleContext*, uint32_t) {
    return VK_FALSE;
}

FfxVkPortableResult ffxVkPortableUpscaleContextCreate(const FfxVkPortableDeviceInfo*,
                                                      const FfxVkPortableUpscaleCreateInfo*,
                                                      FfxVkPortableUpscaleContext** context) {
    *context = nullptr;
    return FFX_VK_PORTABLE_ERROR_UNSUPPORTED;
}

FfxVkPortableResult ffxVkPortableUpscaleContextRecordDispatch(
    FfxVkPortableUpscaleContext*, const FfxVkPortableUpscaleDispatchInfo*) {
    return FFX_VK_PORTABLE_ERROR_UNSUPPORTED;
}

FfxVkPortableResult ffxVkPortableUpscaleContextDestroy(FfxVkPortableUpscaleContext*) {
    return FFX_VK_PORTABLE_OK;
}

FfxVkPortableResult ffxVkPortableFrameGenerationContextCreate(
    const FfxVkPortableDeviceInfo*, const FfxVkPortableFrameGenerationCreateInfo*,
    FfxVkPortableFrameGenerationContext** context) {
    *context = nullptr;
    return FFX_VK_PORTABLE_ERROR_UNSUPPORTED;
}

FfxVkPortableResult ffxVkPortableFrameGenerationContextPrepare(
    FfxVkPortableFrameGenerationContext*, const FfxVkPortableFrameGenerationPrepareInfo*,
    const FfxVkPortableImage*) {
    return FFX_VK_PORTABLE_ERROR_UNSUPPORTED;
}

FfxVkPortableResult ffxVkPortableFrameGenerationContextRecordDispatch(
    FfxVkPortableFrameGenerationContext*, const FfxVkPortableFrameGenerationDispatchInfo*) {
    return FFX_VK_PORTABLE_ERROR_UNSUPPORTED;
}

FfxVkPortableResult ffxVkPortableFrameGenerationContextDestroy(
    FfxVkPortableFrameGenerationContext*) {
    return FFX_VK_PORTABLE_OK;
}

uint64_t ffxVkPortableValidateFrameGenerationPrepareInfo(
    const FfxVkPortableFrameGenerationCreateInfo*, const FfxVkPortableFrameGenerationPrepareInfo*) {
    return 0;
}

uint64_t ffxVkPortableValidateFrameGenerationDispatchInfo(
    const FfxVkPortableFrameGenerationCreateInfo*,
    const FfxVkPortableFrameGenerationDispatchInfo*) {
    return 0;
}
#endif

FfxVkFsr3_3_1_6FrameGenerationResult ffxVkFsr3_3_1_6FrameGenerationContextCreate(
    const FfxVkFsr3_3_1_6FrameGenerationCreateInfo*,
    FfxVkFsr3_3_1_6FrameGenerationContext** context) {
    *context = nullptr;
    return FFX_VK_FSR3_3_1_6_FRAMEGEN_ERROR_BACKEND;
}

FfxVkFsr3_3_1_6FrameGenerationResult ffxVkFsr3_3_1_6FrameGenerationContextRecordPrepare(
    FfxVkFsr3_3_1_6FrameGenerationContext*, const FfxVkFsr3_3_1_6FrameGenerationPrepareInfo*) {
    return FFX_VK_FSR3_3_1_6_FRAMEGEN_ERROR_BACKEND;
}

FfxVkFsr3_3_1_6FrameGenerationResult ffxVkFsr3_3_1_6FrameGenerationContextRecordDispatch(
    FfxVkFsr3_3_1_6FrameGenerationContext*, const FfxVkFsr3_3_1_6FrameGenerationDispatchInfo*) {
    return FFX_VK_FSR3_3_1_6_FRAMEGEN_ERROR_BACKEND;
}

FfxVkFsr3_3_1_6FrameGenerationResult ffxVkFsr3_3_1_6FrameGenerationContextRetireFrame(
    FfxVkFsr3_3_1_6FrameGenerationContext*, uint64_t) {
    return FFX_VK_FSR3_3_1_6_FRAMEGEN_ERROR_BACKEND;
}

void ffxVkFsr3_3_1_6FrameGenerationContextDestroy(FfxVkFsr3_3_1_6FrameGenerationContext*) {}
#endif

bool Gr2Fsr4GetAssetNames(uint32_t, uint32_t, uint32_t, Gr2Fsr4AssetNames*) {
    return false;
}

uint64_t Gr2Fsr4ScratchBytes(uint32_t, uint32_t) {
    return 0;
}

int32_t Gr2Fsr4ValidateShader(const Gr2Fsr4Shader*, uint32_t) {
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

Gr2Fsr4Status Gr2Fsr4Create(const Gr2Fsr4CreateInfo*, Gr2Fsr4Context** context) {
    *context = nullptr;
    return Fsr4Unsupported;
}

Gr2Fsr4Status Gr2Fsr4Dispatch(Gr2Fsr4Context*, const Gr2Fsr4DispatchInfo*) {
    return Fsr4Unsupported;
}

int32_t Gr2Fsr4Retire(Gr2Fsr4Context*, uint64_t) {
    return 0;
}

void Gr2Fsr4Destroy(Gr2Fsr4Context*) {}

} // extern "C"
