// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <atomic>
#include <cstring>

#ifndef GR2_HORIZON_NATIVE
#include <xbyak/xbyak.h>
#endif

#include "common/logging/log.h"
#include "core/recompiled/recompiled.h"
#include "graphics/gr2port/hooks.h"
#include "graphics/gr2port/hud_items.h"

namespace Gr2Port::HudItems {

namespace {

#ifndef GR2_HORIZON_NATIVE
using namespace Xbyak::util;
#endif

// The pools the game takes each frame's draw items from: the pool in use, each pool's memory, and
// how many of its bytes are taken.
constexpr VAddr ItemPool = 0x1f21bac;
constexpr VAddr ItemPools = 0x1f21bf0;
constexpr VAddr ItemPoolTaken = 0x1f21c08;
constexpr size_t ItemPoolCount = 3;

// The HUD table at 0x1ee2ee0 holds a widget of each kind at the kind's index. Not the HUD: the
// pause menu, whose pages draw through its method 9, and the loading screen with the access
// indicator.
constexpr size_t Widgets = 49;
constexpr u64 PauseMenu = 28;
constexpr u64 LoadingScreen = 44;
// A widget's drawing: method 9 of its virtual table.
constexpr u64 WidgetDraw = 0x48;
using WidgetDrawFunction = void PS4_SYSV_ABI (*)(VAddr widget);

// FUN_0085e330 before its loop over the table: mov rax, [0x1f30620].
constexpr Hooks::Entry LoopStart{0x861ab0, 7, {0x48, 0x8b, 0x05, 0x69, 0xeb, 0x6c, 0x01}};
constexpr VAddr LoopStartLoad = 0x1f30620;
constexpr VAddr LoopStartNext = 0x861ab7;
// The loop's call of an active widget's drawing, with the widget in rdi and its index times 8 in
// rbx: mov rax, [rdi]; call [rax + 0x48].
constexpr Hooks::Entry WidgetCall{0x861aef, 6, {0x48, 0x8b, 0x07, 0xff, 0x50, 0x48}};
constexpr VAddr WidgetCallNext = 0x861af5;

// The HUD's items in a pool: a span of items for each HUD widget that added any, those that follow
// each other joined.
struct Span {
    std::atomic<VAddr> first{0};
    std::atomic<VAddr> end{0};
};
struct PoolSpans {
    std::atomic<u32> count{0};
    std::array<Span, Widgets> spans;
};

VAddr g_base = 0;
std::array<PoolSpans, ItemPoolCount> g_pools;

template <typename T>
T Load(VAddr address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

VAddr Game(VAddr address) {
    return g_base + address - Hooks::CodeBase;
}

// The end of the items taken from pool.
VAddr Taken(u32 pool) {
    return Load<VAddr>(Game(ItemPools) + pool * sizeof(VAddr)) +
           Load<u32>(Game(ItemPoolTaken) + pool * sizeof(u32));
}

// Main thread, before the loop over the table: the pool of the frame holds no HUD items yet.
void PS4_SYSV_ABI OnLoopStart() {
    g_pools[Load<u32>(Game(ItemPool))].count.store(0, std::memory_order_relaxed);
}

// Main thread, in place of the loop's call of a widget's drawing.
void PS4_SYSV_ABI DrawWidget(VAddr widget, u64 index_bytes) {
    const u32 pool = Load<u32>(Game(ItemPool));
    const VAddr first = Taken(pool);
    Core::Recompiled::Call(Load<WidgetDrawFunction>(Load<VAddr>(widget) + WidgetDraw), widget);
    const VAddr end = Taken(pool);
    const u64 index = index_bytes / sizeof(VAddr);
    if (end == first || index == PauseMenu || index == LoadingScreen) {
        return;
    }
    PoolSpans& pool_spans = g_pools[pool];
    const u32 count = pool_spans.count.load(std::memory_order_relaxed);
    if (count != 0 && pool_spans.spans[count - 1].end.load(std::memory_order_relaxed) == first) {
        pool_spans.spans[count - 1].end.store(end, std::memory_order_relaxed);
        return;
    }
    pool_spans.spans[count].first.store(first, std::memory_order_relaxed);
    pool_spans.spans[count].end.store(end, std::memory_order_relaxed);
    pool_spans.count.store(count + 1, std::memory_order_relaxed);
}

} // namespace

#ifndef GR2_HORIZON_NATIVE
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const void* const loop_start = c.getCurr();
    c.mov(rax, reinterpret_cast<u64>(&OnLoopStart));
    c.call(rax);
    c.mov(rax, Game(LoopStartLoad));
    c.mov(rax, ptr[rax]);
    c.jmp(Hooks::Code(module_base, LoopStartNext), Xbyak::CodeGenerator::T_NEAR);
    if (Hooks::Replace(module_base, LoopStart, c, capacity, loop_start) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GR2port: the HUD's drawing is not the expected code");
        return;
    }
    const void* const widget_call = c.getCurr();
    c.mov(rsi, rbx);
    c.mov(rax, reinterpret_cast<u64>(&DrawWidget));
    c.call(rax);
    c.jmp(Hooks::Code(module_base, WidgetCallNext), Xbyak::CodeGenerator::T_NEAR);
    if (Hooks::Replace(module_base, WidgetCall, c, capacity, widget_call) !=
        Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GR2port: the HUD widgets' drawing is not the expected code");
    }
}

#endif

bool Holds(VAddr item) {
    for (const PoolSpans& pool_spans : g_pools) {
        const u32 count = pool_spans.count.load(std::memory_order_relaxed);
        for (u32 i = 0; i < count; i++) {
            const Span& span = pool_spans.spans[i];
            if (item >= span.first.load(std::memory_order_relaxed) &&
                item < span.end.load(std::memory_order_relaxed)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace Gr2Port::HudItems
