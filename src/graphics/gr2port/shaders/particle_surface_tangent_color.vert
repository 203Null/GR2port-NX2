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
    const vec4 tangent = vec4(DebrisNormal(draw, point, vertex.tangent.xyz), vertex.tangent.w);
    const vec2 coordinates = DebrisCoordinates(point, surface, vertex.texcoord);
    const vec2 parallax = ParallaxShift(DebrisMovedView(draw, point), normal, tangent);
    const vec3 fog = DebrisFog(draw, vertex.position.y);
    const vec4 color = DebrisListedColor(
        draw, surface.listed, vec4(vertex.color.rgb * point.color.rgb, point.color.a));
    attr4 = vec4(fog.y, fog.z, color.a, 0.0);
    attr3 = vec4(normal, fog.x);
    attr2 = vec4(color.rgb, vertex.color.a);
    attr1 = vec4(coordinates, parallax);
    attr0 = tangent;
}
