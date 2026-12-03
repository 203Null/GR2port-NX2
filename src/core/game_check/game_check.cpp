// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <functional>
#include <span>
#include <string>
#include <vector>
#include <SDL3/SDL_messagebox.h>
#include <cmrc/cmrc.hpp>
#include <fmt/format.h>
#include <pugixml.hpp>

#include "common/logging/log.h"
#include "common/path_util.h"
#include "core/emulator_settings.h"
#include "core/file_format/npbind.h"
#include "core/file_format/psf.h"
#include "core/file_sys/fs.h"
#include "core/file_sys/ifile.h"
#include "core/game_check/dump_reference.h"
#include "core/game_check/game_check.h"
#include "core/language/language.h"
#include "core/loader/elf.h"
#if (defined(_WIN32) || defined(__linux__) || defined(__APPLE__)) && !defined(__ANDROID__)
#include "launcher/launcher.h"
#endif
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#endif

CMRC_DECLARE(gr2port_patches);

namespace Gr2Port::GameCheck {

namespace {

using Core::FileSys::IBackend;

constexpr const char* PatchFile = "src/resources/patches/GravityDaze2-Orbis.xml";
constexpr std::string_view Version = "01.11";
constexpr std::array Archives{"Gravite2_Chunk0", "Gravite2_Chunk1", "Gravite2_Patch_Chunk0",
                              "Gravite2_Patch_Chunk1"};
// The folders the four archives hold between them. A dump with the archives extracted over it
// has the folders in the archives' place, and the loose-files patch has the game read them.
constexpr std::array ExtractedFolders{"bin", "debug", "eaf", "font", "gcd", "gfx", "hkx",
                                      "lua", "mp4",   "pfx", "sxd",  "tex", "txb", "xml"};
// One of them that the update's archives do not hold.
constexpr std::string_view GameFolder = "xml";
constexpr u64 PatchBase = 0x400000;
constexpr std::string_view NpBind = "sce_sys/npbind.dat";

constexpr std::string_view PkgNote =
    "If your game dump is in .pkg format, please extract it beforehand.";

struct Expected {
    u64 address;
    std::string_view bytes;
};

// The v1.11 eboot.bin's bytes where some of the built-in patches, the detail settings, the menus'
// bone pool, the photo's square, the photo album and the save slots' patches write, at their
// addresses, read from a good dump. The patches fit only an eboot.bin that holds them.
constexpr std::array ExpectedBytes{
    Expected{0x0137a6d8, "75"},
    Expected{0x0137a738, "488b3d31529600"},
    Expected{0x0137b041, "0f84aaf7ffff"},
    Expected{0x01377bbc, "75"},
    Expected{0x01377c1c, "488b3d4d7d9600"},
    Expected{0x0143e71f, "e81c8c1d00"},
    Expected{0x0143ea18, "e823891d00"},
    Expected{0x014365f4, "7309"},
    Expected{0x01c320c4, "820e0e36"},
    Expected{0x01c3220c, "820c0c36"},
    Expected{0x01c32354, "820c0c36"},
    Expected{0x01c32498, "82101036"},
    Expected{0x01c3266c, "f6020c7e"},
    Expected{0x01c32761, "00"},
    Expected{0x01c33bd9, "00"},
    Expected{0x0142dea0, "bafe010000"},
    Expected{0x0142deb7, "bafe010000"},
    Expected{0x0143ef3d, "83c20783c307c1ea03c1eb030fafda"},
    Expected{0x00a317cc, "c5fa58059883e800"},
    Expected{0x01c1b3d8, "6f82611400000000"},
    Expected{0x008501da, "2f617263"},
    Expected{0x0086c7da, "2f617263"},
    Expected{0x0086c8b6, "2f617263"},
    Expected{0x0086cb23, "2f617263"},
    Expected{0x0086cbdc, "2f617263"},
    Expected{0x0086cfca, "2f617263"},
    Expected{0x014ce352, "2f617263"},
    Expected{0x014e0b7a, "2f617263"},
    Expected{0x01515f92, "2f617263"},
    Expected{0x0151caf1, "2f617263"},
    Expected{0x018ce7de, "2f617263"},
    Expected{0x018af120, "0000000000000c4200005c420000a0420000dc42000011430000394300006643"},
    Expected{0x018af140, "00000000000070410000c841"},
    Expected{0x018c567c, "00006146"},
    Expected{0x018c74d4, "0000f041"},
    Expected{0x018c7538, "0000f041"},
    Expected{0x0098284e, "c5fa11053ae22f01c5fa110d2ae22f01c5fa111526e22f01"},
    Expected{0x00982881, "c5fa1105efe12f01c5fa110ddfe12f01c5fa1115dbe12f01"},
    Expected{0x009828a5, "c5fa1105d7e12f01c5fa110dc7e12f01c5fa1115c3e12f01"},
    Expected{0x009828ee, "c5fa11056ae12f01c5fa110d66e12f01"},
    Expected{0x0183e088, "00008dba00000000"},
    Expected{0x0141d7c1, "c783880b000000006000"},
    Expected{0x0141d7d4, "b900006000"},
    Expected{0x0141d864, "b900004000"},
    Expected{0x0141d889, "c7835c0b000000004000"},
    Expected{0x0085656f, "b900000400"},
    Expected{0x008565c3, "b900000400"},
    Expected{0x0141d80c, "b900001000"},
    Expected{0x0141d827, "c7839c0b000000001000"},
    Expected{0x014209d6, "3d2b010000"},
    Expected{0x014e6705, "b9001c0000"},
    Expected{0x018a9878, "0000000a00000000"},
    Expected{0x0119f917, "b900d80000"},
    Expected{0x0119f928, "c7430800480000"},
    Expected{0x018963c0, "00480000000000000090000000000000"},
    Expected{0x018adc4c, "efee6e3eeb5c793f"},
    Expected{0x018adc78, "4444443feb5c793f"},
    Expected{0x018adca4, "efee6e3e9b62d43c"},
    Expected{0x018adcd0, "4444443f9b62d43c"},
    Expected{0x018c2bf8, "0000e0430000b8440000e04100808344"},
    Expected{0x014cc833, "b818fcffff4881f9e903000041bde8030000"},
    Expected{0x017813fb, "81fae803000041bde8030000"},
    Expected{0x01781447, "81fbe7030000"},
    Expected{0x017816f1, "81fae8030000b8e8030000"},
    Expected{0x01781721, "81fbe7030000"},
    Expected{0x01782c89, "81fae7030000"},
    Expected{0x01783a90, "81fae7030000"},
    Expected{0x011aea74, "813d2630ad00e8030000"},
    Expected{0x00868910, "b980020000"},
    Expected{0x0086894b, "be14000000"},
    Expected{0x0086979d, "83fe13"},
    Expected{0x0086a811, "448b742420"},
    Expected{0x0086a85c, "ff4c2420"},
    Expected{0x0086a869, "8b4c2420"},
    Expected{0x0086ae52, "4183f813488d0502b8f900480f47c8"},
    Expected{0x0086b075, "4183f813"},
    Expected{0x0086b089, "480f4fc8"},
    Expected{0x0086b0a3, "480f47c8"},
    Expected{0x0086b1bf, "4183f813480f47c8"},
    Expected{0x0086bb3a, "4183f813"},
    Expected{0x0086bb5c, "480f47c8"},
    Expected{0x0086bb79, "833d5049470113"},
    Expected{0x0086bbaa, "7f05"},
    Expected{0x0086c045, "4183f813480f47c8"},
    Expected{0x0086c05a, "833d6f44470113"},
    Expected{0x0086c08b, "7f05"},
    Expected{0x0086c3df, "4183f813480f47c8"},
    Expected{0x0086c3f6, "833dd340470113"},
    Expected{0x0086c427, "7f05"},
    Expected{0x0095d172, "83fb13"},
    Expected{0x0095d17e, "7706"},
};

struct Segment {
    u64 address;
    u64 size;
};

// The address and file size of each segment the loader maps from the v1.11 eboot.bin, the same in
// every region's dump. An eboot.bin with code or data added or cut has segments of other sizes.
constexpr std::array EbootSegments{
    Segment{0x0000000, 0x165c518},
    Segment{0x1660000, 0x00a6678},
    Segment{0x1708000, 0x017e548},
};

enum class Form {
    Missing,
    Archive,
    Folder,
};

std::atomic<bool> g_loose_files{false};
// Set by Find before anything reads it.
std::string g_title_id;
// The roots of the game Find found, the update's first.
std::vector<std::filesystem::path> g_roots;

// English text with fmt's {} markers in the player's language, filled in. A translation that does
// not take the values falls back to the English.
template <typename... Args>
std::string Say(std::string_view english, const Args&... args) {
    try {
        return fmt::format(fmt::runtime(Language::Text(english)), args...);
    } catch (const fmt::format_error&) {
        return fmt::format(fmt::runtime(english), args...);
    }
}

void Tell(const std::string& text) {
    LOG_ERROR(Loader, "GR2port: {}", text);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Gravity Rush 2", text.c_str(), nullptr);
}

void Warn(const std::string& text) {
    LOG_WARNING(Loader, "GR2port: {}", text);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "Gravity Rush 2", text.c_str(), nullptr);
}

// The title IDs of the regions the patches fit, from the patch file's own list.
std::vector<std::string> TitleIds() {
    std::vector<std::string> ids;
    pugi::xml_document doc;
    const std::string_view xml = PatchXml();
    if (doc.load_buffer(xml.data(), xml.size())) {
        for (const pugi::xml_node id : doc.child("Patch").child("TitleID").children("ID")) {
            ids.emplace_back(id.text().get());
        }
    }
    return ids;
}

std::optional<std::string> AppVersion(IBackend& files) {
    const std::optional<std::vector<u8>> bytes = files.ReadFile("sce_sys/param.sfo");
    PSF psf;
    if (!bytes || !psf.Open(*bytes)) {
        return std::nullopt;
    }
    const std::optional<std::string_view> version = psf.GetString("APP_VER");
    return version ? std::optional<std::string>{*version} : std::nullopt;
}

std::vector<u8> FromHex(std::string_view hex) {
    std::vector<u8> bytes(hex.size() / 2);
    for (size_t i = 0; i < bytes.size(); ++i) {
        std::from_chars(hex.data() + 2 * i, hex.data() + 2 * i + 2, bytes[i], 16);
    }
    return bytes;
}

// Checks the size of each segment eboot.bin maps, then reads it at each expected address through
// its program headers, as the loader would.
bool EbootFits(IBackend& files) {
    std::unique_ptr<Core::FileSys::IFile> file =
        files.Open("eboot.bin", Common::FS::FileAccessMode::Read);
    if (file == nullptr) {
        return false;
    }
    Core::Loader::Elf elf;
    elf.Open(std::move(file));
    if (!elf.IsElfFile()) {
        return false;
    }
    const std::span<const elf_program_header> headers = elf.GetProgramHeader();
    size_t mapped = 0;
    for (const elf_program_header& header : headers) {
        if (header.p_type != PT_LOAD && header.p_type != PT_SCE_RELRO) {
            continue;
        }
        if (mapped == EbootSegments.size() || header.p_vaddr != EbootSegments[mapped].address ||
            header.p_filesz != EbootSegments[mapped].size) {
            LOG_ERROR(Loader,
                      "GR2port: eboot.bin's segment at {:#x} is {:#x} bytes, unlike the v1.11 "
                      "eboot.bin's",
                      header.p_vaddr, header.p_filesz);
            return false;
        }
        ++mapped;
    }
    if (mapped != EbootSegments.size()) {
        LOG_ERROR(Loader, "GR2port: eboot.bin has {} segments to map, the v1.11 eboot.bin {}",
                  mapped, EbootSegments.size());
        return false;
    }
    for (const Expected& expected : ExpectedBytes) {
        const std::vector<u8> wanted = FromHex(expected.bytes);
        const u64 address = expected.address - PatchBase;
        const auto segment = std::ranges::find_if(headers, [&](const auto& header) {
            return header.p_type == PT_LOAD && address >= header.p_vaddr &&
                   address + wanted.size() <= header.p_vaddr + header.p_filesz;
        });
        if (segment == headers.end()) {
            return false;
        }
        std::vector<u8> found(wanted.size());
        if (!elf.TryLoadSegment(reinterpret_cast<u64>(found.data()),
                                segment->p_offset + address - segment->p_vaddr, found.size()) ||
            found != wanted) {
            return false;
        }
    }
    return true;
}

// The game reads the update over the game, so either may hold an archive. An archive beside its
// own extracted folder counts as the archive.
Form FormOf(std::string_view name, std::initializer_list<IBackend*> roots) {
    const std::string archive = std::string(name) + ".psarc";
    bool folder = false;
    for (IBackend* const files : roots) {
        if (files == nullptr) {
            continue;
        }
        if (files->Exists(archive) && !files->IsDirectory(archive)) {
            return Form::Archive;
        }
        folder = folder || files->IsDirectory(name);
    }
    return folder ? Form::Folder : Form::Missing;
}

// The folders searched, one to a line: the executable's and, when the player chose one, the
// chosen folder.
std::string Searched(const std::filesystem::path& beside, const std::filesystem::path& chosen) {
    std::string folders = Common::FS::PathToUTF8String(beside);
    if (!chosen.empty()) {
        folders += '\n' + Common::FS::PathToUTF8String(chosen);
    }
    return folders;
}

std::string NoGame(const std::filesystem::path& beside, const std::filesystem::path& chosen) {
    return Say(
        "No CUSAXXXXX and/or CUSAXXXXX-patch folder found in\n{}\n\nPut Gravity Rush 2 and its "
        "1.11 update beside Gravity Rush 2\xE2\x84\xA2"
        ".exe: either two folders, the game and the update (for example CUSA04934 and "
        "CUSA04934-patch), or one folder with the update copied over the game. Folders and .zar "
        "archives both work.\n\n{}",
        Searched(beside, chosen), Language::Text(PkgNote));
}

// A folder or archive's own name, as the player sees it.
std::string NameOf(const std::filesystem::path& root) {
    return Common::FS::PathToUTF8String(root.filename());
}

// The searched folders hold folders named as dumps, and none of them holds a param.sfo. Each name
// is listed once.
std::string NoViableGame(const std::filesystem::path& beside, const std::filesystem::path& chosen,
                         const std::vector<std::filesystem::path>& unusable) {
    std::vector<std::string> names;
    std::string listing;
    for (const std::filesystem::path& root : unusable) {
        if (std::ranges::find(names, NameOf(root)) == names.end()) {
            names.push_back(NameOf(root));
            listing += (listing.empty() ? "" : "\n") + names.back();
        }
    }
    return Say("No viable CUSAXXXXX and CUSAXXXXX-patch folder found in\n{}\n\nThese folders have "
               "no sce_sys\\param.sfo directly inside them:\n{}\n\nIf the game's files are one "
               "folder deeper, move them up a level.\n\n{}",
               Searched(beside, chosen), listing, Language::Text(PkgNote));
}

// The game's or the update's folder is there, without a param.sfo.
std::string NotViable(const std::filesystem::path& root) {
    return Say("{} has no sce_sys\\param.sfo directly inside it, so GR2port cannot use it. If its "
               "files are one folder deeper, move them up a level.\n\n{}",
               NameOf(root), Language::Text(PkgNote));
}

// Tells the player that no game is found. Where the launcher has the dialog for it, the player
// can choose the folder that holds the game instead, and that folder is returned.
std::optional<std::filesystem::path> AskFolder(const std::string& text) {
#if (defined(_WIN32) || defined(__linux__) || defined(__APPLE__)) && !defined(__ANDROID__)
    LOG_ERROR(Loader, "GR2port: {}", text);
    return Launcher::AskGameFolder(text);
#else
    Tell(text);
    return std::nullopt;
#endif
}

// Whether name starts with prefix, in either case of the ASCII letters.
bool StartsWith(std::string_view name, std::string_view prefix) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; };
    return name.size() >= prefix.size() &&
           std::ranges::equal(name.substr(0, prefix.size()), prefix, {}, lower, lower);
}

