// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The game's UI program 0x1b11ef0: as 0x1b11508, with a second pair of texture coordinates passed
// on as the draw gives them and the colour in the fourth slot.
#version 460
#extension GL_GOOGLE_include_directive : require

#include "ui_transform.glsl"

layout(location = 0) out vec4 attr0;
layout(location = 1) out vec4 attr1;

// A blanked block has no constants and draws nothing.
bool Blanked(UiDraw draw) {
    return IsNull(draw.vertex_constants);
}

vec4 Position(UiDraw draw, uint vertex) {
    return TransformPosition(VertexConstants(draw), Attribute(draw, 0u, vertex).xyz);
}

void Outputs(UiDraw draw, uint vertex) {
    UiConstants constants = VertexConstants(draw);
    attr1 = vec4(TransformTexture(constants, Attribute(draw, 1u, vertex).xy),
                 Attribute(draw, 2u, vertex).xy);
    attr0 = ConstantVec4(constants, 16u) * Attribute(draw, 3u, vertex);
}

#include "ui_text.glsl"
