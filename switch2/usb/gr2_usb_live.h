#ifndef GR2_USB_LIVE_H
#define GR2_USB_LIVE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Open before running guest code. The report path must remain valid until close. */
bool gr2UsbOpen(const char *report_path);
void gr2UsbPublish(const char *snapshot, size_t bytes);
/* Records one staged request. Stop and join guest workers before scheduling it. */
bool gr2UsbPollReload(void);
uint32_t gr2UsbScheduleReload(void);
void gr2UsbClose(void);
/* Existing finite probes can still call this after writing their report. */
int gr2UsbMain(void);

#endif

