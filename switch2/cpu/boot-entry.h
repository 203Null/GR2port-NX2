// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Register executable segments and install PS4 relocations, TLS and any game
 * patches before invoking the corresponding AOT loader. All addresses point
 * to actual process mappings and the segment offsets remain unchanged. */
int gr2_load_main_aot(uintptr_t image_base);
void gr2_load_module_aot(const char *prx_name, uintptr_t image_base);
int gr2_start_guest(uintptr_t entry, const void *params, const void *exit_function,
                    void *stack, size_t stack_size);

#ifdef __cplusplus
}
#endif
