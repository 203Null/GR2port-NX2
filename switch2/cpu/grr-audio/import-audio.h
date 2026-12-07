// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stdint.h>

uintptr_t gr2_audio_import(const char *module, const char *nid);
uintptr_t gr2_ngs2_import(const char *module, const char *nid);
void gr2_audio_shutdown(void);
