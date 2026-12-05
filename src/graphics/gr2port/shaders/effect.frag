// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The game's effect pixel program 0x1baf378, an effect model: the effect material
// (effect_material.glsl) with the material's constants at the effect draw and its maps in the
// effect mesh, the colour times the output's colour scale and premultiplied by the alpha. The
// depth is 1 less the material's depth.
#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_nonuniform_qualifier : require
#include "address.glsl"

#include "texture_slots.glsl"
layout(set = 0, binding = 0) uniform texture2D textures[];
layout(set = 0, binding = 1) uniform sampler texture_sampler;
layout(set = 1, binding = 0) uniform texture2D depth_texture;
layout(set = 1, binding = 1) uniform sampler depth_sampler;
layout(set = 1, binding = 2) uniform texture2D background_texture;
layout(set = 1, binding = 3) uniform sampler background_sampler;

layout(push_constant) uniform Push {
    Address draws_address;
    Address lights_address;
    Address point_lights_address;
    Address light_grid_address;
    // The draw's record, which each draw pushes.
    Address draw_address;
};

#include "particle_lit.glsl"

// The colour; the tangent, and its w; the normal, and the world position's x; the world
// position's y and z, and the view position's x and y; the view position's z, and the texture
// coordinates.
layout(location = 0) in vec4 attr0;
layout(location = 1) in vec4 attr1;
layout(location = 2) in vec4 attr2;
layout(location = 3) in vec4 attr3;
layout(location = 4) in vec4 attr4;
layout(location = 0) out vec4 color0;

// Scene::EffectDraw (784 bytes): the material's pixel constants from word 104, the effect mesh's
// colour maps from word 190.
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer EffectDrawWords {
    uint words[];
};

// main copies the record's words here before anything tests one. The record's address is a
// constant of the draw, so the copies can load once a draw; a load past a test is paid by every
// pixel, which waits for it.
float g_constants[70];
uint g_maps[4];

float EffectConstant(uint word) {
    return g_constants[word];
}

uint EffectMap(uint map) {
    return g_maps[map];
}

vec3 EffectBackground(vec2 place) {
    return textureLod(sampler2D(background_texture, background_sampler), place, 0.0).rgb;
}

// The game's size, the material's words 0 and 1, scaled to the depth texture's.
vec2 EffectGameSize() {
    return vec2(EffectConstant(0u), EffectConstant(1u));
}

float EffectSceneDepth(ivec2 pixel) {
    const vec2 target = vec2(textureSize(sampler2D(depth_texture, depth_sampler), 0));
    const ivec2 at = ivec2((vec2(pixel) + 0.5) * (target / EffectGameSize()));
    return 1.0 - texelFetch(sampler2D(depth_texture, depth_sampler), at, 0).x;
}

#include "effect_material.glsl"

