#version 320 es
// SPDX-FileCopyrightText: Copyright (c) 2024, Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: BSD-3-Clause

// Snapdragon Game Super Resolution 2's convert pass, of Qualcomm's 2-pass fragment variant
// (sgsr/v2/include/glsl_2_pass_fs/sgsr2_convert.fs), adapted for GR2port:
// - Reversed depth (1 near, 0 far -> 1 - depth for standard near=0, far=1)
// - GR2port clip-space velocity (previous - current, y-up -> negated)
// - Clamped texelFetch over the 4x4 neighborhood so edge texels never wrap or smear.

#extension GL_GOOGLE_include_directive : require

precision highp float;
precision highp int;

layout(set = 0, binding = 0) uniform highp sampler2D InputDepth;
layout(set = 0, binding = 1) uniform highp sampler2D InputVelocity;
layout(location = 0) out mediump vec4 MotionDepthClipAlphaBuffer;

#include "sgsr2_2pass_params.glsl"

float FetchStdDepth(ivec2 pos, ivec2 max_pos) {
    float raw = texelFetch(InputDepth, clamp(pos, ivec2(0), max_pos), 0).x;
    return clamp(1.0 - mix(raw, 0.0, isnan(raw)), 0.0, 1.0);
}

void main() {
    ivec2 max_pos = max(ivec2(params.renderSize) - ivec2(1), ivec2(0));
    ivec2 center = clamp(ivec2(gl_FragCoord.xy), ivec2(0), max_pos);

    // The 4 quads match Qualcomm's 4 textureGather calls centered around (-0.5, -0.5) from pixel:
    // btmLeft: [-1..0, -1..0], btmRight: [1..2, -1..0],
    // topLeft: [-1..0, 1..2], topRight: [1..2, 1..2].
    float d_m1_m1 = FetchStdDepth(center + ivec2(-1, -1), max_pos);
    float d_0_m1  = FetchStdDepth(center + ivec2( 0, -1), max_pos);
    float d_1_m1  = FetchStdDepth(center + ivec2( 1, -1), max_pos);
    float d_2_m1  = FetchStdDepth(center + ivec2( 2, -1), max_pos);

    float d_m1_0  = FetchStdDepth(center + ivec2(-1,  0), max_pos);
    float d_0_0   = FetchStdDepth(center + ivec2( 0,  0), max_pos);
    float d_1_0   = FetchStdDepth(center + ivec2( 1,  0), max_pos);
    float d_2_0   = FetchStdDepth(center + ivec2( 2,  0), max_pos);

    float d_m1_1  = FetchStdDepth(center + ivec2(-1,  1), max_pos);
    float d_0_1   = FetchStdDepth(center + ivec2( 0,  1), max_pos);
    float d_1_1   = FetchStdDepth(center + ivec2( 1,  1), max_pos);
    float d_2_1   = FetchStdDepth(center + ivec2( 2,  1), max_pos);

    float d_m1_2  = FetchStdDepth(center + ivec2(-1,  2), max_pos);
    float d_0_2   = FetchStdDepth(center + ivec2( 0,  2), max_pos);
    float d_1_2   = FetchStdDepth(center + ivec2( 1,  2), max_pos);
    float d_2_2   = FetchStdDepth(center + ivec2( 2,  2), max_pos);

    // Center 2x2 nearest depth (btmLeft.z=(0,0), btmRight.w=(1,0), topLeft.y=(0,1), topRight.x=(1,1)).
    float maxC = min(min(d_0_0, d_1_0), min(d_0_1, d_1_1));
    float btmLeft4 = min(min(d_m1_m1, d_0_m1), min(d_m1_0, d_0_0));

    float depthclip = 0.0;
    if (maxC < 1.0 - 1.0e-05f) {
        float btmRight4 = min(min(d_1_m1, d_2_m1), min(d_1_0, d_2_0));
        float topLeft4 = min(min(d_m1_1, d_0_1), min(d_m1_2, d_0_2));
        float topRight4 = min(min(d_1_1, d_2_1), min(d_1_2, d_2_2));

        float Wdepth = 0.0;
        float Ksep = 1.37e-05f;
        float Kfov = params.cameraFovAngleHor;
        float diagonal_length = length(vec2(params.renderSize));
        float Ksep_Kfov_diagonal = Ksep * Kfov * diagonal_length;

        float Depthsep = Ksep_Kfov_diagonal * (1.0 - maxC);
        float EPSILON = 1.19e-07f;
        Wdepth += clamp(Depthsep / (abs(maxC - btmLeft4) + EPSILON), 0.0, 1.0);
        Wdepth += clamp(Depthsep / (abs(maxC - btmRight4) + EPSILON), 0.0, 1.0);
        Wdepth += clamp(Depthsep / (abs(maxC - topLeft4) + EPSILON), 0.0, 1.0);
        Wdepth += clamp(Depthsep / (abs(maxC - topRight4) + EPSILON), 0.0, 1.0);
        depthclip = clamp(1.0f - Wdepth * 0.25f, 0.0, 1.0);
    }

    vec2 raw_vel = texelFetch(InputVelocity, center, 0).xy;
    vec2 motion = -mix(raw_vel, vec2(0.0), isnan(raw_vel));
    MotionDepthClipAlphaBuffer = vec4(motion, depthclip, 0.0);
}
