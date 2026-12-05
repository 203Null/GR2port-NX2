// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The GPU particle model vertex programs' particle: the mesh point scaled and turned by the
// particle, placed at the particle (or in its emitter's frame), through the view and projection,
// and its colour from the material. Include particle_gpu_vertex.glsl first.

// The point's view position, whether the turned point was added in view space (the material's
// flag 8), and the colour. Particles out of their life, dropped by the model block's level of
// detail, or without an emitter of kind 0 or 1 are not shown and give 0.
struct ParticleModelPoint {
    bool shown;
    bool view_turn;
    vec3 view;
    vec4 color;
    // For the outputs past the position: the particle's emitter, material, seed (the first
    // material plus the particle's), age t and time elapsed; its turn, the spin's cosines and
    // sines (where the turned point spun), the emitter's turn where its frame applies, the
    // world position where the turned point spun, and the particle's size (times the emitter's
    // scale in its frame).
    uint emitter;
    uint material;
    uint seed;
    float t;
    float elapsed;
    vec4 turn;
    vec3 spin_cos;
    vec3 spin_sin;
    bool emitter_frame;
    vec4 emitter_turn;
    vec3 world;
    float size;
};

// What of a particle's mesh points depends on the particle alone: the point as ParticleModel
// gives it but for its view and world positions, the particle's place and size in w, its model
// scale, the emitter's scale and place, and the place the turned point is added to in view space
// (the material's flag 8).
struct ParticleModelSetup {
    ParticleModelPoint point;
    vec4 place;
    vec3 scale;
    float place_scale;
    vec4 emitter_place;
    vec3 view_place;
};

// The mesh point scaled by the particle's size (place.w) and the scale, turned by q. With
// PARTICLE_MODEL_SIZED_MESH the size scales the mesh point first on every axis.
vec3 TurnedMeshPoint(vec4 place, vec3 scale, vec4 q, vec3 mesh_position) {
#ifdef PARTICLE_MODEL_SIZED_MESH
    const vec3 local = (place.w * mesh_position) * scale;
#else
    const vec3 local = vec3((mesh_position.x * place.w) * scale.x,
                            (place.w * scale.y) * mesh_position.y,
                            (place.w * scale.z) * mesh_position.z);
#endif
    return Turned(q, local);
}

// The turned point spun by angles of the cosines and sines about x, then y, then z, onto the
// particle's place; where emitter_frame, then scaled by place_scale, turned by emitter_turn and
// moved to emitter_place.
vec3 SpunPosition(vec3 turned, vec3 spin_cos, vec3 spin_sin, vec3 place, bool emitter_frame,
                  float place_scale, vec4 emitter_turn, vec3 emitter_place) {
    const float u = fma(spin_cos.x, turned.z, turned.y * -spin_sin.x);
    const float v = fma(spin_cos.y, turned.x, spin_sin.y * -u);
    const float w = fma(turned.z, spin_sin.x, spin_cos.x * turned.y);
    vec3 position = vec3(fma(w, spin_sin.z, fma(v, spin_cos.z, place.x)),
                         fma(-v, spin_sin.z, fma(w, spin_cos.z, place.y)),
                         fma(spin_sin.y, turned.x, fma(spin_cos.y, u, place.z)));
    if (emitter_frame) {
        position = fma(vec3(place_scale), Turned(emitter_turn, position), emitter_place);
    }
    return position;
}

