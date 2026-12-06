// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstring>
#include <string>

#include "core/prompt_packs/menu_text.h"

namespace PromptPacks::MenuText {

namespace {

// A text file: "txbL", a version, the file's size, the count of texts and the file's name; the
// texts' ids as FNV-1a hashes in rising order; each text's offset from the first one; the texts.
constexpr u64 HeaderSize = 40;
constexpr u64 SizeAt = 8;
constexpr u64 CountAt = 12;
// A text: its count of characters and of UTF-8 bytes, its count of runs and 22 bytes of how it is
// laid out; the bytes and one to four zeros, to a multiple of four; then each run of one font, from
// its first character to the one past its last.
constexpr u64 TextHead = 28;
constexpr u64 RunSize = 8;

u16 Read16(const std::vector<u8>& bytes, u64 at) {
    u16 value;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}

u32 Read32(const std::vector<u8>& bytes, u64 at) {
    u32 value;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}

void Write16(std::vector<u8>& bytes, u64 at, u16 value) {
    std::memcpy(bytes.data() + at, &value, sizeof(value));
}

void Append32(std::vector<u8>& bytes, u32 value) {
    const auto* const raw = reinterpret_cast<const u8*>(&value);
    bytes.insert(bytes.end(), raw, raw + sizeof(value));
}

u32 Hash(std::string_view id) {
    u32 hash = 0x811c9dc5;
    for (const char c : id) {
        hash = (hash ^ static_cast<u8>(c)) * 0x01000193;
    }
    return hash;
}

} // namespace

bool AddKeyboardTitle(std::vector<u8>& txb, std::string_view title) {
    if (txb.size() < HeaderSize || std::memcmp(txb.data(), "txbL", 4) != 0 ||
        Read32(txb, SizeAt) != txb.size()) {
        return false;
    }
    const u64 count = Read32(txb, CountAt);
    const u64 texts = HeaderSize + 8 * count;
    if (texts > txb.size()) {
        return false;
    }
    std::vector<u32> hashes(count);
    std::vector<std::vector<u8>> records(count);
    for (u64 i = 0; i < count; ++i) {
        hashes[i] = Read32(txb, HeaderSize + 4 * i);
        const u64 begin = texts + Read32(txb, HeaderSize + 4 * (count + i));
        const u64 end =
            i + 1 < count ? texts + Read32(txb, HeaderSize + 4 * (count + i + 1)) : txb.size();
        if (begin > end || end > txb.size()) {
            return false;
        }
        records[i].assign(txb.begin() + begin, txb.begin() + end);
    }
    // A UTF-8 byte that does not continue a character starts one.
    const auto characters = static_cast<u16>(
        std::ranges::count_if(title, [](char c) { return (static_cast<u8>(c) & 0xc0) != 0x80; }));
    for (const Id& id : Ids) {
        const auto own = std::ranges::lower_bound(hashes, Hash(id.id));
        if (own == hashes.end() || *own != Hash(id.id)) {
            return false;
        }
        // The game's text, which is one run from its first character.
        const std::vector<u8>& text = records[own - hashes.begin()];
        if (text.size() < TextHead || Read16(text, 4) != 1) {
            return false;
        }
        const u64 run = TextHead + (Read16(text, 2) + 4) / 4 * 4;
        if (text.size() != run + RunSize || Read16(text, run) != 0) {
            return false;
        }
        std::vector<u8> added(text.begin(), text.begin() + TextHead);
        Write16(added, 0, characters);
        Write16(added, 2, static_cast<u16>(title.size()));
        added.insert(added.end(), title.begin(), title.end());
        added.resize(TextHead + (title.size() + 4) / 4 * 4);
        added.insert(added.end(), text.begin() + run, text.end());
        Write16(added, added.size() - RunSize + 2, characters);

        std::string keyboard{id.id};
        keyboard[id.at] = Keyboard;
        const u32 hash = Hash(keyboard);
        const auto place = std::ranges::lower_bound(hashes, hash);
        if (place != hashes.end() && *place == hash) {
            return false;
        }
        records.insert(records.begin() + (place - hashes.begin()), std::move(added));
        hashes.insert(place, hash);
    }

    std::vector<u8> out(txb.begin(), txb.begin() + HeaderSize);
    for (const u32 hash : hashes) {
        Append32(out, hash);
    }
    u32 offset = 0;
    for (const std::vector<u8>& record : records) {
        Append32(out, offset);
        offset += static_cast<u32>(record.size());
    }
    for (const std::vector<u8>& record : records) {
        out.insert(out.end(), record.begin(), record.end());
    }
    const u32 size = static_cast<u32>(out.size());
    const u32 texts_count = static_cast<u32>(hashes.size());
    std::memcpy(out.data() + SizeAt, &size, sizeof(size));
    std::memcpy(out.data() + CountAt, &texts_count, sizeof(texts_count));
    txb = std::move(out);
    return true;
}

} // namespace PromptPacks::MenuText
