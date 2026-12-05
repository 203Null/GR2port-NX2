// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The debris G-buffer and shadow programs' draw, instance and mesh vertex, from a draw
// particle_merge.comp merged or from the draw's own. Declare mesh_vertex, define MESH_VERTEX as
// it before effect_mesh.glsl, and include particle_gpu_vertex.glsl with PARTICLE_PUSH_LIGHTS
// first.

// Sets draw_index and mesh_vertex, and gives the instance. A merged draw's base instance is odd:
// half of it is the live word of the run's first slot, and the index holds the slot in its upper
// 16 bits, whose word holds the draw over the instance, and the mesh vertex in its lower 16.
uint DebrisInstance() {
    const uint base = uint(gl_BaseInstance);
    if ((base & 1u) != 0u) {
        const uint index = uint(gl_VertexIndex);
        const uint slot = RecordWords(live_instances_address).words[(base >> 1) + (index >> 16)];
        draw_index = slot >> 20;
        mesh_vertex = index & 0xffffu;
        return slot & 0xfffffu;
    }
    draw_index = base >> 20;
    mesh_vertex = uint(gl_VertexIndex);
    return LiveInstance(uint(gl_InstanceIndex) & 0xfffffu);
}

#ifdef PARTICLE_PUSH_SETUPS
// A G-buffer debris vertex takes what it needs from memory in three lots, each loaded side by
// side: the draw's values (its mesh's layout, its list's first live word, the view and projection
// rows and the constants), which wait for the draw's index; then the mesh vertex's words and the
// instance's set-up as the compaction stored it, which wait for those; then the material's words
// for map 0's window and the emitter's entry in the colour list, which wait for the set-up.
// Loaded where each was used, between one test and the next, a vertex waited for memory at
// nearly every use. The steps below are ParticleModelAt, ModelClip, MovedView, ParticleNormal
// (particle_gpu_model_vertex.glsl), MapCoordinates and ListedColor
// (particle_gpu_surface_vertex.glsl) on those values, to be kept in step with them.
struct DebrisDraw {
    // The mesh (Scene::ParticleDraw at byte 384).
    Address vertices;
    uint stride;
    uint position;
    uint texcoord;
    uint normal;
    uint tangent;
    uint vertex_color;
    // The first live word of the draw's list.
    uint list;
    // c_viewMat's first three rows, c_projMat's four, and c_projInvMat's first three.
    vec4 view_x;
    vec4 view_y;
    vec4 view_z;
    vec4 clip_x;
    vec4 clip_y;
    vec4 clip_z;
    vec4 clip_w;
    vec4 back_x;
    vec4 back_y;
    vec4 back_z;
    // c_clipPlane.z, c_materialAttr.z and c_materialAttr2.x.
    float clip_plane_z;
    float eye_pull;
    float listed_colors;
    // Vertex constants 48 to 51 and 52 to 55.
    vec4 fog_low;
    vec4 fog_high;
};

struct DebrisVertex {
    // The mesh vertex as MeshPosition, MeshNormal, MeshTexcoord, MeshTangent and MeshColor give it.
    vec3 position;
    vec3 normal;
    ivec2 texcoord;
    vec4 tangent;
    vec4 color;
    // The instance's set-up.
    ParticleModelSetup setup;
};

// Map 0's words (MapWindowOf) and the emitter's entry in the colour list (0 past the list).
struct DebrisSurface {
    float power;
    uint flags;
    float first_frame;
    float rate;
    vec3 listed;
};

