// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#version 460
#extension GL_GOOGLE_include_directive : require

// MergedDraws draws each list's draws merged, whose indices hold their draw's record in the upper 16
// bits and the vertex in the lower.
#define VERTEX_INDEX (uint(gl_VertexIndex) & 0xffffu)
#define DRAW_RECORD (uint(gl_VertexIndex) >> 16)
#include "scene.glsl"
#include "vertex.glsl"

layout(push_constant) uniform Constants {
    Draws scene_draws;
    Materials scene_materials;
};

layout(location = 0) out vec3 normal;
// The tangent, and in w the sign of the bitangent.
layout(location = 1) out vec4 tangent;
// Texture coordinates, and in zw the parallax direction.
layout(location = 2) out vec4 texcoord;
layout(location = 3) out vec4 vertex_color;
layout(location = 4) out vec3 gradation;
layout(location = 5) flat out uint draw_index;
// The draw's material, its flags and its texture, and its colour scale: what the pixel program
// would otherwise wait for its record to load before it reads the material.
layout(location = 6) flat out uvec4 draw_words;
layout(location = 7) flat out vec4 draw_color_scale;

// The closest the eye counts as to a surface's plane in the parallax direction, in metres: the
// least of 0.25, 0.5 and 1 that clears the slices on the Lei Colmosna marketplace dome by eye.
// Closer, the game's 1 / dot grows without bound and the walk smears the texture into slices.
const float ParallaxEyeDistance = 0.25;

#ifdef SPEEDUPS
// The elements of a vertex read whole (WholeVertexStride), or one at a time.
#define VERTEX_ELEMENT(Whole, Load, element)                                                      \
    (whole ? Whole(whole_vertex, element) : Load(vertices, stride, element))
#else
#define VERTEX_ELEMENT(Whole, Load, element) Load(vertices, stride, element)
#endif

