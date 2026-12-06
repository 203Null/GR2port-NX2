// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include <cmrc/cmrc.hpp>
#include <nlohmann/json.hpp>
#include <zlib.h>

#include "common/elf_info.h"
#include "common/gravity_rush.h"
#include "common/logging/log.h"
#include "common/memory_patcher.h"
#include "common/path_util.h"
#include "common/singleton.h"
#include "common/string_util.h"
#include "common/types.h"
#include "core/emulator_settings.h"
#include "core/file_sys/fs.h"
#include "core/game_check/game_patches.h"
#include "core/prompt_packs/gnf.h"
#include "core/prompt_packs/keyboard_prompts.h"
#include "core/prompt_packs/menu_text.h"
#include "core/prompt_packs/pad_prompts.h"
#include "core/prompt_packs/photo_prompts.h"
#include "core/prompt_packs/prompt_packs.h"
#include "core/recompiled/recompiled.h"
#include "input/input_handler.h"
#include "input/selected_pad.h"

#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/textures.h"

CMRC_DECLARE(gr2port_prompt_mods);

namespace PromptPacks {

namespace {

using Core::FileSys::FileMapContext;
using Core::FileSys::FileStat;
using Core::FileSys::IFile;
using Core::FileSys::MmapPolicy;

constexpr u64 MaxPackFormat = 3;
// Code patch addresses are in the address space of the game's GoldHEN patches: the executable's
// first segment at 0x400000.
constexpr u64 CodeBase = 0x400000;
constexpr u64 MaxCodePatchSize = 4096;
constexpr u64 HeaderSize = 32;
constexpr u64 EntrySize = 30;
constexpr u32 EncryptedTocFlag = 4;
constexpr u64 MaxTocLength = 64_MB;

// An original member, possibly of another archive, whose bytes a delta copies after those of the
// member it rebuilds.
struct Source {
    std::string archive_name;
    std::string archive;
    std::string path;
    u64 size{};
    u32 crc{};
};

struct Member {
    std::string archive_name; // As the pack writes it.
    std::string archive;      // Lower case.
    std::string path;         // Lower case, without a leading slash.
    u64 orig_size{};
    u32 orig_crc{};
    u64 new_size{};
    u32 new_crc{};
    std::filesystem::path delta;
    std::vector<Source> sources;
};

// Bytes a pack replaces in the game's executable, which its members depend on.
struct CodePatch {
    u64 address{};
    std::vector<u8> orig;
    std::vector<u8> patched;
};

enum class CodeState {
    None,    // The pack has no code patches.
    Pending, // Not applied yet: the executable is not loaded.
    Applied,
    Failed, // The executable is not the version the pack was made for.
};

struct Pack {
    std::string name; // The layout or the mod.
    std::filesystem::path dir;
    bool motion_controls{true};
    bool has_input_override{};
    // The keyboard pack: its members are blank and slots.json says where the bound keys go.
    bool has_slots{};
    std::vector<Member> members;
    std::vector<CodePatch> code;
    CodeState code_state{CodeState::None};
};

// The packs of the running game in the order they apply: the button prompt layout, then the mods.
struct PackSet {
    std::vector<Pack> packs;
    std::optional<std::size_t> layout;
    // The keyboard pack's blank textures, when the pad's prompts follow changed button bindings,
    // and the pad whose names they show.
    std::optional<Pack> pad_blank;
    std::string pad_layout;
    // The pad whose photo mode prompts follow the photo functions' changed pad bindings, and those
    // bindings (Photo).
    std::string photo_layout;
    Input::PadBindings::Map photo;
    // The Automatic setting: the packs of each layout of LiveLayouts, in its order, without the
    // mods and with the members that keep their size; the start layout's place there.
    std::vector<PackSet> live;
    u32 live_start{};
    // The words of the keyboard prompts' Control Layout page (MenuText) by the language of the UI
    // text file that gets them, in lower case, when the keyboard prompts may show; whether they
    // show at the start.
    std::map<std::string, std::string> titles;
    bool keyboard_start{};
};

// A mod pack of Gravity Rush 2 and the GR2Fork setting that turns it off. Mods are on unless the
// setting is false.
struct ModPack {
    const char* folder;
    const char* key;
};

constexpr std::array Gr2ModPacks{
    ModPack{"halloween", "gr2HalloweenItems"},
};

// Button prompt layouts; each one's pack is the folder of the same name.
constexpr std::array<std::string_view, 6> Layouts{
    "xbox", "switch", "steamdeck", "steamcontroller", "keyboard", "touchscreen"};

// The layouts the Automatic setting follows the input device between, as StartLayout names them:
// "off" is the game's own PlayStation prompts. Android's on screen controls have the touchscreen's.
#ifdef __ANDROID__
constexpr std::array<std::string_view, 7> LiveLayouts{
    "off", "xbox", "switch", "steamdeck", "steamcontroller", "keyboard", "touchscreen"};
constexpr u32 LiveTouchscreen = 6;
static_assert(LiveLayouts[LiveTouchscreen] == "touchscreen");
#else
constexpr std::array<std::string_view, 6> LiveLayouts{
    "off", "xbox", "switch", "steamdeck", "steamcontroller", "keyboard"};
#endif
constexpr u32 LivePlayStation = 0;
constexpr u32 LiveKeyboard = 5;
static_assert(LiveLayouts[LivePlayStation] == "off");
static_assert(LiveLayouts[LiveKeyboard] == "keyboard");

// An input of a pad moves a stick or trigger past AxisInput of 32767. A mouse move is an input
// once the mouse moved MouseInput pixels with no pad input for PadQuiet nanoseconds: Steam Input
// and gyro aiming move the mouse while a pad plays.
constexpr Sint16 AxisInput = 16384;
constexpr float MouseInput = 64.0f;
constexpr Uint64 PadQuiet = 2'000'000'000;

// A GNF blob: a 0x100-byte header, which holds the blob's size at 0xc, then the texture data.
constexpr u64 GnfHeader = 0x100;
constexpr u64 GnfSize = 0xc;

// The font the keyboard prompts draw key names in: the game's own DIN Round Bold.
constexpr std::string_view KeyFontArchive = "gravite2_chunk0.psarc";
constexpr std::string_view KeyFontArchiveName = "Gravite2_Chunk0.psarc";
constexpr std::string_view KeyFontPath = "font/dinroundoffcpro-bold.ttf";

// The archives that hold the UI's texts, one file for each language, as the packs name them.
constexpr std::array<std::pair<std::string_view, std::string_view>, 2> TextArchives{{
    {"gravite2_chunk0.psarc", "Gravite2_Chunk0.psarc"},
    {"gravite2_patch_chunk0.psarc", "Gravite2_Patch_Chunk0.psarc"},
}};

// The GR2 packs built into the executable, written to the user folder before the game starts.
constexpr std::string_view BundledPacks = "src/resources/prompt_mods/GR2";

// Valve's pads. Under Steam Input SDL reports the vendor and product of the pad behind Steam's
// virtual gamepad.
constexpr Uint16 ValveVendor = 0x28DE;
constexpr Uint16 SteamDeckProduct = 0x1205;
constexpr Uint16 SteamVirtualGamepadProduct = 0x11FF;
constexpr std::array<Uint16, 11> SteamControllerProducts{
    0x1101, 0x1102, 0x1105, 0x1106, 0x1142, 0x1201, 0x1202, 0x1302, 0x1303, 0x1304, 0x1305,
};

// 8BitDo's pads. In the modes whose gyro SDL reads, SDL gives them no type of pad; their face
// buttons carry the Xbox letters.
constexpr Uint16 EightBitDoVendor = 0x2DC8;

std::string LayoutOfType(SDL_GamepadType type) {
    switch (type) {
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE:
        return "xbox";
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return "switch";
    default:
        return {};
    }
}

std::string LayoutOfValvePad(Uint16 product) {
    if (product == SteamDeckProduct) {
        return "steamdeck";
    }
    if (std::find(SteamControllerProducts.begin(), SteamControllerProducts.end(), product) !=
        SteamControllerProducts.end()) {
        return "steamcontroller";
    }
    // Steam's virtual gamepad without the information of the pad behind it. Steam sets
    // SteamDeck=1 on a Steam Deck, where that pad is most likely the built-in controls.
    const char* deck = SDL_getenv("SteamDeck");
    if (product == SteamVirtualGamepadProduct && deck != nullptr && std::string_view(deck) == "1") {
        return "steamdeck";
    }
    return {};
}

std::string LayoutOfPad(SDL_JoystickID id) {
    const Uint16 vendor = SDL_GetGamepadVendorForID(id);
    const Uint16 product = SDL_GetGamepadProductForID(id);
    const SDL_GamepadType type = SDL_GetGamepadTypeForID(id);
    std::string layout = vendor == ValveVendor ? LayoutOfValvePad(product) : std::string{};
    if (layout.empty()) {
        layout = LayoutOfType(type);
    }
    if (layout.empty() && vendor == EightBitDoVendor) {
        layout = "xbox";
    }
    // The built-in controls of a Retroid Pocket in their Nintendo layout have Nintendo's prints.
    if (layout.empty() && Input::SendsNintendoPrints(id)) {
        layout = "switch";
    }
    // A pad of a vendor SDL does not know may name its layout itself: the built-in controls of a
    // Retroid Pocket in their Xbox layout are an "Xbox Wireless Controller".
    const char* const name = SDL_GetGamepadNameForID(id);
    if (layout.empty() && type == SDL_GAMEPAD_TYPE_STANDARD && name != nullptr &&
        std::string_view{name}.find("Xbox") != std::string_view::npos) {
        layout = "xbox";
    }
    const char* type_name = SDL_GetGamepadStringForType(type);
    LOG_INFO(Input, "Pad {:04x}:{:04x} ({}): button prompt layout \"{}\"", vendor, product,
             type_name != nullptr ? type_name : "unknown", layout);
    return layout;
}

// Whether a connected pad has a gyro sensor.
bool PadHasGyro(SDL_JoystickID id) {
    SDL_Gamepad* const pad = SDL_OpenGamepad(id);
    if (pad == nullptr) {
        return false;
    }
    const bool gyro = SDL_GamepadHasSensor(pad, SDL_SENSOR_GYRO);
    SDL_CloseGamepad(pad);
    return gyro;
}

// The layout of the pad that plays as player 1, else of the first pad with a layout; "off" for a
// PlayStation pad, which keeps the game's own prompts, and "keyboard" when no pad is connected,
// but "touchscreen" on Android with its on screen controls on.
// If gyro is not null, it receives whether that pad has a gyro sensor.
std::string ConnectedPadLayout(bool* gyro = nullptr) {
    if (gyro != nullptr) {
        *gyro = false;
    }
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        LOG_WARNING(Input, "Cannot check the pad type: {}", SDL_GetError());
        return "off";
    }
    SDL_UpdateJoysticks();
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    std::string layout;
    if (ids == nullptr || count == 0) {
        layout = "keyboard";
#ifdef __ANDROID__
        if (Gr2Port::Settings::Get().on_screen.on) {
            layout = "touchscreen";
        }
#endif
    }
    if (ids != nullptr) {
        const std::string picked = Input::SelectedPad::Guid();
        const auto chosen = std::find_if(ids, ids + count, [&](SDL_JoystickID id) {
            return !picked.empty() && Input::SelectedPad::GuidOf(id) == picked;
        });
        SDL_JoystickID pad = 0;
        if (chosen != ids + count) {
            pad = *chosen;
            layout = LayoutOfPad(pad);
        } else {
            for (int i = 0; i < count && layout.empty(); ++i) {
                pad = ids[i];
                layout = LayoutOfPad(pad);
            }
        }
        if (gyro != nullptr && pad != 0) {
            *gyro = PadHasGyro(pad);
        }
        SDL_free(ids);
    }
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    return layout.empty() ? "off" : layout;
}

// The player's input config.
std::filesystem::path PlayerInputConfig() {
    const std::string serial{Common::ElfInfo::Instance().GameSerial()};
    return Input::GetInputConfigFile(EmulatorSettings.IsUseUnifiedInputConfig() ? "default"
                                                                                : serial);
}

// The pad bindings of the player's input config.
Input::PadBindings::Map PlayerPadBindings() {
    return Input::PadBindings::Read(PlayerInputConfig());
}

// The layout GR2 starts with: the launcher's choice, else the connected pad's. "playstation" is the
// game's own prompts. gyro receives whether the connected pad has a gyro sensor.
std::string StartLayout(bool& gyro) {
    const std::string connected = ConnectedPadLayout(&gyro);
    const std::string prompts = Gr2Port::Settings::Get().mouse.prompts;
    if (prompts == "playstation") {
        return "off";
    }
    if (std::find(Layouts.begin(), Layouts.end(), prompts) != Layouts.end()) {
        return prompts;
    }
    return connected;
}

// Whether GR2's prompts follow the input device: the Automatic setting, which StartLayout takes
// for any value that names no layout.
bool IsAutomatic() {
    const std::string prompts = Gr2Port::Settings::Get().mouse.prompts;
    return prompts != "playstation" &&
           std::find(Layouts.begin(), Layouts.end(), prompts) == Layouts.end();
}

// Writes the embedded folder at from, with all it holds, to the folder to.
bool WriteTree(const cmrc::embedded_filesystem& files, const std::string& from,
               const std::filesystem::path& to) {
    std::error_code ec;
    std::filesystem::create_directories(to, ec);
    for (const auto& entry : files.iterate_directory(from)) {
        const std::string name = entry.filename();
        if (entry.is_directory()) {
            if (!WriteTree(files, from + "/" + name, to / name)) {
                return false;
            }
            continue;
        }
        const cmrc::file file = files.open(from + "/" + name);
        std::ofstream out{to / name, std::ios::binary | std::ios::trunc};
        out.write(file.begin(), static_cast<std::streamsize>(file.size()));
        if (!out) {
            return false;
        }
    }
    return true;
}

struct Live;

// An archive as the game sees it with the pack applied: the patched table of contents, the
// original bytes after it, then the replaced members, then the members of the Automatic setting.
struct Overlay {
    // A member of the Automatic setting at offset in the archive: the index of its Live::Member.
    struct Span {
        u64 offset;
        u32 member;
    };

