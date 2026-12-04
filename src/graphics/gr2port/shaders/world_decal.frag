// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#ifdef SPEEDUPS
#extension GL_KHR_shader_subgroup_basic : require
#extension GL_KHR_shader_subgroup_ballot : require
#endif

#include "scene.glsl"
#include "surface.glsl"

layout(set = 1, binding = 0) uniform sampler2D scene_depth;

layout(push_constant) uniform Constants {
    WorldDecals scene_decals;
    Light light;
};

layout(location = 0) flat in uint decal;
#ifdef SPEEDUPS
// The decal main shades in this turn.
uint g_decal;
#else
#define g_decal decal
#endif

layout(location = 0) out vec4 g_albedo;
layout(location = 1) out vec4 g_normal;
layout(location = 2) out vec4 g_surface;

// The game's decal pixel program: the surface under the pixel, if the decal's box holds it, takes
// the decal's colour, normal and material, by the colour's alpha.
#ifdef SPEEDUPS
void Shade() {
#else
void main() {
#endif
    const float depth = texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r;
    // Reverse depth to the game's OpenGL depth.
    const float distance_to_eye =
        1.0 / (light.inverse_projection.z * (1.0 - 2.0 * depth) + light.inverse_projection.w);
    // The upscaler's jitter moved the surface this depth belongs to by its offset.
    const vec2 uv_on_screen = (gl_FragCoord.xy - vec2(light.jitter[0], light.jitter[1])) /
                              vec2(textureSize(scene_depth, 0));
    const vec2 ndc = vec2(2.0 * uv_on_screen.x - 1.0, 1.0 - 2.0 * uv_on_screen.y);
    const vec3 position =
        vec3(light.inverse_projection.xy * distance_to_eye * ndc, -distance_to_eye);

    WorldDecals decals = scene_decals;
    const mat4 view_to_decal = decals.decals[g_decal].view_to_decal;
    const vec3 place = (view_to_decal * vec4(position, 1.0)).xyz;
    const vec4 normal_transform = decals.decals[g_decal].normal_transform;
    const uint normal_map = decals.decals[g_decal].normal_map;
    vec2 normal_uv = Transformed(normal_transform, place.xy);
    const vec2 dx = dFdx(normal_uv);
    const vec2 dy = dFdy(normal_uv);
    const vec4 parallax = decals.decals[g_decal].parallax;
    if (parallax.w > 0.0 && normal_map != 0u) {
        const vec3 view = normalize(position);
        const vec3 along = mat3(view_to_decal) * view;
        normal_uv = Parallax(normal_map, normal_uv, dx, dy, parallax.w * along.xy / -along.z,
                             dot(parallax.xyz, view));
    }
    const vec2 uv = (normal_uv - normal_transform.xy) / normal_transform.zw;
    const vec4 color = Sample(decals.decals[g_decal].color_map,
                              Transformed(decals.decals[g_decal].color_transform, uv)) *
                       decals.decals[g_decal].color_scale;
    const vec3 tangent_normal =
        normal_map != 0u ? 2.0 * Sample(normal_map, normal_uv).rgb - 1.0 : vec3(0.0, 0.0, 1.0);
    // After the samples, whose derivatives need every pixel of their quad. The box holds x from 0
    // to 1, y from -1 to 0 and z from 0 to 1.
    if (depth <= 0.0 || any(greaterThan(abs(place - vec3(0.5, -0.5, 0.5)), vec3(0.5)))) {
        discard;
    }
    const vec3 n = normalize(-(mat3(decals.decals[g_decal].world_view) *
                               (decals.decals[g_decal].normal_scale.xyz * tangent_normal)));
    g_albedo = color;
    g_normal = vec4(PackNormal(n), 0.0, color.a);
    g_surface = vec4(decals.decals[g_decal].roughness, decals.decals[g_decal].metallic,
                     decals.decals[g_decal].translucency, color.a);
}

#ifdef SPEEDUPS
// A wave can hold the pixels of several decals. It shades one decal's pixels at a time, so the
// decal's constants and its textures' handles are the same in every lane: they load into scalar
// registers once for the wave, and a texture read needs no loop over the lanes' handles. It takes
// at most one turn a lane: a lane no turn reached shades its own decal.
void main() {
    for (uint turn = 0u; turn < gl_SubgroupSize; turn++) {
        g_decal = subgroupBroadcastFirst(decal);
        if (g_decal == decal) {
            Shade();
            return;
        }
    }
    g_decal = decal;
    Shade();
}
#endif
