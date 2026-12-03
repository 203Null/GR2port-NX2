// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The picture's sRGB, as the game's antialias program encodes its output.

// The program's encoding: 12.92 x below 0.0031308, else 1.055 x^(1/2.4) - 0.055.
float Encode(float x) {
    const float curve = uintBitsToFloat(0x3f870a3du) *
                            exp2(uintBitsToFloat(0x3ed55555u) * log2(max(0.0, x))) +
                        uintBitsToFloat(0xbd6147aeu);
    return uintBitsToFloat(0x3b4d2e1cu) > x ? uintBitsToFloat(0x414eb852u) * x : curve;
}
