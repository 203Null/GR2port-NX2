// SPDX-License-Identifier: GPL-2.0-or-later
#include "gr2_app0.h"

#include <stdint.h>
#include <string.h>

typedef int (*Gr2FileGuestCheck)(uintptr_t, size_t);
static Gr2FileGuestCheck check_pointer;
#define ORBIS_EFAULT ((int32_t)UINT32_C(0x8002000e))

void gr2_file_set_pointer_check(Gr2FileGuestCheck check) {
    check_pointer = check;
}

static int valid(const void *pointer, size_t length) {
    return check_pointer && check_pointer((uintptr_t)pointer, length);
}

static int valid_path(const char *path) {
    uintptr_t address = (uintptr_t)path;
    if (!path || address > UINTPTR_MAX - 1024)
        return 0;
    for (size_t i = 0; i < 1024 && valid((const void *)(address + i), 1); ++i)
        if (!path[i])
            return 1;
    return 0;
}

static int32_t gr2_checked_open(const char *path, int32_t flags, uint32_t mode) {
    return valid_path(path) ? gr2_kernel_open(path, flags, mode) : ORBIS_EFAULT;
}

static int64_t gr2_checked_read(int32_t fd, void *out, size_t bytes) {
    return (!bytes || valid(out, bytes)) ? gr2_kernel_read(fd, out, bytes) : ORBIS_EFAULT;
}

static int64_t gr2_checked_pread(int32_t fd, void *out, size_t bytes, int64_t pos) {
    return (!bytes || valid(out, bytes)) ? gr2_kernel_pread(fd, out, bytes, pos) : ORBIS_EFAULT;
}

static int64_t gr2_checked_write(int32_t fd, const void *buf, size_t bytes) {
    return (!bytes || valid(buf, bytes)) ? gr2_kernel_write(fd, buf, bytes) : ORBIS_EFAULT;
}

static int64_t gr2_checked_pwrite(int32_t fd, const void *buf, size_t bytes, int64_t pos) {
    return (!bytes || valid(buf, bytes)) ? gr2_kernel_pwrite(fd, buf, bytes, pos) : ORBIS_EFAULT;
}

static int64_t gr2_checked_getdirentries(int32_t fd, void *out, size_t bytes, int64_t *base) {
    if (!out || (bytes && !valid(out, bytes)) || (base && !valid(base, sizeof(*base))))
        return ORBIS_EFAULT;
    return gr2_kernel_getdirentries(fd, out, bytes, base);
}

static int64_t gr2_checked_getdents(int32_t fd, void *out, size_t bytes) {
    return (!out || (bytes && !valid(out, bytes))) ? ORBIS_EFAULT : gr2_kernel_getdents(fd, out, bytes);
}

static int32_t gr2_checked_stat(const char *path, struct gr2_kernel_stat *out) {
    return valid_path(path) && valid(out, sizeof(*out)) ? gr2_kernel_stat(path, out) : ORBIS_EFAULT;
}

static int32_t gr2_checked_fstat(int32_t fd, struct gr2_kernel_stat *out) {
    return valid(out, sizeof(*out)) ? gr2_kernel_fstat(fd, out) : ORBIS_EFAULT;
}

static int32_t gr2_checked_mkdir(const char *path, uint32_t mode) {
    return valid_path(path) ? gr2_kernel_mkdir(path, mode) : ORBIS_EFAULT;
}

static int32_t gr2_checked_unlink(const char *path) {
    return valid_path(path) ? gr2_kernel_unlink(path) : ORBIS_EFAULT;
}

static int32_t gr2_checked_rename(const char *oldpath, const char *newpath) {
    return valid_path(oldpath) && valid_path(newpath) ? gr2_kernel_rename(oldpath, newpath) : ORBIS_EFAULT;
}

static int32_t gr2_checked_rmdir(const char *path) {
    return valid_path(path) ? gr2_kernel_rmdir(path) : ORBIS_EFAULT;
}

static int32_t gr2_checked_truncate(const char *path, int64_t length) {
    return valid_path(path) ? gr2_kernel_truncate(path, length) : ORBIS_EFAULT;
}

static int32_t gr2_discmap_is_on_hdd(const char *path, int64_t offset, int64_t length, int *is_hdd) {
    (void)path;
    (void)offset;
    (void)length;
    (void)is_hdd;
    return (int32_t)UINT32_C(0x81100004); /* No bitmap metadata; FIOS can continue via app0. */
}

uintptr_t gr2_file_import(const char *library, const char *nid) {
    if (strcmp(library, "libSceDiscMap") == 0 && strcmp(nid, "lbQKqsERhtE") == 0)
        return (uintptr_t)gr2_discmap_is_on_hdd;
    if (strcmp(library, "libkernel") != 0 && strcmp(library, "libScePosix") != 0)
        return 0;
    static const struct { const char *nid; uintptr_t address; } bindings[] = {
        {"1G3lF1Gg1k8", (uintptr_t)gr2_checked_open},
        {"UK2Tl2DWUns", (uintptr_t)gr2_kernel_close},
        {"bY-PO6JhzhQ", (uintptr_t)gr2_kernel_close},
        {"Cg4srZ6TKbU", (uintptr_t)gr2_checked_read},
        {"DRuBt2pvICk", (uintptr_t)gr2_checked_read},
        {"+r3rMFwItV4", (uintptr_t)gr2_checked_pread},
        {"4wSze92BhLI", (uintptr_t)gr2_checked_write},
        {"FxVZqBAA7ks", (uintptr_t)gr2_checked_write},
        {"nKWi-N2HBV4", (uintptr_t)gr2_checked_pwrite},
        {"oib76F-12fk", (uintptr_t)gr2_kernel_lseek},
        {"taRWhTJFTgE", (uintptr_t)gr2_checked_getdirentries},
        {"j2AIqSqJP0w", (uintptr_t)gr2_checked_getdents},
        {"kBwCPsYX-m4", (uintptr_t)gr2_checked_fstat},
        {"eV9wAD2riIA", (uintptr_t)gr2_checked_stat},
        {"1-LFLmRFxxM", (uintptr_t)gr2_checked_mkdir},
        {"AUXVxWeJU-A", (uintptr_t)gr2_checked_unlink},
        {"52NcYU9+lEo", (uintptr_t)gr2_checked_rename},
        {"NN01qLRhiqU", (uintptr_t)gr2_checked_rename},
        {"naInUjYt3so", (uintptr_t)gr2_checked_rmdir},
        {"WlyEA-sLDf0", (uintptr_t)gr2_checked_truncate},
        {"VW3TVZiM4-E", (uintptr_t)gr2_kernel_ftruncate},
        {"fTx66l5iWIA", (uintptr_t)gr2_kernel_fsync},
    };
    for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
        if (strcmp(nid, bindings[i].nid) == 0)
            return bindings[i].address;
    return 0;
}
