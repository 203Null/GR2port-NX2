#ifndef GR_ASSET_USB_H
#define GR_ASSET_USB_H

#include <stdbool.h>
#include <stddef.h>

bool asset_usb_open(const char *root, char *message, size_t capacity);
bool asset_usb_open_with_log(const char *root, char *message, size_t capacity,
                             size_t (*read_log)(char *, size_t), size_t log_capacity);
void asset_usb_report(char *message, size_t capacity);
void asset_usb_close(void);

#endif
