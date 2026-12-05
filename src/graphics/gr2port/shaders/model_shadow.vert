// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The game's particle vertex program 0x1b659e0, a GPU particle's model in the shadow pass: the
// mesh point scaled and turned by the particle, placed at the particle (or in its emitter's
// frame), through the view and projection; its colour from the material. Particles out of their
// life, dropped by the model block's level of detail, or without an emitter of kind 0 or 1 give 0.
#version 460
#extension GL_GOOGLE_include_directive : require

#define PARTICLE_PUSH_LIGHTS
#include "particle_gpu_push.glsl"
uint mesh_vertex;
#define MESH_VERTEX mesh_vertex
#include "effect_mesh.glsl"
#include "particle_gpu_vertex.glsl"
#include "particle_gpu_model_vertex.glsl"
#include "particle_merged_vertex.glsl"
#include "shadow_budget.glsl"

// The particle's colour.
layout(location = 0) out vec4 attr0;

void main() {
    const uint instance = DebrisInstance();
    gl_Position = vec4(0.0);
    EffectMesh mesh = EffectMesh(AddressAt(draws_address, draw_index, ParticleDrawBytes, 384u));
    if (IsNull(mesh.vertices)) {
        return;
    }
    const vec3 mesh_position = MeshPosition(mesh);
    const ParticleModelPoint point =
        ParticleModel(DrawWords().words[80] + instance, instance, mesh_position);
    gl_Position = ShadowBudgeted(VulkanClip(ModelClip(point)), shadow_budget_address);
    attr0 = point.color;
}
