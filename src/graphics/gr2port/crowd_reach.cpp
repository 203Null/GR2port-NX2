// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstring>

#include <array>

#include "common/logging/log.h"
#include "core/game_check/game_patches.h"
#include "core/recompiled/recompiled.h"
#include "graphics/gr2port/crowd_reach.h"
#include "graphics/gr2port/hooks.h"

namespace Gr2Port::CrowdReach {

namespace {

// FUN_00854a50, the game's start, loads mob_value.evd into a vector of records sorted by key, each
// {u32 FNV-1a hash of the key, u32, float values[4]}, whose bounds it keeps at ValuesBegin and
// ValuesEnd. Nothing writes the records later.
constexpr Hooks::Entry LoadValues{0x854a50, 6, Hooks::FramePrologue};
constexpr VAddr ValuesBegin = 0x1ee16b8;
constexpr VAddr ValuesEnd = 0x1ee16c0;
constexpr u64 RecordBytes = 0x18;
constexpr u64 FirstValue = 8;
// hatcheryVolHalfWidth: the spawn cube's half width. cameraClip: the near clip, the distance
// within which the game tests a person against its joints, and the distance it draws people to.
constexpr u32 SpawnHalfWidth = 0xb5d8907d;
constexpr u32 CameraClip = 0x64663658;
constexpr u64 DrawDistance = FirstValue + 2 * sizeof(float);

// Mob.getPhotablePawnSetArrayInCamera, FUN_010c3ff0, a Lua function: a table of {id, object} of
// the main crowd partition's people in view that a photo counts. The game takes the first 64 in
// view, in spawn order, and only then keeps those a photo counts, so a crowd drawn farther leaves
// later targets out. In its place PhotablePeople keeps the first 64 that a photo counts.
constexpr Hooks::Entry PhotablePawns{0x10c3ff0, 6, Hooks::FramePrologue};
constexpr VAddr CrowdManager = 0x1ee1728;
constexpr u64 MainPartition = 0x181a;
constexpr u64 Partitions = 0x18;
constexpr u64 PartitionBytes = 0x20;
// A partition's camera entries of 0x20 bytes: the pawn, and whether it is in view.
constexpr u64 Entries = 0x3e0;
constexpr u64 EntryCount = 0x3c4;
constexpr u64 FirstEntry = 0x3ce;
constexpr u64 EntryBytes = 0x20;
constexpr u64 EntryPawn = 8;
constexpr u64 EntryInView = 0x1a;
// A pawn a photo counts is a person (kind 1) whose photo kind has CountedKind set in the table of
// 0x28-byte photo kinds.
constexpr u64 PawnKind = 0x5e;
constexpr u8 PersonKind = 1;
constexpr u64 PawnPhotoKind = 0xda;
constexpr u64 PawnId = 0x54;
constexpr u64 PawnObject = 0x80;
constexpr VAddr PhotoKindsBegin = 0x1ed7ec0;
constexpr VAddr PhotoKindsEnd = 0x1ed7ec8;
constexpr u64 PhotoKindBytes = 0x28;
constexpr u64 PhotoKindFlags = 4;
constexpr u8 CountedKind = 2;
constexpr u32 MostPhotable = 64;
// lua_createtable, lua_pushinteger, lua_rawseti and the game's push of an object.
constexpr VAddr CreateTable = 0x783630;
constexpr VAddr PushInteger = 0x782ec0;
constexpr VAddr RawSetI = 0x783b10;
constexpr VAddr PushObject = 0x15cd520;
using CreateTableFunction = void PS4_SYSV_ABI (*)(u64 lua, s32 array, s32 record);
using PushIntegerFunction = void PS4_SYSV_ABI (*)(u64 lua, s64 value);
using RawSetIFunction = void PS4_SYSV_ABI (*)(u64 lua, s32 table, s32 index);
using PushObjectFunction = void PS4_SYSV_ABI (*)(u64 lua, u64 object);

VAddr g_module_base = 0;
float g_scale = 1.0f;

template <typename T>
T Load(VAddr address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

template <typename T>
T Game(VAddr address) {
    return Load<T>(reinterpret_cast<VAddr>(Hooks::Code(g_module_base, address)));
}

template <typename F>
F GameFunction(VAddr address) {
    return reinterpret_cast<F>(g_module_base + address - Hooks::CodeBase);
}

bool Photable(VAddr pawn) {
    const s16 kind = Load<s16>(pawn + PawnPhotoKind);
    if (Load<u8>(pawn + PawnKind) != PersonKind || kind == 0) {
        return false;
    }
    const VAddr end = Game<VAddr>(PhotoKindsEnd);
    for (VAddr entry = Game<VAddr>(PhotoKindsBegin); entry != 0 && entry < end;
         entry += PhotoKindBytes) {
        if (Load<s16>(entry) == kind) {
            return (Load<u8>(entry + PhotoKindFlags) & CountedKind) != 0;
        }
    }
    return false;
}

u64 PS4_SYSV_ABI PhotablePeople(u64 lua) {
    std::array<VAddr, MostPhotable> people;
    u32 count = 0;
    const VAddr manager = Game<VAddr>(CrowdManager);
    const s16 main = Load<s16>(manager + MainPartition);
    const VAddr partition =
        main < 0 ? 0 : Load<VAddr>(manager + Partitions + u64(main) * PartitionBytes);
    if (partition != 0) {
        const s16 entries = Load<s16>(partition + EntryCount);
        const s16 first = Load<s16>(partition + FirstEntry);
        const VAddr list = Load<VAddr>(partition + Entries) + s64{first} * EntryBytes;
        if (entries > 0 && first != -1 && list != 0) {
            for (s16 i = 0; i < entries && count < MostPhotable; i++) {
                const VAddr entry = list + u64(i) * EntryBytes;
                const VAddr pawn = Load<VAddr>(entry + EntryPawn);
                if (Load<u8>(entry + EntryInView) != 0 && pawn != 0 && Photable(pawn)) {
                    people[count++] = pawn;
                }
            }
        }
    }
    const auto create_table = GameFunction<CreateTableFunction>(CreateTable);
    const auto push_integer = GameFunction<PushIntegerFunction>(PushInteger);
    const auto raw_set = GameFunction<RawSetIFunction>(RawSetI);
    const auto push_object = GameFunction<PushObjectFunction>(PushObject);
    Core::Recompiled::Call(create_table, lua, static_cast<s32>(count), 0);
    for (u32 i = 0; i < count; i++) {
        Core::Recompiled::Call(create_table, lua, 2, 0);
        Core::Recompiled::Call(push_integer, lua, s64{Load<s32>(people[i] + PawnId)});
        Core::Recompiled::Call(raw_set, lua, -2, 1);
        Core::Recompiled::Call(push_object, lua, Load<u64>(people[i] + PawnObject));
        Core::Recompiled::Call(raw_set, lua, -2, 2);
        Core::Recompiled::Call(raw_set, lua, -2, static_cast<s32>(i + 1));
    }
    return 1;
}

void Scale(VAddr value) {
    float distance;
    std::memcpy(&distance, reinterpret_cast<const void*>(value), sizeof(distance));
    distance *= g_scale;
    std::memcpy(reinterpret_cast<void*>(value), &distance, sizeof(distance));
}

void PS4_SYSV_ABI OnLoadValues(u32, const Hooks::Arguments*, u64) {
    VAddr begin;
    VAddr end;
    std::memcpy(&begin, Hooks::Code(g_module_base, ValuesBegin), sizeof(begin));
    std::memcpy(&end, Hooks::Code(g_module_base, ValuesEnd), sizeof(end));
    u32 scaled = 0;
    for (VAddr record = begin; record + RecordBytes <= end; record += RecordBytes) {
        u32 key;
        std::memcpy(&key, reinterpret_cast<const void*>(record), sizeof(key));
        if (key == SpawnHalfWidth) {
            Scale(record + FirstValue);
            scaled++;
        } else if (key == CameraClip) {
            Scale(record + DrawDistance);
            scaled++;
        }
    }
    LOG_INFO(Render_Vulkan, "GR2port: the crowd reaches {:.2f} times as far ({} of 2 values)",
             g_scale, scaled);
}

} // namespace

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_module_base = module_base;
    g_scale = GamePatches::CrowdScale();
    if (g_scale <= 1.0f) {
        return true;
    }
    if (Hooks::ObserveReturn(module_base, LoadValues, c, capacity, &OnLoadValues, 0) ==
            Hooks::Result::Mismatch ||
        Hooks::Replace(module_base, PhotablePawns, c, capacity,
                       reinterpret_cast<const void*>(&PhotablePeople)) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GR2port: the crowd's hooks are not the expected code");
        return false;
    }
    return true;
}

} // namespace Gr2Port::CrowdReach
