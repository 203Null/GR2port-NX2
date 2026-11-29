// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The GPU particle pixel programs' push constants, included before particle_pixel.glsl: the draws,
// then the particles, the emitters, the effects, the descriptions and the materials. Programs that
// define PARTICLE_PUSH_LIGHTS also take the colours, the light, the fog, the instances, the point
// lights, their grid and the shadow pass's budget record (shadow_budget.glsl).

#include "address.glsl"

#define PARTICLE_GPU_PUSH
layout(push_constant) uniform Push {
    Address draws_address;
    Address particle_address;
    Address emitter_address;
    Address effect_address;
    Address description_address;
    Address material_address;
#ifdef PARTICLE_PUSH_LIGHTS
    Address color_address;
    Address light_address;
    Address fog_address;
    Address instance_address;
    Address point_lights_address;
    Address light_grid_address;
    Address shadow_budget_address;
#endif
};

#include "particle_pools.glsl"
