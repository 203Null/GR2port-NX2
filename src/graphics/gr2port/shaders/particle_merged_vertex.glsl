// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The debris G-buffer and shadow programs' draw, instance and mesh vertex, from a draw
// particle_merge.comp merged or from the draw's own. Declare mesh_vertex, define MESH_VERTEX as
// it before effect_mesh.glsl, and include particle_gpu_vertex.glsl with PARTICLE_PUSH_LIGHTS
// first.

// Sets draw_index and mesh_vertex, and gives the instance. A merged draw's base instance is odd:
// half of it is the live word of the run's first slot, and the index holds the slot in its upper
// 16 bits, whose word holds the draw over the instance, and the mesh vertex in its lower 16.
uint DebrisInstance() {
    const uint base = uint(gl_BaseInstance);
    if ((base & 1u) != 0u) {
        const uint index = uint(gl_VertexIndex);
        const uint slot = RecordWords(live_instances_address).words[(base >> 1) + (index >> 16)];
        draw_index = slot >> 20;
        mesh_vertex = index & 0xffffu;
        return slot & 0xfffffu;
    }
    draw_index = base >> 20;
    mesh_vertex = uint(gl_VertexIndex);
    return LiveInstance(uint(gl_InstanceIndex) & 0xfffffu);
}
