// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <optional>

#include "graphics/gr2port/scene_ring.h"

namespace Gr2Port::SceneRing {

namespace {

enum class State : u32 {
    Free,
    Writing,
    Ready,
    InUse,
};

struct Slot {
    State state = State::Free;
    u64 frame = 0;
    bool keep = false;
    Memory memory;
    // Counts the slot's memories: a new memory may come at the address of an old one.
    u32 generation = 0;
};

// Every slot's state, frame and memory change under g_mutex, so that counting and taking slots,
// the render thread's takes and its growth of free slots see one another whole. The draw thread
// reads the memory of the slot it writes, and the render thread that of a slot it holds, without
// it: no thread changes the memory of a slot that is not free.
std::mutex g_mutex;
std::condition_variable g_renderer_moved;
std::array<Slot, Slots> g_slots;
std::array<Commands, Slots> g_commands;
// The newest frame the render thread took.
u64 g_taken = 0;
std::atomic<bool> g_attached{false};
std::atomic<u64> g_published{0};
#ifdef GR2_HORIZON_NATIVE
constexpr u64 StoppedFrame = std::numeric_limits<u64>::max();
#endif
std::atomic<u64> g_skipped{0};
// The slot the draw thread is writing; only the draw thread touches it.
u32 g_writing = Slots;
// The room the frames want: in each count the most a frame wanted. Once a slot found no memory
// for more, every frame takes the least room of the slots, so that all of them leave out the same
// items.
std::mutex g_wanted_mutex;
Scene::Room g_wanted{};
std::optional<Scene::Room> g_cap;

// With g_mutex held.
u32 FreeSlots() {
    return static_cast<u32>(
        std::ranges::count_if(g_slots, [](const Slot& slot) { return slot.state == State::Free; }));
}

bool Holds(const Scene::Room& room, const Scene::Room& wanted) {
    return std::ranges::all_of(
        Scene::RoomCounts, [&](u32 Scene::Room::* count) { return room.*count >= wanted.*count; });
}

Scene::Room Least(const Scene::Room& a, const Scene::Room& b) {
    Scene::Room least = a;
    for (u32 Scene::Room::* count : Scene::RoomCounts) {
        least.*count = std::min(a.*count, b.*count);
    }
    return least;
}

// In each count the more of a and b.
Scene::Room Most(const Scene::Room& a, const Scene::Room& b) {
    Scene::Room most = a;
    for (u32 Scene::Room::* count : Scene::RoomCounts) {
        most.*count = std::max(a.*count, b.*count);
    }
    return most;
}

Scene::Room Wanted() {
    std::scoped_lock lock{g_wanted_mutex};
    return g_wanted;
}

// The bytes of a slot's room, which orders slots by room.
u64 Size(const Slot& slot) {
    return Scene::PacketBytes(slot.memory.room);
}

} // namespace

void Attach(u32 slot, const Memory& memory) {
    {
        std::scoped_lock lock{g_mutex};
        g_slots[slot].memory = memory;
    }
    if (slot + 1 == Slots) {
        g_attached.store(true, std::memory_order_release);
    }
}

u8* Begin(bool keep) {
    if (!g_attached.load(std::memory_order_acquire)) {
        return nullptr;
    }
    const Scene::Room wanted = Wanted();
    std::scoped_lock lock{g_mutex};
    // Other frames leave the last free slot to kept ones.
    if (FreeSlots() < (keep ? 1u : 2u)) {
        g_skipped.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }
    // A slot with the room the frames want comes first, then the slot with the most room, the last
    // of equals: Outgrown gives the slot with the least room, the first of equals, more, and the
    // other frees slots it may take meanwhile.
    u32 chosen = Slots;
    for (u32 i = 0; i < Slots; i++) {
        if (g_slots[i].state != State::Free) {
            continue;
        }
        if (Holds(g_slots[i].memory.room, wanted)) {
            chosen = i;
            break;
        }
        if (chosen == Slots || Size(g_slots[i]) >= Size(g_slots[chosen])) {
            chosen = i;
        }
    }
    g_slots[chosen].state = State::Writing;
    g_writing = chosen;
    return g_slots[chosen].memory.cpu;
}

Scene::Room WritingRoom() {
    const Scene::Room room = g_slots[g_writing].memory.room;
    std::scoped_lock lock{g_wanted_mutex};
    return g_cap ? Least(room, *g_cap) : room;
}

u32 WritingGeneration() {
    return g_slots[g_writing].generation;
}

u64 Address(const u8* data) {
    const Memory& memory = g_slots[g_writing].memory;
    return memory.address + static_cast<u64>(data - memory.cpu);
}

u32 WritingSlot() {
    return g_writing;
}

Commands& SlotCommands(u32 slot) {
    return g_commands[slot];
}

void Publish(u64 frame, bool keep) {
    // Empties the CPU's write-combining buffers: a plain store could pass the packet's last writes.
    std::atomic_thread_fence(std::memory_order_seq_cst);
    {
        std::scoped_lock lock{g_mutex};
        Slot& slot = g_slots[g_writing];
        slot.frame = frame;
        slot.keep = keep;
        slot.state = State::Ready;
    }
    g_published.store(frame, std::memory_order_release);
    g_published.notify_one();
}

void Want(const Scene::Room& room) {
    std::scoped_lock lock{g_wanted_mutex};
    g_wanted = Most(g_wanted, room);
}

u32 Want(const Scene::Room& room, const Scene::Room& used, const Scene::Room& past) {
    Scene::Room wanted = room;
    bool grows = false;
    u32 past_items = 0;
    for (u32 Scene::Room::* count : Scene::RoomCounts) {
        // Doubled until a quarter of it is spare with what the frame had, so that frames which
        // grow a little at a time never fill it.
        const u64 all = u64{used.*count} + past.*count;
        const u64 spare = all / 3 * 4 + all % 3 + 1;
        u64 grown = std::max(room.*count, 1u);
        while (grown < spare) {
            grown *= 2;
        }
        const bool records = count == &Scene::Room::draws || count == &Scene::Room::casters;
        wanted.*count = static_cast<u32>(std::min<u64>(grown, records ? Scene::MaxRecords : ~0u));
        grows |= wanted.*count != room.*count;
        past_items += past.*count;
    }
    if (grows) {
        Want(wanted);
    }
    return past_items;
}

bool Take(u64 seen, Packet& packet) {
    g_published.wait(seen, std::memory_order_acquire);
#ifdef GR2_HORIZON_NATIVE
    if (Stopped()) {
        return false;
    }
#endif
    {
        std::scoped_lock lock{g_mutex};
        u32 newest = Slots;
        u64 newest_frame = 0;
        u32 kept = Slots;
        u64 kept_frame = 0;
        for (u32 i = 0; i < Slots; i++) {
            if (g_slots[i].state != State::Ready) {
                continue;
            }
            const u64 frame = g_slots[i].frame;
            if (newest == Slots || frame > newest_frame) {
                newest = i;
                newest_frame = frame;
            }
            if (g_slots[i].keep && (kept == Slots || frame < kept_frame)) {
                kept = i;
                kept_frame = frame;
            }
        }
        if (newest == Slots) {
            return false;
        }
        if (kept != Slots) {
            newest = kept;
            newest_frame = kept_frame;
        }
        for (u32 i = 0; i < Slots; i++) {
            if (g_slots[i].state != State::Ready ||
                (i != newest && g_slots[i].frame > newest_frame)) {
                continue;
            }
            g_slots[i].state = i == newest ? State::InUse : State::Free;
        }
        packet = {
            .slot = newest,
            .frame = newest_frame,
            .data = g_slots[newest].memory.cpu,
            .address = g_slots[newest].memory.address,
            .keep = g_slots[newest].keep,
        };
        g_taken = newest_frame;
    }
    g_renderer_moved.notify_one();
    return true;
}

#ifdef GR2_HORIZON_NATIVE
void Stop() {
    g_published.store(StoppedFrame, std::memory_order_release);
    g_published.notify_all();
}

bool Stopped() {
    return g_published.load(std::memory_order_acquire) == StoppedFrame;
}
#endif

void Release(u32 slot) {
    {
        std::scoped_lock lock{g_mutex};
        g_slots[slot].state = State::Free;
    }
    g_renderer_moved.notify_one();
}

void Hold() {
    std::unique_lock lock{g_mutex};
    for (;;) {
        bool writing = false;
        for (Slot& slot : g_slots) {
            if (slot.state == State::Writing) {
                writing = true;
            } else {
                slot.state = State::InUse;
            }
        }
        if (!writing) {
            return;
        }
        // Publish takes the lock before it stores the frame, so the frame read here is older.
        const u64 published = g_published.load(std::memory_order_acquire);
        lock.unlock();
        g_published.wait(published, std::memory_order_acquire);
        lock.lock();
    }
}

void Resume(const std::array<Memory, Slots>& memories) {
    {
        std::scoped_lock lock{g_mutex};
        for (u32 i = 0; i < Slots; i++) {
            g_slots[i].memory = memories[i];
            g_slots[i].generation++;
            g_slots[i].state = State::Free;
        }
    }
    g_renderer_moved.notify_one();
}

u32 Outgrown(Scene::Room& room) {
    const Scene::Room wanted = Wanted();
    std::scoped_lock lock{g_mutex};
    // The free slot with the least room, the first of equals, which Begin takes last.
    u32 chosen = Slots;
    for (u32 i = 0; i < Slots; i++) {
        if (g_slots[i].state != State::Free || Holds(g_slots[i].memory.room, wanted)) {
            continue;
        }
        if (chosen == Slots || Size(g_slots[i]) < Size(g_slots[chosen])) {
            chosen = i;
        }
    }
    if (chosen == Slots) {
        return Slots;
    }
    room = Most(g_slots[chosen].memory.room, wanted);
    return chosen;
}

bool Replace(u32 slot, const Memory& memory) {
    std::scoped_lock lock{g_mutex};
    if (g_slots[slot].state != State::Free) {
        return false;
    }
    g_slots[slot].memory = memory;
    g_slots[slot].generation++;
    return true;
}

void Cap() {
    Scene::Room least;
    {
        std::scoped_lock lock{g_mutex};
        least = g_slots[0].memory.room;
        for (const Slot& slot : g_slots) {
            least = Least(least, slot.memory.room);
        }
    }
    std::scoped_lock lock{g_wanted_mutex};
    g_cap = least;
}

bool Uncap() {
    const Scene::Room wanted = Wanted();
    {
        std::scoped_lock lock{g_mutex};
        if (!std::ranges::all_of(
                g_slots, [&](const Slot& slot) { return Holds(slot.memory.room, wanted); })) {
            return false;
        }
    }
    std::scoped_lock lock{g_wanted_mutex};
    g_cap.reset();
    return true;
}

bool WaitRenderer(std::chrono::steady_clock::time_point until) {
    const u64 published = g_published.load(std::memory_order_relaxed);
    const auto caught_up = [published] { return g_taken >= published && FreeSlots() >= 2; };
    std::unique_lock lock{g_mutex};
    if (caught_up()) {
        return false;
    }
    g_renderer_moved.wait_until(lock, until, caught_up);
    return true;
}

u64 Skipped() {
    return g_skipped.load(std::memory_order_relaxed);
}

} // namespace Gr2Port::SceneRing
