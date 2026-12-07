// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>

void gr2_diag_wait_begin(const char *kind, uint64_t obj);
void gr2_diag_wait_end(void);

static inline void gr2_wait_begin(const char *kind, uint64_t obj) {
    gr2_diag_wait_begin(kind, obj);
}

static inline void gr2_wait_end(void) {
    gr2_diag_wait_end();
}
