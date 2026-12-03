// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#include "common/types.h"
#include "core/file_sys/ifile.h"

union SDL_Event;

// Button prompt packs and mod packs for Gravity Rush 2 and Gravity Rush Remastered. A pack replaces
// members of the game's PSARC archives: a button prompt pack with Xbox or Switch Pro button art and
// text, a mod pack with its own content, applied after the button prompt pack. The game files stay
// as they are: the archive the game opens is served with a patched table of contents and the new
// member data appended after the original bytes. A pack may also replace bytes of the game's
// executable that its members depend on.
namespace PromptPacks {

/// Applies the code patches of the active packs to the loaded executable. A pack whose code does
/// not match is not applied at all. Runs once the executable is loaded, before its code is decoded
/// for the CPU patches.
void ApplyCodePatches();

/// Returns the handle the game reads an archive through: the original one, or one that serves
/// the archive with the members the active packs replace.
std::unique_ptr<Core::FileSys::IFile> WrapArchive(std::string_view guest_path,
                                                  std::unique_ptr<Core::FileSys::IFile> file);

/// Sets the size a path stat reports for an archive the active packs replace members of.
void FixArchiveStat(std::string_view guest_path, Core::FileSys::FileStat& stat);

/// The input config lines the button prompt pack applies on top of the player's own config, or an
/// empty path when no button prompt pack is active.
std::filesystem::path InputOverrideFile();

/// Whether motion sensors may be enabled while the button prompt pack is in use.
bool MotionAllowed();

/// The button prompts GR2 starts with on the launcher's Automatic setting: the layout of the pad
/// that plays as player 1, "keyboard" when no pad is connected, "off" for the game's own
/// PlayStation prompts.
std::string AutomaticLayout();

/// Before the game starts: writes the GR2 packs built into the executable to the prompt_mods
/// folder of the user folder, each one whose manifest is missing there or different. Gravity
/// Rush 2 shows the button prompts of the pad that plays it, and that pack's input presets.
void InstallBundled();

/// Main thread, each event: on GR2's Automatic setting the prompts follow the device of the last
/// input, a key, a mouse button, the wheel or a mouse move, or a pad's button, stick or touch pad.
/// The textures the game holds change at once; the members it reads later are those of the device.
void OnInput(const SDL_Event& event);

/// Texture init: on the Automatic setting, gives a texture the game builds from a prompt of
/// another device the current device's prompt, written into its GNF blob, and keeps it to change.
void OnTexture(VAddr texture, VAddr blob);

/// Texture destroy: the texture is no longer the game's.
void OnTextureDestroyed(VAddr texture);

} // namespace PromptPacks