// Whether a folder or archive is named as the game's dumps are: CUSA and five digits first.
bool NamedAsDump(const std::filesystem::path& root) {
    const std::string name = NameOf(root);
    return StartsWith(name, "CUSA") && name.size() >= 9 &&
           std::ranges::all_of(std::string_view{name}.substr(4, 5),
                               [](char c) { return c >= '0' && c <= '9'; });
}

// Title id's game folder, or its update folder named id-patch, among the folders without a
// param.sfo.
std::optional<std::filesystem::path> FindUnusable(
    const std::vector<std::filesystem::path>& unusable, const std::string& id, bool update) {
    const auto found = std::ranges::find_if(unusable, [&](const std::filesystem::path& root) {
        const std::string name = NameOf(root);
        return StartsWith(name, id) && StartsWith(name, id + "-patch") == update;
    });
    if (found == unusable.end()) {
        return std::nullopt;
    }
    return *found;
}

// What a folder or archive holds of the game.
struct Dump {
    std::filesystem::path root;
    std::string title_id;
    // The game's own archives are in it, as they are or extracted over it, alone or with the
    // update copied over them.
    bool game = false;
};

// The dumps in folder, in the order of their names. Its param.sfo tells what a folder or a .zar
// archive holds, whatever it is called. The folders and archives named as dumps that hold no
// param.sfo go to unusable.
std::vector<Dump> ListDumps(const std::filesystem::path& folder,
                            std::vector<std::filesystem::path>* unusable = nullptr) {
    std::vector<std::filesystem::path> roots;
    std::error_code ignored;
    for (const std::filesystem::directory_entry& entry :
         std::filesystem::directory_iterator{folder, ignored}) {
        if (entry.is_directory(ignored) || Core::FileSys::IsZArchiveFile(entry.path())) {
            roots.push_back(entry.path());
        }
    }
    std::ranges::sort(roots);
    std::vector<Dump> dumps;
    const auto note_unusable = [unusable](const std::filesystem::path& root) {
        if (unusable != nullptr && NamedAsDump(root)) {
            unusable->push_back(root);
        }
    };
    for (const std::filesystem::path& root : roots) {
        // A folder without the file is not opened, so other folders cost one look each.
        if (std::filesystem::is_directory(root, ignored) &&
            !std::filesystem::exists(root / "sce_sys" / "param.sfo", ignored)) {
            note_unusable(root);
            continue;
        }
        const std::unique_ptr<IBackend> files = Core::FileSys::OpenGameBackend(root);
        if (files == nullptr) {
            continue;
        }
        if (!files->Exists("sce_sys/param.sfo")) {
            note_unusable(root);
            continue;
        }
        const std::optional<std::vector<u8>> bytes = files->ReadFile("sce_sys/param.sfo");
        PSF psf;
        if (!bytes || !psf.Open(*bytes)) {
            continue;
        }
        const std::optional<std::string_view> title_id = psf.GetString("TITLE_ID");
        if (!title_id) {
            continue;
        }
        const std::string archive = std::string(Archives[0]) + ".psarc";
        dumps.push_back({
            .root = root,
            .title_id = std::string(*title_id),
            .game = files->Exists(archive) || files->IsDirectory(Archives[0]) ||
                    files->IsDirectory(GameFolder),
        });
    }
    return dumps;
}

