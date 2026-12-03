// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// A shadow caster's vertex, for shadow.vert and, with ALPHA_TEST, shadow_alpha.vert.

// MergedDraws draws each list's casters merged, whose indices hold their caster's record in the
// upper 16 bits and the vertex in the lower.
#define VERTEX_INDEX (uint(gl_VertexIndex) & 0xffffu)
#define DRAW_RECORD (uint(gl_VertexIndex) >> 16)
#include "scene.glsl"
#include "shadow_budget.glsl"
#include "vertex.glsl"

layout(push_constant) uniform Constants {
    Casters scene_casters;
    Shadows shadows;
    uint cascade;
};

#ifdef ALPHA_TEST
layout(location = 0) out vec2 texcoord;
layout(location = 1) flat out uint texture_index;
layout(location = 2) flat out float alpha_reference;
layout(location = 3) flat out float fade;
#endif

// A caster in one cascade, as the game's vertex program draws it: the skinned position, the world
// matrix, then the cascade's view-projection, with depth clamped to the near plane (pancaking).
void main() {
    Casters casters = scene_casters;
    const uint i = DRAW_RECORD;
#ifdef SPEEDUPS
    // The record and the cascade's view-projections of each table load before any test of them, so
    // that a draw waits for memory once: a load after a branch waits for the loads it tests.
    const Address vertices = casters.casters[i].vertices;
    const uint stride = casters.casters[i].stride;
    const uint position_element = casters.casters[i].position;
    const uint table = casters.casters[i].table;
    const uint bones = casters.casters[i].bones;
    const Address skin = casters.casters[i].skin;
    const Address palette = casters.casters[i].palette;
    const mat4 world_matrix = casters.casters[i].world;
    const uint first_table = cascade * CasterTables;
    const mat4 projection0 = shadows.view_projection[first_table];
    const mat4 projection1 = shadows.view_projection[first_table + 1u];
    const mat4 projection2 = shadows.view_projection[first_table + 2u];
#endif
    // A blanked record, or a caster of a table past the cascade's, draws nothing.
#ifdef SPEEDUPS
    if (!Loadable(vertices, bones, skin, palette) || table >= CasterTables) {
#else
    if (!Loadable(casters.casters[i].vertices, casters.casters[i].bones, casters.casters[i].skin,
                  casters.casters[i].palette) ||
        casters.casters[i].table >= CasterTables) {
#endif
        gl_Position = vec4(0.0);
        return;
    }
#ifdef SPEEDUPS
    vec3 model = LoadPosition(vertices, stride, position_element);
#else
    vec3 model = LoadPosition(casters.casters[i].vertices, casters.casters[i].stride,
                              casters.casters[i].position);
    const uint bones = casters.casters[i].bones;
#endif
    if (bones != 0u) {
#ifdef SPEEDUPS
        model = SkinPosition(model, skin, palette, bones);
#else
        model = SkinPosition(model, casters.casters[i].skin, casters.casters[i].palette, bones);
#endif
    }
    const vec4 position = vec4(model, 1.0);
#ifdef SPEEDUPS
    const vec4 world = world_matrix * position;
    vec4 clip = (table == 0u ? projection0 : table == 1u ? projection1 : projection2) * world;
#else
    const vec4 world = casters.casters[i].world * position;
    vec4 clip = shadows.view_projection[cascade * CasterTables + casters.casters[i].table] * world;
#endif
    if (clip.w > 0.5) {
        clip.z = max(-clip.w, clip.z);
    }
    // OpenGL depth, -w to w, to Vulkan depth, 0 to w.
    clip.z = 0.5 * (clip.z + clip.w);
    gl_Position = ShadowBudgeted(clip, AddressAt(Address(shadows), ShadowBudgetOffset));
#ifdef ALPHA_TEST
    texcoord = LoadTexcoord(casters.casters[i].vertices, casters.casters[i].stride,
                            casters.casters[i].texcoord);
    texture_index = casters.casters[i].texture;
    alpha_reference = casters.casters[i].alpha_reference;
    fade = casters.casters[i].fade;
#endif
}
