// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

// Use the Switch 2 runtime's live report stream. The caller owns the stream.
void gr2_horizon_set_log(FILE *stream);
void gr2_horizon_log_write(FILE *fallback, const char *data, size_t bytes);
typedef void (*Gr2HorizonLogObserver)(const char *line, size_t bytes);
void gr2_horizon_set_log_observer(Gr2HorizonLogObserver observer);

#ifdef __cplusplus
}
#endif
