// SPDX-License-Identifier: GPL-2.0-or-later
#include <errno.h>
#include <pthread.h>
#include <stddef.h>

#ifdef __aarch64__
/* devkitA64 has no libatomic. The guest CMPXCHG16B requires a 16-byte aligned
 * address and seq_cst ordering. CASPAL preserves the returned expected word. */
__asm__ (
    ".text\n"
    ".p2align 2\n"
    ".global __atomic_compare_exchange_16\n"
    ".type __atomic_compare_exchange_16, %function\n"
    "__atomic_compare_exchange_16:\n"
    "ldp x4, x5, [x1]\n"
    "mov x6, x4\n"
    "mov x7, x5\n"
    "dmb ish\n"
    "caspal x4, x5, x2, x3, [x0]\n"
    "dmb ish\n"
    "cmp x4, x6\n"
    "ccmp x5, x7, #0, eq\n"
    "b.eq 1f\n"
    "stp x4, x5, [x1]\n"
    "mov w0, #0\n"
    "ret\n"
    "1: mov w0, #1\n"
    "ret\n"
    ".size __atomic_compare_exchange_16, .-__atomic_compare_exchange_16\n"
);
#endif

/* Current libounce does not expose pthread names. The guest runtime queries
 * them only for optional GUEST_RECOMP_THREADS diagnostics. */
int gr2_pthread_getname_np(pthread_t thread, char *name, size_t size) {
    (void)thread;
    if (size)
        name[0] = '\0';
    return ENOTSUP;
}
