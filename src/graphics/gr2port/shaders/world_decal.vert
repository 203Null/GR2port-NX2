// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#version 460
#extension GL_GOOGLE_include_directive : require

#include "scene.glsl"

layout(push_constant) uniform Constants {
    WorldDecals scene_decals;
};

layout(location = 0) flat out uint decal;

#ifdef GR2PORT_ANDROID
// The game's decal box, x and y from -1 to 1 and z from 0 to 1: the corner of each of its 36
// vertices, 3 bits a vertex and 10 vertices a word. No table of points: Qualcomm's linker fails on
// a vertex shader that indexes an array.
const uvec4 BoxCorners = uvec4(0x36b1300au, 0x3cc8e367u, 0x1acf70f8u, 0x00008865u);
#else
// The game's decal box: x and y from -1 to 1, z from 0 to 1.
const vec3 BoxPoints[8] = vec3[8](vec3(-1.0, -1.0, 1.0), vec3(1.0, -1.0, 1.0), vec3(1.0, -1.0, 0.0),
                                  vec3(-1.0, -1.0, 0.0), vec3(-1.0, 1.0, 1.0), vec3(1.0, 1.0, 1.0),
                                  vec3(1.0, 1.0, 0.0), vec3(-1.0, 1.0, 0.0));
const uint BoxCorners[36] =
    uint[36](2u, 1u, 0u, 0u, 3u, 2u, 4u, 5u, 6u, 6u, 7u, 4u, 5u, 1u, 6u, 1u, 2u, 6u, 4u, 7u, 0u, 7u,
             3u, 0u, 7u, 6u, 3u, 6u, 2u, 3u, 5u, 4u, 1u, 4u, 0u, 1u);
#endif

#ifdef GR2PORT_ANDROID
// A vertex's point on the box: x is 1 at corners 1, 2, 5 and 6, y at corners 4 to 7, and z is 1 at
// corners 0, 1, 4 and 5.
vec3 BoxPoint(uint vertex) {
    const uint corner = (BoxCorners[vertex / 10u] >> (3u * (vertex % 10u))) & 7u;
    return vec3(((corner ^ (corner >> 1u)) & 1u) != 0u ? 1.0 : -1.0,
                (corner & 4u) != 0u ? 1.0 : -1.0, (corner & 2u) != 0u ? 0.0 : 1.0);
}

#endif
// The game's decal vertex program: a corner of the decal's box.
void main() {
    WorldDecals decals = scene_decals;
    decal = gl_InstanceIndex;
    vec4 clip = decals.decals[gl_InstanceIndex].world_view_projection *
#ifdef GR2PORT_ANDROID
                vec4(BoxPoint(uint(gl_VertexIndex)), 1.0);
#else
                vec4(BoxPoints[BoxCorners[gl_VertexIndex]], 1.0);
#endif
    // OpenGL depth, -w near to w far, to reverse depth, 1 near to 0 far.
    clip.z = 0.5 * (clip.w - clip.z);
    gl_Position = clip;
}
