#version 320 es
// SPDX-FileCopyrightText: Copyright (c) 2024, Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: BSD-3-Clause

// Snapdragon Game Super Resolution 2's activate pass, of Qualcomm's 3-pass compute variant
// (sgsr/v2/include/glsl_3_pass_cs/sgsr2_activate.comp), drawn as a fragment program over the
// render size to two targets: where the last frame's depth does not hold
// the pixel, and its luma history.

#extension GL_GOOGLE_include_directive : require

// The packed colour needs 32-bit integers, which a fragment program does not take by default.
precision highp float;
precision highp int;

#define EPSILON 1.19e-07f

float DecodeColorY(uint sample32) {
    uint x11 = sample32 >> 21u;
    return float(x11) * (1.0 / 2047.5);
}

layout(set = 0, binding = 0) uniform highp usampler2D PrevLumaHistory;
layout(set = 0, binding = 1) uniform mediump sampler2D MotionDepthAlphaBuffer;
layout(set = 0, binding = 2) uniform highp usampler2D YCoCgColor;
layout(location = 0) out mediump vec4 MotionDepthClipAlphaBuffer;
layout(location = 1) out highp uint LumaHistory;

#include "sgsr2_params.glsl"

void main() {
    ivec2 sampleOffset[4] = ivec2[4](ivec2(-1, -1), ivec2(-1, +0), ivec2(+0, -1), ivec2(+0, +0));

    uvec2 InputPos = uvec2(gl_FragCoord.xy);
    ivec2 MaxPos = max(ivec2(params.renderSize) - ivec2(1), ivec2(0));
    ivec2 ClampedPos = clamp(ivec2(InputPos), ivec2(0), MaxPos);

    vec2 ViewportUV = (vec2(ClampedPos) + vec2(0.5)) * params.renderSizeRcp;
    uint luma_reference32 = texelFetch(YCoCgColor, ClampedPos, 0).x;
    float luma_reference = DecodeColorY(luma_reference32);

    vec4 mda = texelFetch(MotionDepthAlphaBuffer, ClampedPos, 0).xyzw;
    float depth = mda.z;
    float alphamask = mda.w;
    vec2 motion = mda.xy;

    // GR2port's clip space has y up.
    vec2 PrevUV = vec2(-0.5f * motion.x + ViewportUV.x, 0.5f * motion.y + ViewportUV.y);
    bool prev_oob = any(lessThan(PrevUV, vec2(0.0))) || any(greaterThan(PrevUV, vec2(1.0)));
    float depthclip = prev_oob ? 1.0 : 0.0;

    if (!prev_oob && depth < 1.0 - 1.0e-05f) {
        vec2 Prevf_sample = PrevUV * vec2(params.renderSize) - 0.5f;
        vec2 Prevfloor = floor(Prevf_sample);
        vec2 Prevfrac = Prevf_sample - Prevfloor;
        ivec2 Prevbase = ivec2(Prevfloor);
        float OneMinusPrevfacx = 1.0 - Prevfrac.x;

        float Bilinweights[4] = float[4](OneMinusPrevfacx - OneMinusPrevfacx * Prevfrac.y,
                                         Prevfrac.x - Prevfrac.x * Prevfrac.y,
                                         OneMinusPrevfacx * Prevfrac.y, Prevfrac.x * Prevfrac.y);

        float diagonal_length = length(vec2(params.renderSize));
        float Wdepth = 0.0;
        float Ksep = 1.37e-05f;
        float Kfov = params.cameraFovAngleHor;
        float Ksep_Kfov_diagonal = Ksep * Kfov * diagonal_length;
        for (int index = 0; index < 4; ++index) {
            ivec2 o = sampleOffset[index];
            float d00 = texelFetch(MotionDepthAlphaBuffer, clamp(Prevbase + o + ivec2(0, 0), ivec2(0), MaxPos), 0).z;
            float d10 = texelFetch(MotionDepthAlphaBuffer, clamp(Prevbase + o + ivec2(1, 0), ivec2(0), MaxPos), 0).z;
            float d01 = texelFetch(MotionDepthAlphaBuffer, clamp(Prevbase + o + ivec2(0, 1), ivec2(0), MaxPos), 0).z;
            float d11 = texelFetch(MotionDepthAlphaBuffer, clamp(Prevbase + o + ivec2(1, 1), ivec2(0), MaxPos), 0).z;
            float fPrevdepth = min(min(d00, d10), min(d01, d11));

            float Depthsep = Ksep_Kfov_diagonal * (1.0 - min(fPrevdepth, depth));
            float weight = Bilinweights[index];
            Wdepth += clamp(Depthsep / (abs(fPrevdepth - depth) + EPSILON), 0.0, 1.0) * weight;
        }
        depthclip = clamp(1.0f - Wdepth, 0.0, 1.0);
    }

    vec2 current_luma_diff;
    ivec2 PrevLumaPos = clamp(ivec2(PrevUV * vec2(params.renderSize)), ivec2(0), MaxPos);
    uint prev_luma_diff_pack = texelFetch(PrevLumaHistory, PrevLumaPos, 0).x;
    vec2 prev_luma_diff;
    prev_luma_diff.x = unpackHalf2x16(prev_luma_diff_pack >> 16u).x;
    prev_luma_diff.y = unpackHalf2x16((prev_luma_diff_pack & uint(0xFFFF))).x;

    bool enable = false;
    if (depthclip + float(params.reset) < 0.1) {
        enable =
            (all(greaterThanEqual(PrevUV, vec2(0.0))) && all(lessThanEqual(PrevUV, vec2(1.0))));
    }
    float luma_diff = luma_reference - prev_luma_diff.x;
    if (!enable) {
        current_luma_diff.x = 0.0;
        current_luma_diff.y = 0.0;
    } else {
        current_luma_diff.x = luma_reference;
        current_luma_diff.y =
            (prev_luma_diff.y != 0.0f)
                ? ((sign(luma_diff) == sign(prev_luma_diff.y))
                       ? (sign(luma_diff) * min(abs(prev_luma_diff.y), abs(luma_diff)))
                       : prev_luma_diff.y)
                : luma_diff;
    }

    alphamask = floor(alphamask) + 0.5f * float((current_luma_diff.x != 0.0f) &&
                                                (abs(current_luma_diff.y) != abs(luma_diff)));
    uint pack = (packHalf2x16(vec2(current_luma_diff.x, 0.0)) << 16u) |
                packHalf2x16(vec2(current_luma_diff.y, 0.0));
    LumaHistory = pack;
    MotionDepthClipAlphaBuffer = vec4(motion, depthclip, alphamask);
}
