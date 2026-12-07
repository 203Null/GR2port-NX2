// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*Gr2UiItemEvent)(uintptr_t item);

// Bind before starting guest threads. The neutral CPU-only runtime may leave observers unbound.
int gr2_bind_aot_ui(uintptr_t image_base, Gr2UiItemEvent begin, Gr2UiItemEvent end);
void gr2_aot_ui_item_begin(uint64_t image_base, uint64_t item);
void gr2_aot_ui_item_end(uint64_t image_base, uint64_t item);

#ifdef __cplusplus
}
#endif