// After DebrisInstance.
DebrisDraw LoadDebrisDraw() {
    const Address draw = AddressAt(draws_address, draw_index, ParticleDrawBytes);
    EffectMesh mesh = EffectMesh(AddressAt(draw, 384u));
    DebrisDraw loaded;
    loaded.vertices = mesh.vertices;
    loaded.stride = mesh.stride;
    loaded.position = mesh.position;
    loaded.texcoord = mesh.texcoord;
    loaded.normal = mesh.normal;
    loaded.tangent = mesh.tangent;
    loaded.vertex_color = mesh.vertex_color;
    loaded.list = RecordWords(live_instances_address).words[draw_index];
    loaded.view_x = uintBitsToFloat(RecordRow(draw).row);
    loaded.view_y = uintBitsToFloat(RecordRow(AddressAt(draw, 16u)).row);
    loaded.view_z = uintBitsToFloat(RecordRow(AddressAt(draw, 32u)).row);
    loaded.clip_x = uintBitsToFloat(RecordRow(AddressAt(draw, 64u)).row);
    loaded.clip_y = uintBitsToFloat(RecordRow(AddressAt(draw, 80u)).row);
    loaded.clip_z = uintBitsToFloat(RecordRow(AddressAt(draw, 96u)).row);
    loaded.clip_w = uintBitsToFloat(RecordRow(AddressAt(draw, 112u)).row);
    loaded.back_x = uintBitsToFloat(RecordRow(AddressAt(draw, 192u)).row);
    loaded.back_y = uintBitsToFloat(RecordRow(AddressAt(draw, 208u)).row);
    loaded.back_z = uintBitsToFloat(RecordRow(AddressAt(draw, 224u)).row);
    loaded.clip_plane_z = uintBitsToFloat(RecordWords(draw).words[70]);
    loaded.eye_pull = uintBitsToFloat(RecordWords(draw).words[74]);
    loaded.listed_colors = uintBitsToFloat(RecordWords(draw).words[76]);
    loaded.fog_low = uintBitsToFloat(RecordRow(AddressAt(draw, 656u)).row);
    loaded.fog_high = uintBitsToFloat(RecordRow(AddressAt(draw, 672u)).row);
    return loaded;
}

// The mesh vertex's words at an element (its place in the vertex in the low byte).
MeshWords DebrisElement(DebrisDraw draw, uint element) {
    return MeshWords(AddressAt(AddressAt(draw.vertices, element & 0xffu),
                               mesh_vertex * (draw.stride & 0xffffu)));
}

// Of a mesh whose vertices are not null. An element the mesh lacks or keeps in a form its loader
// does not read is read at the position's place instead, which every vertex holds eight bytes
// of, and of a second word that the form does not have the first is read again: every load is
// of the vertex's own bytes whatever the layout, and none waits for a test.
DebrisVertex LoadDebrisVertex(DebrisDraw draw, uint instance) {
    const bool half_position = (draw.position >> 8) == MeshFormatRgba16Float;
    const bool has_texcoord = (draw.texcoord >> 8) == MeshFormatRg16Sint;
    const bool has_normal = (draw.normal >> 8) != 0u;
    const bool has_tangent = (draw.tangent >> 8) != 0u;
    const uint color_format = draw.vertex_color >> 8;
    MeshWords position_at = DebrisElement(draw, draw.position);
    MeshWords texcoord_at = DebrisElement(draw, has_texcoord ? draw.texcoord : draw.position);
    MeshWords normal_at = DebrisElement(draw, has_normal ? draw.normal : draw.position);
    MeshWords tangent_at = DebrisElement(draw, has_tangent ? draw.tangent : draw.position);
    MeshWords color_at =
        DebrisElement(draw, color_format != 0u ? draw.vertex_color : draw.position);
    SetupRecord record = SetupRecord(AddressAt(setups_address, draw.list + instance, SetupBytes));

    const uvec3 position_words = uvec3(position_at.words[0], position_at.words[1],
                                       position_at.words[half_position ? 1u : 2u]);
    const uint texcoord_word = texcoord_at.words[0];
    const uint normal_word = normal_at.words[0];
    const uvec2 tangent_words = uvec2(tangent_at.words[0], tangent_at.words[1]);
    const uvec2 color_words =
        uvec2(color_at.words[0], color_at.words[color_format == MeshFormatRgba8Unorm ? 0u : 1u]);
    const vec4 place = record.values[0];
    const vec4 scale = record.values[1];
    const vec4 emitter_place = record.values[2];
    const vec4 view_place = record.values[3];
    const vec4 color = record.values[4];
    const vec4 turn = record.values[5];
    const vec4 spin_cos = record.values[6];
    const vec4 spin_sin = record.values[7];
    const vec4 emitter_turn = record.values[8];
    const uvec4 words = record.words;

    DebrisVertex vertex;
    vertex.position =
        half_position ? vec3(unpackHalf2x16(position_words.x), unpackHalf2x16(position_words.y).x)
                      : uintBitsToFloat(position_words);
    vertex.texcoord = has_texcoord ? ivec2(int(texcoord_word << 16) >> 16, int(texcoord_word) >> 16)
                                   : ivec2(0);
    vertex.normal = has_normal ? vec3(unpackHalf2x16((normal_word << 4) & 0x7ff0u).x,
                                      unpackHalf2x16((normal_word >> 7) & 0x7ff0u).x,
                                      unpackHalf2x16((normal_word >> 17) & 0x7fe0u).x)
                               : vec3(0.5);
    vertex.tangent =
        has_tangent ? vec4(unpackHalf2x16(tangent_words.x), unpackHalf2x16(tangent_words.y))
                    : vec4(0.0);
    vertex.color = vec4(1.0);
    if (color_format == MeshFormatRgba8Unorm) {
        vertex.color = unpackUnorm4x8(color_words.x);
    } else if (color_format == MeshFormatRgba16Unorm) {
        vertex.color = vec4(unpackUnorm2x16(color_words.x), unpackUnorm2x16(color_words.y));
    } else if (color_format != 0u) {
        vertex.color = vec4(unpackHalf2x16(color_words.x), unpackHalf2x16(color_words.y));
    }
    const ParticleModelPoint point =
        ParticleModelPoint(true, (words.w & 1u) != 0u, vec3(0.0), color, words.x, words.y,
                           words.z, spin_cos.w, spin_sin.w, turn, spin_cos.xyz, spin_sin.xyz,
                           (words.w & 2u) != 0u, emitter_turn, vec3(0.0), view_place.w);
    vertex.setup =
        ParticleModelSetup(point, place, scale.xyz, scale.w, emitter_place, view_place.xyz);
    return vertex;
}

