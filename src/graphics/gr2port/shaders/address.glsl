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

// The sums use only plain 32-bit adds, compares and multiplies: uaddCarry and umulExtended
// return structures, which few programs use.

// address + offset: the low word wraps below the offset exactly when it carries.
Address AddressAt(Address address, uint offset) {
    const uint low = address.x + offset;
    return Address(low, address.y + uint(low < offset));
}

// address + index * stride, with the product's high word, from the products of 16-bit halves.
Address AddressAt(Address address, uint index, uint stride) {
    const uint low_low = (index & 0xffffu) * (stride & 0xffffu);
    const uint low_high = (index & 0xffffu) * (stride >> 16);
    const uint high_low = (index >> 16) * (stride & 0xffffu);
    const uint middle = (low_low >> 16) + (low_high & 0xffffu) + (high_low & 0xffffu);
    const uint high = (index >> 16) * (stride >> 16) + (low_high >> 16) + (high_low >> 16) +
                      (middle >> 16);
    return AddressAt(Address(address.x, address.y + high), (middle << 16) | (low_low & 0xffffu));
}

// address + index * stride + offset.
Address AddressAt(Address address, uint index, uint stride, uint offset) {
    return AddressAt(AddressAt(address, index, stride), offset);
}

#endif