    u64 base_size{};
    std::vector<u8> toc;
    std::vector<u8> data;
    std::shared_ptr<const Live> live;
    std::vector<Span> spans;
    u64 live_size{};

    u64 Size() const {
        return base_size + data.size() + live_size;
    }

    // Copies bytes of the Automatic setting's members from at on, as the layout shown has them,
    // up to the end of the member at at. Returns the bytes copied.
    u64 ReadLive(u64 at, std::span<u8> dst) const;
};

// The parts of a PSARC header the overlay uses. All header fields are big-endian.
struct Toc {
    u64 length{};
    u64 entry_count{};
    u64 block_size{};
    u64 width{}; // Bytes per block-size slot.
    u64 table_offset{};
    u64 block_count{};
};

struct Entry {
    u64 block{};
    u64 length{};
    u64 offset{};
};

u64 ReadBe(const u8* bytes, u64 count) {
    u64 value = 0;
    for (u64 i = 0; i < count; ++i) {
        value = (value << 8) | bytes[i];
    }
    return value;
}

void WriteBe(u8* bytes, u64 count, u64 value) {
    for (u64 i = count; i-- > 0;) {
        bytes[i] = static_cast<u8>(value);
        value >>= 8;
    }
}

u32 ReadLe32(const u8* bytes) {
    return static_cast<u32>(bytes[0]) | static_cast<u32>(bytes[1]) << 8 |
           static_cast<u32>(bytes[2]) << 16 | static_cast<u32>(bytes[3]) << 24;
}

u32 Crc32(std::span<const u8> bytes) {
    return static_cast<u32>(crc32_z(crc32_z(0, nullptr, 0), bytes.data(), bytes.size()));
}

u64 BlockCount(u64 length, u64 block_size) {
    return (length + block_size - 1) / block_size;
}

std::string NormalizeMemberPath(std::string_view path) {
    while (path.starts_with('/')) {
        path.remove_prefix(1);
    }
    return Common::ToLower(path);
}

// The lower-case file name of an archive under /app0, or nothing for any other path.
std::optional<std::string> ArchiveName(std::string_view guest_path) {
    if (!guest_path.starts_with("/app0/")) {
        return std::nullopt;
    }
    std::string name = Common::ToLower(guest_path.substr(guest_path.find_last_of('/') + 1));
    if (!name.ends_with(".psarc")) {
        return std::nullopt;
    }
    return name;
}

template <typename T>
std::optional<T> Field(const nlohmann::json& object, const char* key) {
    const auto it = object.find(key);
    if (it == object.end()) {
        return std::nullopt;
    }
    if constexpr (std::is_same_v<T, std::string>) {
        if (!it->is_string()) {
            return std::nullopt;
        }
    } else if constexpr (std::is_same_v<T, bool>) {
        if (!it->is_boolean()) {
            return std::nullopt;
        }
    } else if (!it->is_number_unsigned()) {
        return std::nullopt;
    }
    return it->get<T>();
}

std::optional<u32> ParseCrc(const std::string& text) {
    u32 value{};
    const char* end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value, 16);
    if (text.size() != 8 || result.ec != std::errc{} || result.ptr != end) {
        return std::nullopt;
    }
    return value;
}

std::optional<std::vector<u8>> ReadHostFile(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary};
    if (!file) {
        return std::nullopt;
    }
    std::vector<u8> bytes{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    if (file.bad()) {
        return std::nullopt;
    }
    return bytes;
}

// Reads a GR2Fork setting from config.json, like the other GR2Fork settings. A value of another
// type is ignored.
template <typename T>
std::optional<T> ReadSetting(const char* key) {
    const std::array files{
        Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "config.json",
    };
    for (const auto& path : files) {
        std::ifstream file{path};
        if (!file) {
            continue;
        }
        const auto root = nlohmann::json::parse(file, nullptr, false);
        if (!root.is_object()) {
            continue;
        }
        const auto section = root.find("GR2Fork");
        if (section == root.end() || !section->is_object()) {
            continue;
        }
        if (const auto value = Field<T>(*section, key)) {
            return value;
        }
        if (section->contains(key)) {
            LOG_WARNING(Loader, "Prompt packs: ignoring {} = {} in {}", key,
                        section->at(key).dump(), Common::FS::PathToUTF8String(path));
        }
    }
    return std::nullopt;
}

std::string ReadLayout(const char* key) {
    const auto layout = ReadSetting<std::string>(key);
    return layout ? Common::ToLower(*layout) : "off";
}

bool IsSafeRelative(const std::filesystem::path& path) {
    return !path.is_absolute() &&
           std::none_of(path.begin(), path.end(),
                        [](const std::filesystem::path& part) { return part == ".."; });
}

std::optional<std::vector<u8>> ParseHex(const std::string& text) {
    if (text.empty() || text.size() % 2 != 0) {
        return std::nullopt;
    }
    std::vector<u8> bytes(text.size() / 2);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const char* first = text.data() + 2 * i;
        const auto result = std::from_chars(first, first + 2, bytes[i], 16);
        if (result.ec != std::errc{} || result.ptr != first + 2) {
            return std::nullopt;
        }
    }
    return bytes;
}

std::optional<CodePatch> ParseCodePatch(const nlohmann::json& object) {
    const auto address = Field<std::string>(object, "address");
    const auto orig = Field<std::string>(object, "orig");
    const auto patched = Field<std::string>(object, "new");
    if (!address || !orig || !patched || !address->starts_with("0x")) {
        return std::nullopt;
    }
    u64 value{};
    const char* end = address->data() + address->size();
    const auto result = std::from_chars(address->data() + 2, end, value, 16);
    auto orig_bytes = ParseHex(*orig);
    auto patched_bytes = ParseHex(*patched);
    if (result.ec != std::errc{} || result.ptr != end || value < CodeBase || !orig_bytes ||
        !patched_bytes || orig_bytes->size() != patched_bytes->size() ||
        orig_bytes->size() > MaxCodePatchSize) {
        return std::nullopt;
    }
    return CodePatch{
        .address = value,
        .orig = std::move(*orig_bytes),
        .patched = std::move(*patched_bytes),
    };
}

std::optional<Source> ParseSource(const nlohmann::json& object) {
    const auto archive = Field<std::string>(object, "archive");
    const auto path = Field<std::string>(object, "path");
    const auto size = Field<u64>(object, "size");
    const auto crc = Field<std::string>(object, "crc32");
    const auto crc_value = crc ? ParseCrc(*crc) : std::nullopt;
    if (!archive || !path || !size || !crc_value) {
        return std::nullopt;
    }
    return Source{
        .archive_name = *archive,
        .archive = Common::ToLower(*archive),
        .path = NormalizeMemberPath(*path),
        .size = *size,
        .crc = *crc_value,
    };
}

