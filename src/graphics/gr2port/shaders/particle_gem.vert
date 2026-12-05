// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The game's particle vertex program 0x1b3ff20, a GPU particle's gem: the model's point with the
// mesh's normal and tangent turned as the point turns, the moved view position, the texture
// coordinates of the material's window and the colour's alpha.
#version 460
#extension GL_GOOGLE_include_directive : require

#define PARTICLE_PUSH_LIGHTS
#define PARTICLE_PUSH_SETUPS
#include "particle_gpu_push.glsl"
uint mesh_vertex;
#define MESH_VERTEX mesh_vertex
#include "effect_mesh.glsl"
#include "particle_gpu_vertex.glsl"
#include "particle_gpu_model_vertex.glsl"
#include "particle_gpu_surface_vertex.glsl"
#include "particle_merged_vertex.glsl"

// The tangent, and its w; the normal, and the view position's x; the view position's y and z,
// and the texture coordinates; the colour's alpha in x. All 0 for particles not shown.
layout(location = 0) out vec4 attr0;
layout(location = 1) out vec4 attr1;
layout(location = 2) out vec4 attr2;
layout(location = 3) out vec4 attr3;

void main() {
    const uint instance = DebrisInstance();
    gl_Position = vec4(0.0);
    const DebrisDraw draw = LoadDebrisDraw();
    if (IsNull(draw.vertices)) {
        return;
    }
    const DebrisVertex vertex = LoadDebrisVertex(draw, instance);
    const DebrisSurface surface = LoadDebrisSurface(vertex.setup.point);
    const ParticleModelPoint point = DebrisModelAt(draw, vertex.setup, vertex.position);
    const vec4 clip = DebrisModelClip(draw, point);
    gl_Position = vec4(clip.x, clip.y, 0.5 * (clip.w - clip.z), clip.w);
    const vec3 view = DebrisMovedView(draw, point);
    const vec3 normal = DebrisNormal(draw, point, 2.0 * vertex.normal + -1.0);
    const vec4 tangent = vec4(DebrisNormal(draw, point, vertex.tangent.xyz), vertex.tangent.w);
    const vec2 coordinates = DebrisCoordinates(point, surface, vertex.texcoord);
    attr3 = vec4(point.color.a, 0.0, 0.0, 0.0);
    attr2 = vec4(view.yz, coordinates);
    attr1 = vec4(normal, view.x);
    attr0 = tangent;
}