// The particle's set-up, and where placed its mesh point mesh_position too.
ParticleModelSetup ParticleModelSetUp(uint particle, uint instance, bool placed,
                                      vec3 mesh_position) {
    ParticleModelPoint point = ParticleModelPoint(false, false, vec3(0.0), vec4(0.0), 0u, 0u, 0u,
                                                  0.0, 0.0, vec4(0.0), vec3(0.0), vec3(0.0),
                                                  false, vec4(0.0), vec3(0.0), 0.0);
    ParticleModelSetup setup =
        ParticleModelSetup(point, vec4(0.0), vec3(0.0), 0.0, vec4(0.0), vec3(0.0));
    vec4 color = vec4(0.0);
    const float left = ParticleFloat(particle, 7u);
    if (!(left <= 0.0)) {
        const uint particle_seed = ParticleWord(particle, 13u);
        const uint first_material = DrawWords().words[87];
        const uint seed = first_material + particle_seed;
        // Past a level of detail of 1, the instances whose hash lands half a unit off the model
        // block's mark drop out.
        bool shown = true;
        const float detail = uintBitsToFloat(ModelWords().words[0]);
        if (detail > 1.0) {
            const float hashed = float(seed) + float((instance & 0xffffu) * 256u);
            const float spread = SeedHash(GameUintOf(hashed)) * (-1.0 + detail);
            shown = !(abs(fma(uintBitsToFloat(0x3ec01c14u), -spread,
                              uintBitsToFloat(ModelWords().words[1]))) >= 0.5);
        }
        const uint emitter = ParticleWord(particle, 12u) & 0xffffffu;
        const uint kind = emitter != 0u ? EmitterWord(emitter, 10u) : 2u;
        if (shown && emitter != 0u && (kind == 0u || kind == 1u)) {
            // The particle's life from the description's shortest to longest by its hash, and
            // its age t from 0 to 1.
            const uint description = EmitterWord(emitter, 8u);
            const float shortest = DescriptionFloat(description, 39u);
            const float longest = DescriptionFloat(description, 43u);
            const float life = fma(SeedHash(particle_seed) * (longest - shortest),
                                   uintBitsToFloat(0x3ec01c14u), shortest);
            const float elapsed = life - left;
            const float t = (1.0 / life) * elapsed;
            if (!(t < 0.0) && !(t > 1.0)) {
                const uint set = EffectWord(EmitterWord(emitter, 9u), 45u) << 6;
                const uint material = first_material + set;
                point.shown = true;
                point.emitter = emitter;
                point.material = material;
                point.seed = seed;
                point.t = t;
                point.elapsed = elapsed;
                // The model's scale: the material's curve 124, or a random mix of its words 24
                // to 26 and 28 to 30.
                vec3 scale;
                const float scale_random = SeedRandom(seed + 0xd80u);
                const uint scale_curve = MaterialWord(material, 124u);
                if (scale_curve != 0u) {
                    scale = SpreadCurve(scale_curve + set, t, MaterialFloat(material, 128u),
                                        scale_random).xyz;
                } else {
                    const vec3 low = MaterialVector(material, 24u).xyz;
                    const vec3 high = MaterialVector(material, 28u).xyz;
                    scale = fma(high - low, vec3(scale_random), low);
                }
                // The colour: the material's curve 125, or a random mix of its words 16 to 19
                // and 20 to 23.
                const float color_random = SeedRandom(seed + 0x4d2u);
                const uint color_curve = MaterialWord(material, 125u);
                if (color_curve != 0u) {
                    color = SpreadCurve(color_curve + set, t, MaterialFloat(material, 129u),
                                        color_random);
                } else {
                    const vec4 low = MaterialVector(material, 16u);
                    const vec4 high = MaterialVector(material, 20u);
                    color = fma(high - low, vec4(color_random), low);
                }
                // The emitter's place and scale; with the description's flag 0x100 its scale
                // moves onto the model's (w on y, word 25 on x and z).
                const vec4 emitter_place = EmitterVector(emitter, 0u);
                float place_scale = emitter_place.w;
                if ((DescriptionWord(description, 3u) & 0x100u) != 0u) {
                    const float model_scale = EmitterFloat(emitter, 25u);
                    scale.y = emitter_place.w * scale.y;
                    place_scale = 1.0;
                    scale.z = scale.z * model_scale;
                    scale.x = scale.x * model_scale;
                }
                // The particle's turn by the description's mode: 5 angles in degrees, 2 an axis
                // and angle, 3 none, else up turned onto the particle's direction.
                const uint mode = DescriptionWord(description, 49u) & 0xffu;
                const vec4 turn = ParticleVector(particle, 8u);
                vec4 q;
                if (mode != 5u) {
                    if (mode != 2u) {
                        q = vec4(0.0, 0.0, 0.0, 1.0);
                        if (mode != 3u) {
                            const float inverse = 1.0 / sqrt(fma(
                                turn.z, turn.z, fma(turn.y, turn.y, turn.x * turn.x)));
                            const float up = inverse * turn.y;
                            if (!(up >= uintBitsToFloat(0x3f7fff58u))) {
                                q.x = 1.0;
                                q.w = 0.0;
                                if (!(up <= uintBitsToFloat(0xbf7fff58u))) {
                                    const float z = inverse * turn.z;
                                    const float x = fma(-turn.x, inverse, 0.0);
                                    const float w = sqrt(0.5 * up + 0.5);
                                    const float across = fma(x, x, z * z);
                                    const float inverse_across = 1.0 / sqrt(across);
                                    const float k = sqrt(across) * (1.0 / (2.0 * w));
                                    q = vec4((inverse_across * z) * k, 0.0,
                                             (x * inverse_across) * k, w);
                                }
                            }
                        }
                    } else {
                        const float turns = uintBitsToFloat(0x3e22f983u) * (0.5 * turn.w);
                        const float s = sin(6.283185307 * fract(turns));
                        // The driver sums the axis' x and y squares first.
                        const float axis_z = sqrt(1.0 - fma(turn.x, turn.x, turn.y * turn.y));
                        q = vec4(turn.x * s, turn.y * s, s * axis_z,
                                 cos(6.283185307 * fract(abs(turns))));
                    }
                } else {
                    q = EulerTurn(turn.xyz);
                }
                const vec4 place = ParticleVector(particle, 0u);
                const vec3 turned =
                    placed ? TurnedMeshPoint(place, scale, q, mesh_position) : vec3(0.0);
                setup.place = place;
                setup.scale = scale;
                setup.place_scale = place_scale;
                setup.emitter_place = emitter_place;
                point.turn = q;
                const bool emitter_frame = DescriptionWord(description, 18u) == 1u;
                const vec4 emitter_turn = EmitterVector(emitter, 4u);
                point.emitter_frame = emitter_frame;
                point.emitter_turn = emitter_turn;
                point.size = emitter_frame ? place.w * place_scale : place.w;
                if ((MaterialWord(material, 136u) & 0x8u) != 0u) {
                    // The material's flag 8: the turned point is added in view space, and the
                    // depth moves.
                    vec3 position = place.xyz;
                    if (emitter_frame) {
                        position = fma(vec3(place_scale), Turned(emitter_turn, position),
                                       emitter_place.xyz);
                    }
                    setup.view_place = position;
                    point.view_turn = true;
                    if (placed) {
                        point.view = ViewPosition(position, ViewTranslation() + turned);
                    }
                } else {
                    // Else the turned point spins by angles in degrees: the material's curve
                    // 126, or per axis a random start in its words 32/36/40 and 33/37/41 plus a
                    // random speed in 34/38/42 and 35/39/43 times the time elapsed.
                    vec3 angles;
                    const float spin_random = SeedRandom(seed + 0x1a57u);
                    const uint spin_curve = MaterialWord(material, 126u);
                    if (spin_curve != 0u) {
                        angles = SpreadCurve(spin_curve + set, t, MaterialFloat(material, 130u),
                                             spin_random).xyz;
                    } else {
                        const vec4 spin_x = MaterialVector(material, 32u);
                        const vec4 spin_y = MaterialVector(material, 36u);
                        const vec4 spin_z = MaterialVector(material, 40u);
                        const float z_speed =
                            fma(SeedRandom(seed + 0x1a9eu), spin_z.w - spin_z.z, spin_z.z);
                        const float z_start =
                            fma(SeedRandom(seed + 0x166fu), spin_z.y - spin_z.x, spin_z.x);
                        const float y_speed =
                            fma(SeedRandom(seed + 0x12ceu), spin_y.w - spin_y.z, spin_y.z);
                        const float y_start =
                            fma(spin_y.y - spin_y.x, SeedRandom(seed + 0xe9fu), spin_y.x);
                        const float x_speed =
                            fma(SeedRandom(seed + 0x2656u), spin_x.w - spin_x.z, spin_x.z);
                        const float x_start = fma(spin_random, spin_x.y - spin_x.x, spin_x.x);
                        angles = vec3(fma(elapsed, x_speed, x_start),
                                      fma(y_speed, elapsed, y_start),
                                      fma(elapsed, z_speed, z_start));
                    }
                    // Full angles; cos = sin(a + pi/2) with the add left to the driver.
                    const float k = uintBitsToFloat(0x3c8ef921u);
                    const float to_turns = uintBitsToFloat(0x3e22f983u);
                    const float quarter = uintBitsToFloat(0x3fc90fdbu);
                    const float cos_x =
                        sin(6.283185307 * fract(to_turns * (k * angles.x + quarter)));
                    const float sin_x = sin(6.283185307 * fract(to_turns * (k * angles.x)));
                    const float cos_y =
                        sin(6.283185307 * fract(to_turns * (k * angles.y + quarter)));
                    const float sin_y = sin(6.283185307 * fract(to_turns * (k * angles.y)));
                    const float cos_z =
                        sin(6.283185307 * fract(to_turns * (k * angles.z + quarter)));
                    const float sin_z = sin(6.283185307 * fract(to_turns * (k * angles.z)));
                    point.spin_cos = vec3(cos_x, cos_y, cos_z);
                    point.spin_sin = vec3(sin_x, sin_y, sin_z);
                    if (placed) {
                        const vec3 position =
                            SpunPosition(turned, point.spin_cos, point.spin_sin, place.xyz,
                                         emitter_frame, place_scale, emitter_turn,
                                         emitter_place.xyz);
                        point.world = position;
                        point.view = ViewPosition(position, ViewTranslation());
                    }
                }
            }
        }
    }
    point.color = color;
    setup.point = point;
    return setup;
}

