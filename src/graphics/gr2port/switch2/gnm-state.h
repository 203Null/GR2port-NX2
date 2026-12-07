// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "frame-hook.h"

#ifdef __cplusplus
extern "C" {
#endif

// sceGnmDispatchInitDefaultHardwareState (nF6bFRUBRAU). Sizes are in dwords.
uint32_t gr2_gnm_dispatch_init_default_hardware_state(uintptr_t commands, uint32_t capacity,
                                                       bool neo, Gr2GuestWrite write, void *context);
// sceGnmDrawInitDefaultHardwareState350 (yb2cRhagD1I).
uint32_t gr2_gnm_draw_init_default_hardware_state_350(uintptr_t commands, uint32_t capacity,
                                                       bool neo, Gr2GuestWrite write, void *context);

// sceGnmMapComputeQueue (29oKvKXzEZo).
int32_t gr2_gnm_map_compute_queue(uint32_t pipe, uint32_t queue, uintptr_t ring,
                                   uint32_t ring_dwords, uintptr_t read_ptr,
                                   Gr2GuestReadable readable, Gr2GuestWrite write, void *context);

typedef int32_t (*Gr2SubmitEopFlip)(int32_t handle, uint32_t buffer, uint32_t mode, int64_t arg,
                                     void *context);
// Shared by sceGnmSubmitAndFlipCommandBuffers and its ForWorkload variant.
int32_t gr2_gnm_submit_eop_flip(uint32_t handle, uint32_t buffer, uint32_t mode, int64_t arg,
                                Gr2SubmitEopFlip flip, void *context);

#ifdef __cplusplus
}
#endif
