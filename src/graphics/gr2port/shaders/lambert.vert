// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#version 460
#extension GL_GOOGLE_include_directive : require

// MergedDraws draws each list as one draw, whose indices hold their draw's record in the upper 16
// bits and the vertex in the lower.
#define VERTEX_INDEX (uint(gl_VertexIndex) & 0xffffu)
#define DRAW_RECORD (uint(gl_VertexIndex) >> 16)
#include "scene.glsl"
#include "vertex.glsl"

layout(push_constant) uniform Constants {
    Draws scene_draws;
    Characters scene_characters;
    // The records the packet's character table has room for.
    layout(offset = 80) uint character_room;
};

// The cascades' coordinates before the divide, the model's normal and the texture coordinates.
layout(location = 0) out vec4 shadow_clip[3];
layout(location = 3) out vec3 model_normal;
layout(location = 4) out vec2 texcoord;
layout(location = 5) flat out uint draw_index;

// The game's opaque/Lambert vertex programs: WorldViewProj, the three ShadowProj and the normal,
// all from the model's space.
void main() {
    Draws draws = scene_draws;
    draw_index = DRAW_RECORD;
    const Address vertices = draws.draws[DRAW_RECORD].vertices;
    const uint stride = draws.draws[DRAW_RECORD].stride;
    const uint bones = draws.draws[DRAW_RECORD].bones;
    const Address skin = draws.draws[DRAW_RECORD].skin;
    const Address palette = draws.draws[DRAW_RECORD].palette;
    // A blanked record, or constants past the character table, draws nothing.
    if (!Loadable(vertices, bones, skin, palette) ||
        draws.draws[DRAW_RECORD].material - 1u >= character_room) {
        gl_Position = vec4(0.0);
        return;
    }
    const vec3 unskinned = LoadPosition(vertices, stride, draws.draws[DRAW_RECORD].position);
#ifdef SPEEDUPS
    // The position and the normal take one blend of the bones.
    BlendedBones blended;
    if (bones != 0u) {
        blended = BlendBones(skin, palette, bones);
    }
    const vec4 model = vec4(bones != 0u ? Skinned(blended, unskinned) : unskinned, 1.0);
#else
    const vec4 model =
        vec4(bones != 0u ? SkinPosition(unskinned, skin, palette, bones) : unskinned, 1.0);
#endif
    vec4 clip = draws.draws[DRAW_RECORD].world_view_projection * model;
    // OpenGL depth, -w near to w far, to reverse depth, 1 near to 0 far.
    clip.z = 0.5 * (clip.w - clip.z);
    gl_Position = clip;

    const uint index = draws.draws[DRAW_RECORD].material - 1u;
    LambertConstants m =
        LambertConstants(AddressAt(Address(scene_characters), index, CharacterBytes));
    for (uint cascade = 0u; cascade < 3u; cascade++) {
        shadow_clip[cascade] = m.shadow_projection[cascade] * model;
    }
    const uint normal_element = draws.draws[DRAW_RECORD].normal;
    const vec3 normal = (normal_element >> 8) != 0u ? LoadNormal(vertices, stride, normal_element)
                                                    : vec3(0.0, 0.0, 1.0);
#ifdef SPEEDUPS
    model_normal = bones != 0u ? Turned(blended, normal) : normal;
#else
    model_normal = bones != 0u ? SkinDirection(normal, skin, palette, bones) : normal;
#endif
    texcoord = LoadTexcoord(vertices, stride, draws.draws[DRAW_RECORD].texcoord);
}