ParticleModelPoint ParticleModel(uint particle, uint instance, vec3 mesh_position) {
    return ParticleModelSetUp(particle, instance, true, mesh_position).point;
}

// A shown instance's set-up as the compaction stores it for the G-buffer's debris programs, at
// the instance's place in its draw's list of the live words: the particle's place; its scale and
// the emitter's scale of the place; the emitter's place; the place a turn in view space starts
// from and the size; the colour; the turn; the spin's cosines and the part of the life; the
// spin's sines and the time lived; the emitter's turn; then the emitter, the material, the seed
// and the flags (1: turned in view space, 2: in its emitter's frame).
const uint SetupBytes = 160u;

layout(buffer_reference, std430, buffer_reference_align = 16) buffer SetupRecord {
    vec4 values[9];
    uvec4 words;
};

#ifdef PARTICLE_PUSH_COMPACTION
void StoreSetup(Address address, ParticleModelSetup setup) {
    SetupRecord record = SetupRecord(address);
    record.values[0] = setup.place;
    record.values[1] = vec4(setup.scale, setup.place_scale);
    record.values[2] = setup.emitter_place;
    record.values[3] = vec4(setup.view_place, setup.point.size);
    record.values[4] = setup.point.color;
    record.values[5] = setup.point.turn;
    record.values[6] = vec4(setup.point.spin_cos, setup.point.t);
    record.values[7] = vec4(setup.point.spin_sin, setup.point.elapsed);
    record.values[8] = setup.point.emitter_turn;
    record.words =
        uvec4(setup.point.emitter, setup.point.material, setup.point.seed,
              (setup.point.view_turn ? 1u : 0u) | (setup.point.emitter_frame ? 2u : 0u));
}
#endif

