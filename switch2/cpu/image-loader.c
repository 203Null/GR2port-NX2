// SPDX-License-Identifier: GPL-2.0-or-later
#include "image-loader.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    char magic[8];
    uint64_t size;
    uint32_t images, imports, relocations, reserved;
} ImageHeader;

typedef struct {
    uint64_t target;
    int64_t value;
    uint32_t kind, import_index;
} ImageRelocation;

_Static_assert(sizeof(ImageHeader) == 32, "image header format");
_Static_assert(sizeof(Gr2Image) == 104, "image record format");
_Static_assert(sizeof(Gr2Import) == 100, "import record format");
_Static_assert(sizeof(ImageRelocation) == 24, "relocation record format");

static int in_span(uint64_t offset, uint64_t size, uint64_t span) {
    return offset <= span && size <= span - offset;
}

int gr2_image_layout(FILE *file, Gr2ImageLayout *layout) {
    ImageHeader head;
    if (fseek(file, 0, SEEK_SET) != 0 || fread(&head, sizeof(head), 1, file) != 1 ||
        memcmp(head.magic, "GR2IMG1", sizeof(head.magic)) != 0 ||
        head.images != GR2_IMAGE_COUNT || head.size == 0 || head.size > (256u << 20) ||
        head.imports > 16384u || head.relocations > (1u << 20) || head.reserved != 0)
        return -1;
    if (fread(layout->images, sizeof(Gr2Image), head.images, file) != head.images)
        return -1;
    uint64_t previous_end = 0;
    for (size_t i = 0; i < head.images; ++i) {
        const Gr2Image *image = &layout->images[i];
        if (!memchr(image->name, '\0', sizeof(image->name)) || image->offset < previous_end ||
            image->span == 0 || !in_span(image->offset, image->span, head.size) ||
            image->entry >= image->span || image->fini >= image->span || image->code_size == 0 ||
            !in_span(image->code_offset, image->code_size, image->span) ||
            !in_span(image->tls_offset, image->tls_initial, image->span) ||
            image->tls_initial > image->tls_size || image->tls_size > (1u << 20) ||
            (image->tls_align && (image->tls_align & (image->tls_align - 1))))
            return -1;
        previous_end = image->offset + image->span;
    }
    layout->mapped_size = head.size;
    layout->imports = head.imports;
    layout->relocations = head.relocations;
    layout->unresolved = 0;
    return 0;
}

static int apply_relocations(FILE *file, const Gr2ImageLayout *layout, unsigned char *arena,
                             const uintptr_t *external) {
    for (uint32_t i = 0; i < layout->relocations; ++i) {
        ImageRelocation rela;
        if (fread(&rela, sizeof(rela), 1, file) != 1 ||
            !in_span(rela.target, sizeof(uint64_t), layout->mapped_size))
            return -1;
        uint64_t value;
        switch (rela.kind) {
        case 0:
            if (rela.value < 0 || (uint64_t)rela.value > layout->mapped_size)
                return -1;
            value = (uintptr_t)arena + (uint64_t)rela.value;
            break;
        case 1:
            if (rela.value < 1 || rela.value > GR2_IMAGE_COUNT)
                return -1;
            value = (uint64_t)rela.value;
            break;
        case 2:
            if (rela.import_index >= layout->imports)
                return -1;
            value = external[rela.import_index];
            if (value)
                value += (uint64_t)rela.value;
            break;
        default:
            return -1;
        }
        memcpy(arena + rela.target, &value, sizeof(value));
    }
    return 0;
}

int gr2_image_load(FILE *file, Gr2ImageLayout *layout, void *arena, size_t capacity,
                   Gr2ResolveImport resolver, void *context) {
    if (!arena || gr2_image_layout(file, layout) != 0 || capacity < layout->mapped_size)
        return -1;
    uintptr_t *external = calloc(layout->imports ? layout->imports : 1, sizeof(*external));
    if (!external)
        return -1;
    int result = -1;
    for (uint32_t i = 0; i < layout->imports; ++i) {
        Gr2Import ref;
        if (fread(&ref, sizeof(ref), 1, file) != 1 || !memchr(ref.nid, '\0', sizeof(ref.nid)) ||
            !memchr(ref.library, '\0', sizeof(ref.library)) ||
            !memchr(ref.module, '\0', sizeof(ref.module)))
            goto finish;
        external[i] = resolver ? resolver(&ref, context) : 0;
        layout->unresolved += external[i] == 0;
    }
    long reloc_start = ftell(file);
    if (reloc_start < 0 ||
        fseek(file, reloc_start + (long)layout->relocations * sizeof(ImageRelocation), SEEK_SET) != 0 ||
        fread(arena, (size_t)layout->mapped_size, 1, file) != 1 ||
        fseek(file, reloc_start, SEEK_SET) != 0)
        goto finish;
    result = apply_relocations(file, layout, arena, external);
finish:
    free(external);
    return result;
}