// Every load is of the material's record or of the list, whatever the map's flags say.
DebrisSurface LoadDebrisSurface(ParticleModelPoint point) {
    DebrisSurface surface;
    surface.power = MaterialFloat(point.material, 116u);
    surface.flags = MaterialWord(point.material, 120u);
    surface.first_frame = MaterialFloat(point.material, 44u);
    surface.rate = MaterialFloat(point.material, 48u);
    surface.listed = TableVector(color_address, point.emitter, EmitterCount, 16u, 0u).xyz;
    return surface;
}

// MatrixRow of a row loaded beforehand.
float DebrisRow(vec4 row, vec3 p, float translation) {
    return fma(row.z, p.z, fma(row.y, p.y, fma(row.x, p.x, translation)));
}

vec3 DebrisView(DebrisDraw draw, vec3 p, vec3 translation) {
    return vec3(DebrisRow(draw.view_x, p, translation.x), DebrisRow(draw.view_y, p, translation.y),
                DebrisRow(draw.view_z, p, translation.z));
}

float DebrisDepthOffset(DebrisDraw draw) {
    return -draw.eye_pull * (1.0 / draw.clip_plane_z);
}

// ParticleModelAt of a stored set-up, which is a shown instance's.
ParticleModelPoint DebrisModelAt(DebrisDraw draw, ParticleModelSetup setup, vec3 mesh_position) {
    ParticleModelPoint point = setup.point;
    const vec3 turned = TurnedMeshPoint(setup.place, setup.scale, point.turn, mesh_position);
    const vec3 translation = vec3(draw.view_x.w, draw.view_y.w, draw.view_z.w);
    if (point.view_turn) {
        point.view = DebrisView(draw, setup.view_place, translation + turned);
        return point;
    }
    point.world = SpunPosition(turned, point.spin_cos, point.spin_sin, setup.place.xyz,
                               point.emitter_frame, setup.place_scale, point.emitter_turn,
                               setup.emitter_place.xyz);
    point.view = DebrisView(draw, point.world, translation);
    return point;
}