// The game's G2_BG_Main vertex programs without their velocity: the view-space frame, the parallax
// direction in the frame's tangent plane, and the colour the model's height blends to.
void main() {
    Draws draws = scene_draws;
    draw_index = DRAW_RECORD;
#ifdef SPEEDUPS
    // The record and its material load before any test of them, so that a draw waits for memory
    // twice, once for each: a load after a branch waits for the loads it tests. A draw without a
    // material reads the first material's, which it does not use.
#endif
    const Address vertices = draws.draws[DRAW_RECORD].vertices;
#ifdef SPEEDUPS
    const uint stride_bits = draws.draws[DRAW_RECORD].stride;
    const uint stride = stride_bits & ~WholeVertexStride;
    const bool whole = (stride_bits & WholeVertexStride) != 0u;
#else
    const uint stride = draws.draws[DRAW_RECORD].stride;
#endif
    const uint bones = draws.draws[DRAW_RECORD].bones;
    const Address skin = draws.draws[DRAW_RECORD].skin;
    const Address palette = draws.draws[DRAW_RECORD].palette;
#ifdef SPEEDUPS
    const uint position_element = draws.draws[DRAW_RECORD].position;
    const mat4 world_view = draws.draws[DRAW_RECORD].world_view;
    const mat4 world_view_projection = draws.draws[DRAW_RECORD].world_view_projection;
    const vec4 transform = draws.draws[DRAW_RECORD].texcoord_transform;
    const uint texcoord_element = draws.draws[DRAW_RECORD].texcoord;
    const uint material = draws.draws[DRAW_RECORD].material;
    const uint normal_element = draws.draws[DRAW_RECORD].normal;
    const uint tangent_element = draws.draws[DRAW_RECORD].tangent;
    const uint color_element = draws.draws[DRAW_RECORD].vertex_color;
    const uint index = max(material, 1u) - 1u;
    const uint material_flags = scene_materials.materials[index].flags;
    const vec4 low = scene_materials.materials[index].gradation_low;
    const vec4 high = scene_materials.materials[index].gradation_high;
#endif
    // A blanked record draws nothing.
    if (!Loadable(vertices, bones, skin, palette)) {
        gl_Position = vec4(0.0);
        return;
    }
#ifdef SPEEDUPS
    WholeVertex whole_vertex;
    if (whole) {
        whole_vertex = LoadWholeVertex(vertices, stride);
    }
    const vec3 unskinned = VERTEX_ELEMENT(WholePosition, LoadPosition, position_element);
    // The position, the normal and the tangent take one blend of the bones.
    BlendedBones blended;
    if (bones != 0u) {
        blended = BlendBones(skin, palette, bones);
    }
    const vec3 model = bones != 0u ? Skinned(blended, unskinned) : unskinned;
#else
    const vec3 unskinned = LoadPosition(vertices, stride, draws.draws[DRAW_RECORD].position);
    const vec3 model =
        bones != 0u ? SkinPosition(unskinned, skin, palette, bones) : unskinned;
    const mat4 world_view = draws.draws[DRAW_RECORD].world_view;
#endif
    const vec3 view_position = (world_view * vec4(model, 1.0)).xyz;
#ifdef SPEEDUPS
    vec4 clip = world_view_projection * vec4(model, 1.0);
#else
    vec4 clip = draws.draws[DRAW_RECORD].world_view_projection * vec4(model, 1.0);
#endif
    // OpenGL depth, -w near to w far, to reverse depth, 1 near to 0 far.
    clip.z = 0.5 * (clip.w - clip.z);
    gl_Position = clip;

#ifdef SPEEDUPS
    const vec2 uv = VERTEX_ELEMENT(WholeTexcoord, LoadTexcoord, texcoord_element);
#else
    const vec4 transform = draws.draws[DRAW_RECORD].texcoord_transform;
    const vec2 uv = LoadTexcoord(vertices, stride, draws.draws[DRAW_RECORD].texcoord);
    const uint material = draws.draws[DRAW_RECORD].material;
#endif
    texcoord = vec4(material != 0u ? uv : transform.xy + transform.zw * uv, 0.0, 0.0);
#ifdef SPEEDUPS
    const uint flags = material != 0u ? material_flags : 0u;
#else
    uint flags = 0u;
    if (material != 0u) {
        flags = scene_materials.materials[material - 1u].flags;
    }
#endif
    draw_words = uvec4(material, flags, draws.draws[DRAW_RECORD].texture, 0u);
    draw_color_scale = draws.draws[DRAW_RECORD].color_scale;

#ifndef SPEEDUPS
    const uint normal_element = draws.draws[DRAW_RECORD].normal;
    const uint tangent_element = draws.draws[DRAW_RECORD].tangent;
#endif
    normal = vec3(0.0);
    tangent = vec4(0.0);
    vec3 model_normal = vec3(0.0);
    if ((normal_element >> 8) != 0u) {
        vec3 n = VERTEX_ELEMENT(WholeNormal, LoadNormal, normal_element);
#ifdef SPEEDUPS
        n = bones != 0u ? Turned(blended, n) : n;
#else
        n = bones != 0u ? SkinDirection(n, skin, palette, bones) : n;
#endif
        model_normal = n;
        normal = normalize(mat3(world_view) * n);
    }
    if ((normal_element >> 8) != 0u && (tangent_element >> 8) != 0u) {
        const vec4 t = VERTEX_ELEMENT(WholeTangent, LoadTangent, tangent_element);
#ifdef SPEEDUPS
        const vec3 turned = bones != 0u ? Turned(blended, t.xyz) : t.xyz;
#else
        const vec3 turned = bones != 0u ? SkinDirection(t.xyz, skin, palette, bones) : t.xyz;
#endif
        tangent = vec4(normalize(mat3(world_view) * turned), t.w);
        const vec3 eye = normalize(view_position);
        // The eye counts as at least ParallaxEyeDistance from the surface's plane, and in front of
        // it on a draw that culls back faces: every triangle such a draw shows faces the eye.
        const float least = ParallaxEyeDistance / length(view_position);
        const float cosine = dot(normal, eye);
        const float facing = 1.0 / ((flags & MaterialTwoSided) != 0u && cosine > 0.0
                                        ? max(cosine, least)
                                        : min(cosine, -least));
        texcoord.zw = 0.1 * facing *
                      vec2(dot(tangent.xyz, eye), t.w * dot(eye, cross(normal, tangent.xyz)));
    }
#ifndef SPEEDUPS
    const uint color_element = draws.draws[DRAW_RECORD].vertex_color;
#endif
    vertex_color = (color_element >> 8) != 0u
                       ? VERTEX_ELEMENT(WholeVertexColor, LoadVertexColor, color_element)
                       : vec4(1.0);
    gradation = vec3(1.0);
    // The pixels of a material with one of these flags read the gradation.
    if ((flags & (MaterialGradation | MaterialGem | MaterialRooms)) != 0u) {
#ifndef SPEEDUPS
        const uint index = material - 1u;
        const vec4 low = scene_materials.materials[index].gradation_low;
        const vec4 high = scene_materials.materials[index].gradation_high;
#endif
        gradation = mix(low.rgb, high.rgb, clamp(high.w * (unskinned.y - low.w), 0.0, 1.0));
        // A gem has no gradation: its pixels refract the view ray instead.
        if ((flags & MaterialGem) != 0u) {
            gradation = view_position;
        }
        // Nor do rooms: their pixels look into rooms laid out in the model's space, from the
        // position and normal there.
        if ((flags & MaterialRooms) != 0u) {
            gradation = model;
            vertex_color = vec4(model_normal, 0.0);
        }
    }
}
