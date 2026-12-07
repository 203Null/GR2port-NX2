// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stdbool.h>
#include "sync-mutex.h"

void gr2_sema_configure(Gr2CheckPointer check);
void gr2_sema_set_wait_poll(bool (*enabled)(void), bool (*poll)(void), void (*stop)(void));
void gr2_sema_wake_all_for_shutdown(void);
uintptr_t gr2_sema_import(const char *nid);