std::optional<Member> ParseMember(const nlohmann::json& object, const std::filesystem::path& dir) {
    const auto archive = Field<std::string>(object, "archive");
    const auto path = Field<std::string>(object, "path");
    const auto orig_size = Field<u64>(object, "orig_size");
    const auto orig_crc = Field<std::string>(object, "orig_crc32");
    const auto new_size = Field<u64>(object, "new_size");
    const auto new_crc = Field<std::string>(object, "new_crc32");
    const auto delta = Field<std::string>(object, "delta");
    if (!archive || !path || !orig_size || !orig_crc || !new_size || !new_crc || !delta) {
        return std::nullopt;
    }
    const auto orig_crc_value = ParseCrc(*orig_crc);
    const auto new_crc_value = ParseCrc(*new_crc);
    const std::filesystem::path delta_path{*delta};
    if (!orig_crc_value || !new_crc_value || !IsSafeRelative(delta_path)) {
        return std::nullopt;
    }
    Member member{
        .archive_name = *archive,
        .archive = Common::ToLower(*archive),
        .path = NormalizeMemberPath(*path),
        .orig_size = *orig_size,
        .orig_crc = *orig_crc_value,
        .new_size = *new_size,
        .new_crc = *new_crc_value,
        .delta = dir / delta_path,
    };
    if (const auto sources = object.find("sources"); sources != object.end()) {
        if (!sources->is_array()) {
            return std::nullopt;
        }
        for (const auto& item : *sources) {
            auto source = ParseSource(item);
            if (!source) {
                return std::nullopt;
            }
            member.sources.push_back(std::move(*source));
        }
    }
    return member;
}

// Loads prompt_mods/<game>/<folder>/pack.json. kind names the field that holds the folder name:
// "layout" for a button prompt pack, "mod" for a mod pack.
std::optional<Pack> LoadPack(const std::string& game, const std::string& folder, const char* kind) {
    Pack pack{
        .name = folder,
        .dir =
            Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "prompt_mods" / game / folder,
    };
    const auto manifest_path = pack.dir / "pack.json";
    std::ifstream file{manifest_path};
    if (!file) {
        LOG_ERROR(Loader, "Prompt packs: {} is missing, the {} pack is not applied",
                  Common::FS::PathToUTF8String(manifest_path), folder);
        return std::nullopt;
    }
    const auto root = nlohmann::json::parse(file, nullptr, false);
    const auto members = root.is_object() ? root.find("members") : root.end();
    const auto format = root.is_object() ? Field<u64>(root, "format") : std::nullopt;
    if (!format || *format == 0 || *format > MaxPackFormat ||
        Field<std::string>(root, "game") != game || Field<std::string>(root, kind) != folder ||
        members == root.end() || !members->is_array()) {
        LOG_ERROR(Loader, "Prompt packs: {} is not a {} pack for {} {}",
                  Common::FS::PathToUTF8String(manifest_path), kind, game, folder);
        return std::nullopt;
    }
    for (const auto& object : *members) {
        auto member = ParseMember(object, pack.dir);
        if (!member) {
            LOG_ERROR(Loader, "Prompt packs: {} holds a malformed member {}",
                      Common::FS::PathToUTF8String(manifest_path), object.dump());
            return std::nullopt;
        }
        pack.members.push_back(std::move(*member));
    }
    if (const auto code = root.find("code"); code != root.end()) {
        if (!code->is_array()) {
            LOG_ERROR(Loader, "Prompt packs: {} holds malformed code patches",
                      Common::FS::PathToUTF8String(manifest_path));
            return std::nullopt;
        }
        for (const auto& object : *code) {
            auto patch = ParseCodePatch(object);
            if (!patch) {
                LOG_ERROR(Loader, "Prompt packs: {} holds a malformed code patch {}",
                          Common::FS::PathToUTF8String(manifest_path), object.dump());
                return std::nullopt;
            }
            pack.code.push_back(std::move(*patch));
        }
        if (!pack.code.empty()) {
            pack.code_state = CodeState::Pending;
        }
    }
    pack.motion_controls = Field<bool>(root, "motion_controls").value_or(true);
    std::error_code ec;
    pack.has_input_override = std::filesystem::is_regular_file(pack.dir / "input.ini", ec);
    pack.has_slots = std::filesystem::is_regular_file(pack.dir / "slots.json", ec);
    LOG_INFO(Loader, "Prompt packs: {} {} {} with {} members", game, folder,
             Field<std::string>(root, "version").value_or("(no version)"), pack.members.size());
    return pack;
}

// The Xbox pack's text says the motion controls are not supported. The Switch pack's text is the
// same but for those records, which it leaves as the game has them: the pack takes it for a pad
// with a gyro, each text member from the Switch member of the same original.
void TakeMotionText(const std::string& game, Pack& pack) {
    const auto worded = LoadPack(game, "switch", "layout");
    if (!worded) {
        return;
    }
    u32 taken = 0;
    for (Member& member : pack.members) {
        if (!member.path.ends_with(".txb")) {
            continue;
        }
        const auto same = std::ranges::find_if(worded->members, [&member](const Member& other) {
            return other.archive == member.archive && other.path == member.path &&
                   other.orig_size == member.orig_size && other.orig_crc == member.orig_crc;
        });
        if (same != worded->members.end()) {
            member = *same;
            ++taken;
        }
    }
    LOG_INFO(Loader,
             "Prompt packs: the pad has a gyro, so {} text members of the {} pack keep the motion "
             "controls' wording",
             taken, pack.name);
}

// The words of the keyboard prompts' Control Layout page for each language's UI text file, from
// the keyboard pack's titles.json: by the language as the file's name has it, in lower case.
std::map<std::string, std::string> ReadTitles(const std::string& game) {
    std::map<std::string, std::string> titles;
    std::ifstream file{Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "prompt_mods" /
                       game / "keyboard" / "titles.json"};
    if (!file) {
        return titles;
    }
    const auto root = nlohmann::json::parse(file, nullptr, false);
    const auto texts = root.is_object() ? root.find("control_layout") : root.end();
    if (texts == root.end() || !texts->is_object()) {
        return titles;
    }
    for (const auto& [language, title] : texts->items()) {
        if (title.is_string()) {
            titles.emplace(Common::ToLower(language), title.get<std::string>());
        }
    }
    return titles;
}

// The packs of a button prompt layout of game: the layout's pack, and when the pad's bindings
// changed, the keyboard pack's blank textures and the photo prompts. gyro says whether the pad has
// a gyro sensor.
PackSet LoadLayoutPacks(const std::string& game, const std::string& layout, bool gyro) {
    PackSet set;
    const bool is_gr2 = game == "GR2";
    // GR2's own PlayStation prompts take the playstation pack: the icons of GR2port's own
    // functions, in the game's art.
    if (std::find(Layouts.begin(), Layouts.end(), layout) != Layouts.end() ||
        (is_gr2 && layout == "off")) {
        if (auto pack = LoadPack(game, layout == "off" ? "playstation" : layout, "layout")) {
            if (is_gr2 && layout == "xbox" && gyro && EmulatorSettings.IsMotionControlsEnabled()) {
                TakeMotionText(game, *pack);
            }
            set.layout = set.packs.size();
            set.packs.push_back(std::move(*pack));
        }
    } else if (layout != "off") {
        LOG_WARNING(Loader, "Prompt packs: unknown layout \"{}\", the game keeps its prompts",
                    layout);
    }
    if (!is_gr2) {
        return set;
    }
    // The touchscreen prompts are the PlayStation's but for the touch pad and the pad's picture.
    const std::string buttons = layout == "off" || layout == "touchscreen" ? "playstation" : layout;
    // Pad prompts follow the player's button bindings; the keyboard's follow its keys already.
    if (layout != "keyboard" && !Pad::Changed(PlayerPadBindings()).empty()) {
        if (auto blank = LoadPack(game, "keyboard", "layout"); blank && blank->has_slots) {
            set.pad_blank = std::move(*blank);
            set.pad_layout = buttons;
        }
    }
    // The photo functions' prompts follow their pad bindings, drawn from the layout's own icons;
    // a back paddle takes a shoulder key of the keyboard pack's.
    if (layout != "keyboard" &&
        (layout == "off" || std::find(Layouts.begin(), Layouts.end(), layout) != Layouts.end())) {
        if (auto photo = Input::PadBindings::ReadPhoto(PlayerInputConfig());
            Photo::Changed(buttons, photo)) {
            set.photo_layout = buttons;
            set.photo = std::move(photo);
            if (!set.pad_blank && Photo::UsesPaddle(set.photo)) {
                if (auto blank = LoadPack(game, "keyboard", "layout"); blank && blank->has_slots) {
                    set.pad_blank = std::move(*blank);
                    set.pad_layout = buttons;
                }
            }
        }
    }
    return set;
}

PackSet LoadPacks() {
    const bool is_gr2 = Common::IsGravityRush2();
    if (!is_gr2 && !Common::IsGravityRushRemastered()) {
        return {};
    }
    const std::string game = is_gr2 ? "GR2" : "GRR";
    // GR2 shows the buttons of the pad that plays it.
    bool gyro = false;
    const std::string layout = is_gr2 ? StartLayout(gyro) : ReadLayout("grrPromptLayout");
    PackSet set = LoadLayoutPacks(game, layout, gyro);
    if (!is_gr2) {
        return set;
    }
    // Under the keyboard prompts the Control Layout page is the mouse and keyboard's.
    if (layout == "keyboard" || IsAutomatic()) {
        set.titles = ReadTitles(game);
        set.keyboard_start = layout == "keyboard";
    }
    const auto mods = Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "prompt_mods" / game;
    for (const ModPack& mod : Gr2ModPacks) {
        // GR2port's launcher holds the Halloween items' switch.
        const bool on = std::string_view{mod.folder} == "halloween"
                            ? Gr2Port::GamePatches::HalloweenItems()
                            : ReadSetting<bool>(mod.key).value_or(true);
        if (!on) {
            continue;
        }
        std::error_code ec;
        if (!std::filesystem::is_directory(mods / mod.folder, ec)) {
            LOG_INFO(Loader, "Prompt packs: the {} mod is not installed", mod.folder);
            continue;
        }
        if (auto pack = LoadPack(game, mod.folder, "mod")) {
            set.packs.push_back(std::move(*pack));
        }
    }
    // The Automatic setting follows the input device: every layout's members that keep their size
    // change with it. A member any layout resizes, such as the text, stays the start layout's.
    if (IsAutomatic()) {
        std::set<std::pair<std::string, std::string>> resized;
        for (const std::string_view name : LiveLayouts) {
            if (name == layout) {
                set.live_start = static_cast<u32>(set.live.size());
            }
            for (const Pack& pack :
                 set.live.emplace_back(LoadLayoutPacks(game, std::string{name}, false)).packs) {
                for (const Member& member : pack.members) {
                    if (member.new_size != member.orig_size) {
                        resized.emplace(member.archive, member.path);
                    }
                }
            }
        }
        for (PackSet& live : set.live) {
            for (Pack& pack : live.packs) {
                std::erase_if(pack.members, [&](const Member& member) {
                    return resized.contains({member.archive, member.path});
                });
            }
        }
    }
    return set;
}