#ifdef PARTICLE_PUSH_SETUPS
// The set-up the compaction stored for instance `instance` of the draw, which it lists only if
// the instance is shown.
ParticleModelSetup StoredSetup(uint instance) {
    const uint list = RecordWords(live_instances_address).words[draw_index];
    SetupRecord record = SetupRecord(AddressAt(setups_address, list + instance, SetupBytes));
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
    const ParticleModelPoint point =
        ParticleModelPoint(true, (words.w & 1u) != 0u, vec3(0.0), color, words.x, words.y,
                           words.z, spin_cos.w, spin_sin.w, turn, spin_cos.xyz, spin_sin.xyz,
                           (words.w & 2u) != 0u, emitter_turn, vec3(0.0), view_place.w);
    return ParticleModelSetup(point, place, scale.xyz, scale.w, emitter_place, view_place.xyz);
}
#endif

// The mesh point mesh_position of the particle setup holds, as ParticleModel places it.
ParticleModelPoint ParticleModelAt(ParticleModelSetup setup, vec3 mesh_position) {
    ParticleModelPoint point = setup.point;
    if (!point.shown) {
        return point;
    }
    const vec3 turned = TurnedMeshPoint(setup.place, setup.scale, point.turn, mesh_position);
    if (point.view_turn) {
        point.view = ViewPosition(setup.view_place, ViewTranslation() + turned);
        return point;
    }
    point.world = SpunPosition(turned, point.spin_cos, point.spin_sin, setup.place.xyz,
                               point.emitter_frame, setup.place_scale, point.emitter_turn,
                               setup.emitter_place.xyz);
    point.view = ViewPosition(point.world, ViewTranslation());
    return point;
}

