// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef GR2_NATIVE_CRASH_H
#define GR2_NATIVE_CRASH_H

#include <switch.h>

Result gr2_native_crash_start(u64 session);
void gr2_native_crash_stop(void);
void gr2_native_crash_record_abort(const char *reason, uintptr_t lr);
void gr2_native_crash_record_detail(const char *reason, uintptr_t lr, const char *detail);
uintptr_t gr2_native_load_base(void);
void gr2_native_crash_set_periodic(void (*fn)(void));

#endif
