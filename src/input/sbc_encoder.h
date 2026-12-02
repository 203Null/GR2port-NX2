// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>

#include "common/types.h"

namespace Input {

/// SBC, the Bluetooth A2DP subband codec, in the format the DualShock 4 plays over Bluetooth:
/// 32 kHz, 16 blocks, joint stereo, SNR allocation, 8 subbands and a bitpool of 48.
class SbcEncoder {
public:
    static constexpr int FrameSamples = 128; ///< Samples of each channel in a frame.
    static constexpr int FrameBytes = 109;

    /// Encodes 128 samples of each channel, at full scale at 1.0, into one frame.
    void Encode(const float* left, const float* right, u8* frame);

private:
    /// The analysis window's input of each channel, newest sample first.
    std::array<std::array<float, 80>, 2> history{};
};

} // namespace Input
