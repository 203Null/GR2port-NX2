// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The game's UI program 0x1b11508: the position through the matrix, the texture coordinates turned,
// and the colour times the master colour in constants 16-19.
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
    attr1 = vec4(TransformTexture(constants, Attribute(draw, 1u, vertex).xy), 0.0, 0.0);
    attr0 = ConstantVec4(constants, 16u) * Attribute(draw, 2u, vertex);
}

#include "ui_text.glsl"
