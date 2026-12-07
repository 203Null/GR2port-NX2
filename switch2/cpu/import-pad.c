// SPDX-License-Identifier: GPL-2.0-or-later
#include "pad/gr2_pad.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int32_t pad_init_traced(void) {
    const int32_t rc = gr2PadInit();
    static _Atomic bool logged;
    if (!atomic_exchange_explicit(&logged, true, memory_order_relaxed))
        fprintf(stderr, "[Pad] init -> %#x\n", (uint32_t)rc);
    return rc;
}

static int32_t pad_open_traced(int32_t user, int32_t type, int32_t index, const void *param) {
    const int32_t rc = gr2PadOpen(user, type, index, param);
    static _Atomic bool logged;
    if (!atomic_exchange_explicit(&logged, true, memory_order_relaxed))
        fprintf(stderr, "[Pad] open user=%d type=%d -> %#x\n", user, type, (uint32_t)rc);
    return rc;
}

static int32_t pad_read_traced(int32_t handle, void *sample, int32_t count) {
    static _Atomic bool logged;
    if (!atomic_exchange_explicit(&logged, true, memory_order_relaxed))
        fprintf(stderr, "[Pad] read handle=%d count=%d\n", handle, count);
    return gr2PadRead(handle, sample, count);
}

static int32_t pad_read_state_traced(int32_t handle, void *sample) {
    static _Atomic bool logged;
    if (!atomic_exchange_explicit(&logged, true, memory_order_relaxed))
        fprintf(stderr, "[Pad] read_state handle=%d\n", handle);
    return gr2PadReadState(handle, sample);
}

static int32_t pad_set_light_bar(int32_t handle, const void *color) {
    (void)handle;
    (void)color;
    return 0;
}

uintptr_t gr2_hid_pad_import(const char *module, const char *nid) {
    if (strcmp(module, "libScePad") != 0)
        return 0;
    static const struct { const char *nid; uintptr_t address; } bindings[] = {
        {"hv1luiJrqQM", (uintptr_t)pad_init_traced},
        {"xk0AcarP3V4", (uintptr_t)pad_open_traced},
        {"u1GRHp+oWoY", (uintptr_t)gr2PadGetHandle},
        {"6ncge5+l5Qs", (uintptr_t)gr2PadClose},
        {"q1cHNfGycLI", (uintptr_t)pad_read_traced},
        {"YndgXqQVV7c", (uintptr_t)pad_read_state_traced},
        {"gjP9-KQzoUk", (uintptr_t)gr2PadInformation},
        {"yFVnOdGxvZY", (uintptr_t)gr2PadVibration},
        {"clVvL4ZDntw", (uintptr_t)gr2PadMotion},
        {"vDLMoJLde8I", (uintptr_t)gr2PadTilt},
        {"r44mAxdSG+U", (uintptr_t)gr2PadDeadband},
        {"rIZnR6eSpvk", (uintptr_t)gr2PadResetOrientation},
        {"RR4novUEENY", (uintptr_t)pad_set_light_bar},
    };
    for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
        if (strcmp(nid, bindings[i].nid) == 0)
            return bindings[i].address;
    return 0;
}
