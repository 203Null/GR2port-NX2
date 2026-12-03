// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "core/game_check/game_patches.h"
#include "core/recompiled/recompiled.h"
#include "graphics/gr2port/hooks.h"
#include "graphics/gr2port/save_slots.h"

namespace Gr2Port::SaveSlots {

namespace {

// u32 FUN_0086a750(names, bound, count, lowest): lists the names of the saves of the save prefix
// whose slot is from lowest and below bound, in name order, counts them and returns 0.
constexpr Hooks::Entry ListSaves{0x86a750, 6, Hooks::FramePrologue};
// char* FUN_0095d150(title, slot): writes the title of the save in slot and returns it.
constexpr Hooks::Entry MakeTitle{0x95d150, 6, Hooks::FramePrologue};
// The save prefix: "data" for the game's saves, "crow" for Raven's.
constexpr u64 SavePrefix = 0x01c80890;
constexpr size_t PrefixBytes = 8;
constexpr size_t NameBytes = 0x20;

VAddr g_base = 0;

// After the save list's search: the names of the held slots join the list in name order, so that
// the save list's walk to the first free slot passes them.
void PS4_SYSV_ABI OnSavesListed(u32, const Hooks::Arguments* arguments, u64 result) {
    if (static_cast<u32>(result) != 0 ||
        static_cast<u32>(arguments->rsi) != GamePatches::SaveListBound) {
        return;
    }
    auto* const names = reinterpret_cast<char(*)[NameBytes]>(arguments->rdi);
    auto* const count = reinterpret_cast<u32*>(arguments->rdx);
    std::vector<std::string> list;
    for (u32 i = 0; i < *count; ++i) {
        list.emplace_back(names[i], strnlen(names[i], NameBytes));
    }
    const char* const prefix = reinterpret_cast<const char*>(g_base + SavePrefix - Hooks::CodeBase);
    const std::string_view prefix_name{prefix, strnlen(prefix, PrefixBytes)};
    for (const u32 slot : GamePatches::HeldSaveSlots) {
        std::string name = fmt::format("{}{:04}", prefix_name, slot);
        const auto at = std::ranges::lower_bound(list, name);
        if (at == list.end() || *at != name) {
            list.insert(at, std::move(name));
        }
    }
    if (list.size() > GamePatches::SaveListBound) {
        return;
    }
    for (size_t i = 0; i < list.size(); ++i) {
        std::memset(names[i], 0, NameBytes);
        std::memcpy(names[i], list[i].data(), list[i].size());
    }
    *count = static_cast<u32>(list.size());
}

// After a save's title is made: a slot past the held ones shows the number of its Game Data save,
// which is the slot less the held slots.
void PS4_SYSV_ABI OnTitleMade(u32, const Hooks::Arguments* arguments, u64) {
    const u32 slot = static_cast<u32>(arguments->rsi);
    if (slot < GamePatches::FirstExtraSaveSlot) {
        return;
    }
    char* const title = reinterpret_cast<char*>(arguments->rdi);
    const std::string number = std::to_string(slot);
    const size_t length = std::strlen(title);
    if (length < number.size() || number != title + length - number.size()) {
        return;
    }
    const std::string shown = std::to_string(slot - GamePatches::HeldSaveSlots.size());
    std::memcpy(title + length - number.size(), shown.c_str(), shown.size() + 1);
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    if (!Hooks::Hooked(
            Hooks::ObserveReturn(module_base, ListSaves, c, capacity, &OnSavesListed, 0))) {
        // Without the held slots in the list, the walk to a free slot would give a new save slot
        // 20, the settings save's: the save list keeps the game's last slot.
        LOG_ERROR(Render_Vulkan, "GR2port: the save list's search is not the expected code");
        const VAddr limit = module_base + GamePatches::NewSaveLimit - Hooks::CodeBase;
        Core::Recompiled::CheckWrite(limit, 1);
        *reinterpret_cast<u8*>(limit) = GamePatches::GameNewSaveLimit;
        Core::Recompiled::Invalidate(limit, 1);
    }
    if (!Hooks::Hooked(
            Hooks::ObserveReturn(module_base, MakeTitle, c, capacity, &OnTitleMade, 0))) {
        LOG_ERROR(Render_Vulkan, "GR2port: the maker of a save's title is not the expected code");
    }
}

} // namespace Gr2Port::SaveSlots