// The game takes its trophy list's ID from npbind.dat, the update's over the game's. A missing or
// unreadable one fails the game's trophy setup for the whole run, so the player is warned.
void CheckTrophyIds(IBackend& game, IBackend* update, const std::string& game_name,
                    const std::string& update_name) {
    const auto holds = [](IBackend* files) {
        return files != nullptr && files->Exists(NpBind) && !files->IsDirectory(NpBind);
    };
    IBackend* const files = holds(update) ? update : holds(&game) ? &game : nullptr;
    if (files == nullptr) {
        Warn(Say("No sce_sys\\npbind.dat found in:\n{}\n\nYou will not be able to earn trophies. "
                 "Please dump the game and the update again.",
                 update != nullptr ? update_name + '\n' + game_name : game_name));
        return;
    }
    const std::optional<std::vector<u8>> bytes = files->ReadFile(NpBind);
    NPBindFile npbind;
    if (!bytes || !npbind.Load(std::span<const u8>{*bytes}) || npbind.GetNpCommIds().empty()) {
        Warn(Say("sce_sys\\npbind.dat in {} is corrupted. You will not be able to earn trophies. "
                 "Please dump the game and the update again.",
                 files == update ? update_name : game_name));
    }
}

// unusable holds the folders beside root and update_root named as dumps that hold no param.sfo.
std::optional<Game> Check(const std::string& id, const std::optional<std::filesystem::path>& root,
                          const std::optional<std::filesystem::path>& update_root,
                          const std::vector<std::filesystem::path>& unusable) {
    // The names the folders have, or those the messages suggest for the missing one.
    const std::string game_name = root ? NameOf(*root) : id;
    const std::string update_name = update_root ? NameOf(*update_root) : id + "-patch";
    if (!root) {
        if (const auto folder = FindUnusable(unusable, id, false)) {
            Tell(NotViable(*folder));
        } else {
            Tell(Say("No {} folder found beside {}. GR2port needs the game as well as its update: "
                     "put the game beside it as {}, or copy the update over the game folder.\n\n{}",
                     id, update_name, id, Language::Text(PkgNote)));
        }
        return std::nullopt;
    }
    const std::unique_ptr<IBackend> game = Core::FileSys::OpenGameBackend(*root);
    const std::unique_ptr<IBackend> update =
        update_root ? Core::FileSys::OpenGameBackend(*update_root) : nullptr;
    if (game == nullptr || (update_root && update == nullptr)) {
        Tell(Say("{} cannot be opened. Your game files may be corrupted.",
                 update_root && update == nullptr ? update_name : game_name));
        return std::nullopt;
    }

    // Without an update beside the game, the update is copied over it and its version shows it.
    if (update == nullptr) {
        if (const auto version = AppVersion(*game); version && *version != Version) {
            if (const auto folder = FindUnusable(unusable, id, true)) {
                Tell(NotViable(*folder));
            } else {
                Tell(Say("No {} folder found. {} holds version {} of the game, and GR2port needs "
                         "the 1.11 update: put it beside the game as {}, or copy it over the game "
                         "folder.\n\n{}",
                         update_name, game_name, *version, update_name, Language::Text(PkgNote)));
            }
            return std::nullopt;
        }
    } else if (const auto version = AppVersion(*update); version && *version != Version) {
        Tell(Say("The update in {} is version {}. GR2port needs Gravity Rush 2 update 1.11.",
                 update_name, *version));
        return std::nullopt;
    }

    IBackend* eboot = nullptr;
    if (update != nullptr && update->Exists("eboot.bin")) {
        eboot = update.get();
    } else if (game->Exists("eboot.bin")) {
        eboot = game.get();
    }
    if (eboot == nullptr) {
        Tell(Say("No eboot.bin found. Your game files may be corrupted."));
        return std::nullopt;
    }
    if (!EbootFits(*eboot)) {
        Tell(Say("Your game files are corrupted: eboot.bin in {} is not the Gravity Rush 2 "
                 "v1.11 eboot.bin that GR2port's patches fit.",
                 eboot == update.get() ? update_name : game_name));
        return std::nullopt;
    }

    constexpr std::array FormNames{"missing", ".psarc archive", "extracted folder"};
    std::array<Form, Archives.size()> forms{};
    std::string listing;
    for (size_t i = 0; i < Archives.size(); ++i) {
        forms[i] = FormOf(Archives[i], {update.get(), game.get()});
        listing += fmt::format("\n{}: {}", Archives[i],
                               Language::Text(FormNames[static_cast<size_t>(forms[i])]));
    }
    const auto all = [&forms](Form form) {
        return std::ranges::all_of(forms, [form](Form found) { return found == form; });
    };
    const bool extracted =
        all(Form::Missing) && std::ranges::all_of(ExtractedFolders, [&](const char* folder) {
            return game->IsDirectory(folder) || (update != nullptr && update->IsDirectory(folder));
        });
    if (!all(Form::Archive) && !all(Form::Folder) && !extracted) {
        Tell(Say("Bad dump: the game's four archives must all be .psarc files, or all be "
                 "extracted to folders of the same names.\n{}",
                 listing));
        return std::nullopt;
    }
    const bool loose_files = !all(Form::Archive);
    if (const std::vector<std::string> differing =
            CompareDump(id, *game, update.get(), !loose_files);
        !differing.empty()) {
        std::string names;
        for (const std::string& name : differing) {
            names += '\n' + name;
        }
        Tell(Say("Bad dump: these game files differ from a good dump of Gravity Rush 2 with its "
                 "1.11 update. Please dump the game and the update again.\n{}",
                 names));
        return std::nullopt;
    }
    g_loose_files.store(loose_files, std::memory_order_relaxed);
    g_title_id = id;
    g_roots.clear();
    if (update_root) {
        g_roots.push_back(*update_root);
    }
    g_roots.push_back(*root);
    // The emulator's mounts read the update over the game from where it is.
    Core::FileSys::MntPoints::update_root = update_root.value_or(std::filesystem::path{});
    LOG_INFO(Loader, "GR2port: Gravity Rush 2 v1.11 {} in {}, {}; update in {}", id,
             Common::FS::PathToUTF8String(*root), loose_files ? "loose files" : "archives",
             update_root ? Common::FS::PathToUTF8String(*update_root) : "the game's folder");
    CheckTrophyIds(*game, update.get(), game_name, update_name);
    return Game{*root, loose_files};
}