// The code state of a pack changes only in ApplyCodePatches, which runs while the executable loads,
// before any game thread reads the packs.
PackSet& LoadedPacks() {
    static PackSet none;
    static std::mutex mutex;
    static PackSet set;
    static bool loaded{};
    std::scoped_lock lock{mutex};
    if (!loaded) {
        // The settings are per game, so nothing is decided before the game serial is known.
        if (Common::ElfInfo::Instance().GameSerial().empty()) {
            return none;
        }
        loaded = true;
        set = LoadPacks();
    }
    return set;
}

const PackSet& ActivePacks() {
    return LoadedPacks();
}

u8* CodeAddress(const CodePatch& patch) {
    const u64 offset = patch.address - CodeBase;
    if (offset > MemoryPatcher::g_eboot_image_size ||
        patch.orig.size() > MemoryPatcher::g_eboot_image_size - offset) {
        return nullptr;
    }
    return reinterpret_cast<u8*>(MemoryPatcher::g_eboot_address + offset);
}

// Puts back the original bytes of an applied pack whose members failed to apply. Bytes that are no
// longer the pack's are left alone.
void RevertCodePatches(const Pack& pack) {
    for (const CodePatch& patch : pack.code) {
        u8* code = CodeAddress(patch);
        if (code != nullptr && std::memcmp(code, patch.patched.data(), patch.patched.size()) == 0) {
            // Recompiled mode: recompiled C that does not read these bytes as it runs leaves
            // their functions to the runtime, so the bytes put back take effect.
            const VAddr address = reinterpret_cast<VAddr>(code);
            Core::Recompiled::CheckWrite(address, patch.orig.size());
            std::memcpy(code, patch.orig.data(), patch.orig.size());
            Core::Recompiled::Invalidate(address, patch.orig.size());
        } else {
            LOG_ERROR(Loader, "Prompt packs: the code at {:#x} changed, the {} pack leaves it",
                      patch.address, pack.name);
        }
    }
}

const Pack* LayoutPack() {
    const PackSet& set = ActivePacks();
    return set.layout ? &set.packs[*set.layout] : nullptr;
}

bool HasArchive(const PackSet& set, const std::string& name) {
    const auto in = [&](const Pack& pack) {
        return std::ranges::any_of(pack.members,
                                   [&](const Member& member) { return member.archive == name; });
    };
    return std::ranges::any_of(set.packs, in) || (set.pad_blank && in(*set.pad_blank)) ||
           std::ranges::any_of(set.live,
                               [&](const PackSet& live) { return HasArchive(live, name); });
}

bool ReadAt(IFile& file, u64 offset, std::span<u8> dst) {
    if (!file.Seek(static_cast<s64>(offset), Common::FS::SeekOrigin::SetOrigin)) {
        return false;
    }
    u64 done = 0;
    while (done < dst.size()) {
        const s64 got = file.Read(dst.data() + done, dst.size() - done);
        if (got <= 0) {
            return false;
        }
        done += static_cast<u64>(got);
    }
    return true;
}

std::optional<Toc> ReadToc(IFile& file, std::vector<u8>& toc_bytes) {
    std::array<u8, HeaderSize> header{};
    if (!ReadAt(file, 0, header) || std::memcmp(header.data(), "PSAR", 4) != 0 ||
        std::memcmp(header.data() + 8, "zlib", 4) != 0) {
        return std::nullopt;
    }
    Toc toc{
        .length = ReadBe(header.data() + 12, 4),
        .entry_count = ReadBe(header.data() + 20, 4),
        .block_size = ReadBe(header.data() + 24, 4),
    };
    const u64 entry_size = ReadBe(header.data() + 16, 4);
    const u64 flags = ReadBe(header.data() + 28, 4);
    if (entry_size != EntrySize || toc.entry_count == 0 || toc.block_size == 0 ||
        (flags & EncryptedTocFlag) != 0) {
        return std::nullopt;
    }
    toc.width = 1;
    while ((u64{1} << (8 * toc.width)) < toc.block_size) {
        ++toc.width;
    }
    toc.table_offset = HeaderSize + toc.entry_count * EntrySize;
    if (toc.length < toc.table_offset || toc.length > MaxTocLength) {
        return std::nullopt;
    }
    toc.block_count = (toc.length - toc.table_offset) / toc.width;
    toc_bytes.resize(toc.length);
    if (!ReadAt(file, 0, toc_bytes)) {
        return std::nullopt;
    }
    return toc;
}

u8* EntryBytes(std::vector<u8>& toc_bytes, u64 index) {
    return toc_bytes.data() + HeaderSize + index * EntrySize;
}

Entry ReadEntry(std::vector<u8>& toc_bytes, u64 index) {
    const u8* bytes = EntryBytes(toc_bytes, index);
    return {
        .block = ReadBe(bytes + 16, 4),
        .length = ReadBe(bytes + 20, 5),
        .offset = ReadBe(bytes + 25, 5),
    };
}

u8* BlockSlot(std::vector<u8>& toc_bytes, const Toc& toc, u64 block) {
    return toc_bytes.data() + toc.table_offset + block * toc.width;
}

// A stored size of 0 is a raw block of block_size bytes, a stored size equal to the block's
// length is a raw block, and any other size is a zlib stream.
std::optional<std::vector<u8>> ReadMember(IFile& file, const Toc& toc, std::vector<u8>& toc_bytes,
                                          const Entry& entry) {
    const u64 blocks = BlockCount(entry.length, toc.block_size);
    if (entry.block > toc.block_count || blocks > toc.block_count - entry.block) {
        return std::nullopt;
    }
    std::vector<u8> member(entry.length);
    std::vector<u8> stored;
    u64 offset = entry.offset;
    for (u64 i = 0; i < blocks; ++i) {
        const u64 length = std::min(toc.block_size, entry.length - i * toc.block_size);
        const u64 slot = ReadBe(BlockSlot(toc_bytes, toc, entry.block + i), toc.width);
        stored.resize(slot != 0 ? slot : toc.block_size);
        if (!ReadAt(file, offset, stored)) {
            return std::nullopt;
        }
        u8* dst = member.data() + i * toc.block_size;
        if (stored.size() == length) {
            std::memcpy(dst, stored.data(), length);
        } else {
            uLongf dst_length = static_cast<uLongf>(length);
            if (uncompress(dst, &dst_length, stored.data(), static_cast<uLong>(stored.size())) !=
                    Z_OK ||
                dst_length != length) {
                return std::nullopt;
            }
        }
        offset += stored.size();
    }
    return member;
}

// Builds a member from a GPD1 delta: COPY ops take ranges of the original, DATA ops carry the
// bytes that are not in it.
std::optional<std::vector<u8>> ApplyDelta(std::span<const u8> orig, std::span<const u8> delta) {
    u64 pos = 0;
    const auto take = [&](u64 count) -> const u8* {
        if (delta.size() - pos < count) {
            return nullptr;
        }
        const u8* bytes = delta.data() + pos;
        pos += count;
        return bytes;
    };
    const u8* header = take(16);
    if (header == nullptr || std::memcmp(header, "GPD1", 4) != 0 ||
        ReadLe32(header + 4) != orig.size()) {
        return std::nullopt;
    }
    const u64 new_size = ReadLe32(header + 8);
    const u32 op_count = ReadLe32(header + 12);
    std::vector<u8> member;
    member.reserve(new_size);
    for (u32 i = 0; i < op_count; ++i) {
        const u8* kind = take(1);
        if (kind == nullptr) {
            return std::nullopt;
        }
        if (*kind == 0) {
            const u8* args = take(8);
            if (args == nullptr) {
                return std::nullopt;
            }
            const u64 offset = ReadLe32(args);
            const u64 length = ReadLe32(args + 4);
            if (offset > orig.size() || length > orig.size() - offset ||
                length > new_size - member.size()) {
                return std::nullopt;
            }
            member.insert(member.end(), orig.data() + offset, orig.data() + offset + length);
        } else if (*kind == 1) {
            const u8* args = take(4);
            if (args == nullptr) {
                return std::nullopt;
            }
            const u64 length = ReadLe32(args);
            const u8* bytes = take(length);
            if (bytes == nullptr || length > new_size - member.size()) {
                return std::nullopt;
            }
            member.insert(member.end(), bytes, bytes + length);
        } else {
            return std::nullopt;
        }
    }
    if (member.size() != new_size || pos != delta.size()) {
        return std::nullopt;
    }
    return member;
}

// Whether any block of any entry is a zlib stream. Some archives store every block raw.
bool HasZlibBlocks(std::vector<u8>& toc_bytes, const Toc& toc) {
    for (u64 index = 0; index < toc.entry_count; ++index) {
        const Entry entry = ReadEntry(toc_bytes, index);
        const u64 blocks = BlockCount(entry.length, toc.block_size);
        if (entry.block > toc.block_count || blocks > toc.block_count - entry.block) {
            continue;
        }
        for (u64 i = 0; i < blocks; ++i) {
            const u64 length = std::min(toc.block_size, entry.length - i * toc.block_size);
            const u64 slot = ReadBe(BlockSlot(toc_bytes, toc, entry.block + i), toc.width);
            if (slot != 0 && slot != length) {
                return true;
            }
        }
    }
    return false;
}

// Appends the member in block_size pieces and fills its block-size slots. A piece is stored raw
// unless compress is set and zlib shrinks it.
void AppendBlocks(std::span<const u8> member, const Toc& toc, std::vector<u8>& toc_bytes,
                  u64 first_block, bool compress, std::vector<u8>& data) {
    std::vector<u8> packed(compressBound(static_cast<uLong>(toc.block_size)));
    for (u64 i = 0; i < BlockCount(member.size(), toc.block_size); ++i) {
        const u8* piece = member.data() + i * toc.block_size;
        const u64 length = std::min(toc.block_size, member.size() - i * toc.block_size);
        uLongf packed_length = static_cast<uLongf>(packed.size());
        const bool shrunk = compress &&
                            compress2(packed.data(), &packed_length, piece,
                                      static_cast<uLong>(length), Z_DEFAULT_COMPRESSION) == Z_OK &&
                            packed_length < length;
        u64 slot;
        if (shrunk) {
            data.insert(data.end(), packed.data(), packed.data() + packed_length);
            slot = packed_length;
        } else {
            data.insert(data.end(), piece, piece + length);
            slot = length == toc.block_size ? 0 : length;
        }
        WriteBe(BlockSlot(toc_bytes, toc, first_block + i), toc.width, slot);
    }
}

