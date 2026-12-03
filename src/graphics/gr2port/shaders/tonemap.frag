// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#version 460
#extension GL_GOOGLE_include_directive : require

#include "scene.glsl"

layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 0, binding = 1) uniform sampler2D bloom;
#ifdef COMPOSITE
// Texel i holds i in each channel, read through sRGB as the composite reads the picture.
layout(set = 0, binding = 2) uniform sampler2D decode;
#endif

layout(push_constant) uniform Constants {
    Grade grade;
    Meter meter;
#if defined(COMPOSITE) && defined(SPEEDUPS)
    // composite.frag's: each channel's knots with the first and the last repeated.
    float curve_knots[3][9];
#endif
};

layout(location = 0) in vec2 position;

layout(location = 0) out vec4 color;

#ifdef ENCODE
#include "picture_encode.glsl"

// x rounded toward zero to a 16-bit float, as an Adreno writes floats into the toned scene's
// R16G16B16A16_SFLOAT image.
float Half(float x) {
    const float a = abs(x);
    if (a < uintBitsToFloat(0x38800000u)) {
        return trunc(x * 16777216.0) * (1.0 / 16777216.0);
    }
    if (a >= 65504.0 && a <= uintBitsToFloat(0x7f7fffffu)) {
        return sign(x) * 65504.0;
    }
    return uintBitsToFloat(floatBitsToUint(x) & 0xffffe000u);
}
#endif

#ifdef COMPOSITE
#include "composite.glsl"

// A channel of the picture as the composite reads it: its encoding stored in 8 bits, then read
// through sRGB.
float Read(float encoded) {
    const float stored = floor(clamp(encoded, 0.0, 1.0) * 255.0 + 0.5);
    return texture(decode, vec2((stored + 0.5) / 256.0, 0.5)).r;
}
#endif

// The game's Tonemap program: a filmic curve scaled so a white of 11.2 maps to 1, then the bloom.
// Alpha holds the luma that the antialias program reads.
void main() {
    const vec2 texcoord = 0.5 * position + 0.5;
    const vec3 x = max(texture(scene, texcoord).rgb, vec3(0.0)) * meter.exposure;
    const vec3 curve = ((0.22 * x + 0.03) * x + 0.002) / ((0.22 * x + 0.3) * x + 0.06);
    vec3 toned = 2.3060 * curve - 0.07687;
    if (grade.bloom_strength.w != 0.0) {
        toned += grade.bloom_strength.rgb * texture(bloom, texcoord).rgb;
    }
#if defined(COMPOSITE)
    // The composite of the picture that ENCODE writes, at this pixel.
    const vec3 picture = vec3(Read(Encode(Half(toned.r))), Read(Encode(Half(toned.g))),
                              Read(Encode(Half(toned.b))));
    color = vec4(Composite(picture), 1.0);
#elif defined(ENCODE)
    // The picture as antialias_off.comp encodes it from the toned scene's image.
    color = vec4(Encode(Half(toned.r)), Encode(Half(toned.g)), Encode(Half(toned.b)),
                 Half(dot(toned, vec3(0.299, 0.587, 0.114))));
#else
    color = vec4(toned, dot(toned, vec3(0.299, 0.587, 0.114)));
#endif
}
