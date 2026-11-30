// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// The dialog that tells the player the system ran out of virtual memory, shown when an assertion
// ends the game after Windows answered ERROR_NO_SYSTEM_RESOURCES.
namespace Gr2Port::OutOfMemory {

/// Shows the dialog if a native error said the system ran out of resources.
void TellIfSeen();

} // namespace Gr2Port::OutOfMemory
