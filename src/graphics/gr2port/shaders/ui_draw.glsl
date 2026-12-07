// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// Scene::UiDraw, the block of a screen draw that the UI programs read, and the push constant that
// holds the address of the draws' blocks and the run's values.

#extension GL_EXT_buffer_reference : require
#include "address.glsl"

struct UiAttribute {
    Address address;
    uint stride;
    uint format;
};
layout(buffer_reference, std430, buffer_reference_align = 8) readonly buffer UiDraw {
    Address indices;
    Address vertex_constants;
    Address vertex_palette;
    Address pixel_constants;
    uint draw_textures[2];
    uint draw_samplers[2];
    UiAttribute attributes[6];
    uint index_bits;
    uint first_index;
    uint flags;
    // The rows of 16 bytes the palette holds; 0 leaves them unbounded.
    uint palette_rows;
};
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer UiConstants {
    float constants[];
};
layout(push_constant) uniform Push {
    Address draws_address;
    // ui_text.glsl's: the text's scale; the fit scale, 1 on an axis that keeps the game's layout;
    // the target's size; and the run's viewport, x, y, width and height.
    vec2 text_scale;
    vec2 fit_scale;
    vec2 target_size;
    vec4 viewport;
    // The game's pixels per pixel of the target's image, which is larger than the game's target
    // where the screen drawing is drawn larger than the render size.
    vec2 pixel_scale;
    // 1 when the run's draws are strips, which ui_text.glsl and ui_stroke.vert draw as lists of
    // their triangles.
    uint strip;
    // The texture handle of the target this frame's world went into stretched, or 0; and the
    // handle of the world's picture at the render size, which ui_photo.frag's shot reads in its
    // place.
    uint stretched_world;
    uint world_picture;
};
const uint DrawBytes = 160u;
