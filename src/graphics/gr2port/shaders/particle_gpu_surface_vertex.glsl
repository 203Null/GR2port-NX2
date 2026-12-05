// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// What the GPU particle surface vertex programs add past the model's point: the texture
// coordinates of the material's flipbook frame or scrolled window, the vertex constants, and the
// emitter's entry in the colour list.
// Include particle_gpu_model_vertex.glsl first.

// The vertex constants (Scene::ParticleDraw at byte 464).
float VertexConstant(uint word) {
    return DrawFloat(116u + word);
}

// The game's unsigned division: all ones for a divisor of 0.
uint GameDivide(uint n, uint d) {
    return d != 0u ? n / d : 0xffffffffu;
}

// The window of map 0 to 3 that its texture coordinates span. Its time is the age t through
// the material's power curve (word 116 + map: t^p from p = 0, 1 - (1 - t)^-p below), or with
// flag 2 of word 120 + map the time elapsed. With that word's bits 6 and 7 the window scrolls:
// a random start in words 52 and 84 (+ 4 map) plus a random speed in 68 and 100 (+ 4 map)
// times the time; else it is the frame of a flipbook of bits 8 to 15 frames across and 16 to
// 23 down, the frame word 44 + map (plus with flag 1 a random share of all frames) plus word
// 48 + map times the time.
vec4 MapWindow(uint material, uint seed, float t, float elapsed, uint map) {
    const float power = MaterialFloat(material, 116u + map);
    float curved;
    if (0.0 <= power) {
        curved = exp2(power * log2(abs(t)));
    } else {
        curved = 1.0 - exp2(-power * log2(abs(clamp(1.0 - t, 0.0, 1.0))));
    }
    const uint flags = MaterialWord(material, 120u + map);
    const float time = bitfieldExtract(flags, 2, 1) > 0u ? elapsed : curved;
    vec4 window;
    if (bitfieldExtract(flags, 6, 2) != 0u) {
        const float random = SeedRandom(seed + 0x1a8eu);
        const uint words = 4u * map;
        const vec4 speed_low = MaterialVector(material, 68u + words);
        const vec4 start_low = MaterialVector(material, 52u + words);
        const vec4 speed =
            fma(vec4(random), MaterialVector(material, 100u + words) - speed_low, speed_low);
        const vec4 start =
            fma(vec4(random), MaterialVector(material, 84u + words) - start_low, start_low);
        window = fma(vec4(time), speed, start);
    } else {
        const uint across = bitfieldExtract(flags, 8, 8);
        const uint down = bitfieldExtract(flags, 16, 8);
        float first = 0.0;
        if (bitfieldExtract(flags, 1, 1) != 0u) {
            first = uintBitsToFloat(0x3ec01c14u) *
                    (SeedHash(seed + 0x1a8eu) * float(across * down));
        }
        const float to_across = 1.0 / float(across);
        const float to_down = 1.0 / float(down);
        const uint frame = GameUintOf(fma(time, MaterialFloat(material, 48u + map),
                                          MaterialFloat(material, 44u + map) + first));
        const uint line = GameDivide(frame, across);
        const uint column = frame - line * across;
        const uint row = line - GameDivide(line, down) * down;
        // The driver leaves the next frame's edges unfused.
        precise const float next_column = to_across * float(column) + to_across;
        precise const float next_row = float(row) * to_down + to_down;
        window = vec4(float(column) * to_across, float(row) * to_down, next_column, next_row);
    }
    return window;
}

// MapWindow, to be kept in step with it, of words loaded beforehand:
// the map's power (word 116 + map), flags (120 + map), first frame (44 + map) and frames a time
// (48 + map).
vec4 MapWindowOf(uint material, uint seed, float t, float elapsed, uint map, float power,
                 uint flags, float first_frame, float rate) {
    float curved;
    if (0.0 <= power) {
        curved = exp2(power * log2(abs(t)));
    } else {
        curved = 1.0 - exp2(-power * log2(abs(clamp(1.0 - t, 0.0, 1.0))));
    }
    const float time = bitfieldExtract(flags, 2, 1) > 0u ? elapsed : curved;
    vec4 window;
    if (bitfieldExtract(flags, 6, 2) != 0u) {
        const float random = SeedRandom(seed + 0x1a8eu);
        const uint words = 4u * map;
        const vec4 speed_low = MaterialVector(material, 68u + words);
        const vec4 start_low = MaterialVector(material, 52u + words);
        const vec4 speed =
            fma(vec4(random), MaterialVector(material, 100u + words) - speed_low, speed_low);
        const vec4 start =
            fma(vec4(random), MaterialVector(material, 84u + words) - start_low, start_low);
        window = fma(vec4(time), speed, start);
    } else {
        const uint across = bitfieldExtract(flags, 8, 8);
        const uint down = bitfieldExtract(flags, 16, 8);
        float first = 0.0;
        if (bitfieldExtract(flags, 1, 1) != 0u) {
            first = uintBitsToFloat(0x3ec01c14u) *
                    (SeedHash(seed + 0x1a8eu) * float(across * down));
        }
        const float to_across = 1.0 / float(across);
        const float to_down = 1.0 / float(down);
        const uint frame = GameUintOf(fma(time, rate, first_frame + first));
        const uint line = GameDivide(frame, across);
        const uint column = frame - line * across;
        const uint row = line - GameDivide(line, down) * down;
        // The driver leaves the next frame's edges unfused.
        precise const float next_column = to_across * float(column) + to_across;
        precise const float next_row = float(row) * to_down + to_down;
        window = vec4(float(column) * to_across, float(row) * to_down, next_column, next_row);
    }
    return window;
}

// Map 0 to 3's texture coordinates at the mesh's (in 1/1024 units) within its window.
vec2 MapCoordinates(ParticleModelPoint point, uint map, ivec2 texcoord) {
    const vec4 window = MapWindow(point.material, point.seed, point.t, point.elapsed, map);
    const vec2 place = (1.0 / 1024.0) * vec2(texcoord);
    return vec2(fma(place.x, window.z - window.x, window.x),
                fma(place.y, window.w - window.y, window.y));
}

// The parallax shift of a view position on a surface: its shares along the tangent and along
// the bitangent (cross(normal, tangent) times the tangent's w) over its share along the normal,
// times 0.1. Plain products and sums: the driver fuses them as it does the game's.
vec2 ParallaxShift(vec3 view, vec3 normal, vec4 tangent) {
    const float to_normal = 1.0 / (view.x * normal.x + (normal.y * view.y + view.z * normal.z));
    const vec3 bitangent = vec3(normal.z * -tangent.y + tangent.z * normal.y,
                                normal.x * -tangent.z + tangent.x * normal.z,
                                normal.y * -tangent.x + tangent.y * normal.x);
    const float along_tangent =
        tangent.x * view.x + (tangent.y * view.y + view.z * tangent.z);
    const float along_bitangent =
        view.x * bitangent.x + (view.y * bitangent.y + bitangent.z * view.z);
    return vec2(0.1 * (to_normal * along_tangent),
                0.1 * ((tangent.w * to_normal) * along_bitangent));
}

// The colour times the emitter's entry in the colour list (16 bytes an emitter) where
// c_materialAttr2.x reaches 1 - 2^-23.
vec4 ListedColor(uint emitter, vec4 color) {
    if (DrawFloat(76u) >= uintBitsToFloat(0x3f7ffffeu)) {
        // Past the list, which holds an entry an emitter of the pool, the entry reads 0.
        const vec3 listed = TableVector(color_address, emitter, EmitterCount, 16u, 0u).xyz;
        color.rgb = listed * color.rgb;
    }
    return color;
}
