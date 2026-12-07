// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <pthread.h>
#include <stddef.h>

int gr2_pthread_getname_np(pthread_t thread, char *name, size_t size);
#define pthread_getname_np gr2_pthread_getname_np

/* Used only by the optional address-to-symbol report in upstream recomp.c. */
typedef struct {
    const char *dli_fname;
    void *dli_fbase;
    const char *dli_sname;
    void *dli_saddr;
} Dl_info;

static inline int dladdr(const void *address, Dl_info *info) {
    (void)address;
    (void)info;
    return 0;
}
