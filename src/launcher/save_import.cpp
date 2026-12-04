// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <string>
#include <system_error>
#include <utility>
#include <vector>
#include "launcher/save_import.h"

namespace Gr2Port::Launcher {

namespace fs = std::filesystem;

namespace {

constexpr int SearchDepth = 5;

// Whether a savedata folder holds saves of the title.
bool HoldsTitle(const fs::path& saves, const std::string& title) {
    std::error_code ec;
    return fs::is_directory(saves / title, ec) && !fs::is_empty(saves / title, ec);
}

// The savedata folder of a user folder, when it holds saves of one of the titles.
fs::path SavesOf(const fs::path& user, const Titles& titles) {
    const fs::path saves = user / "home" / "1000" / "savedata";
    for (const std::string& title : titles) {
        if (HoldsTitle(saves, title)) {
            return saves;
        }
    }
    return {};
}

// The saves of the user folder nearest to top, in it or up to SearchDepth folders below it.
fs::path FindBelow(const fs::path& top, const Titles& titles) {
    std::vector<fs::path> level{top};
    for (int depth = 0; depth <= SearchDepth && !level.empty(); ++depth) {
        std::vector<fs::path> below;
        for (const fs::path& folder : level) {
            if (fs::path saves = SavesOf(folder / "user", titles); !saves.empty()) {
                return saves;
            }
            if (depth == SearchDepth) {
                continue;
            }
            std::error_code ec;
            fs::directory_iterator entry{folder, fs::directory_options::skip_permission_denied, ec};
            for (; !ec && entry != fs::directory_iterator{}; entry.increment(ec)) {
                std::error_code kind;
                if (entry->is_directory(kind) && !entry->is_symlink(kind)) {
                    below.push_back(entry->path());
                }
            }
        }
        level = std::move(below);
    }
    return {};
}

// Whether folder is above, or is inside it.
bool Within(fs::path folder, const fs::path& above) {
    std::error_code ec;
    for (;; folder = folder.parent_path()) {
        if (fs::equivalent(folder, above, ec)) {
            return true;
        }
        if (folder == folder.parent_path()) {
            return false;
        }
    }
}

} // namespace

fs::path FindSaveData(const fs::path& picked, const fs::path& account, const Titles& titles) {
    std::error_code ec;
    fs::path folder = fs::absolute(picked, ec).lexically_normal();
    if (!folder.has_filename()) {
        folder = folder.parent_path();
    }
    if (fs::path saves = FindBelow(folder, titles); !saves.empty()) {
        return saves;
    }
    for (int depth = 0; depth < SearchDepth && folder != folder.parent_path(); ++depth) {
        folder = folder.parent_path();
        if (fs::path saves = SavesOf(folder / "user", titles); !saves.empty()) {
            return saves;
        }
    }
    return account.empty() ? fs::path{} : SavesOf(account, titles);
}

std::optional<fs::path> ImportSaveData(const fs::path& found, const fs::path& saves,
                                       const Titles& titles) {
    std::error_code ec;
    // A copy into a folder of the copied one never ends.
    if (Within(fs::weakly_canonical(saves, ec), found)) {
        return std::nullopt;
    }
    // The copy is whole before the folders change names, so a copy that fails changes nothing.
    fs::path staged = saves;
    staged += ".importing";
    fs::remove_all(staged, ec);
    bool copied = false;
    fs::create_directories(staged, ec);
    for (const std::string& title : titles) {
        if (!ec && HoldsTitle(found, title)) {
            fs::copy(found / title, staged / title, fs::copy_options::recursive, ec);
            copied = true;
        }
    }
    if (ec || !copied) {
        fs::remove_all(staged, ec);
        return std::nullopt;
    }
    // A folder without saves is removed; one with saves takes the first free backup name.
    fs::path backup;
    fs::remove(saves, ec);
    if (fs::exists(saves, ec)) {
        backup = saves;
        backup += ".old";
        for (int number = 2; fs::exists(backup, ec); ++number) {
            backup = saves;
            backup += ".old." + std::to_string(number);
        }
        fs::rename(saves, backup, ec);
        if (ec) {
            fs::remove_all(staged, ec);
            return std::nullopt;
        }
    }
    fs::rename(staged, saves, ec);
    if (ec) {
        if (backup.empty()) {
            fs::create_directory(saves, ec);
        } else {
            fs::rename(backup, saves, ec);
        }
        fs::remove_all(staged, ec);
        return std::nullopt;
    }
    return backup;
}

} // namespace Gr2Port::Launcher
