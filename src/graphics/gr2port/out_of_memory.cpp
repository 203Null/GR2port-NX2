// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <string>

#include <SDL3/SDL_messagebox.h>

#include "common/error.h"
#include "common/logging/log.h"
#include "core/language/language.h"
#include "graphics/gr2port/out_of_memory.h"

namespace Gr2Port::OutOfMemory {

void TellIfSeen() {
    if (!Common::OutOfSystemResources()) {
        return;
    }
    LOG_CRITICAL(Core, "GR2port: the system ran out of virtual memory");
    Common::Log::Flush();
#ifndef __APPLE__
    // macOS shows a message box through the main thread, which may be the one that stopped.
    const std::string text = Language::Text(
        "Out of virtual memory. Please increase the page file size on Windows or swap on Linux");
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Gravity Rush 2", text.c_str(), nullptr);
#endif
}

} // namespace Gr2Port::OutOfMemory
