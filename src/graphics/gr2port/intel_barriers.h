// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/gr2port/device.h"

// Intel's Windows driver does not make a write visible to a read that a barrier names only with a
// synchronization2 bit: a fragment shader that samples a UI target after a barrier with
// VK_ACCESS_2_SHADER_SAMPLED_READ_BIT reads the target's earlier contents and blocks of stray
// texels. With VK_ACCESS_SHADER_READ_BIT added to that barrier, it reads what the rendering
// wrote. The renderer's barriers name such bits (shader sampled and storage access, copy, clear,
// index input), so on that driver each barrier also names the Vulkan 1.0 bits that cover them.
namespace Gr2Port::IntelBarriers {

/// With the device made: on Intel's Windows driver, the device's barriers get the Vulkan 1.0 bits
/// from here on.
void Install(Device& device);

} // namespace Gr2Port::IntelBarriers
