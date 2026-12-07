// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#version 460
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_GOOGLE_include_directive : require

#include "texture_slots.glsl"
layout(set = 0, binding = 0) uniform texture2D textures[];
layout(set = 1, binding = 0) uniform sampler samplers[4];

layout(push_constant) uniform Constants {
    uint picture;
    // The world's picture as the back buffer took it, stretched, before the screen drawing.
    uint stretched;
    // The world's picture at the render size.
    uint world;
};

layout(location = 0) in vec2 position;

layout(location = 0) out vec4 color;

// The frame's back buffer over the window where the back buffer is larger than the world's
// picture, through the clamping bilinear sampler. The back buffer's alpha holds the share of the
// world the screen drawing left; a draw that multiplies the world leaves the alpha alone, and the
// colour it leaves caps the share. That share of the picture comes from the world's picture
// itself, as a back buffer of the render size shows it, and not from its stretched copy.
void main() {
    const vec2 texcoord = 0.5 * position + 0.5;
    const vec4 shown =
        texture(sampler2D(textures[picture & TextureSlotMask], samplers[1]), texcoord);
    const vec3 drawn =
        texture(sampler2D(textures[stretched & TextureSlotMask], samplers[1]), texcoord).rgb;
    const vec3 direct =
        texture(sampler2D(textures[world & TextureSlotMask], samplers[1]), texcoord).rgb;
    const vec3 left = clamp(drawn * shown.a, vec3(0.0), shown.rgb);
    const bvec3 lit = greaterThan(drawn, vec3(0.0));
    const vec3 share = mix(vec3(shown.a), left / mix(vec3(1.0), drawn, lit), lit);
    color = vec4(direct * share + (shown.rgb - drawn * share), 1.0);
}
