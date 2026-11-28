// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// Buffer device addresses as two 32-bit words, low then high, so that no shader needs 64-bit
// integers: Qualcomm's 512.676 driver for the Adreno 740 has no shaderInt64. In std140 and std430
// an Address has a uint64_t's size and alignment, so the blocks that hold addresses keep their
// layouts. The sums here are exact 64-bit sums; + on an Address adds to both of its words.

#ifndef ADDRESS_GLSL
#define ADDRESS_GLSL

#extension GL_EXT_buffer_reference_uvec2 : require

#define Address uvec2

bool IsNull(Address address) {
    return address == Address(0u);
}

// address + offset.
Address AddressAt(Address address, uint offset) {
    uint carry;
    const uint low = uaddCarry(address.x, offset, carry);
    return Address(low, address.y + carry);
}

// address + index * stride, with the product's high word.
Address AddressAt(Address address, uint index, uint stride) {
    uint high;
    uint low;
    umulExtended(index, stride, high, low);
    uint carry;
    const uint sum = uaddCarry(address.x, low, carry);
    return Address(sum, address.y + high + carry);
}

// address + index * stride + offset.
Address AddressAt(Address address, uint index, uint stride, uint offset) {
    return AddressAt(AddressAt(address, index, stride), offset);
}

#endif
