// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/gr2port/device.h"

namespace Gr2Port {
class Memory;
}

// Intel's Windows driver queues a command buffer's indirect draws and indirect dispatches, 48 bytes
// each, and writes the queue into a 64 KiB block before a command that would take it to 1364. It
// rounds the queue up to 16 entries for that, so 1361 to 1364 queued entries write 512 bytes past
// the block: an access violation in igvk64.dll, or another block overwritten. The guard records the
// device's indirect draws and dispatches so that the queue holds at most 1360 when the driver
// writes it.
namespace Gr2Port::IntelIndirect {

/// With the device made: on Intel's Windows driver, the device's renderings, indirect draws and
/// indirect dispatches go through the guard from here on.
void Install(Device& device);

/// Render thread, once, before the first frame: makes the draws of no vertices that the guard
/// pads the queue with. False when their buffer failed.
bool Start(Memory& memory);

} // namespace Gr2Port::IntelIndirect
