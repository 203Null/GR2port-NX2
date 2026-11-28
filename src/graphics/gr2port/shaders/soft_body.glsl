// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The SoftBody jobs of the scene packet, laid out as Scene::SoftBodyJob, and the state of an
// instance's particles.

#include "effectors.glsl"

layout(push_constant) uniform Push {
    Address jobs;
    Address effectors;
    Address grid;
};

const uint JobBytes = 384u;

layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer SoftBodyJob {
    Address skinned;
    Address particles;
    Address constraints;
    Address map;
    Address state;
    Address destination;
    uint reset;
    uint padding[3];
    uvec4 constants[15];
    uvec4 write[5];
};

// An instance's particles: a flag the write pass sets once they hold positions, then {position,
// previous position} per particle. The simulate pass reads positions that other invocations
// store while it runs, as the game's program does.
layout(buffer_reference, std430, buffer_reference_align = 16) coherent buffer State {
    uint valid;
    uint unused[7];
    vec4 particles[];
};

// The workgroup's job.
SoftBodyJob Job() {
    return SoftBodyJob(AddressAt(jobs, gl_WorkGroupID.y, JobBytes));
}

uint Word(SoftBodyJob job, uint i) {
    return job.constants[i / 4u][i % 4u];
}

float Constant(SoftBodyJob job, uint i) {
    return uintBitsToFloat(Word(job, i));
}

// The three constants from i, a multiple of 4.
vec3 ConstantVector(SoftBodyJob job, uint i) {
    return uintBitsToFloat(job.constants[i / 4u].xyz);
}

// The matrix of the 16 constants from i, a multiple of 4: the game's matrices are column-major.
mat4 ConstantMatrix(SoftBodyJob job, uint i) {
    return mat4(uintBitsToFloat(job.constants[i / 4u]), uintBitsToFloat(job.constants[i / 4u + 1u]),
                uintBitsToFloat(job.constants[i / 4u + 2u]),
                uintBitsToFloat(job.constants[i / 4u + 3u]));
}
