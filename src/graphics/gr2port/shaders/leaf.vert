// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#version 460
#extension GL_GOOGLE_include_directive : require

#include "isolines.glsl"
#include "leaf.glsl"
#include "shadow_budget.glsl"
#include "vertex.glsl"

#ifdef SHADOW
layout(push_constant) uniform Constants {
    Leaves scene_leaves;
    Shadows shadows;
    uint cascade;
};

layout(location = 0) out vec2 texcoord;
layout(location = 1) flat out uint texture_index;
layout(location = 2) flat out float alpha_reference;
layout(location = 3) flat out float fade;
#else
layout(push_constant) uniform Constants {
    Leaves scene_leaves;
};

// The normal's lean in xy and the texture coordinates in zw.
layout(location = 0) out vec4 surface;
layout(location = 1) flat out uint leaf;
#endif

// The two triangles of a segment's quad in the order of the game's geometry program's strip, each
// corner an end of the segment in bit 1 and a side in bit 0.
const uint QuadCorners[6] = uint[6](0u, 1u, 2u, 1u, 3u, 2u);

// The game's leaf programs, with SHADOW its leaf shadow programs, for the leaf record at
// gl_BaseInstance. The hull program gives each patch of three vertices, a branch's curve, isolines
// leaves of tessellation segments; the domain program grows each leaf's points in the game's clip
// space, by the view-projection, or with SHADOW by the cascade's after the leaf's world matrix, and
// its edge's offset by its WVP; the geometry program makes each segment a quad, each end pushed out
// to either side by the leaf's width in clip space, u across it and v from the tip. The colour pass
// leans each end's normal along the cross of the segment and the width. A vertex is a corner of a
// quad: of a segment, of a leaf, of a patch, in the tessellator's order.
void main() {
    Leaves leaves = scene_leaves;
    const uint i = gl_BaseInstance;
    const uint lines = IsolineCount(leaves.leaves[i].isolines);
    const uint segments = IsolineCount(leaves.leaves[i].tessellation);
    gl_Position = vec4(0.0);
    // A blanked record draws nothing.
    if (IsNull(leaves.leaves[i].vertices) || lines == 0u || segments == 0u) {
        return;
    }
    const uint quad = uint(gl_VertexIndex) / 6u;
    const uint corner = QuadCorners[uint(gl_VertexIndex) % 6u];
    const uint patch_index = quad / (lines * segments);
    const uint line = quad / segments % lines;
    const uint segment = quad % segments;
    vec3 curve_point[3];
    for (uint k = 0u; k < 3u; k++) {
        curve_point[k] = LoadPositionOf(leaves.leaves[i].vertices, leaves.leaves[i].stride,
                                        leaves.leaves[i].position, 3u * patch_index + k);
    }
    const float t = IsolinePoint(lines, line);
#ifdef SHADOW
    const mat4 view_projection = shadows.view_projection[cascade * CasterTables];
#endif
    // The segment's two ends as the domain program gives them.
    vec4 leaf_position[2];
    vec3 leaf_side[2];
    float leaf_along[2];
    for (uint e = 0u; e < 2u; e++) {
        const float u = IsolinePoint(segments, segment + e);
        vec4 position;
        vec3 offset;
        GrowLeaf(leaves, i, curve_point, t, u, position, offset);
#ifdef SHADOW
        leaf_position[e] = view_projection * position;
        leaf_side[e] = (view_projection * (leaves.leaves[i].world * vec4(offset, 0.0))).xyz;
#else
        leaf_position[e] = leaves.leaves[i].view_projection * position;
        leaf_side[e] = (leaves.leaves[i].world_view_projection * vec4(offset, 0.0)).xyz;
#endif
        leaf_along[e] = 1.0 - u;
    }
    const uint e = corner >> 1;
    const uint s = corner & 1u;
    vec4 clip = leaf_position[e];
    clip.xy += (s == 0u ? -1.0 : 1.0) * leaf_side[e].xy;
#ifdef SHADOW
    // OpenGL depth, -w to w, to Vulkan depth, 0 to w.
    clip.z = 0.5 * (clip.z + clip.w);
    texcoord = vec2(float(s), leaf_along[e]);
    texture_index = leaves.leaves[i].texture;
    alpha_reference = leaves.leaves[i].alpha_reference;
    // A leaf casts every fragment its texture lets through.
    fade = 1.0;
    gl_Position = ShadowBudgeted(clip, AddressAt(Address(shadows), ShadowBudgetOffset));
#else
    const vec3 segment_vector = leaf_position[1].xyz - leaf_position[0].xyz;
    const vec2 lean = normalize(cross(segment_vector, leaf_side[e])).xy;
    // OpenGL depth, -w near to w far, to reverse depth, 1 near to 0 far.
    clip.z = 0.5 * (clip.w - clip.z);
    surface = vec4(lean, float(s), leaf_along[e]);
    leaf = i;
    gl_Position = clip;
#endif
}
