// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The game's particle vertex program 0x1b49bb4, a GPU particle's surface: the model's point (as
// model_shadow.vert, with the depth's sign turned in GR2port's clip z), the mesh normal turned
// as the point, the texture coordinates of the material's window, the height fog's colour and
// the colour through the colour list.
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

// The texture coordinates in x and y; the colour, and 1 for a shown particle in w; the normal,
// and the fog's red in w; the fog's green and blue, and the colour's alpha in z. All 0 for
// particles not shown.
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
    const vec3 normal = DebrisNormal(draw, point, 2.0 * vertex.normal + -1.0);
    const vec2 coordinates = DebrisCoordinates(point, surface, vertex.texcoord);
    const vec3 fog = DebrisFog(draw, vertex.position.y);
    const vec4 color = DebrisListedColor(draw, surface.listed, point.color);
    attr3 = vec4(fog.y, fog.z, color.a, 0.0);
    attr2 = vec4(normal, fog.x);
    attr1 = vec4(color.rgb, 1.0);
    attr0 = vec4(coordinates, 0.0, 0.0);
}
