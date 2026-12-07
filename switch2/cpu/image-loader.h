// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { GR2_IMAGE_COUNT = 6 };

typedef struct {
    char name[24];
    uint64_t offset, span, entry, code_offset, code_size;
    uint64_t tls_offset, tls_initial, tls_size, tls_align, fini;
} Gr2Image;

typedef struct {
    char nid[12], library[40], module[40];
    uint16_t library_version, module_version;
    uint32_t type;
} Gr2Import;

typedef uintptr_t (*Gr2ResolveImport)(const Gr2Import *, void *);

typedef struct {
    Gr2Image images[GR2_IMAGE_COUNT];
    uint64_t mapped_size;
    uint32_t imports;
    uint32_t relocations;
    uint32_t unresolved;
} Gr2ImageLayout;

/* After a valid read, the caller can reserve mapped_size bytes in its guest
 * address space and load the images into that allocation. Undefined import
 * addresses become zero and are counted in layout->unresolved. */
int gr2_image_layout(FILE *file, Gr2ImageLayout *layout);
int gr2_image_load(FILE *file, Gr2ImageLayout *layout, void *arena, size_t capacity,
                   Gr2ResolveImport resolver, void *context);

/* Generates a clean GR2IMG1 boot image (gr2-boot.bin) directly from decrypted PS4
 * binaries under app0_root (matching prepare-image.py). Returns 0 on success, -1 on error. */
int gr2_image_build_from_app0(const char *app0_root, const char *out_path,
                              char *err_buf, size_t err_cap);

#ifdef __cplusplus
}
#endif
