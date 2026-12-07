// SPDX-License-Identifier: GPL-2.0-or-later
#include "gnm-state.h"
#include <pthread.h>
#include <string.h>
#include "gnm-draw-state.h"

enum { HardwareStateDwords = 0x100 };

static uint32_t pm4_header(uint32_t opcode, uint32_t body_dwords, bool compute) {
    return UINT32_C(0xc0000000) | ((body_dwords - 1) << 16) | (opcode << 8) |
           ((uint32_t)compute << 1);
}

static uint32_t *set_compute_register(uint32_t *packet, uint32_t reg, uint32_t value) {
    *packet++ = pm4_header(0x76, 2, true); // SET_SH_REG
    *packet++ = reg;
    *packet++ = value;
    return packet;
}

uint32_t gr2_gnm_dispatch_init_default_hardware_state(uintptr_t commands, uint32_t capacity,
                                                       bool neo, Gr2GuestWrite write, void *context) {
    if (!commands || commands % sizeof(uint32_t) || capacity < HardwareStateDwords || !write) {
        return 0;
    }
    uint32_t words[24];
    // COMPUTE_STATIC_THREAD_MGMT_SE0 through SE3, then COMPUTE_RESOURCE_LIMITS.
    uint32_t *end = set_compute_register(words, 0x216, UINT32_MAX);
    end = set_compute_register(end, 0x217, UINT32_MAX);
    if (neo) {
        end = set_compute_register(end, 0x219, UINT32_MAX);
        end = set_compute_register(end, 0x21a, UINT32_MAX);
    }
    end = set_compute_register(end, 0x215, 0x170);
    *end++ = pm4_header(0x58, 6, false); // ACQUIRE_MEM
    *end++ = 0x28000000;
    *end++ = 0;
    *end++ = 0;
    *end++ = 0;
    *end++ = 0;
    *end++ = 0xa;
    // The NOP covers the rest of the 256-dword packet. The driver writes its first payload
    // word and leaves the padding alone.
    *end++ = pm4_header(0x10, neo ? 0xe9 : 0xef, false);
    *end++ = 0;
    const size_t bytes = (size_t)(end - words) * sizeof(*words);
    return write(commands, words, bytes, context) ? HardwareStateDwords : 0;
}

uint32_t gr2_gnm_draw_init_default_hardware_state_350(uintptr_t commands, uint32_t capacity,
                                                       bool neo, Gr2GuestWrite write, void *context) {
    if (!commands || commands % sizeof(uint32_t) || capacity < HardwareStateDwords || !write) {
        return 0;
    }
    enum { ClearDwords = sizeof(ClearState) / sizeof(uint32_t) };
    uint32_t words[ClearDwords + sizeof(DrawStateNeo) / sizeof(uint32_t) + 2];
    const uint32_t *sequence = neo ? DrawStateNeo : DrawStateOrbis;
    const size_t sequence_bytes = neo ? sizeof(DrawStateNeo) : sizeof(DrawStateOrbis);
    memcpy(words, ClearState, sizeof(ClearState));
    memcpy(words + ClearDwords, sequence, sequence_bytes);
    const size_t body = ClearDwords + sequence_bytes / sizeof(uint32_t);
    words[body] = pm4_header(0x10, HardwareStateDwords - body - 1, false);
    words[body + 1] = 0;
    return write(commands, words, (body + 2) * sizeof(uint32_t), context) ?
               HardwareStateDwords : 0;
}

int32_t gr2_gnm_map_compute_queue(uint32_t pipe, uint32_t queue, uintptr_t ring,
                                   uint32_t ring_dwords, uintptr_t read_ptr,
                                   Gr2GuestReadable readable, Gr2GuestWrite write, void *context) {
    enum { UserPipes = 7, QueuesPerPipe = 8 };
    const size_t ring_bytes = (size_t)ring_dwords * sizeof(uint32_t);
    if (pipe >= UserPipes) return (int32_t)UINT32_C(0x80d17000);
    if (queue >= QueuesPerPipe) return (int32_t)UINT32_C(0x80d17001);
    if (!ring_dwords || (ring_dwords & (ring_dwords - 1)) != 0)
        return (int32_t)UINT32_C(0x80d17002);
    if (!ring || ring % 256 != 0 || ring_bytes - 1 > UINTPTR_MAX - ring ||
        !readable || !readable(ring, ring_bytes, context))
        return (int32_t)UINT32_C(0x80d17003);
    if (!read_ptr || read_ptr % sizeof(uint32_t) != 0 || !write)
        return (int32_t)UINT32_C(0x80d17004);

    static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    static int32_t mapped_queues;
    const uint32_t initial_offset = 0;
    pthread_mutex_lock(&mutex);
    int32_t id = (int32_t)UINT32_C(0x80d170ff);
    if (mapped_queues < UserPipes * QueuesPerPipe) {
        if (write(read_ptr, &initial_offset, sizeof(initial_offset), context)) {
            // As in GR2port's native backend, only the virtual number is retained.
            id = ++mapped_queues;
        } else {
            id = (int32_t)UINT32_C(0x80d17004);
        }
    }
    pthread_mutex_unlock(&mutex);
    return id;
}

int32_t gr2_gnm_submit_eop_flip(uint32_t handle, uint32_t buffer, uint32_t mode, int64_t arg,
                                Gr2SubmitEopFlip flip, void *context) {
    if (!flip) {
        return (int32_t)UINT32_C(0x80d11000);
    }
    // The guest's PM4 commands are replaced by native capture and frame label writers.
    const int32_t result = flip((int32_t)handle, buffer, mode, arg, context);
    return result == (int32_t)UINT32_C(0x80290012) ? (int32_t)UINT32_C(0x80d11081) : result;
}
