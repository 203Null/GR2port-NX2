// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef int (*Gr2CheckPointer)(uintptr_t guest_address, size_t bytes);
void gr2_mutex_set_pointer_check(Gr2CheckPointer check);
void gr2_mutex_set_wait_poll(bool (*enabled)(void), bool (*poll)(void), void (*stop)(void));
void gr2_mutex_wake_all_for_shutdown(void);
uintptr_t gr2_mutex_import(const char *nid);
