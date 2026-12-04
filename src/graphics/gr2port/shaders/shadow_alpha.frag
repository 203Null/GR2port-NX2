// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#version 460
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_GOOGLE_include_directive : require

#include "surface.glsl"

layout(location = 0) in vec2 texcoord;
layout(location = 1) flat in uint texture_index;
layout(location = 2) flat in float alpha_reference;
layout(location = 3) flat in float fade;

// The game's caster program: the fragments its screen door shuts while a prop fades let the light
// through, and so do texels with less alpha than the caster's reference.
void main() {
    const float alpha = Sample(texture_index, texcoord).a;
    if (ScreenDoorShut(fade) || alpha < alpha_reference) {
        discard;
    }
}
