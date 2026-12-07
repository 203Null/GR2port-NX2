// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "sync-mutex.h"

#ifdef __cplusplus
extern "C" {
#endif

void gr2_stdio_configure(Gr2CheckPointer check, void (*emit)(const char *));
int gr2_guest_vprintf(const char *format, void *args);

#ifdef __cplusplus
}
#endif
