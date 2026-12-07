// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>

/* Select one compatible placement for both original PS4 GPU arenas. */
int gr2_configure_gpu_addresses(void);
int gr2_translate_gpu_fixed(uintptr_t logical, size_t length, uintptr_t *actual);
uintptr_t gr2_gpu_address_bias(void);
uintptr_t gr2_gpu_tessellation_ring(void);