// ModelClip.
vec4 DebrisModelClip(DebrisDraw draw, ParticleModelPoint point) {
    vec4 clip = vec4(DebrisRow(draw.clip_x, point.view, draw.clip_x.w),
                     DebrisRow(draw.clip_y, point.view, draw.clip_y.w),
                     DebrisRow(draw.clip_z, point.view, draw.clip_z.w),
                     DebrisRow(draw.clip_w, point.view, draw.clip_w.w));
    if (point.view_turn || draw.eye_pull != 0.0) {
        clip.z = 2.0 * DebrisDepthOffset(draw) + clip.z;
    }
    return clip;
}

// MovedView.
vec3 DebrisMovedView(DebrisDraw draw, ParticleModelPoint point) {
    vec3 view = point.view;
    if (!point.view_turn && draw.eye_pull != 0.0) {
        const vec3 projected = vec3(DebrisRow(draw.clip_x, view, draw.clip_x.w),
                                    DebrisRow(draw.clip_y, view, draw.clip_y.w),
                                    DebrisRow(draw.clip_z, view, draw.clip_z.w));
        const vec3 moved = vec3(projected.xy, 2.0 * DebrisDepthOffset(draw) + projected.z);
        view = vec3(DebrisRow(draw.back_x, moved, draw.back_x.w),
                    DebrisRow(draw.back_y, moved, draw.back_y.w),
                    DebrisRow(draw.back_z, moved, draw.back_z.w));
    }
    return view;
}

// ParticleNormal.
vec3 DebrisNormal(DebrisDraw draw, ParticleModelPoint point, vec3 n) {
    const vec3 turned = Turned(point.turn, n);
    if (point.view_turn) {
        return turned;
    }
    const vec3 c = point.spin_cos;
    const vec3 s = point.spin_sin;
    const float u = fma(c.x, turned.z, turned.y * -s.x);
    const float v = fma(c.y, turned.x, s.y * -u);
    const float w = fma(turned.z, s.x, c.x * turned.y);
    vec3 spun = vec3(fma(w, s.z, v * c.z), fma(c.z, w, s.z * -v), fma(turned.x, s.y, u * c.y));
    if (point.emitter_frame) {
        spun = Turned(point.emitter_turn, spun);
    }
    const vec3 view =
        vec3(fma(draw.view_x.z, spun.z, fma(draw.view_x.y, spun.y, draw.view_x.x * spun.x)),
             fma(draw.view_y.z, spun.z, fma(draw.view_y.y, spun.y, draw.view_y.x * spun.x)),
             fma(draw.view_z.z, spun.z, fma(draw.view_z.y, spun.y, draw.view_z.x * spun.x)));
    return (1.0 / sqrt(fma(view.z, view.z, fma(view.y, view.y, view.x * view.x)))) * view;
}

// MapCoordinates of map 0.
vec2 DebrisCoordinates(ParticleModelPoint point, DebrisSurface surface, ivec2 texcoord) {
    const vec4 window =
        MapWindowOf(point.material, point.seed, point.t, point.elapsed, 0u, surface.power,
                    surface.flags, surface.first_frame, surface.rate);
    const vec2 place = (1.0 / 1024.0) * vec2(texcoord);
    return vec2(fma(place.x, window.z - window.x, window.x),
                fma(place.y, window.w - window.y, window.y));
}

// The fog colour of a fade along the mesh's height: vertex constants 48 to 50 towards 52 to 54
// by clamp(c55 (height - c51)).
vec3 DebrisFog(DebrisDraw draw, float height) {
    const float fade =
        clamp(fma(draw.fog_high.w, height, -draw.fog_low.w * draw.fog_high.w), 0.0, 1.0);
    return fma(draw.fog_high.xyz - draw.fog_low.xyz, vec3(fade), draw.fog_low.xyz);
}

// ListedColor of the entry loaded beforehand.
vec4 DebrisListedColor(DebrisDraw draw, vec3 listed, vec4 color) {
    if (draw.listed_colors >= uintBitsToFloat(0x3f7ffffeu)) {
        color.rgb = listed * color.rgb;
    }
    return color;
}
#endif