// Checks the dump in folder of the first title that has one there. Returns whether there is one.
// Without one, the folders there named as dumps that hold no param.sfo are added to unusable.
bool CheckIn(const std::filesystem::path& folder, std::optional<Game>& game,
             std::vector<std::filesystem::path>& unusable) {
    std::vector<std::filesystem::path> here;
    const std::vector<Dump> dumps = ListDumps(folder, &here);
    for (const std::string& id : TitleIds()) {
        std::optional<std::filesystem::path> root;
        std::optional<std::filesystem::path> update;
        for (const Dump& dump : dumps) {
            std::optional<std::filesystem::path>& found = dump.game ? root : update;
            if (dump.title_id == id && !found) {
                found = dump.root;
            }
        }
        if (root || update) {
            game = Check(id, root, update, here);
            return true;
        }
    }
    unusable.insert(unusable.end(), here.begin(), here.end());
    return false;
}

} // namespace

std::optional<Game> Find() {
    const std::filesystem::path beside = Common::FS::GetExecutableDirectory();
    std::filesystem::path chosen = EmulatorSettings.GetGameDirectory();
    std::optional<Game> game;
    for (;;) {
        // The searched folders' folders named as dumps that hold no param.sfo.
        std::vector<std::filesystem::path> unusable;
        // The folder the player chose counts before the executable's.
        if (!chosen.empty() && CheckIn(chosen, game, unusable)) {
            // The settings keep a chosen folder once its dump passes the checks.
            if (game && chosen != EmulatorSettings.GetGameDirectory()) {
                EmulatorSettings.SetGameDirectory(chosen);
                EmulatorSettings.Save();
            }
            break;
        }
        if (CheckIn(beside, game, unusable)) {
            break;
        }
        const std::optional<std::filesystem::path> folder = AskFolder(
            unusable.empty() ? NoGame(beside, chosen) : NoViableGame(beside, chosen, unusable));
        if (!folder) {
            break;
        }
        chosen = *folder;
    }
    return game;
}

