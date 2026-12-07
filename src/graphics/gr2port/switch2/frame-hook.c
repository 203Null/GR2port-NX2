// SPDX-License-Identifier: GPL-2.0-or-later
#include "frame-hook.h"

#include <stdatomic.h>
#include <string.h>

#include "cpu/guest_cpu.h"

// Match Hooks::CodeBase and the FrameGraph / NextContext entries in gr2port.cpp.
enum { CodeBase = 0x400000, FrameGraph = 0x142ec00, NextContext = 0x16147e0 };
// Exact fields already consumed by Capture::OnFrame, for a small readable snapshot.
enum {
    ViewMatrix = 0x20, ViewProjection = 0xa0, ViewKeyCount = 0xb58, ViewItemPoolBytes = 0xb5c,
    ViewItems = 0xb60, ViewKeys = 0xb70, ViewWorldTarget = 0xfe0, FrameGraphHatching = 0x91b8,
    ViewReadBytes = ViewWorldTarget + sizeof(uint64_t),
};
enum { GuestRsi = 6, GuestRdi = 7 };
static const uint8_t frame_prologue[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57};
static Gr2GuestReadable guest_readable;
static Gr2FrameSink frame_sink;
static void *reader_context, *observer_context;
static bool attempted;
static atomic_uint_fast64_t sequence;
static _Thread_local Gr2FrameSample current_frame;
static _Thread_local bool have_frame;

static bool readable_at(uintptr_t base, size_t length, Gr2GuestReadable readable, void *context) {
    return base && length && length - 1 <= UINTPTR_MAX - base && readable(base, length, context);
}

static bool read_sample(Gr2FrameSample *out, uintptr_t graph, uintptr_t view) {
    out->frame_graph = graph;
    out->view = view;
    if (!readable_at(graph, FrameGraphHatching + sizeof(uint64_t), guest_readable, reader_context) ||
        !readable_at(view, ViewReadBytes, guest_readable, reader_context))
        return false;
    const uint8_t *const fields = (const uint8_t *)view;
    memcpy(out->world_view, fields + ViewMatrix, sizeof(out->world_view));
    memcpy(out->projection, fields + ViewProjection, sizeof(out->projection));
    memcpy(&out->items, fields + ViewItems, sizeof(out->items));
    memcpy(&out->keys, fields + ViewKeys, sizeof(out->keys));
    memcpy(&out->key_count, fields + ViewKeyCount, sizeof(out->key_count));
    memcpy(&out->item_pool_bytes, fields + ViewItemPoolBytes, sizeof(out->item_pool_bytes));
    memcpy(&out->world_target, fields + ViewWorldTarget, sizeof(out->world_target));
    return out->key_count >= 0 && (uint32_t)out->key_count <= out->item_pool_bytes / (64 + 4);
}

static void frame_graph(GuestHookCpu *cpu, void *unused, void (*original)(GuestHookCpu *)) {
    (void)unused;
    if (!frame_sink) {
        original(cpu);
        return;
    }
    Gr2FrameSample sample = {.sequence = atomic_fetch_add_explicit(&sequence, 1, memory_order_relaxed) + 1};
    const bool valid = read_sample(&sample, cpu->r[GuestRdi], cpu->r[GuestRsi]);
    have_frame = valid;
    if (valid) current_frame = sample;
    frame_sink(valid ? Gr2FrameBegin : Gr2FrameUnreadable, &sample, observer_context);
    original(cpu);
    // A nested or terminated context may have replaced the current frame during the graph.
    if (have_frame && current_frame.sequence == sample.sequence)
        frame_sink(Gr2FrameGraphComplete, &current_frame, observer_context);
}

static void next_context(GuestHookCpu *cpu, void *unused, void (*original)(GuestHookCpu *)) {
    (void)unused;
    if (frame_sink) {
        frame_sink(Gr2FramePublish, have_frame ? &current_frame : NULL, observer_context);
        have_frame = false;
    }
    original(cpu);
}

int gr2_install_frame_hooks(uintptr_t main_image_base, Gr2GuestReadable readable,
                            void *read_context, Gr2FrameSink sink, void *sink_context) {
    if (attempted || !main_image_base || !readable || !sink ||
        main_image_base > UINTPTR_MAX - (NextContext - CodeBase))
        return -1;
    _Static_assert(sizeof(uintptr_t) == sizeof(uint64_t), "GR2 guest and host both use 64-bit pointers");
    const uintptr_t graph = main_image_base + (FrameGraph - CodeBase);
    const uintptr_t next = main_image_base + (NextContext - CodeBase);
    if (!readable_at(graph, sizeof(frame_prologue), readable, read_context) ||
        !readable_at(next, sizeof(frame_prologue), readable, read_context) ||
        memcmp((const void *)graph, frame_prologue, sizeof(frame_prologue)) ||
        memcmp((const void *)next, frame_prologue, sizeof(frame_prologue)))
        return -1;

    attempted = true;
    // The public AOT API cannot remove an installed hook. An incomplete installation stays inert
    // because frame_sink is assigned after both entries have been accepted.
    if (!guest_cpu_recomp_hook_entry(next, next_context, NULL, 0) ||
        !guest_cpu_recomp_hook_entry(graph, frame_graph, NULL, 0))
        return -2;
    guest_readable = readable;
    reader_context = read_context;
    observer_context = sink_context;
    frame_sink = sink;
    return 0;
}
