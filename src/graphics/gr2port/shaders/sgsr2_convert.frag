#version 320 es
// SPDX-FileCopyrightText: Copyright (c) 2024, Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: BSD-3-Clause

// Snapdragon Game Super Resolution 2's convert pass, of Qualcomm's 3-pass compute variant
// (sgsr/v2/include/glsl_3_pass_cs/sgsr2_convert.comp), drawn as a fragment program over the
// render size to two targets, on GR2port's inputs: the depth is reversed,
// so the pass takes 1 - depth, and the velocity holds every pixel's clip-space motion from this
// frame to the last with y up, which it negates. The scene has no copy from before its
// transparencies, so the alpha mask is 0.

#extension GL_GOOGLE_include_directive : require

// The packed colour needs 32-bit integers, which a fragment program does not take by default.
precision highp float;
precision highp int;

layout(set = 0, binding = 0) uniform highp sampler2D InputDepth;
layout(set = 0, binding = 1) uniform highp sampler2D InputVelocity;
layout(set = 0, binding = 2) uniform highp sampler2D InputColor;
layout(location = 0) out highp uint YCoCgColor;
layout(location = 1) out mediump vec4 MotionDepthAlphaBuffer;

#include "sgsr2_params.glsl"

// The standard depth of a gather of reversed depths: near is 0.
vec4 Standard(vec4 reversed) {
    return 1.0 - reversed;
}

void main() {
    mediump float h0 = params.preExposure;
    vec2 ViewportSizeInverse = params.renderSizeRcp;
    uvec2 InputPos = uvec2(gl_FragCoord.xy);

    vec2 gatherCoord = vec2(uvec2(gl_FragCoord.xy)) * ViewportSizeInverse;

    // derived from ffx_fsr2_reconstruct_dilated_velocity_and_previous_depth.h
    // FindNearestDepth

    ivec2 InputPosBtmRight = ivec2(1) + ivec2(uvec2(gl_FragCoord.xy));
    float NearestZ = 1.0 - texelFetch(InputDepth, InputPosBtmRight, 0).x;
    vec4 topleft = Standard(textureGather(InputDepth, gatherCoord, 0));

    NearestZ = min(topleft.x, NearestZ);
    NearestZ = min(topleft.y, NearestZ);
    NearestZ = min(topleft.z, NearestZ);
    NearestZ = min(topleft.w, NearestZ);

    vec2 v11 = vec2(ViewportSizeInverse.x, 0.0);
    vec2 topRight = Standard(textureGather(InputDepth, (gatherCoord + v11), 0)).yz;

    NearestZ = min(topRight.x, NearestZ);
    NearestZ = min(topRight.y, NearestZ);

    vec2 v13 = vec2(0.0, ViewportSizeInverse.y);
    vec2 bottomLeft = Standard(textureGather(InputDepth, (gatherCoord + v13), 0)).xy;

    NearestZ = min(bottomLeft.x, NearestZ);
    NearestZ = min(bottomLeft.y, NearestZ);

    // This frame's place less the last frame's, in clip space with y up.
    vec2 motion = -texelFetch(InputVelocity, ivec2(InputPos), 0).xy;

    ////////////compute luma
    mediump vec3 Colorrgb = texelFetch(InputColor, ivec2(InputPos), 0).xyz;

    ///simple tonemap
    Colorrgb /= vec3(max(max(Colorrgb.x, Colorrgb.y), Colorrgb.z) + h0);

    vec3 Colorycocg;
    Colorycocg.x = 0.25 * (Colorrgb.x + 2.0 * Colorrgb.y + Colorrgb.z);
    Colorycocg.y = clamp(0.5 * Colorrgb.x + 0.5 - 0.5 * Colorrgb.z, 0.0, 1.0);
    Colorycocg.z = clamp(Colorycocg.x + Colorycocg.y - Colorrgb.x, 0.0, 1.0);

    // now color YCoCG all in the range of [0,1]
    uint x11 = uint(Colorycocg.x * 2047.5);
    uint y11 = uint(Colorycocg.y * 2047.5);
    uint z10 = uint(Colorycocg.z * 1023.5);

    mediump float alpha_mask = 0.0;

    YCoCgColor = ((x11 << 21u) | (y11 << 10u)) | z10;

    mediump vec4 v29 = vec4(motion, NearestZ, alpha_mask);
    MotionDepthAlphaBuffer = v29;
}
