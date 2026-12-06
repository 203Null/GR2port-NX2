// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/gr2port/device.h"

// On Intel's Gen11 GPUs, Intel's Windows driver lets Windows preempt the GPU's work in the middle
// of a draw, and resumes a submit that has used more than about 12 shader programs wrongly: the
// GPU faults or hangs, and the device is lost every 20 to 60 s in the world. With Windows' GPU
// preemption off (EnablePreemption = 0 under the GPU scheduler's registry key, from the next
// start of Windows), the world runs without a loss. Mesa never preempts inside a draw on these
// GPUs.
namespace Gr2Port::IntelPreemption {

/// Render thread, after the device is lost: on an Intel Gen11 GPU under Intel's Windows driver with
/// Windows' GPU preemption on, asks once a run whether to turn it off. Yes sets EnablePreemption to
/// 0 with an administrator's consent and restarts Windows.
void OfferToTurnOff(const Device& device);

} // namespace Gr2Port::IntelPreemption
