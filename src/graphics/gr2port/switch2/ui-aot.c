// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui-aot.h"

static uintptr_t image;
static Gr2UiItemEvent before, after;

int gr2_bind_aot_ui(uintptr_t image_base, Gr2UiItemEvent begin, Gr2UiItemEvent end) {
    if (!image_base || !begin || !end || image) return -1;
    before = begin;
    after = end;
    image = image_base;
    return 0;
}

void gr2_aot_ui_item_begin(uint64_t image_base, uint64_t item) {
    if (before && image_base == image) before(item);
}

void gr2_aot_ui_item_end(uint64_t image_base, uint64_t item) {
    if (after && image_base == image) after(item);
}
