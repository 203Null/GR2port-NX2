// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void *gr2_horizon_window(void);
void gr2_horizon_size(uint32_t *width, uint32_t *height);
void gr2_horizon_set_output_size(uint32_t width, uint32_t height);
void gr2_horizon_get_output_size(uint32_t *width, uint32_t *height);
bool gr2_horizon_output_resize_pending(void);
void gr2_horizon_apply_output_resize(void);
uint64_t gr2_horizon_memory_bytes(void);
uint64_t gr2_horizon_used_memory_bytes(void);
void gr2_horizon_sha256(void *digest, const void *input, size_t size);
void gr2_horizon_preview(void);
void gr2_horizon_set_loose_files(bool loose);
void gr2_horizon_set_vrr(bool enable);
bool gr2_horizon_vrr_requested(void);
bool gr2_horizon_query_display(uint32_t *out_hz, bool *out_vrr);
bool gr2_horizon_get_shared_font(int font_type, const void **out_data, size_t *out_size);

#ifdef __cplusplus
}
#endif