bool HoldsGame(const std::filesystem::path& folder) {
    const std::vector<std::string> ids = TitleIds();
    return std::ranges::any_of(ListDumps(folder), [&ids](const Dump& dump) {
        return std::ranges::find(ids, dump.title_id) != ids.end();
    });
}

std::string DumpTitleId() {
    const std::vector<std::string> ids = TitleIds();
    for (const std::filesystem::path& folder :
         {EmulatorSettings.GetGameDirectory(), Common::FS::GetExecutableDirectory()}) {
        if (folder.empty()) {
            continue;
        }
        const std::vector<Dump> dumps = ListDumps(folder);
        for (const std::string& id : ids) {
            if (std::ranges::any_of(dumps,
                                    [&id](const Dump& dump) { return dump.title_id == id; })) {
                return id;
            }
        }
    }
    return {};
}

bool HoldUserFolder() {
    const std::filesystem::path& folder = Common::FS::GetUserPath(Common::FS::PathType::UserDir);
#ifdef _WIN32
    // A named mutex marks the folder. Its name holds a hash of the canonical path, which spells
    // the folder one way whatever path started the executable.
    std::error_code error;
    const std::filesystem::path canonical = std::filesystem::canonical(folder, error);
    const std::wstring name =
        L"Local\\GR2port " +
        std::to_wstring(std::hash<std::wstring>{}((error ? folder : canonical).wstring()));
    SetLastError(ERROR_SUCCESS);
    // The handle stays open until the process ends.
    const HANDLE mutex = CreateMutexW(nullptr, FALSE, name.c_str());
    const bool held = mutex == nullptr || GetLastError() != ERROR_ALREADY_EXISTS;
    if (!held) {
        CloseHandle(mutex);
    }
#else
    // A lock on the folder marks it. The descriptor stays open until the process ends.
    const int handle = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    const bool held = handle < 0 || flock(handle, LOCK_EX | LOCK_NB) == 0 || errno != EWOULDBLOCK;
#endif
    if (!held) {
        LOG_WARNING(Loader, "GR2port: another copy of the game runs from {}; this one closes",
                    Common::FS::PathToUTF8String(folder));
        const std::string text = Say("Gravity Rush 2 is already running.");
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "Gravity Rush 2", text.c_str(), nullptr);
    }
    return held;
}

bool LooseFiles() {
    return g_loose_files.load(std::memory_order_relaxed);
}

std::string TitleId() {
    return g_title_id;
}

std::unique_ptr<WholeRead> StartWholeRead() {
    return LooseFiles() ? nullptr : std::make_unique<WholeRead>(g_title_id, g_roots);
}

std::vector<std::vector<u8>> Files(std::string_view path) {
    std::vector<std::vector<u8>> copies;
    for (const std::filesystem::path& root : g_roots) {
        if (auto bytes = Core::FileSys::ReadGameFile(root, path)) {
            copies.push_back(std::move(*bytes));
        }
    }
    return copies;
}

std::string_view PatchXml() {
    const cmrc::file file = cmrc::gr2port_patches::get_filesystem().open(PatchFile);
    return std::string_view{file.begin(), file.size()};
}

} // namespace Gr2Port::GameCheck
