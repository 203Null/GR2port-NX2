// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>
#include <string_view>

#include "core/file_sys/ifile.h"

// The Cheats & Extras switch Episode Select (All Complete): the game starts at its debug episode
// select with every episode open. The game takes its command line from the dump's args.txt, which
// GR2port serves changed; the dump's file stays as it is.
namespace Gr2Port::EpisodeSelect {

/// The handle the game reads guest_path through: with the switch on, /app0/args.txt is served with
/// the launch script free_all_comp, any other file as file itself.
std::unique_ptr<Core::FileSys::IFile> WrapArgs(std::string_view guest_path,
                                               std::unique_ptr<Core::FileSys::IFile> file);

} // namespace Gr2Port::EpisodeSelect
