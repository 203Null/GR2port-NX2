// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The shadow pass's time budget, in the programs built with SHADOW_BUDGET: once the device clock
// passes the deadline shadow_budget.comp wrote as the pass began, each vertex lands outside the
// map. The pass then ends with its shadows cut short instead of running until the device is
// lost. The deadline sits at ShadowBudgetOffset in the frame's Shadows block.

#ifndef SHADOW_BUDGET_GLSL
#define SHADOW_BUDGET_GLSL

#include "address.glsl"

const uint ShadowBudgetOffset = 688u;

#ifdef SHADOW_BUDGET
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_realtime_clock : require

layout(buffer_reference, std430, buffer_reference_align = 8) readonly buffer ShadowBudget {
    uvec2 deadline;
};

vec4 ShadowBudgeted(vec4 position, Address record) {
    const uvec2 now = clockRealtime2x32EXT();
    const uvec2 deadline = ShadowBudget(record).deadline;
    const bool passed = now.y > deadline.y || (now.y == deadline.y && now.x > deadline.x);
    return passed ? vec4(2.0, 2.0, 2.0, 1.0) : position;
}
#else
#define ShadowBudgeted(position, record) (position)
#endif

#endif
