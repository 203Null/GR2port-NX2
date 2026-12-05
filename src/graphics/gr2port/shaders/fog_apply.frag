// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#version 460
#extension GL_GOOGLE_include_directive : require

#include "scene.glsl"

// With PANES the program runs on the glass panes' triangles: its set and its constant follow
// their vertex program's.
#ifdef PANES
#define FOG_SET 2
#define FOG_OFFSET 32
#else
#define FOG_SET 0
#define FOG_OFFSET 0
#endif

layout(set = FOG_SET, binding = 0) uniform sampler2D scene_depth;
layout(set = FOG_SET, binding = 1) uniform sampler3D scattered;
#ifdef BEHIND
layout(set = FOG_SET, binding = 2) uniform sampler2D scene_color;
#endif

layout(push_constant) uniform Constants {
    layout(offset = FOG_OFFSET) Fog fog;
};

layout(location = 0) out vec4 color;

#ifdef BEHIND
// x as the nearest 16-bit float, a tie as the even one.
float HalfNearest(float x) {
    const uint bits = floatBitsToUint(x);
    const uint sign = (bits >> 16) & 0x8000u;
    const int exponent = int((bits >> 23) & 0xffu) - 112;
    uint mantissa = bits & 0x7fffffu;
    uint half_bits;
    if (exponent >= 31) {
        half_bits = 0x7c00u;
    } else {
        // The bits below the 16-bit float's last: 13 of them, more for a denormal.
        uint high = uint(exponent) << 10;
        uint dropped = 13u;
        if (exponent <= 0) {
            mantissa |= 0x800000u;
            high = 0u;
            dropped = uint(min(14 - exponent, 31));
        }
        const uint kept = mantissa >> dropped;
        const uint rest = mantissa & ((1u << dropped) - 1u);
        const uint middle = 1u << (dropped - 1u);
        half_bits = (high | kept) + uint(rest > middle || (rest == middle && (kept & 1u) != 0u));
    }
    return unpackHalf2x16(sign | half_bits).x;
}
#endif

// The game's FogRender (CS 0x1c2b88c) as a blend over the scene: the scattered light at the
// pixel's depth, a fog near the ground below a height, and a fade toward the fog's colour as less
// of the scene shows. The blend adds color.rgb to the scene times 1 - color.a. With BEHIND the
// program reads the scene and writes the blend's result, with the scene's alpha: the blend's
// product and its sum each round to a 16-bit float, as medium precision does but for a denormal,
// which medium precision takes for 0.
void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const vec2 size = vec2(textureSize(scene_depth, 0));
    // Reverse depth to the game's depth.
    const float z = 1.0 - texelFetch(scene_depth, pixel, 0).r;
    const float distance_to_eye = 1.0 / (fog.apply_depth.x * (2.0 * z - 1.0) + fog.apply_depth.y);
    const vec2 uv = (vec2(pixel) + 0.5) / size;
    const vec2 ndc = vec2(2.0 * uv.x - 1.0, 1.0 - 2.0 * uv.y);
    const vec3 position =
        (fog.view_to_rotated *
         vec4(distance_to_eye * ndc * fog.projection.xy, -distance_to_eye, 1.0))
            .xyz;
    const float low = min(fog.eye.y, position.y);
    const float high = max(fog.eye.y, position.y);
    const float below = clamp((fog.puddle_height - low) / (high - low), 0.0, 1.0);
    const float puddle = exp(-fog.puddle_density *
                             min(fog.puddle_range, length(fog.eye.xyz - position) * below));
    const float slice =
        sqrt(clamp((distance_to_eye - fog.apply_depth.z) * fog.apply_depth.w, 0.0, 1.0));
    const vec4 fogged = textureLod(scattered, vec3(uv, slice), 0.0);
    const float shown = min(fogged.a, puddle);
    const float fade = fog.apply_color.w * clamp(-log(shown), 0.0, 1.0);
    color = vec4(mix(fogged.rgb, fog.apply_color.rgb, fade), 1.0 - (1.0 - fade) * shown);
#ifdef BEHIND
    const vec4 scene = texelFetch(scene_color, pixel, 0);
    mediump vec4 source = color;
    mediump vec3 under = scene.rgb;
    mediump float through = 1.0 - source.a;
    mediump vec3 blended = under * through + source.rgb;
    color = vec4(blended, scene.a);
    // Where the product, the fog's colour or the sum is under twice the least normal 16-bit float,
    // the same in whole precision, where both are exact before they round.
    precise vec3 product = scene.rgb * float(through);
    const vec3 added = vec3(source.rgb);
    const vec3 least = vec3(1.220703125e-4);
    const ivec3 products = ivec3(notEqual(product, vec3(0.0)));
    const ivec3 adds = ivec3(notEqual(added, vec3(0.0)));
    const bvec3 small =
        bvec3(products * ivec3(lessThan(abs(product), least)) +
              adds * ivec3(lessThan(abs(added), least)) +
              (products + adds) * ivec3(lessThan(abs(vec3(blended)), least)));
    if (any(small)) {
        product = vec3(HalfNearest(product.r), HalfNearest(product.g), HalfNearest(product.b));
        precise vec3 sum = added + product;
        color.rgb =
            mix(color.rgb, vec3(HalfNearest(sum.r), HalfNearest(sum.g), HalfNearest(sum.b)), small);
    }
#endif
}