// A model's clip position: the view position projected, its depth moved where the turned point
// was added in view space or c_materialAttr.z is not 0.
vec4 ModelClip(ParticleModelPoint point) {
    if (!point.shown) {
        return vec4(0.0);
    }
    vec4 clip = ClipPosition(point.view);
    if (point.view_turn || DrawFloat(74u) != 0.0) {
        clip.z = 2.0 * DepthOffset() + clip.z;
    }
    return clip;
}

// The view position; where the point spun and c_materialAttr.z is not 0, its depth moved by a
// trip through c_projMat's and c_projInvMat's first three rows.
vec3 MovedView(ParticleModelPoint point) {
    vec3 view = point.view;
    if (!point.view_turn && DrawFloat(74u) != 0.0) {
        const vec3 projected = vec3(MatrixRow(16u, view, DrawFloat(19u)),
                                    MatrixRow(20u, view, DrawFloat(23u)),
                                    MatrixRow(24u, view, DrawFloat(27u)));
        const vec3 moved = vec3(projected.xy, 2.0 * DepthOffset() + projected.z);
        view = vec3(MatrixRow(48u, moved, DrawFloat(51u)), MatrixRow(52u, moved, DrawFloat(55u)),
                    MatrixRow(56u, moved, DrawFloat(59u)));
    }
    return view;
}

// The world position: where the turned point was added in view space or the depth moved, the
// (moved) view position back through the first three rows of c_viewMat's inverse (word 32).
vec3 WorldPosition(ParticleModelPoint point) {
    if (point.view_turn || DrawFloat(74u) != 0.0) {
        const vec3 view = MovedView(point);
        return vec3(MatrixRow(32u, view, DrawFloat(35u)), MatrixRow(36u, view, DrawFloat(39u)),
                    MatrixRow(40u, view, DrawFloat(43u)));
    }
    return point.world;
}

// A gem's clip position: the moved view position projected.
vec4 GemClip(ParticleModelPoint point) {
    if (!point.shown) {
        return vec4(0.0);
    }
    return ClipPosition(MovedView(point));
}

// A direction at the mesh point (n from -1 to 1) as the point turns: turned by the particle,
// then where it spun, spun (without the place), in the emitter's frame where that applies,
// through c_viewMat's rotation and normalized. Where the turned point was added in view space,
// only turned.
vec3 ParticleNormal(ParticleModelPoint point, vec3 n) {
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
        vec3(fma(DrawFloat(2u), spun.z, fma(DrawFloat(1u), spun.y, DrawFloat(0u) * spun.x)),
             fma(DrawFloat(6u), spun.z, fma(DrawFloat(5u), spun.y, DrawFloat(4u) * spun.x)),
             fma(DrawFloat(10u), spun.z, fma(DrawFloat(9u), spun.y, DrawFloat(8u) * spun.x)));
    return (1.0 / sqrt(fma(view.z, view.z, fma(view.y, view.y, view.x * view.x)))) * view;
}