// Set while the packs open their other archives, so those opens return the original files.
thread_local bool g_opening_archives{};

// An archive the packs replace members of or read source members from.
struct Archive {
    std::string name; // As a pack writes it.
    std::unique_ptr<IFile> owned;
    IFile* file{};
    Toc toc;
    std::vector<u8> toc_bytes;
    bool compress{};
    std::unordered_map<std::string, u64> entries; // Member path -> entry index, 0 when absent.
    // The members read so far, by path: the layouts of the Automatic setting read the same ones.
    std::unordered_map<std::string, std::vector<u8>> read;
};

using MemberKey = std::pair<std::string, std::string>; // Archive, member path.

// Reads the table of contents and finds the entry of every path the packs ask for.
bool IndexArchive(Archive& archive) {
    const auto toc = ReadToc(*archive.file, archive.toc_bytes);
    if (!toc) {
        LOG_ERROR(Loader, "Prompt packs: {} is not a PSARC archive the packs can patch",
                  archive.name);
        return false;
    }
    archive.toc = *toc;
    const auto manifest =
        ReadMember(*archive.file, *toc, archive.toc_bytes, ReadEntry(archive.toc_bytes, 0));
    if (!manifest) {
        LOG_ERROR(Loader, "Prompt packs: the file list of {} is unreadable", archive.name);
        return false;
    }
    // The new blocks follow the archive's own convention, so a reader that only ever sees raw
    // blocks in it gets raw blocks.
    archive.compress = HasZlibBlocks(archive.toc_bytes, *toc);

    // Line i of the file list names entry i + 1.
    const std::string_view list{reinterpret_cast<const char*>(manifest->data()), manifest->size()};
    u64 line_index = 0;
    for (u64 start = 0; start < list.size() && line_index + 1 < toc->entry_count; ++line_index) {
        const u64 end = std::min<u64>(list.find('\n', start), list.size());
        std::string_view line = list.substr(start, end - start);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (const auto it = archive.entries.find(NormalizeMemberPath(line));
            it != archive.entries.end()) {
            it->second = line_index + 1;
        }
        start = end + 1;
    }
    return true;
}

std::optional<std::vector<u8>> ReadOriginal(std::map<std::string, Archive>& archives,
                                            const std::string& name, const std::string& path) {
    // The layouts compose on several threads, which share the archives' files and reads.
    static std::mutex mutex;
    std::scoped_lock lock{mutex};
    Archive& archive = archives.at(name);
    const u64 index = archive.file != nullptr ? archive.entries.at(path) : 0;
    if (index == 0) {
        LOG_ERROR(Loader, "Prompt packs: {} has no {}", archive.name, path);
        return std::nullopt;
    }
    if (const auto it = archive.read.find(path); it != archive.read.end()) {
        return it->second;
    }
    auto member = ReadMember(*archive.file, archive.toc, archive.toc_bytes,
                             ReadEntry(archive.toc_bytes, index));
    if (member) {
        archive.read.emplace(path, *member);
    }
    return member;
}

// Applies one pack on top of the members the packs before it replaced, or changes nothing when
// any member fails to verify. A pack may list a path once per version of it the pack accepts;
// the member whose original is the path's current content applies.
bool ApplyPack(const Pack& pack, std::map<std::string, Archive>& archives,
               std::map<MemberKey, std::vector<u8>>& members, std::vector<MemberKey>& order) {
    std::map<MemberKey, std::vector<u8>> updates;
    for (const Member& member : pack.members) {
        MemberKey key{member.archive, member.path};
        if (updates.contains(key)) {
            continue;
        }
        std::optional<std::vector<u8>> current;
        if (const auto it = members.find(key); it != members.end()) {
            current = it->second;
        } else {
            current = ReadOriginal(archives, member.archive, member.path);
        }
        if (!current) {
            return false;
        }
        const u32 crc = Crc32(*current);
        const auto match = std::ranges::find_if(pack.members, [&](const Member& other) {
            return other.archive == member.archive && other.path == member.path &&
                   other.orig_size == current->size() && other.orig_crc == crc;
        });
        if (match == pack.members.end()) {
            LOG_ERROR(Loader, "Prompt packs: {} in {} is not the version the {} pack was made for",
                      member.path, member.archive_name, pack.name);
            return false;
        }
        for (const Source& source : match->sources) {
            const auto bytes = ReadOriginal(archives, source.archive, source.path);
            if (!bytes || bytes->size() != source.size || Crc32(*bytes) != source.crc) {
                LOG_ERROR(Loader,
                          "Prompt packs: {} in {} is not the version the {} pack was made for",
                          source.path, source.archive_name, pack.name);
                return false;
            }
            current->insert(current->end(), bytes->begin(), bytes->end());
        }
        Archive& archive = archives.at(member.archive);
        const Entry entry = ReadEntry(archive.toc_bytes, archive.entries.at(member.path));
        const auto delta = ReadHostFile(match->delta);
        auto updated = delta ? ApplyDelta(*current, *delta) : std::nullopt;
        if (!updated || updated->size() != match->new_size || Crc32(*updated) != match->new_crc ||
            BlockCount(updated->size(), archive.toc.block_size) !=
                BlockCount(entry.length, archive.toc.block_size)) {
            LOG_ERROR(Loader, "Prompt packs: the delta for {} in {} is missing or damaged",
                      member.path, member.archive_name);
            return false;
        }
        updates.emplace(std::move(key), std::move(*updated));
    }
    for (const Member& member : pack.members) {
        MemberKey key{member.archive, member.path};
        if (!members.contains(key) && std::ranges::find(order, key) == order.end()) {
            order.push_back(key);
        }
    }
    for (auto& [key, bytes] : updates) {
        members[key] = std::move(bytes);
    }
    return true;
}

// Asks archives for every member the packs of set replace or read, the layouts' of the Automatic
// setting included.
void WantMembers(const PackSet& set, std::map<std::string, Archive>& archives) {
    const auto want = [&](const std::string& archive, const std::string& name,
                          const std::string& path) {
        Archive& entry = archives[archive];
        if (entry.name.empty()) {
            entry.name = name;
        }
        entry.entries.emplace(path, 0);
    };
    if (set.pad_blank) {
        for (const Member& member : set.pad_blank->members) {
            want(member.archive, member.archive_name, member.path);
        }
        want(std::string(KeyFontArchive), std::string(KeyFontArchiveName),
             std::string(KeyFontPath));
    }
    if (!set.photo_layout.empty()) {
        for (const std::string& path : Photo::Members()) {
            want(std::string(KeyFontArchive), std::string(KeyFontArchiveName), path);
        }
    }
    for (const Pack& pack : set.packs) {
        for (const Member& member : pack.members) {
            want(member.archive, member.archive_name, member.path);
            for (const Source& source : member.sources) {
                want(source.archive, source.archive_name, source.path);
            }
        }
        if (pack.has_slots) {
            want(std::string(KeyFontArchive), std::string(KeyFontArchiveName),
                 std::string(KeyFontPath));
        }
    }
    for (const auto& [language, title] : set.titles) {
        for (const auto& [archive, name] : TextArchives) {
            want(std::string(archive), std::string(name), "txb/ui_" + language + ".txb");
        }
    }
    for (const PackSet& live : set.live) {
        WantMembers(live, archives);
    }
}

// The members a set of packs replaces, in the order the overlay appends them, and whether the UI's
// texts hold the keyboard prompts' Control Layout page.
struct Composed {
    std::map<MemberKey, std::vector<u8>> members;
    std::vector<MemberKey> order;
    bool titles{};
};

// Gives each language's UI text, as the packs left it, the keyboard prompts' texts of the Control
// Layout page. False when a text file does not take them, and then none has them.
bool AddTitles(const PackSet& set, std::map<std::string, Archive>& archives,
               std::map<MemberKey, std::vector<u8>>& members, std::vector<MemberKey>& order) {
    std::map<MemberKey, std::vector<u8>> texts;
    for (const auto& [name, shown] : TextArchives) {
        Archive& archive = archives.at(std::string(name));
        for (const auto& [language, title] : set.titles) {
            MemberKey key{std::string(name), "txb/ui_" + language + ".txb"};
            // An archive holds the languages of its region.
            const u64 index = archive.file != nullptr ? archive.entries.at(key.second) : 0;
            if (index == 0) {
                continue;
            }
            const auto current = members.find(key);
            auto text = current != members.end() ? std::optional{current->second}
                                                 : ReadOriginal(archives, key.first, key.second);
            const u64 block = archive.toc.block_size;
            if (!text || !MenuText::AddKeyboardTitle(*text, title) ||
                BlockCount(text->size(), block) !=
                    BlockCount(ReadEntry(archive.toc_bytes, index).length, block)) {
                LOG_ERROR(Loader,
                          "Prompt packs: {} in {} does not take the keyboard prompts' texts, the "
                          "Control Layout page keeps its name",
                          key.second, shown);
                return false;
            }
            texts.emplace(std::move(key), std::move(*text));
        }
    }
    for (auto& [key, text] : texts) {
        if (!members.contains(key)) {
            order.push_back(key);
        }
        members[key] = std::move(text);
    }
    return !texts.empty();
}

