// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#version 460
#extension GL_GOOGLE_include_directive : require

#include "contour_vertex.glsl"

layout(push_constant) uniform Constants {
    Contours scene_contours;
#ifdef SPEEDUPS
    // The meshes' 16-bit indices, and contour_edges.comp's ribbons.
#else
    // The meshes' 16-bit indices, and contour_edges.comp's edge masks.
#endif
    Address indices;
#ifdef SPEEDUPS
    Address ribbons;
#else
    Address masks;
#endif
};

#ifdef SPEEDUPS
// A ribbon's triangle within its record above bit 2 and its edge in bits 0 and 1.
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Ribbons {
    uint ribbons[];
#else
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Masks {
    uint masks[];
#endif
};

// x along the edge, y across the ribbon from its outer side, z the line's phase, w its strength.
layout(location = 0) out vec4 ribbon;
layout(location = 1) flat out uint ribbon_contour;

// The two triangles of a ribbon's quad in the order of the geometry program's strip: each corner
// an end of the edge in bit 1 and a side in bit 0, the outer side 0.
const uint RibbonCorners[6] = uint[6](0u, 1u, 2u, 1u, 3u, 2u);

// The game's G2_CH_Contour geometry program, for the record at gl_BaseInstance: triangles that face
// the eye give the silhouette edges they share with triangles that do not, each a ribbon around
// the edge's two vertices, its outer side pushed back in depth so that the character covers it. A
#ifdef SPEEDUPS
// vertex is a corner of a ribbon that contour_edges.comp has listed: six vertices a ribbon, from
// the draw's first vertex, which puts the record's ribbons at three slots per triangle before it.
#else
// vertex is a corner of the ribbon of an edge of a triangle; contour_edges.comp has marked the
// edges that give one.
#endif
void main() {
    Contours table = scene_contours;
    const uint record = gl_BaseInstance;
    ribbon_contour = record;
#ifdef SPEEDUPS
    const uint listed = Ribbons(ribbons).ribbons[uint(gl_VertexIndex) / 6u];
    const uint triangle = listed >> 2u;
    const uint edge = listed & 3u;
#else
    const uint triangle = uint(gl_VertexIndex) / 18u;
    const uint edge = uint(gl_VertexIndex) / 6u % 3u;
#endif
    const uint corner = RibbonCorners[uint(gl_VertexIndex) % 6u];
#ifndef SPEEDUPS
    gl_Position = vec4(0.0);
    const uint mask = Masks(masks).masks[table.contours[record].first_triangle + triangle];
    if ((mask >> edge & 1u) == 0u) {
        return;
    }
#endif
    const uvec4 c = EdgeCorners[edge];
#ifdef SPEEDUPS
    // The four corners' indices together and, for blended vertices, the corners' values together:
    // a corner at a time, each load waits for the corner before.
    const uint index_a = ContourIndex(table, indices, record, triangle, c.x);
    const uint index_b = ContourIndex(table, indices, record, triangle, c.z);
    const uint index_o = ContourIndex(table, indices, record, triangle, c.w);
    const uint index_n = ContourIndex(table, indices, record, triangle, c.y);
    ContourPoint a;
    ContourPoint b;
    vec3 po;
    vec3 pn;
    if (ContourBlended(table, record)) {
        const vec3 unskinned_a =
            LoadPositionOf(table.contours[record].vertices, table.contours[record].stride,
                           table.contours[record].position, index_a);
        const vec3 unskinned_b =
            LoadPositionOf(table.contours[record].vertices, table.contours[record].stride,
                           table.contours[record].position, index_b);
        const vec3 model_a = ContourBlendedValue(table, record, index_a, 0u);
        const vec3 normal_a = ContourBlendedValue(table, record, index_a, 1u);
        const vec3 model_b = ContourBlendedValue(table, record, index_b, 0u);
        const vec3 normal_b = ContourBlendedValue(table, record, index_b, 1u);
        const vec3 model_o = ContourBlendedValue(table, record, index_o, 0u);
        const vec3 model_n = ContourBlendedValue(table, record, index_n, 0u);
        a = ContourPointOf(table, record, model_a, unskinned_a, normal_a);
        b = ContourPointOf(table, record, model_b, unskinned_b, normal_b);
        const mat4 projection = table.contours[record].world_view_projection;
        po = Ndc(projection * vec4(model_o, 1.0));
        pn = Ndc(projection * vec4(model_n, 1.0));
    } else {
        a = ContourVertex(table, record, index_a);
        b = ContourVertex(table, record, index_b);
        po = Ndc(ContourClip(table, record, index_o));
        pn = Ndc(ContourClip(table, record, index_n));
    }
    const vec3 pa = Ndc(a.clip);
    const vec3 pb = Ndc(b.clip);
#else
    const ContourPoint a =
        ContourVertex(table, record, ContourIndex(table, indices, record, triangle, c.x));
    const ContourPoint b =
        ContourVertex(table, record, ContourIndex(table, indices, record, triangle, c.z));
    const vec3 pa = Ndc(a.clip);
    const vec3 pb = Ndc(b.clip);
    const vec3 po =
        Ndc(ContourClip(table, record, ContourIndex(table, indices, record, triangle, c.w)));
    const vec3 pn =
        Ndc(ContourClip(table, record, ContourIndex(table, indices, record, triangle, c.y)));
#endif
    // The triangle's corners 0, 2 and 4 are a, b and the opposite one, in the edge's turn.
    const vec3 p0 = edge == 0u ? pa : (edge == 1u ? po : pb);
    const vec3 p2 = edge == 0u ? pb : (edge == 1u ? pa : po);
    const vec3 p4 = edge == 0u ? po : (edge == 1u ? pb : pa);
    const float turn = ContourTurn(p0, p2, p4);
    float neighbour_turn;
    NeighbourTurn(pa, pb, po, pn, neighbour_turn);
    const vec3 along = normalize(pb - pa);

    const vec2 inverse_z = table.contours[record].inverse_z;
    const float size = table.contours[record].size_amplitude;
    const vec2 bias = table.contours[record].bias;
    const vec2 to_opposite = po.xy - pa.xy;
    const float t = dot(to_opposite, along.xy);
    const vec2 perpendicular = to_opposite - along.xy * t;
    const float distance_a = 1.0 / (inverse_z.x * pa.z + inverse_z.y);
    const float distance_b = 1.0 / (inverse_z.x * pb.z + inverse_z.y);
    const float distance_o = 1.0 / (inverse_z.x * po.z + inverse_z.y);
    const float slope = (distance_b - distance_a) / length(pb.xy - pa.xy);
    const float foot = distance_a + slope * t;
    const float pushed = foot + (distance_o - foot) * size / length(perpendicular);
    const float behind = max(table.contours[record].offset, pushed - slope * t - distance_a);
    const float pushed_a = distance_a + behind;
    const float pushed_b = distance_b + behind;

    // A sharp turn shows the full line where the surface faces the eye.
    const float sharp = table.contours[record].threshold >= abs(turn - neighbour_turn) ? 1.0 : 0.0;
    const float fading = table.contours[record].fading_scale;
    const float amount_a = max(clamp(2.0 * fading * a.facing * sharp, 0.0, 1.0) - bias.x, 0.0);
    const float amount_b = max(clamp(2.0 * fading * b.facing * sharp, 0.0, 1.0) - bias.x, 0.0);
    const float strength_a = a.strength * (1.0 - bias.y * amount_a);
    const float strength_b = b.strength * (1.0 - bias.y * amount_b);

    const bool at_b = (corner >> 1) != 0u;
    const bool inner = (corner & 1u) != 0u;
    const vec4 clip = at_b ? b.clip : a.clip;
    const vec2 move = size * clip.w * (at_b ? b.direction : a.direction);
    const float pushed_end = at_b ? pushed_b : pushed_a;
    const float depth = (1.0 - inverse_z.y * pushed_end) / (inverse_z.x * pushed_end);
    const vec2 xy = inner ? clip.xy + move : clip.xy - move;
    const float z = inner ? clip.w * depth : clip.z;
    // OpenGL depth, -w near to w far, to reverse depth, 1 near to 0 far.
    gl_Position = vec4(xy, 0.5 * (clip.w - z), clip.w);
    ribbon = vec4(at_b ? 1.0 : 0.0, inner ? 0.0 : 1.0, at_b ? b.phase : a.phase,
                  at_b ? strength_b : strength_a);
}
