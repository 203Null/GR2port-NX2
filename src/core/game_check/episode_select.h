// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>
#include <string_view>

#include "core/file_sys/ifile.h"

// The game takes its command line from the dump's args.txt, which GR2port serves changed; the
// dump's file stays as it is. Its -region sets the languages the game shows: every dump holds the
// text of all of them, and with the region Free the game shows the console language's. The Cheats
// & Extras switch Episode Select (All Complete) also starts the game at its debug episode select
// with every episode open.
namespace Gr2Port::EpisodeSelect {

/// The handle the game reads guest_path through: /app0/args.txt is served with the region Free
/// and, with the switch on, the launch script free_all_comp; any other file as file itself.
std::unique_ptr<Core::FileSys::IFile> WrapArgs(std::string_view guest_path,
                                               std::unique_ptr<Core::FileSys::IFile> file);

} // namespace Gr2Port::EpisodeSelect