// Applies the packs of set, each on top of the members the ones before it replaced, and draws the
// bindings of the keyboard, the pad and the photo functions into the members.
Composed ComposeMembers(const PackSet& set, std::map<std::string, Archive>& archives) {
    Composed composed;
    std::map<MemberKey, std::vector<u8>>& members = composed.members;
    std::vector<MemberKey>& order = composed.order;
    for (const Pack& pack : set.packs) {
        if (pack.code_state == CodeState::Pending || pack.code_state == CodeState::Failed) {
            LOG_ERROR(Loader,
                      "Prompt packs: the {} pack is not applied because its code patches are not",
                      pack.name);
            continue;
        }
        if (!ApplyPack(pack, archives, members, order)) {
            LOG_ERROR(Loader, "Prompt packs: the {} pack is not applied", pack.name);
            if (pack.code_state == CodeState::Applied) {
                RevertCodePatches(pack);
            }
            continue;
        }
        if (pack.has_slots) {
            const auto font =
                ReadOriginal(archives, std::string(KeyFontArchive), std::string(KeyFontPath));
            if (font) {
                Keyboard::Compose(pack.dir / "slots.json", *font, Keyboard::BoundLabels(), members);
            }
        }
    }
    std::map<MemberKey, std::vector<u8>> blank;
    std::optional<std::vector<u8>> font;
    if (set.pad_blank) {
        std::vector<MemberKey> blank_order;
        font = ReadOriginal(archives, std::string(KeyFontArchive), std::string(KeyFontPath));
        if (font && ApplyPack(*set.pad_blank, archives, blank, blank_order)) {
            // The prompts are drawn into the members as the layout left them, the game's own
            // where it left them alone.
            for (const MemberKey& key : blank_order) {
                if (!members.contains(key)) {
                    if (auto original = ReadOriginal(archives, key.first, key.second)) {
                        members.emplace(key, std::move(*original));
                        order.push_back(key);
                    }
                }
            }
            const auto bindings = PlayerPadBindings();
            const std::set<std::string> changed = Pad::Changed(bindings);
            Keyboard::Compose(set.pad_blank->dir / "slots.json", *font,
                              Pad::Labels(set.pad_layout, bindings), members, &changed, &blank);
        }
    }
    if (!set.photo_layout.empty()) {
        const auto read = [&](const std::string& path) -> std::optional<std::vector<u8>> {
            const MemberKey key{std::string(KeyFontArchive), path};
            if (const auto member = members.find(key); member != members.end()) {
                return member->second;
            }
            return ReadOriginal(archives, key.first, key.second);
        };
        // The keyboard pack's L1 key with text on it in place of the key's name.
        const auto shoulder_key = [&](const std::string& text) -> std::optional<std::vector<u8>> {
            const MemberKey key{std::string(KeyFontArchive), "gcd/photomode_key_07.gnf"};
            const auto empty = blank.find(key);
            if (!set.pad_blank || !font || empty == blank.end()) {
                return std::nullopt;
            }
            std::map<MemberKey, std::vector<u8>> drawn{{key, empty->second}};
            const std::set<std::string> only{"L1"};
            Keyboard::Compose(set.pad_blank->dir / "slots.json", *font,
                              {{"L1", Keyboard::Label{text, {}, {}}}}, drawn, &only, &blank);
            const std::vector<u8>& bytes = drawn.at(key);
            const auto texture = Gnf::Parse(bytes);
            return texture ? std::optional{Gnf::Decode(bytes, *texture)} : std::nullopt;
        };
        for (auto& [path, bytes] :
             Photo::Compose(set.photo_layout, set.photo, read, shoulder_key)) {
            const MemberKey key{std::string(KeyFontArchive), path};
            if (!members.contains(key)) {
                order.push_back(key);
            }
            members[key] = std::move(bytes);
        }
    }
    composed.titles = !set.titles.empty() && AddTitles(set, archives, members, order);
    return composed;
}

// The Automatic setting: every layout's version of each member the layouts change and keep the
// size of, in pieces of LiveChunk bytes that the versions share, and the GNF blobs in those members
// whose texture data differs between layouts.
constexpr u64 LiveChunk = 4096;

struct Live {
    struct Member {
        MemberKey key;
        u64 size{};
        // The member's pieces in each layout of LiveLayouts, as indices into chunks.
        std::array<std::vector<u32>, LiveLayouts.size()> pieces;
    };
    // A GNF blob of size bytes at offset in a member, and the CRC of its texture data in each
    // layout.
    struct Slice {
        u32 member{};
        u64 offset{};
        u32 size{};
        std::array<u32, LiveLayouts.size()> crcs{};
    };
    std::vector<Member> members;
    std::vector<std::vector<u8>> chunks;
    std::vector<Slice> slices;
    // The slices by the size of their blob.
    std::unordered_multimap<u32, u32> by_size;
    // The layout each member is read in: the one shown when a read reached the member's start, so
    // the reads of one member agree.
    std::unique_ptr<std::atomic<u32>[]> read_layouts;

    // Copies bytes of member as layout has it, from offset on.
    void Read(const Member& member, u32 layout, u64 offset, std::span<u8> dst) const {
        for (u64 done = 0; done < dst.size();) {
            const u64 at = offset + done;
            const std::vector<u8>& chunk = chunks[member.pieces[layout][at / LiveChunk]];
            const u64 count = std::min<u64>(dst.size() - done, chunk.size() - at % LiveChunk);
            std::memcpy(dst.data() + done, chunk.data() + at % LiveChunk, count);
            done += count;
        }
    }
};

// The Automatic setting: the members once the overlays are built, and the layout shown, an index of
// LiveLayouts, which the reads of the members and the textures the game builds follow.
std::atomic<const Live*> g_live{nullptr};
std::atomic<u32> g_live_layout{0};

// The game's textures of slices of g_live, by texture object: the GNF blob, the slice and the CRC
// of the texture data written into the blob last. Kept until the game destroys the texture.
struct LiveTexture {
    VAddr blob;
    u32 slice;
    u32 crc;
};
std::mutex g_live_mutex;
std::unordered_map<VAddr, LiveTexture> g_live_textures;

// In the loaded executable, the character of each id of MenuText that tells the game's text from
// the keyboard prompts'; none before the executable is loaded or when it does not hold each id
// once. g_titles: the UI's texts hold the keyboard prompts'.
std::array<u8*, MenuText::Ids.size()> g_title_bytes{};
std::atomic<bool> g_titles{};

void FindTitleIds() {
    const std::span<u8> image{reinterpret_cast<u8*>(MemoryPatcher::g_eboot_address),
                              MemoryPatcher::g_eboot_image_size};
    std::array<u8*, MenuText::Ids.size()> found{};
    for (u32 i = 0; i < MenuText::Ids.size(); ++i) {
        // The id as a whole string, with the zero that ends the string before it.
        std::vector<u8> whole{0};
        whole.insert(whole.end(), MenuText::Ids[i].id.begin(), MenuText::Ids[i].id.end());
        whole.push_back(0);
        const std::boyer_moore_horspool_searcher searcher{whole.begin(), whole.end()};
        const auto first = std::search(image.begin(), image.end(), searcher);
        if (first == image.end() || std::search(first + 1, image.end(), searcher) != image.end()) {
            LOG_WARNING(Loader,
                        "Prompt packs: the executable does not hold {} once, the Control Layout "
                        "page keeps its name",
                        MenuText::Ids[i].id);
            return;
        }
        found[i] = &*first + 1 + MenuText::Ids[i].at;
    }
    g_title_bytes = found;
}

// Gives the Control Layout page the game's texts or, if keyboard is true, the keyboard prompts'.
// The game reads an id either way while the character changes.
void ShowTitle(bool keyboard) {
    for (u32 i = 0; i < MenuText::Ids.size(); ++i) {
        if (u8* const character = g_title_bytes[i]) {
            *character = keyboard ? MenuText::Keyboard : MenuText::Ids[i].id[MenuText::Ids[i].at];
        }
    }
}

u64 Overlay::ReadLive(u64 at, std::span<u8> dst) const {
    const auto next = std::ranges::upper_bound(spans, at, {}, &Span::offset);
    if (next == spans.begin()) {
        return 0;
    }
    const Span& span = *std::prev(next);
    const Live::Member& member = live->members[span.member];
    const u64 offset = at - span.offset;
    if (offset >= member.size) {
        return 0;
    }
    const u64 count = std::min<u64>(dst.size(), member.size - offset);
    std::atomic<u32>& layout = live->read_layouts[span.member];
    if (offset == 0) {
        layout.store(g_live_layout.load(std::memory_order_acquire), std::memory_order_relaxed);
    }
    live->Read(member, layout.load(std::memory_order_relaxed), offset, dst.first(count));
    return count;
}

// Notes the slices of member index of live: the GNF blobs at one offset with one header in every
// layout, whose texture data differs between layouts.
void FindSlices(Live& live, u32 index) {
    const Live::Member& member = live.members[index];
    std::array<std::vector<u8>, LiveLayouts.size()> bytes;
    for (u32 layout = 0; layout < bytes.size(); ++layout) {
        bytes[layout].resize(member.size);
        live.Read(member, layout, 0, bytes[layout]);
    }
    const std::vector<u8>& first = bytes[0];
    for (u64 at = 0; at + GnfHeader <= member.size; at += 4) {
        const u64 size = ReadLe32(first.data() + at + GnfSize);
        if (std::memcmp(first.data() + at, "GNF ", 4) != 0 || size <= GnfHeader ||
            size > member.size - at) {
            continue;
        }
        Live::Slice slice{.member = index, .offset = at, .size = static_cast<u32>(size)};
        bool same_header = true;
        for (u32 layout = 0; layout < bytes.size(); ++layout) {
            const u8* const blob = bytes[layout].data() + at;
            same_header = same_header && std::memcmp(blob, first.data() + at, GnfHeader) == 0;
            slice.crcs[layout] = Crc32({blob + GnfHeader, size - GnfHeader});
        }
        if (!same_header) {
            continue;
        }
        if (std::ranges::any_of(slice.crcs, [&](u32 crc) { return crc != slice.crcs[0]; })) {
            live.by_size.emplace(slice.size, static_cast<u32>(live.slices.size()));
            live.slices.push_back(slice);
        }
        // The next blob starts after this one.
        at += (size & ~u64{3}) - 4;
    }
}

