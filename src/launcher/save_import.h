// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#include "common/path_util.h"

namespace Gr2Port::Launcher {

/// The folder shadPS4 keeps in the account's application data, beside GR2port's global folder.
inline std::filesystem::path ShadPs4Folder() {
    const std::filesystem::path global = Common::FS::GetGlobalUserFolder();
    return global.empty() ? global : global.parent_path() / "shadPS4";
}

using Titles = std::vector<std::string>;

/// The savedata folder of a shadPS4 or GR2fork user folder that holds saves of one of the titles,
/// each in a folder named by its title ID. The user folder is looked for in picked, then up to
/// five folders below it, then up to five above it, and at last in account. Empty when none is
/// found.
std::filesystem::path FindSaveData(const std::filesystem::path& picked,
                                   const std::filesystem::path& account, const Titles& titles);

/// Puts a copy of the titles' folders of found in the place of saves, GR2port's savedata folder.
/// The saves it held stay beside it as savedata.old, numbered when that name is taken. Returns
/// the folder they stay in, empty when saves held none, or nothing when the copy fails and saves
/// is unchanged.
std::optional<std::filesystem::path> ImportSaveData(const std::filesystem::path& found,
                                                    const std::filesystem::path& saves,
                                                    const Titles& titles);

} // namespace Gr2Port::Launcher
