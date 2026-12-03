// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// Vertex pulling: a mesh's elements at VERTEX_INDEX, or with "Of" at a given vertex. An element
// holds a byte offset in its low 8 bits and, above them, an index into the game's vertex format
// table.

// gl_VertexIndex, unless the program defines VERTEX_INDEX first: a compute program, which has none,
// such as contour_edges.comp, or a program of MergedDraws' merged draws.
#ifndef VERTEX_INDEX
#define VERTEX_INDEX uint(gl_VertexIndex)
#endif

// Format indices of the game's vertex format table.
const uint FormatRg32Float = 2u;
const uint FormatRg16Float = 6u;
const uint FormatRgba16Float = 7u;
const uint FormatRg16Sint = 12u;
const uint FormatRgba16Unorm = 10u;
const uint FormatRgba8Unorm = 16u;

// The vertex's 32-bit offset from the element's address lets the loads take that address in scalar
// registers.
Words ElementOf(Address vertices, uint stride, uint element, uint vertex) {
    return Words(AddressAt(AddressAt(vertices, element & 0xffu), vertex * stride));
}

Words Element(Address vertices, uint stride, uint element) {
    return ElementOf(vertices, stride, element, VERTEX_INDEX);
}

// The position of vertex `vertex`.
vec3 LoadPositionOf(Address vertices, uint stride, uint position, uint vertex) {
    Words words = ElementOf(vertices, stride, position, vertex);
    if ((position >> 8) == FormatRgba16Float) {
        return vec3(unpackHalf2x16(words.words[0]), unpackHalf2x16(words.words[1]).x);
    }
    return uintBitsToFloat(uvec3(words.words[0], words.words[1], words.words[2]));
}

vec3 LoadPosition(Address vertices, uint stride, uint position) {
    return LoadPositionOf(vertices, stride, position, VERTEX_INDEX);
}

#ifdef SPEEDUPS
// A vertex's four bones blended by their weights, in the order of operations of the game's vertex
// programs: three rows, which skin its position and its directions alike. The skin stream holds
// four RGBA16 FLOAT weights, then four RGBA16 SINT bone indices.
struct BlendedBones {
    vec4 rows[3];
};

