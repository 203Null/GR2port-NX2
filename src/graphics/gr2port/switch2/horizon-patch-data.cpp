// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <pugixml.hpp>
#include "core/game_check/game_check.h"
#include "graphics/gr2port/smoke_effects.h"
#include "gr2-patch-xml.h"

namespace {
std::atomic<bool> loose_files{};

int HexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

constexpr uint32_t SmokeNameHash(std::string_view name) {
    uint32_t hash = 0x811c9dc5u;
    for (const char c : name) {
        hash = (hash ^ static_cast<uint8_t>(c)) * 0x01000193u;
    }
    return hash;
}

constexpr auto kSmokeHashes = [] {
    std::array<uint32_t, Gr2Port::SmokeEffects::Files.size()> hashes{};
    std::ranges::transform(Gr2Port::SmokeEffects::Files, hashes.begin(), SmokeNameHash);
    std::ranges::sort(hashes);
    return hashes;
}();
} // namespace

extern "C" bool gr2_smoke_should_suppress(uint32_t hash) {
    return std::ranges::binary_search(kSmokeHashes, hash);
}

extern "C" void gr2_horizon_set_loose_files(bool loose) {
    loose_files.store(loose, std::memory_order_relaxed);
}

extern "C" size_t gr2_horizon_apply_patch_by_name(uintptr_t image_base, size_t image_span,
                                                  const char* patch_name) {
    if (image_base == 0 || image_span == 0 || patch_name == nullptr || patch_name[0] == '\0') {
        return 0;
    }
    const std::string_view xml{Gr2PatchXml};
    pugi::xml_document doc;
    if (!doc.load_buffer(xml.data(), xml.size())) {
        return 0;
    }
    const pugi::xml_node root = doc.child("Patch");
    if (!root) {
        return 0;
    }
    size_t applied = 0;
    for (const pugi::xml_node patch : root.children("Metadata")) {
        const char* name = patch.attribute("Name").value();
        const char* app_ver = patch.attribute("AppVer").value();
        if (std::strcmp(name, patch_name) != 0) {
            continue;
        }
        if (app_ver[0] != '\0' && std::strcmp(app_ver, "01.11") != 0) {
            continue;
        }
        const pugi::xml_node list = patch.child("PatchList");
        const auto lines = list ? list.children("Line") : patch.children("Line");
        for (const pugi::xml_node line : lines) {
            if (std::strcmp(line.attribute("Type").value(), "bytes") != 0) {
                continue;
            }
            const char* addr_str = line.attribute("Address").value();
            const char* val_str = line.attribute("Value").value();
            if (addr_str[0] == '\0' || val_str[0] == '\0') {
                continue;
            }
            const uint64_t addr = std::strtoull(addr_str, nullptr, 16);
            const uint64_t rva = (addr >= UINT64_C(0x400000)) ? (addr - UINT64_C(0x400000)) : addr;
            const size_t hex_len = std::strlen(val_str);
            const size_t byte_len = hex_len / 2;
            if (byte_len == 0 || (hex_len & 1u) != 0 || rva + byte_len > image_span) {
                continue;
            }
            uint8_t* dst = reinterpret_cast<uint8_t*>(image_base) + rva;
            bool ok = true;
            for (size_t i = 0; i < byte_len; ++i) {
                const int hi = HexVal(val_str[i * 2]);
                const int lo = HexVal(val_str[i * 2 + 1]);
                if (hi < 0 || lo < 0) {
                    ok = false;
                    break;
                }
                dst[i] = static_cast<uint8_t>((hi << 4) | lo);
            }
            if (ok) {
                ++applied;
            }
        }
        break;
    }
    return applied;
}

namespace Gr2Port::GameCheck {

std::string_view PatchXml() {
    return Gr2PatchXml;
}

bool LooseFiles() {
    return loose_files.load(std::memory_order_relaxed);
}

} // namespace Gr2Port::GameCheck
