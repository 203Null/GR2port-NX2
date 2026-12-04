// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "common/types.h"

// GR2port starts only Gravity Rush 2 v1.11, from the folder the player chose or, with nothing
// there, from the executable's own: the game and its update, or one with the update copied
// over it, each a folder or a .zar archive of any name. The param.sfo of each tells what it holds.
// The checks run at every start.
namespace Gr2Port::GameCheck {

class WholeRead;

struct Game {
    /// The game's folder or .zar archive. The mounts take the update's from the check.
    std::filesystem::path root;
    /// The four .psarc archives are extracted, to folders of their names or over the dump.
    bool loose_files = false;
};

/// Finds the game and checks the dump. On a problem, tells the player in a message box and
/// returns nothing. The box for no game at all lets the player choose the folder that holds it.
std::optional<Game> Find();

/// Whether folder holds a dump of the game or of its update, checked or not.
bool HoldsGame(const std::filesystem::path& folder);

/// Holds the user folder for this process: copies of the game share its saves and its log. When
/// another copy holds it, tells the player and returns false.
bool HoldUserFolder();

/// Whether Find found the four archives extracted to folders.
bool LooseFiles();

/// The title ID of the game Find found, such as CUSA04943.
std::string TitleId();

/// The title ID of the dump Find checks first, found without checking the dump or showing
/// anything; empty when there is none.
std::string DumpTitleId();

/// Starts a read of the archives of the game Find found, each as a whole (dump_reference.h).
/// Returns nothing for a dump of loose files, which is not compared.
std::unique_ptr<WholeRead> StartWholeRead();

/// The copies of a file of the game Find found, the update's before the game's.
std::vector<std::vector<u8>> Files(std::string_view path);

/// The title IDs of the regions the patches fit, from the patch file's own list.
std::vector<std::string> TitleIds();

/// The Gravity Rush 2 patch XML built into the executable.
std::string_view PatchXml();

} // namespace Gr2Port::GameCheck
