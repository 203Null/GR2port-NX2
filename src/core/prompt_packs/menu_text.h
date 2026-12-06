// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <string_view>
#include <vector>

#include "common/types.h"

// The Control Layout page of GR2's System Menu under the keyboard prompts, where it is the mouse
// and keyboard's page. The game's executable holds the text ids of the page's title and of its
// entry in the menu, plain and chosen. Each UI text file gets a copy of those three texts with the
// keyboard prompts' words, under the id that differs in one character, and the prompts shown
// decide which of the two characters the executable's id has.
namespace PromptPacks::MenuText {

/// A text id as the executable holds it. With Keyboard in the place of the character at `at`, it
/// is the id of the keyboard prompts' text.
struct Id {
    std::string_view id;
    u32 at;
};
constexpr std::array<Id, 3> Ids{{
    {"ui_system_menu_header_2_3", 22},
    {"ui_system_menu_1_1_3", 17},
    {"ui_system_menu_2_1_3", 17},
}};
constexpr char Keyboard = 'k';

/// Adds the keyboard prompts' texts, with title as their words, to a UI text file of GR2. False
/// when the file is not as the game's are or holds such a text already; txb is unchanged then.
bool AddKeyboardTitle(std::vector<u8>& txb, std::string_view title);

} // namespace PromptPacks::MenuText
