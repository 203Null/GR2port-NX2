// SPDX-License-Identifier: GPL-2.0-or-later
#include "guest-va.h"

#include <stdlib.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

#define GPU_SYSTEM_BASE UINT64_C(0x400000000)
#define GPU_VIDEO_BASE UINT64_C(0x500000000)
#define GPU_APERTURE UINT64_C(0x100000000)
#define TESSELLATION_GAP UINT64_C(0x10000000)
#define ALIGNMENT UINT64_C(0x10000)
#define MAX_PS4_MSPACE UINT64_C(0xfbffffffff)

static uintptr_t bias;

int gr2_configure_gpu_addresses(void) {
    uintptr_t system_base = GPU_SYSTEM_BASE;
#ifdef __SWITCH__
    uint64_t alias_base, alias_span;
    if (R_FAILED(svcGetInfo(&alias_base, InfoType_AliasRegionAddress, CUR_PROCESS_HANDLE, 0)) ||
        R_FAILED(svcGetInfo(&alias_span, InfoType_AliasRegionSize, CUR_PROCESS_HANDLE, 0)) ||
        alias_span < 4 * GPU_APERTURE || alias_base > UINT64_MAX - alias_span)
        return -1;
    /* The backend's non-fixed reservations grow upward from alias_base.
     * Use the upper half for the paired fixed apertures and preserve the
     * original 4-GiB separation with one shared layout displacement. */
    const uint64_t midpoint = alias_base + alias_span / 2;
    system_base = (midpoint + ALIGNMENT - 1) & ~(ALIGNMENT - 1);
    if (system_base > alias_base + alias_span - 2 * GPU_APERTURE)
        return -1;
#else
    const char *test_alias = getenv("GR2_BOOT_GPU_ALIAS");
    if (test_alias && *test_alias) {
        char *end;
        system_base = strtoull(test_alias, &end, 0);
        if (*end)
            return -1;
    }
#endif
    if (system_base < GPU_SYSTEM_BASE || (system_base & (ALIGNMENT - 1)) ||
        system_base > MAX_PS4_MSPACE - 2 * GPU_APERTURE)
        return -1;
    bias = system_base - GPU_SYSTEM_BASE;
    return 0;
}

static int in_aperture(uintptr_t request, size_t length, uintptr_t base) {
    return request >= base && request - base < GPU_APERTURE &&
           length > 0 && length <= GPU_APERTURE - (request - base);
}

int gr2_translate_gpu_fixed(uintptr_t logical, size_t length, uintptr_t *actual) {
    if (!actual || (!in_aperture(logical, length, GPU_SYSTEM_BASE) &&
                    !in_aperture(logical, length, GPU_VIDEO_BASE)))
        return 0;
    *actual = logical + bias;
    return 1;
}

uintptr_t gr2_gpu_address_bias(void) {
    return bias;
}

uintptr_t gr2_gpu_tessellation_ring(void) {
    /* Keep this driver-owned mapping outside the two original game heaps.
     * The game reserves physical pages separately and passes this address
     * back as the mapping preference. */
    return GPU_SYSTEM_BASE + bias - TESSELLATION_GAP;
}
