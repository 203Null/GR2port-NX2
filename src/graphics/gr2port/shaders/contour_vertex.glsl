// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The game's G2_CH_Contour programs on a triangle of an outline's mesh, for contour_edges.comp,
// which picks the triangle's edges that give a ribbon, and contour.vert, which draws them: the
// vertex programs' values, in OpenGL clip space, and the geometry program's tests and ribbons.
// The mesh's adjacency indices come six to a triangle: its corners 0, 2 and 4, each followed by
// the far corner of the neighbour across the edge to the next.

#include "scene.glsl"
#include "vertex.glsl"

layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer IndexWords {
    uint words[];
};

// Index `k` of triangle `triangle` of record `record`'s adjacency indices: 16-bit ones.
uint ContourIndex(Contours table, Address indices, uint record, uint triangle, uint k) {
    const uint at = table.contours[record].first_index + 6u * triangle + k;
    return IndexWords(indices).words[at >> 1] >> ((at & 1u) * 16u) & 0xffffu;
}

// What a vertex program gives a vertex: its clip position, the direction it moves outward on the
// screen, how much it faces the eye, a position along the line for its waves, and its strength.
struct ContourPoint {
    vec4 clip;
    vec2 direction;
    float facing;
    float phase;
    float strength;
};

#ifdef SPEEDUPS
// A vertex of blend.comp's blended vertices: its skinned position and normal.
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer BlendedVertex {
    vec4 values[2];
};

// Whether the record's skinned vertices come from blend.comp, which skinned them in the same steps.
bool ContourBlended(Contours table, uint record) {
    return table.contours[record].bones != 0u && !IsNull(table.contours[record].blended);
}

// Value k of vertex `vertex` of the record's blended vertices: 0 for the skinned position, 1 for
// the skinned normal.
vec3 ContourBlendedValue(Contours table, uint record, uint vertex, uint k) {
    return BlendedVertex(AddressAt(table.contours[record].blended, vertex, 32u)).values[k].xyz;
}

#endif
// The model position of vertex `vertex`, skinned when the record has bones.
vec3 ContourModel(Contours table, uint record, uint vertex, out vec3 unskinned) {
    const uint bones = table.contours[record].bones;
    unskinned = LoadPositionOf(table.contours[record].vertices, table.contours[record].stride,
                               table.contours[record].position, vertex);
#ifdef SPEEDUPS
    if (ContourBlended(table, record)) {
        return ContourBlendedValue(table, record, vertex, 0u);
    }
#endif
    return bones != 0u ? SkinPositionOf(unskinned, table.contours[record].skin,
                                        table.contours[record].palette, bones, vertex)
                       : unskinned;
}

vec4 ContourClip(Contours table, uint record, uint vertex) {
#ifdef SPEEDUPS
    vec3 model;
    if (ContourBlended(table, record)) {
        model = ContourBlendedValue(table, record, vertex, 0u);
    } else {
        vec3 unskinned;
        model = ContourModel(table, record, vertex, unskinned);
    }
#else
    vec3 unskinned;
    const vec3 model = ContourModel(table, record, vertex, unskinned);
#endif
    return table.contours[record].world_view_projection * vec4(model, 1.0);
}

// The game's G2_CH_Contour vertex programs on a vertex's model position, its position before
// skinning and its normal: the view normal's direction, and a strength that grows with the
// distance from a point of the character.
ContourPoint ContourPointOf(Contours table, uint record, vec3 model, vec3 unskinned, vec3 n) {
    const mat4 world_view = table.contours[record].world_view;
    ContourPoint point;
    point.clip = table.contours[record].world_view_projection * vec4(model, 1.0);
    const vec3 view_position = (world_view * vec4(model, 1.0)).xyz;
    const vec3 view_normal = normalize(mat3(world_view) * n);
    point.direction =
        -view_normal.xy * inversesqrt(max(dot(view_normal.xy, view_normal.xy), 1e-12));
    point.facing = abs(view_normal.z);
    point.phase = 0.001 * (unskinned.x + unskinned.y + unskinned.z);
    const vec4 center = table.contours[record].fade_center;
    const vec3 offset = view_position - center.xyz;
    const float offset_length = length(offset);
    const float turned =
        max(1.0 - table.contours[record].fading * abs(offset.z / offset_length), 0.0);
    const float reach = min(center.w * offset_length, 1.0);
    point.strength = clamp(reach * (reach + turned - reach * turned) +
                               table.contours[record].transparency,
                           0.0, 1.0);
    return point;
}

// ContourPointOf on vertex `vertex` of the record.
ContourPoint ContourVertex(Contours table, uint record, uint vertex) {
    const uint bones = table.contours[record].bones;
    vec3 unskinned;
    const vec3 model = ContourModel(table, record, vertex, unskinned);
#ifdef SPEEDUPS
    vec3 n;
    if (ContourBlended(table, record)) {
        n = ContourBlendedValue(table, record, vertex, 1u);
    } else {
        n = LoadNormalOf(table.contours[record].vertices, table.contours[record].stride,
                         table.contours[record].normal, vertex);
        n = bones != 0u ? SkinDirectionOf(n, table.contours[record].skin,
                                          table.contours[record].palette, bones, vertex)
                        : n;
    }
#else
    vec3 n = LoadNormalOf(table.contours[record].vertices, table.contours[record].stride,
                          table.contours[record].normal, vertex);
    n = bones != 0u ? SkinDirectionOf(n, table.contours[record].skin,
                                      table.contours[record].palette, bones, vertex)
                    : n;
#endif
    return ContourPointOf(table, record, model, unskinned, n);
}

vec3 Ndc(vec4 clip) {
    return clip.xyz / clip.w;
}

// The turn of the triangle's corners 0, 2 and 4: the eye sees its front when it is not below 0.
float ContourTurn(vec3 p0, vec3 p2, vec3 p4) {
    const vec3 first = normalize(p2 - p0);
    const vec3 second = normalize(p4 - p2);
    return first.x * second.y - first.y * second.x;
}

// The turn of the neighbour across the edge from a to b, whose far corner is pn; the edge gives a
// ribbon when it is not above 0. False for an edge with no neighbour, which repeats the opposite
// corner po.
bool NeighbourTurn(vec3 pa, vec3 pb, vec3 po, vec3 pn, out float turn) {
    turn = 0.0;
    if (any(equal(pn, po))) {
        return false;
    }
    const vec3 along = normalize(pb - pa);
    const vec3 to_neighbour = normalize(pn - pa);
    turn = to_neighbour.x * along.y - to_neighbour.y * along.x;
    return true;
}

// The corners of each edge in the adjacency indices: a, the neighbour's far corner, b and the
// opposite corner.
const uvec4 EdgeCorners[3] = uvec4[3](uvec4(0u, 1u, 2u, 4u), uvec4(2u, 3u, 4u, 0u),
                                      uvec4(4u, 5u, 0u, 2u));
