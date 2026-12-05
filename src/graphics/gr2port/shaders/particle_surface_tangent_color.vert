// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The game's particle vertex program 0x1b59e88, a GPU particle's surface with a tangent and
// vertex colours: as particle_surface_tangent.vert, with the colour times the mesh's vertex
// colour and the vertex colour's alpha in place of 1.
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

// The tangent, and its w; the texture coordinates in x and y, and the parallax shift in z and w;
// the colour, and the vertex colour's alpha in w; the normal, and the fog's red in w; the fog's
// green and blue, and the colour's alpha in z. All 0 for particles not shown.
layout(location = 0) out vec4 attr0;
layout(location = 1) out vec4 attr1;
layout(location = 2) out vec4 attr2;
layout(location = 3) out vec4 attr3;
layout(location = 4) out vec4 attr4;

void main() {
    const uint instance = DebrisInstance();
    gl_Position = vec4(0.0);
    EffectMesh mesh = EffectMesh(AddressAt(draws_address, draw_index, ParticleDrawBytes, 384u));
    if (IsNull(mesh.vertices)) {
        return;
    }
    const vec3 mesh_position = MeshPosition(mesh);
    const vec3 mesh_normal = MeshNormal(mesh);
    const ivec2 mesh_texcoord = MeshTexcoord(mesh, mesh.texcoord);
    const vec4 mesh_tangent = MeshTangent(mesh);
    const vec4 mesh_color = MeshColor(mesh);
    const ParticleModelPoint point = ParticleModelAt(StoredSetup(instance), mesh_position);
    const vec4 clip = ModelClip(point);
    gl_Position = vec4(clip.x, clip.y, 0.5 * (clip.w - clip.z), clip.w);
    vec2 coordinates = vec2(0.0);
    vec2 parallax = vec2(0.0);
    vec3 normal = vec3(0.0);
    vec4 tangent = vec4(0.0);
    vec3 fog = vec3(0.0);
    vec4 color = point.color;
    float vertex_alpha = 0.0;
    if (point.shown) {
        normal = ParticleNormal(point, 2.0 * mesh_normal + -1.0);
        tangent = vec4(ParticleNormal(point, mesh_tangent.xyz), mesh_tangent.w);
        coordinates = MapCoordinates(point, 0u, mesh_texcoord);
        parallax = ParallaxShift(MovedView(point), normal, tangent);
        color.rgb = mesh_color.rgb * color.rgb;
        vertex_alpha = mesh_color.a;
        fog = HeightFog(mesh_position.y);
        color = ListedColor(point.emitter, color);
    }
    attr4 = vec4(fog.y, fog.z, color.a, 0.0);
    attr3 = vec4(normal, fog.x);
    attr2 = vec4(color.rgb, vertex_alpha);
    attr1 = vec4(coordinates, parallax);
    attr0 = tangent;
}
