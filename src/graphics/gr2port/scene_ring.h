// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <chrono>
#include <vector>

#include "common/types.h"
#include "graphics/gr2port/scene.h"

// The slots the game's draw thread writes each frame's scene into and the render thread draws
// from. The GPU reads a slot in place. The draw thread never waits: when no slot is free, its
// frame is skipped. A kept frame draws what later frames read, as a world drawn into a target of
// its own: it may take the last free slot, which other frames leave, and it is always drawn.
// Each slot has memory of its own with room for its packets. A frame that wants more room than its
// slot had asks for it, and the render thread gives the free slots larger memory.
namespace Gr2Port::SceneRing {

#ifdef GR2_HORIZON_NATIVE
inline constexpr u32 Slots = 4;
#else
inline constexpr u32 Slots = 5;
#endif
/// The bytes of a slot whose packets have room, rounded up to whole megabytes.
inline u64 SlotBytes(const Scene::Room& room) {
    return (Scene::PacketBytes(room) + 1_MB - 1) / 1_MB * 1_MB;
}

/// A slot's memory: mapped at cpu and at address on the GPU, with room for its packets.
struct Memory {
    u8* cpu = nullptr;
    u64 address = 0;
    Scene::Room room{};
};

/// Hands each slot its first memory, before the draw thread writes a packet.
void Attach(u32 slot, const Memory& memory);

/// Draw thread: a free slot to write this frame's scene into, or null. A slot with the room the
/// frames want comes first, then the slot with the most room.
u8* Begin(bool keep = false);

/// Draw thread: the room of the packet in the slot Begin returned: the slot's, or after Cap the
/// least of all slots'.
Scene::Room WritingRoom();

/// Draw thread: the generation of the slot Begin returned, which changes with its memory.
u32 WritingGeneration();

/// Draw thread: the GPU address of data in the slot Begin returned.
u64 Address(const u8* data);

/// Draw thread: the slot Begin returned last.
u32 WritingSlot();

/// A frame's draw and caster commands as its packet holds them, in memory the CPU reads quickly:
/// the packet's memory is for the GPU, and a CPU read of it can wait on the bus.
struct Commands {
    /// As the packet's at Scene::CommandsOffset.
    std::vector<Scene::Command> draws;
    /// As the packet's at Scene::CasterCommandsOffset.
    std::vector<Scene::Command> casters;
    /// As the packet's at Scene::ParticleIndexedCommandsOffset.
    std::vector<Scene::Command> particles;
    /// For each world decal, whether its box is whole between the view's near and far planes: its
    /// front faces then cover the pixels its back faces do.
    std::vector<u8> decal_fronts;
};

/// The commands of slot slot's frame: the draw thread writes those of WritingSlot, and the render
/// thread reads those of the packet it took.
Commands& SlotCommands(u32 slot);

/// Draw thread: the slot Begin returned holds frame's scene; a kept frame is always drawn.
void Publish(u64 frame, bool keep);

/// Draw thread: a frame wanted room, more than its slot had in some of its counts.
void Want(const Scene::Room& room);

/// Draw thread: a packet with room took the counts of used, and found no room for those of past.
/// Asks for room for both with a quarter spare where room is short of it, and returns the items
/// past the room.
u32 Want(const Scene::Room& room, const Scene::Room& used, const Scene::Room& past);

struct Packet {
    u32 slot;
    u64 frame;
    u8* data;
    u64 address;
    bool keep;
};

/// Render thread: waits for a frame newer than seen, then takes the oldest kept frame, or else the
/// newest, and frees the frames older than the one taken. False when none was left to take.
bool Take(u64 seen, Packet& packet);

#ifdef GR2_HORIZON_NATIVE
/// Wakes the render thread for shutdown after the draw thread has stopped publishing.
void Stop();
bool Stopped();
#endif

/// Render thread: the GPU no longer reads slot.
void Release(u32 slot);

/// Render thread, after the device is lost: holds every slot, once the draw thread has published
/// the packet it writes, and drops their packets. Until Resume the draw thread writes no packet
/// and its frames are skipped.
void Hold();

/// Render thread, after Hold: gives the slots memory, free for the draw thread's next frames.
void Resume(const std::array<Memory, Slots>& memories);

/// Render thread: the free slot with the least room of those with less than the frames want, or
/// Slots. room is the room it wants: in each count the more of its own and the frames'.
u32 Outgrown(Scene::Room& room);

/// Render thread: gives slot memory while the slot is free, at once for the draw thread's next
/// frames. False when the draw thread took the slot first: its memory stays.
bool Replace(u32 slot, const Memory& memory);

/// Render thread, when a slot found no memory for more room: from here on every packet takes the
/// least room of the slots, so that all frames leave out the same items.
void Cap();

/// Render thread: ends Cap's room once every slot holds the room the frames want. False while some
/// slot does not.
bool Uncap();

/// Draw thread: waits until the render thread took the newest frame published and Begin has room
/// for any frame, or until until. True when it waited.
bool WaitRenderer(std::chrono::steady_clock::time_point until);

/// Frames the draw thread skipped because no slot was free.
u64 Skipped();

} // namespace Gr2Port::SceneRing