// The Automatic setting: of the members each layout of set.live composed, keeps those the layouts
// change and keep the size of, but those of the mods, which stay as the mods leave them.
std::shared_ptr<const Live> BuildLive(const PackSet& set, std::span<const Composed> composed,
                                      std::map<std::string, Archive>& archives) {
    if (composed.size() != LiveLayouts.size()) {
        return nullptr;
    }
    auto live = std::make_shared<Live>();
    // The pieces stored so far by their CRC, which equal pieces share.
    std::unordered_multimap<u32, u32> stored;
    const auto store = [&](std::span<const u8> bytes) {
        std::vector<u32> pieces;
        for (u64 at = 0; at < bytes.size(); at += LiveChunk) {
            const auto piece = bytes.subspan(at, std::min<u64>(LiveChunk, bytes.size() - at));
            const u32 crc = Crc32(piece);
            auto [it, last] = stored.equal_range(crc);
            while (it != last && !std::ranges::equal(live->chunks[it->second], piece)) {
                ++it;
            }
            if (it == last) {
                it = stored.emplace(crc, static_cast<u32>(live->chunks.size()));
                live->chunks.emplace_back(piece.begin(), piece.end());
            }
            pieces.push_back(it->second);
        }
        return pieces;
    };
    struct Version {
        u64 size;
        std::vector<u32> pieces;
    };
    std::map<MemberKey, std::array<std::optional<Version>, LiveLayouts.size()>> versions;
    for (u32 layout = 0; layout < LiveLayouts.size(); ++layout) {
        for (const auto& [key, bytes] : composed[layout].members) {
            versions[key][layout] = Version{bytes.size(), store(bytes)};
        }
    }
    std::set<MemberKey> mods;
    for (std::size_t i = 0; i < set.packs.size(); ++i) {
        for (const Member& member : set.packs[i].members) {
            if (i != set.layout) {
                mods.emplace(member.archive, member.path);
            }
        }
    }
    for (auto& entry : versions) {
        const MemberKey& key = entry.first;
        auto& layouts = entry.second;
        Archive& archive = archives.at(key.first);
        const u64 index = archive.file != nullptr ? archive.entries.at(key.second) : 0;
        if (mods.contains(key) || index == 0) {
            continue;
        }
        // A layout that leaves the member alone shows the original.
        std::optional<Version> original;
        for (std::optional<Version>& version : layouts) {
            if (version) {
                continue;
            }
            if (!original) {
                const auto bytes = ReadOriginal(archives, key.first, key.second);
                if (!bytes) {
                    break;
                }
                original = Version{bytes->size(), store(*bytes)};
            }
            version = original;
        }
        // Every layout keeps the member's size, which its table of contents entry holds.
        const u64 size = ReadEntry(archive.toc_bytes, index).length;
        const bool kept = std::ranges::all_of(layouts, [&](const std::optional<Version>& version) {
            return version && version->size == size;
        });
        if (!kept || std::ranges::all_of(layouts, [&](const std::optional<Version>& version) {
                return version->pieces == layouts[0]->pieces;
            })) {
            continue;
        }
        Live::Member& member = live->members.emplace_back();
        member.key = key;
        member.size = size;
        for (u32 layout = 0; layout < LiveLayouts.size(); ++layout) {
            member.pieces[layout] = std::move(layouts[layout]->pieces);
        }
        FindSlices(*live, static_cast<u32>(live->members.size() - 1));
    }
    if (live->members.empty()) {
        return nullptr;
    }
    live->read_layouts = std::make_unique<std::atomic<u32>[]>(live->members.size());
    for (std::size_t i = 0; i < live->members.size(); ++i) {
        live->read_layouts[i].store(set.live_start, std::memory_order_relaxed);
    }
    LOG_INFO(Loader,
             "Prompt packs: the Automatic setting holds {} members of {} layouts in {} KB, {} of "
             "their textures change",
             live->members.size(), LiveLayouts.size(), live->chunks.size() * LiveChunk >> 10,
             live->slices.size());
    return live;
}

// The CRC of the texture data of the GNF blob of size bytes at blob in the game's memory.
u32 BlobCrc(VAddr blob, u32 size) {
    return Crc32({reinterpret_cast<const u8*>(blob + GnfHeader), size - GnfHeader});
}

// Writes layout's version of slice into the GNF blob at blob.
void WriteSlice(const Live& live, const Live::Slice& slice, u32 layout, VAddr blob) {
    live.Read(live.members[slice.member], layout, slice.offset + GnfHeader,
              {reinterpret_cast<u8*>(blob + GnfHeader), slice.size - GnfHeader});
}

// Shows layout: the members the game reads from now on are its, and so are the game's textures of
// the slices of live, written into their GNF blobs and uploaded again.
void ShowLayout(const Live& live, u32 layout) {
    std::vector<VAddr> changed;
    {
        std::scoped_lock lock{g_live_mutex};
        g_live_layout.store(layout, std::memory_order_release);
        for (auto it = g_live_textures.begin(); it != g_live_textures.end();) {
            LiveTexture& texture = it->second;
            const Live::Slice& slice = live.slices[texture.slice];
            const u32 crc = BlobCrc(texture.blob, slice.size);
            // A blob with neither the data written last nor layout's holds other data of the game
            // now; another texture of the same blob may have written layout's version already.
            if (crc != texture.crc && crc != slice.crcs[layout]) {
                it = g_live_textures.erase(it);
                continue;
            }
            if (crc != slice.crcs[layout]) {
                WriteSlice(live, slice, layout, texture.blob);
            }
            if (texture.crc != slice.crcs[layout]) {
                texture.crc = slice.crcs[layout];
                changed.push_back(it->first);
            }
            ++it;
        }
    }
    Gr2Port::Textures::Reload(changed);
    if (g_titles.load(std::memory_order_acquire)) {
        ShowTitle(layout == LiveKeyboard);
    }
    LOG_INFO(Loader, "Prompt packs: the prompts of {}, {} textures drawn again",
             LiveLayouts[layout] == "off" ? "playstation" : LiveLayouts[layout], changed.size());
}

// Applies every pack at the first open of an archive one of them replaces members of. The
// archives sit in one folder. A pack that fails to verify is left out and the others still apply.
std::unordered_map<std::string, std::shared_ptr<const Overlay>> BuildOverlays(
    std::string_view guest_path, const std::string& opened, IFile& opened_file,
    const PackSet& set) {
    const std::string folder{guest_path.substr(0, guest_path.find_last_of('/') + 1)};
    std::map<std::string, Archive> archives;
    WantMembers(set, archives);
    for (auto& [name, archive] : archives) {
        if (name == opened) {
            archive.file = &opened_file;
        } else {
            g_opening_archives = true;
            archive.owned = Common::Singleton<Core::FileSys::MntPoints>::Instance()->Open(
                folder + archive.name, false);
            g_opening_archives = false;
            archive.file = archive.owned.get();
            if (archive.file == nullptr) {
                LOG_ERROR(Loader, "Prompt packs: {}{} is missing", folder, archive.name);
            }
        }
        if (archive.file != nullptr && !IndexArchive(archive)) {
            archive.file = nullptr;
        }
    }

    // The packs the game starts with and each layout of the Automatic setting compose at once, on
    // the caller's thread and helpers.
    std::vector<Composed> composed(1 + set.live.size());
    std::atomic<size_t> next{0};
    const auto take = [&] {
        for (size_t i = next++; i < composed.size(); i = next++) {
            composed[i] = ComposeMembers(i == 0 ? set : set.live[i - 1], archives);
        }
    };
    {
        const size_t threads =
            std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), composed.size());
        std::vector<std::jthread> helpers;
        for (size_t i = 1; i < threads; i++) {
            try {
                helpers.emplace_back(take);
            } catch (const std::system_error&) {
                // The threads that did start, the caller's among them, compose the rest.
                break;
            }
        }
        take();
    }
    const auto& [members, order, titles] = composed[0];
    const std::shared_ptr<const Live> live =
        BuildLive(set, std::span<const Composed>{composed}.subspan(1), archives);
    std::set<MemberKey> live_keys;
    if (live) {
        for (const Live::Member& member : live->members) {
            live_keys.insert(member.key);
        }
    }

    std::unordered_map<std::string, std::shared_ptr<Overlay>> built;
    std::unordered_map<std::string, u64> replaced;
    const auto overlay_of = [&](const std::string& name) -> Overlay& {
        auto& overlay = built[name];
        if (!overlay) {
            overlay = std::make_shared<Overlay>();
            overlay->base_size = archives.at(name).file->Size();
            overlay->toc = archives.at(name).toc_bytes;
            overlay->live = live;
        }
        return *overlay;
    };
    for (const MemberKey& key : order) {
        const auto member = members.find(key);
        if (member == members.end() || live_keys.contains(key)) {
            continue;
        }
        Archive& archive = archives.at(key.first);
        Overlay& overlay = overlay_of(key.first);
        const u64 index = archive.entries.at(key.second);
        const Entry entry = ReadEntry(overlay.toc, index);
        u8* entry_bytes = EntryBytes(overlay.toc, index);
        WriteBe(entry_bytes + 20, 5, member->second.size());
        WriteBe(entry_bytes + 25, 5, overlay.Size());
        AppendBlocks(member->second, archive.toc, overlay.toc, entry.block, archive.compress,
                     overlay.data);
        ++replaced[key.first];
    }
    // The members of the Automatic setting follow the replaced ones, in raw blocks: a read at any
    // offset gets the bytes there as the layout shown has them.
    for (u32 i = 0; live && i < live->members.size(); ++i) {
        const Live::Member& member = live->members[i];
        const Archive& archive = archives.at(member.key.first);
        Overlay& overlay = overlay_of(member.key.first);
        const u64 index = archive.entries.at(member.key.second);
        const Entry entry = ReadEntry(overlay.toc, index);
        WriteBe(EntryBytes(overlay.toc, index) + 25, 5, overlay.Size());
        const u64 block_size = archive.toc.block_size;
        for (u64 block = 0; block < BlockCount(member.size, block_size); ++block) {
            const u64 length = std::min(block_size, member.size - block * block_size);
            WriteBe(BlockSlot(overlay.toc, archive.toc, entry.block + block), archive.toc.width,
                    length == block_size ? 0 : length);
        }
        overlay.spans.push_back({overlay.Size(), i});
        overlay.live_size += member.size;
        ++replaced[member.key.first];
    }
    if (titles) {
        ShowTitle(set.keyboard_start);
        g_titles.store(true, std::memory_order_release);
    }
    if (live) {
        g_live_layout.store(set.live_start, std::memory_order_release);
        g_live.store(live.get(), std::memory_order_release);
    }
    std::unordered_map<std::string, std::shared_ptr<const Overlay>> overlays;
    for (auto& [name, overlay] : built) {
        LOG_INFO(Loader, "Prompt packs: replaced {} members in {}", replaced[name],
                 archives.at(name).name);
        overlays.emplace(name, std::move(overlay));
    }
    return overlays;
}

std::shared_ptr<const Overlay> GetOverlay(std::string_view guest_path, const std::string& archive,
                                          IFile& file, const PackSet& set) {
    static std::mutex mutex;
    static std::unordered_map<std::string, std::shared_ptr<const Overlay>> overlays;
    static bool built{};
    std::scoped_lock lock{mutex};
    if (!built) {
        built = true;
        overlays = BuildOverlays(guest_path, archive, file, set);
    }
    const auto it = overlays.find(archive);
    // Another archive of the same name is served unchanged.
    if (it == overlays.end() || it->second->base_size != file.Size()) {
        return nullptr;
    }
    return it->second;
}

class OverlayFile final : public IFile {
public:
    OverlayFile(std::unique_ptr<IFile> base, std::shared_ptr<const Overlay> overlay)
        : m_base{std::move(base)}, m_overlay{std::move(overlay)} {}

    s64 Read(void* dst, u64 size) override {
        const s64 got = ReadVirtual(m_pos, static_cast<u8*>(dst), size);
        if (got > 0) {
            m_pos += static_cast<u64>(got);
        }
        return got;
    }

    s64 Write(const void*, u64) override {
        return -1;
    }

