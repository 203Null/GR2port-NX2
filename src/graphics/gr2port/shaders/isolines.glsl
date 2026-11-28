// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The points of an isoline patch with equal spacing, as the D3D11 reference tessellator places
// them in 16.16 fixed point: the rules the PS4's tessellator and Mesa's poly tessellator, which
// KosmicKrisp runs, follow. A factor is clamped to 1 to 64 and rounded up; one not above 0 culls
// the patch.

// The lines of a patch, or the segments of each line, for a factor: 0 when it culls the patch.
uint IsolineCount(float factor) {
    return factor > 0.0 ? uint(ceil(clamp(factor, 1.0, 64.0))) : 0u;
}

// The lowest set bit kept, the highest cleared.
uint RemoveMsb(uint value) {
    return value != 0u ? value & ~(1u << findMSB(value)) : 0u;
}

uint FloatToFixed(float value) {
    return uint(value * 65536.0 + 0.5);
}

// Point `point` of a line of `count` segments, from 0 to 1: ComputeTessFactorCtx and
// PlacePointIn1D for a whole factor, which have no fractional half factor.
float IsolinePoint(uint count, uint point) {
    const bool odd = (count & 1u) != 0u;
    uint half_factor = ((count << 16) + 1u) / 2u;
    if (odd || half_factor == 0x8000u) {
        half_factor += 0x8000u;
    }
    const uint floor_half = half_factor & 0x7fff0000u;
    const uint ceil_half =
        (half_factor & 0xffffu) != 0u ? (half_factor & 0x7fff0000u) + 0x10000u : half_factor;
    const uint fraction = half_factor - floor_half;
    const uint half_points = ceil_half >> 16;
    uint split;
    if (ceil_half == floor_half) {
        split = half_points + 1u;
    } else if (odd) {
        split = floor_half == 0x10000u ? 0u : (RemoveMsb((floor_half >> 16) - 1u) << 1) + 1u;
    } else {
        split = (RemoveMsb(floor_half >> 16) << 1) + 1u;
    }
    int floor_segments = int((floor_half * 2u) >> 16);
    int ceil_segments = int((ceil_half * 2u) >> 16);
    if (odd) {
        floor_segments -= 1;
        ceil_segments -= 1;
    }
    const uint inverse_floor = FloatToFixed(1.0 / float(floor_segments));
    const uint inverse_ceil = FloatToFixed(1.0 / float(ceil_segments));

    const bool flip = point >= half_points;
    if (flip) {
        point = (half_points << 1) - point - (odd ? 1u : 0u);
    }
    if (point == half_points) {
        return 0.5;
    }
    const uint on_floor = point > split ? point - 1u : point;
    uint location =
        on_floor * inverse_floor * (0x10000u - fraction) + point * inverse_ceil * fraction;
    location = (location + 0x8000u) >> 16;
    return float(flip ? 0x10000u - location : location) / 65536.0;
}