void main() {
    EffectDrawWords record = EffectDrawWords(draw_address);
    g_constants[0] = uintBitsToFloat(record.words[104u]);
    g_constants[1] = uintBitsToFloat(record.words[105u]);
    g_constants[2] = uintBitsToFloat(record.words[106u]);
    g_constants[3] = uintBitsToFloat(record.words[107u]);
    g_constants[4] = uintBitsToFloat(record.words[108u]);
    g_constants[5] = uintBitsToFloat(record.words[109u]);
    g_constants[6] = uintBitsToFloat(record.words[110u]);
    g_constants[7] = uintBitsToFloat(record.words[111u]);
    g_constants[8] = uintBitsToFloat(record.words[112u]);
    g_constants[9] = uintBitsToFloat(record.words[113u]);
    g_constants[10] = uintBitsToFloat(record.words[114u]);
    g_constants[11] = uintBitsToFloat(record.words[115u]);
    g_constants[12] = uintBitsToFloat(record.words[116u]);
    g_constants[13] = uintBitsToFloat(record.words[117u]);
    g_constants[14] = uintBitsToFloat(record.words[118u]);
    g_constants[15] = uintBitsToFloat(record.words[119u]);
    g_constants[16] = uintBitsToFloat(record.words[120u]);
    g_constants[17] = uintBitsToFloat(record.words[121u]);
    g_constants[18] = uintBitsToFloat(record.words[122u]);
    g_constants[19] = uintBitsToFloat(record.words[123u]);
    g_constants[20] = uintBitsToFloat(record.words[124u]);
    g_constants[21] = uintBitsToFloat(record.words[125u]);
    g_constants[22] = uintBitsToFloat(record.words[126u]);
    g_constants[23] = uintBitsToFloat(record.words[127u]);
    g_constants[24] = uintBitsToFloat(record.words[128u]);
    g_constants[25] = uintBitsToFloat(record.words[129u]);
    g_constants[26] = uintBitsToFloat(record.words[130u]);
    g_constants[27] = uintBitsToFloat(record.words[131u]);
    g_constants[28] = uintBitsToFloat(record.words[132u]);
    g_constants[29] = uintBitsToFloat(record.words[133u]);
    g_constants[30] = uintBitsToFloat(record.words[134u]);
    g_constants[31] = uintBitsToFloat(record.words[135u]);
    g_constants[32] = uintBitsToFloat(record.words[136u]);
    g_constants[33] = uintBitsToFloat(record.words[137u]);
    g_constants[34] = uintBitsToFloat(record.words[138u]);
    g_constants[35] = uintBitsToFloat(record.words[139u]);
    g_constants[36] = uintBitsToFloat(record.words[140u]);
    g_constants[37] = uintBitsToFloat(record.words[141u]);
    g_constants[38] = uintBitsToFloat(record.words[142u]);
    g_constants[39] = uintBitsToFloat(record.words[143u]);
    g_constants[40] = uintBitsToFloat(record.words[144u]);
    g_constants[41] = uintBitsToFloat(record.words[145u]);
    g_constants[42] = uintBitsToFloat(record.words[146u]);
    g_constants[43] = uintBitsToFloat(record.words[147u]);
    g_constants[44] = uintBitsToFloat(record.words[148u]);
    g_constants[45] = uintBitsToFloat(record.words[149u]);
    g_constants[46] = uintBitsToFloat(record.words[150u]);
    g_constants[47] = uintBitsToFloat(record.words[151u]);
    g_constants[48] = uintBitsToFloat(record.words[152u]);
    g_constants[49] = uintBitsToFloat(record.words[153u]);
    g_constants[50] = uintBitsToFloat(record.words[154u]);
    g_constants[51] = uintBitsToFloat(record.words[155u]);
    g_constants[52] = uintBitsToFloat(record.words[156u]);
    g_constants[53] = uintBitsToFloat(record.words[157u]);
    g_constants[54] = uintBitsToFloat(record.words[158u]);
    g_constants[55] = uintBitsToFloat(record.words[159u]);
    g_constants[56] = uintBitsToFloat(record.words[160u]);
    g_constants[57] = uintBitsToFloat(record.words[161u]);
    g_constants[58] = uintBitsToFloat(record.words[162u]);
    g_constants[59] = uintBitsToFloat(record.words[163u]);
    g_constants[60] = uintBitsToFloat(record.words[164u]);
    g_constants[61] = uintBitsToFloat(record.words[165u]);
    g_constants[62] = uintBitsToFloat(record.words[166u]);
    g_constants[63] = uintBitsToFloat(record.words[167u]);
    g_constants[64] = uintBitsToFloat(record.words[168u]);
    g_constants[65] = uintBitsToFloat(record.words[169u]);
    g_constants[66] = uintBitsToFloat(record.words[170u]);
    g_constants[67] = uintBitsToFloat(record.words[171u]);
    g_constants[68] = uintBitsToFloat(record.words[172u]);
    g_constants[69] = uintBitsToFloat(record.words[173u]);
    g_maps[0] = record.words[190u];
    g_maps[1] = record.words[191u];
    g_maps[2] = record.words[192u];
    g_maps[3] = record.words[193u];
    const vec2 game = EffectGameSize();
    const vec2 target = vec2(textureSize(sampler2D(depth_texture, depth_sampler), 0));
    const vec2 place = vec2(gl_FragCoord.x * game.x / target.x, gl_FragCoord.y * game.y / target.y);
    const EffectPixel pixel = EffectPixelAt(place, attr1, vec2(attr2.w, attr3.x));
    EffectLayers layers = EffectStart(attr2.xyz, attr4.yz);
    EffectLayer(layers, 0u, pixel, true);
    EffectLayer(layers, 1u, pixel, false);
    EffectLayer(layers, 2u, pixel, false);
    EffectLayer(layers, 3u, pixel, false);
    const vec4 finished = EffectFinish(layers, pixel, attr0, vec3(attr3.zw, attr4.x));
    const float scale = EffectConstant(EffectOutputScale);
    const float alpha = finished.a;
    const vec3 premultiplied = vec3(alpha * (scale * finished.r), alpha * (scale * finished.g),
                                    alpha * (scale * finished.b));
    color0 = vec4(unpackHalf2x16(packHalf2x16(premultiplied.rg)),
                  unpackHalf2x16(packHalf2x16(vec2(premultiplied.b, alpha))));
    gl_FragDepth = 1.0 - layers.depth;
}