    bool Seek(s64 offset, Common::FS::SeekOrigin origin) override {
        s64 start = 0;
        switch (origin) {
        case Common::FS::SeekOrigin::SetOrigin:
            break;
        case Common::FS::SeekOrigin::CurrentPosition:
            start = static_cast<s64>(m_pos);
            break;
        case Common::FS::SeekOrigin::End:
            start = static_cast<s64>(Size());
            break;
        }
        if (start + offset < 0) {
            return false;
        }
        m_pos = static_cast<u64>(start + offset);
        return true;
    }

    u64 Tell() const override {
        return m_pos;
    }

    u64 Size() const override {
        return m_overlay->Size();
    }

    bool Flush() override {
        return true;
    }

    bool IsOpen() const override {
        return m_base->IsOpen();
    }

    std::optional<std::filesystem::path> GetMetadataHostPath() const override {
        return m_base->GetMetadataHostPath();
    }

    void Stat(FileStat& out) override {
        m_base->Stat(out);
        out.size = Size();
    }

    MmapPolicy GetMmapPolicy() const override {
        return MmapPolicy::Copy;
    }

    bool Map(u8* addr, u64 size, u64 offset, u32 raw_prot, const FileMapContext& ctx) override {
        ctx.map_anonymous(addr, size);
        const s64 got = std::max<s64>(ReadVirtual(offset, addr, size), 0);
        std::memset(addr + got, 0, size - static_cast<u64>(got));
        ctx.protect(addr, size, raw_prot);
        return true;
    }

private:
    s64 ReadVirtual(u64 pos, u8* dst, u64 size) {
        if (size == 0 || pos >= Size()) {
            return 0;
        }
        size = std::min(size, Size() - pos);
        const u64 toc_end = m_overlay->toc.size();
        const u64 base_end = m_overlay->base_size;
        const u64 data_end = base_end + m_overlay->data.size();
        u64 done = 0;
        while (done < size) {
            const u64 at = pos + done;
            u64 count = 0;
            if (at < toc_end) {
                count = std::min(size - done, toc_end - at);
                std::memcpy(dst + done, m_overlay->toc.data() + at, count);
            } else if (at < base_end) {
                if (!m_base->Seek(static_cast<s64>(at), Common::FS::SeekOrigin::SetOrigin)) {
                    break;
                }
                const s64 got = m_base->Read(dst + done, std::min(size - done, base_end - at));
                if (got <= 0) {
                    break;
                }
                count = static_cast<u64>(got);
            } else if (at < data_end) {
                count = std::min(size - done, data_end - at);
                std::memcpy(dst + done, m_overlay->data.data() + (at - base_end), count);
            } else {
                count = m_overlay->ReadLive(at, {dst + done, size - done});
                if (count == 0) {
                    break;
                }
            }
            done += count;
        }
        return done == 0 ? -1 : static_cast<s64>(done);
    }

    std::unique_ptr<IFile> m_base;
    std::shared_ptr<const Overlay> m_overlay;
    u64 m_pos{};
};

} // namespace

void ApplyCodePatches() {
    if (!LoadedPacks().titles.empty()) {
        FindTitleIds();
    }
    for (Pack& pack : LoadedPacks().packs) {
        if (pack.code_state != CodeState::Pending) {
            continue;
        }
        const bool matches = std::ranges::all_of(pack.code, [&](const CodePatch& patch) {
            const u8* code = CodeAddress(patch);
            if (code == nullptr || std::memcmp(code, patch.orig.data(), patch.orig.size()) != 0) {
                LOG_ERROR(Loader,
                          "Prompt packs: the code at {:#x} is not the version the {} pack was made "
                          "for",
                          patch.address, pack.name);
                return false;
            }
            return true;
        });
        if (!matches) {
            pack.code_state = CodeState::Failed;
            continue;
        }
        for (const CodePatch& patch : pack.code) {
            std::memcpy(CodeAddress(patch), patch.patched.data(), patch.patched.size());
        }
        pack.code_state = CodeState::Applied;
        LOG_INFO(Loader, "Prompt packs: applied {} code patches of the {} pack", pack.code.size(),
                 pack.name);
    }
}

std::unique_ptr<IFile> WrapArchive(std::string_view guest_path, std::unique_ptr<IFile> file) {
    if (g_opening_archives || !file || !file->IsOpen() || !file->IsReadOnly()) {
        return file;
    }
    const auto name = ArchiveName(guest_path);
    if (!name || !HasArchive(ActivePacks(), *name)) {
        return file;
    }
    auto overlay = GetOverlay(guest_path, *name, *file, ActivePacks());
    if (!overlay) {
        return file;
    }
    return std::make_unique<OverlayFile>(std::move(file), std::move(overlay));
}

void FixArchiveStat(std::string_view guest_path, FileStat& stat) {
    const auto name = ArchiveName(guest_path);
    if (!name || !HasArchive(ActivePacks(), *name)) {
        return;
    }
    // Opening the archive builds its overlay if no open has built it yet.
    const auto file =
        Common::Singleton<Core::FileSys::MntPoints>::Instance()->Open(guest_path, false);
    if (file) {
        stat.size = file->Size();
    }
}

std::filesystem::path InputOverrideFile() {
    const Pack* pack = LayoutPack();
    return pack != nullptr && pack->has_input_override ? pack->dir / "input.ini"
                                                       : std::filesystem::path{};
}

bool MotionAllowed() {
    const Pack* pack = LayoutPack();
    return pack == nullptr || pack->motion_controls;
}

void InstallBundled() {
    const auto files = cmrc::gr2port_prompt_mods::get_filesystem();
    const auto installed =
        Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "prompt_mods" / "GR2";
    for (const auto& entry : files.iterate_directory(std::string{BundledPacks})) {
        if (!entry.is_directory()) {
            continue;
        }
        // A pack whose manifest matches the built-in one is left as it is.
        const std::string from = std::string{BundledPacks} + "/" + entry.filename();
        const cmrc::file manifest = files.open(from + "/pack.json");
        const auto dir = installed / entry.filename();
        const auto current = ReadHostFile(dir / "pack.json");
        if (current && current->size() == manifest.size() &&
            std::memcmp(current->data(), manifest.begin(), manifest.size()) == 0) {
            continue;
        }
        if (WriteTree(files, from, dir)) {
            LOG_INFO(Loader, "Prompt packs: installed the built-in GR2 {} pack", entry.filename());
        } else {
            LOG_ERROR(Loader, "Prompt packs: the built-in GR2 {} pack could not be written to {}",
                      entry.filename(), Common::FS::PathToUTF8String(dir));
        }
    }
}

std::string AutomaticLayout() {
    return ConnectedPadLayout();
}

void OnInput(const SDL_Event& event) {
    const Live* const live = g_live.load(std::memory_order_acquire);
    if (live == nullptr) {
        return;
    }
    // The layout of each pad, the time of the last pad input and the mouse's move since.
    static std::unordered_map<SDL_JoystickID, u32> pad_layouts;
    static Uint64 pad_time{};
    static float moved{};
    std::optional<SDL_JoystickID> pad;
    std::optional<u32> layout;
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
        layout = LiveKeyboard;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        // The wheel or a move over the window while another program has the focus plays nothing.
        if (SDL_GetKeyboardFocus() != nullptr) {
            layout = LiveKeyboard;
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        // The mouse events SDL makes of touches are the touch screen's, which shows no prompts.
        if (event.button.which != SDL_TOUCH_MOUSEID) {
            layout = LiveKeyboard;
        }
        break;
    case SDL_EVENT_MOUSE_MOTION:
        if (event.motion.which == SDL_TOUCH_MOUSEID || SDL_GetKeyboardFocus() == nullptr) {
            break;
        }
        if (event.motion.timestamp < pad_time + PadQuiet) {
            moved = 0.0f;
            break;
        }
        moved += std::abs(event.motion.xrel) + std::abs(event.motion.yrel);
        if (moved >= MouseInput) {
            moved = 0.0f;
            layout = LiveKeyboard;
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        pad = event.gbutton.which;
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (std::abs(event.gaxis.value) >= AxisInput) {
            pad = event.gaxis.which;
        }
        break;
    case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
        pad = event.gtouchpad.which;
        break;
#ifdef __ANDROID__
    case SDL_EVENT_ON_SCREEN_PAD:
        // A button of the on screen controls.
        if (event.user.code != 0) {
            layout = LiveTouchscreen;
        }
        break;
#endif
    default:
        break;
    }
    if (pad) {
        auto it = pad_layouts.find(*pad);
        if (it == pad_layouts.end()) {
            const std::string name = LayoutOfPad(*pad);
            const auto found =
                std::ranges::find(LiveLayouts, name.empty() ? std::string_view{"off"} : name);
            const u32 index =
                found != LiveLayouts.end() ? static_cast<u32>(found - LiveLayouts.begin()) : 0;
            it = pad_layouts.emplace(*pad, index).first;
        }
        pad_time = event.common.timestamp;
        moved = 0.0f;
        layout = it->second;
    }
    if (layout && *layout != g_live_layout.load(std::memory_order_acquire)) {
        ShowLayout(*live, *layout);
    }
}

void OnTexture(VAddr texture, VAddr blob) {
    const Live* const live = g_live.load(std::memory_order_acquire);
    if (live == nullptr || blob == 0 ||
        std::memcmp(reinterpret_cast<const void*>(blob), "GNF ", 4) != 0) {
        return;
    }
    const u32 size = ReadLe32(reinterpret_cast<const u8*>(blob + GnfSize));
    const auto [first, last] = live->by_size.equal_range(size);
    if (first == last) {
        return;
    }
    // Another texture of the same blob may be writing it.
    std::scoped_lock lock{g_live_mutex};
    // The slice whose version in some layout the blob holds; a blob two slices hold in different
    // ways stays as it is.
    const u32 crc = BlobCrc(blob, size);
    const Live::Slice* found = nullptr;
    u32 index = 0;
    for (auto it = first; it != last; ++it) {
        const Live::Slice& slice = live->slices[it->second];
        if (std::ranges::find(slice.crcs, crc) == slice.crcs.end()) {
            continue;
        }
        if (found != nullptr && found->crcs != slice.crcs) {
            return;
        }
        found = &slice;
        index = it->second;
    }
    if (found == nullptr) {
        return;
    }
    const u32 layout = g_live_layout.load(std::memory_order_acquire);
    if (found->crcs[layout] != crc) {
        WriteSlice(*live, *found, layout, blob);
    }
    g_live_textures.insert_or_assign(texture, LiveTexture{blob, index, found->crcs[layout]});
}

void OnTextureDestroyed(VAddr texture) {
    if (g_live.load(std::memory_order_acquire) == nullptr) {
        return;
    }
    std::scoped_lock lock{g_live_mutex};
    g_live_textures.erase(texture);
}

} // namespace PromptPacks