BlendedBones BlendBonesOf(Address skin, Address palette, uint bones, uint vertex) {
#else
// A skinned position: the blend of four bones by their weights, in the order of operations of the
// game's vertex programs. The skin stream holds four RGBA16 FLOAT weights, then four RGBA16 SINT
// bone indices.
vec3 SkinPositionOf(vec3 p, Address skin, Address palette, uint bones, uint vertex) {
#endif
    Words words = Words(AddressAt(skin, vertex * 16u));
    const vec2 w01 = unpackHalf2x16(words.words[0]);
    const vec2 w23 = unpackHalf2x16(words.words[1]);
    const int b0 = bitfieldExtract(int(words.words[2]), 0, 16);
    const int b1 = bitfieldExtract(int(words.words[2]), 16, 16);
    const int b2 = bitfieldExtract(int(words.words[3]), 0, 16);
    const int b3 = bitfieldExtract(int(words.words[3]), 16, 16);
    Rows rows = Rows(palette);
#ifdef SPEEDUPS
    BlendedBones blended;
#else
    vec3 skinned;
#endif
    for (uint r = 0u; r < 3u; r++) {
#ifdef SPEEDUPS
        blended.rows[r] =
#else
        const vec4 row =
#endif
            ((BoneRow(rows, bones, b0, r) * w01.x + BoneRow(rows, bones, b1, r) * w01.y) +
             BoneRow(rows, bones, b2, r) * w23.x) +
            BoneRow(rows, bones, b3, r) * w23.y;
#ifdef SPEEDUPS
    }
    return blended;
}

BlendedBones BlendBones(Address skin, Address palette, uint bones) {
    return BlendBonesOf(skin, palette, bones, VERTEX_INDEX);
}

// A position skinned by blended bones.
vec3 Skinned(BlendedBones blended, vec3 p) {
    vec3 skinned;
    for (uint r = 0u; r < 3u; r++) {
        const vec4 row = blended.rows[r];
#endif
        skinned[r] = ((row.w + row.x * p.x) + row.y * p.y) + row.z * p.z;
    }
    return skinned;
}

#ifdef SPEEDUPS
// A direction turned by blended bones: without the translation, keeping the bones' scale, which
// the game's vertex programs normalise away after the view matrix.
vec3 Turned(BlendedBones blended, vec3 d) {
    vec3 turned;
    for (uint r = 0u; r < 3u; r++) {
        turned[r] = dot(blended.rows[r].xyz, d);
    }
    return turned;
}

// A skinned position: the blend of four bones by their weights.
vec3 SkinPositionOf(vec3 p, Address skin, Address palette, uint bones, uint vertex) {
    return Skinned(BlendBonesOf(skin, palette, bones, vertex), p);
}

#endif
vec3 SkinPosition(vec3 p, Address skin, Address palette, uint bones) {
    return SkinPositionOf(p, skin, palette, bones, VERTEX_INDEX);
}

vec2 LoadTexcoord(Address vertices, uint stride, uint element) {
    const uint format = element >> 8;
    if (format == 0u) {
        return vec2(0.0);
    }
    Words words = Element(vertices, stride, element);
    if (format == FormatRg16Sint) {
        // The game's vertex shaders scale 16-bit integer texture coordinates by 1/1024.
        const uint word = words.words[0];
        return vec2(int(word << 16) >> 16, int(word) >> 16) / 1024.0;
    }
    if (format == FormatRg16Float) {
        return unpackHalf2x16(words.words[0]);
    }
    return uintBitsToFloat(uvec2(words.words[0], words.words[1]));
}

vec3 LoadNormalOf(Address vertices, uint stride, uint element, uint vertex) {
    return UnpackNormal(ElementOf(vertices, stride, element, vertex).words[0]);
}

vec3 LoadNormal(Address vertices, uint stride, uint element) {
    return LoadNormalOf(vertices, stride, element, VERTEX_INDEX);
}

vec4 LoadTangent(Address vertices, uint stride, uint element) {
    Words words = Element(vertices, stride, element);
    return vec4(unpackHalf2x16(words.words[0]), unpackHalf2x16(words.words[1]));
}

vec4 LoadVertexColor(Address vertices, uint stride, uint element) {
    Words words = Element(vertices, stride, element);
    const uint format = element >> 8;
    if (format == FormatRgba8Unorm) {
        return unpackUnorm4x8(words.words[0]);
    }
    if (format == FormatRgba16Unorm) {
        return vec4(unpackUnorm2x16(words.words[0]), unpackUnorm2x16(words.words[1]));
    }
    return vec4(unpackHalf2x16(words.words[0]), unpackHalf2x16(words.words[1]));
}

#ifdef SPEEDUPS
// A world draw's vertex whose stride has WholeVertexStride (Scene::WholeVertexStride), of the
// layout the capture checked: an RGB32 FLOAT position at 0, the packed normal at 12, then from 16
// the RG16 SINT texture coordinates, after an RGBA8 UNORM vertex colour when there is one, and
// right after them the RGBA16 FLOAT tangent when there is one. Its first 32 bytes load from one
// address, 16 at a time, and the elements decode as the Load functions decode them.
const uint WholeVertexStride = 0x80000000u;

struct WholeVertex {
    uvec4 low;
    uvec4 high;
};

WholeVertex LoadWholeVertex(Address vertices, uint stride) {
    Words words = Words(AddressAt(vertices, VERTEX_INDEX * stride));
    WholeVertex vertex;
    vertex.low = uvec4(words.words[0], words.words[1], words.words[2], words.words[3]);
    vertex.high = uvec4(words.words[4], words.words[5], words.words[6], words.words[7]);
    return vertex;
}

vec3 WholePosition(WholeVertex vertex, uint position) {
    return uintBitsToFloat(vertex.low.xyz);
}

vec3 WholeNormal(WholeVertex vertex, uint element) {
    return UnpackNormal(vertex.low.w);
}

// The texture coordinates at 16, or at 20 after a vertex colour.
vec2 WholeTexcoord(WholeVertex vertex, uint element) {
    const uint word = (element & 0xffu) == 16u ? vertex.high.x : vertex.high.y;
    return vec2(int(word << 16) >> 16, int(word) >> 16) / 1024.0;
}

vec4 WholeTangent(WholeVertex vertex, uint element) {
    const uvec2 words = (element & 0xffu) == 20u ? vertex.high.yz : vertex.high.zw;
    return vec4(unpackHalf2x16(words.x), unpackHalf2x16(words.y));
}

vec4 WholeVertexColor(WholeVertex vertex, uint element) {
    return unpackUnorm4x8(vertex.high.x);
}

// A skinned direction: as SkinPosition, without the translation.
#else
// A skinned direction: as SkinPosition, without the translation. It keeps the bones' scale, which
// the game's vertex programs normalise away after the view matrix.
#endif
vec3 SkinDirectionOf(vec3 d, Address skin, Address palette, uint bones, uint vertex) {
#ifdef SPEEDUPS
    return Turned(BlendBonesOf(skin, palette, bones, vertex), d);
#else
    Words words = Words(AddressAt(skin, vertex * 16u));
    const vec2 w01 = unpackHalf2x16(words.words[0]);
    const vec2 w23 = unpackHalf2x16(words.words[1]);
    const int b0 = bitfieldExtract(int(words.words[2]), 0, 16);
    const int b1 = bitfieldExtract(int(words.words[2]), 16, 16);
    const int b2 = bitfieldExtract(int(words.words[3]), 0, 16);
    const int b3 = bitfieldExtract(int(words.words[3]), 16, 16);
    Rows rows = Rows(palette);
    vec3 turned;
    for (uint r = 0u; r < 3u; r++) {
        const vec4 row = BoneRow(rows, bones, b0, r) * w01.x + BoneRow(rows, bones, b1, r) * w01.y +
                         BoneRow(rows, bones, b2, r) * w23.x + BoneRow(rows, bones, b3, r) * w23.y;
        turned[r] = dot(row.xyz, d);
    }
    return turned;
#endif
}

vec3 SkinDirection(vec3 d, Address skin, Address palette, uint bones) {
    return SkinDirectionOf(d, skin, palette, bones, VERTEX_INDEX);
}
