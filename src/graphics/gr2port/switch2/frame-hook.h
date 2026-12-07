// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum Gr2FramePhase {
    Gr2FrameBegin,
    Gr2FrameGraphComplete,
    Gr2FramePublish,
    Gr2FrameUnreadable,
} Gr2FramePhase;

typedef struct Gr2FrameSample {
    uint64_t sequence;
    uintptr_t frame_graph, view;
    uintptr_t items, keys, world_target;
    int32_t key_count;
    uint32_t item_pool_bytes;
    float world_view[16], projection[16];
} Gr2FrameSample;

// The CPU loader's readable-map check. Accepted guest addresses are identity-mapped to the host.
// The mapping must remain readable until the frame event callback returns.
typedef bool (*Gr2GuestReadable)(uintptr_t address, size_t bytes, void *context);
typedef bool (*Gr2GuestWrite)(uintptr_t address, const void *source, size_t bytes, void *context);
// A begin/complete/publish event is synchronous on the guest draw thread. Copy the sample to retain
// it. Publish without a valid world graph (for example a UI-only frame) has a null sample.
typedef void (*Gr2FrameSink)(Gr2FramePhase phase, const Gr2FrameSample *sample, void *context);

// Install after loading the boot image's AOT functions, before starting guest threads.
// Returns 0, -1 for an invalid image/call, or -2 when an AOT entry is unavailable.
int gr2_install_frame_hooks(uintptr_t main_image_base, Gr2GuestReadable readable,
                            void *read_context, Gr2FrameSink sink, void *sink_context);

// Sink for the upstream renderer. Install it once the scene ring and UI capture are initialized.
void gr2_capture_frame_event(Gr2FramePhase phase, const Gr2FrameSample *sample, void *context);
void gr2_set_capture_enabled(bool enabled);
// Install the real world capture and its mesh and texture observers. The original game UI hooks
// are separate. The renderer and guest VM must be initialized before the first draw-thread call.
int gr2_start_world_capture(uintptr_t main_image_base, Gr2GuestReadable readable, void *read_context);
// As above with the original game's screen draw items. Requires the prepared AOT UI item walk.
int gr2_start_game_capture(uintptr_t main_image_base, Gr2GuestReadable readable, void *read_context);

typedef enum Gr2GpuClock {
    Gr2GpuGlobalClock,
    Gr2GpuCoreClock,
} Gr2GpuClock;
typedef uint64_t (*Gr2ReadGpuClock)(Gr2GpuClock clock, void *context);

// The four embedded GNM label/inline write functions. The write callback is responsible for
// validating the destination's writable guest ranges. Call after registering the main AOT image.
int gr2_install_gpu_writes(uintptr_t main_image_base, Gr2GuestReadable readable, Gr2GuestWrite write,
                          Gr2ReadGpuClock clock, void *context);

#ifdef __cplusplus
}
#endif
