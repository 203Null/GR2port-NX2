// SPDX-License-Identifier: GPL-2.0-or-later
#include "image-loader.h"

#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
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

enum {
    BUILD_ALIGN = 0x4000,
    MAX_ELF_BYTES = 512u << 20,
    MAX_SPAN_BYTES = 128u << 20,
};

static const char *const kImagePaths[GR2_IMAGE_COUNT] = {
    "eboot.bin",
    "sce_module/libc.prx",
    "sce_module/libSceFios2.prx",
    "sce_module/libSceJobManager.prx",
    "sce_module/libSceNpToolkit.prx",
    "sysdata/libSceSecure.prx",
};

static void set_err(char *buf, size_t cap, const char *fmt, ...) {
    if (!buf || cap == 0)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
}

static uint16_t rd_u16(const unsigned char *p) {
    uint16_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static uint32_t rd_u32(const unsigned char *p) {
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static uint64_t rd_u64(const unsigned char *p) {
    uint64_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static int64_t rd_i64(const unsigned char *p) {
    int64_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static bool chk_span(uint64_t off, uint64_t sz, size_t total) {
    return off <= (uint64_t)total && sz <= (uint64_t)total - off;
}

static void encode_sce_id(uint64_t value, char out[16]) {
    static const char kAlpha[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-";
    char rev[16];
    size_t len = 0;
    do {
        rev[len++] = kAlpha[value & 63u];
        value >>= 6;
    } while (value != 0 && len < sizeof(rev) - 1);
    for (size_t i = 0; i < len; ++i) {
        out[i] = rev[len - 1 - i];
    }
    out[len] = '\0';
}

typedef struct {
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, filesz, memsz, align;
} BuildPhdr;

typedef struct {
    char id_str[16];
    char name[40];
    uint16_t version;
} IdEntry;

typedef struct {
    IdEntry *items;
    size_t count, cap;
} IdList;

static int idlist_put(IdList *list, const char *id_str, const char *name, uint16_t version,
                      char *err, size_t err_cap) {
    size_t name_len = strlen(name);
    if (name_len >= 40) {
        set_err(err, err_cap, "module/library name too long: %s", name);
        return -1;
    }
    for (size_t i = 0; i < list->count; ++i) {
        if (strcmp(list->items[i].id_str, id_str) == 0) {
            if (list->items[i].version != version || strcmp(list->items[i].name, name) != 0) {
                set_err(err, err_cap, "conflicting module/library IDs for %s", id_str);
                return -1;
            }
            return 0;
        }
    }
    if (list->count == list->cap) {
        size_t ncap = list->cap ? list->cap * 2 : 16;
        IdEntry *ni = realloc(list->items, ncap * sizeof(*ni));
        if (!ni) {
            set_err(err, err_cap, "out of memory growing id list");
            return -1;
        }
        list->items = ni;
        list->cap = ncap;
    }
    IdEntry *e = &list->items[list->count++];
    memset(e, 0, sizeof(*e));
    snprintf(e->id_str, sizeof(e->id_str), "%s", id_str);
    memcpy(e->name, name, name_len + 1);
    e->version = version;
    return 0;
}

static const IdEntry *idlist_find(const IdList *list, const char *id_str) {
    for (size_t i = 0; i < list->count; ++i) {
        if (strcmp(list->items[i].id_str, id_str) == 0)
            return &list->items[i];
    }
    return NULL;
}

typedef struct {
    uint8_t type, binding;
    uint16_t section;
    uint64_t value;
    bool has_identity;
    char nid[12];
    char library[40];
    char module[40];
    uint16_t library_version;
    uint16_t module_version;
} BuildSym;

typedef struct {
    uint64_t dest;
    uint32_t kind;
    uint32_t sym_index;
    int64_t addend;
} RawReloc;

typedef struct {
    BuildPhdr *loads;
    size_t load_count;
    BuildSym *syms;
    size_t sym_count;
    RawReloc *relocs;
    size_t reloc_count;
    uint64_t base;
} ParsedMod;

typedef struct {
    char nid[12], library[40], module[40];
    uint16_t library_version, module_version;
    uint32_t type;
} SymKey;

typedef struct {
    bool used;
    uint8_t binding;
    SymKey key;
    uint64_t value;
    uint32_t slot;
} SymMapSlot;

typedef struct {
    SymMapSlot *slots;
    size_t cap;
    size_t count;
} SymMap;

static uint64_t hash_symkey(const SymKey *k) {
    uint64_t h = UINT64_C(14695981039346656037);
    const unsigned char *p = (const unsigned char *)k;
    for (size_t i = 0; i < sizeof(*k); ++i) {
        h ^= p[i];
        h *= UINT64_C(1099511628211);
    }
    return h ? h : 1;
}

static void make_symkey(SymKey *out, const char *nid, const char *lib, uint16_t lib_ver,
                        const char *mod, uint16_t mod_ver, uint32_t type) {
    memset(out, 0, sizeof(*out));
    snprintf(out->nid, sizeof(out->nid), "%s", nid);
    snprintf(out->library, sizeof(out->library), "%s", lib);
    snprintf(out->module, sizeof(out->module), "%s", mod);
    out->library_version = lib_ver;
    out->module_version = mod_ver;
    out->type = type;
}

static int symmap_grow(SymMap *m, size_t new_cap) {
    SymMapSlot *ns = calloc(new_cap, sizeof(*ns));
    if (!ns)
        return -1;
    for (size_t i = 0; i < m->cap; ++i) {
        if (!m->slots[i].used)
            continue;
        uint64_t h = hash_symkey(&m->slots[i].key);
        size_t idx = (size_t)(h & (new_cap - 1));
        while (ns[idx].used)
            idx = (idx + 1) & (new_cap - 1);
        ns[idx] = m->slots[i];
    }
    free(m->slots);
    m->slots = ns;
    m->cap = new_cap;
    return 0;
}

static SymMapSlot *symmap_find(const SymMap *m, const SymKey *k) {
    if (!m->cap)
        return NULL;
    uint64_t h = hash_symkey(k);
    size_t idx = (size_t)(h & (m->cap - 1));
    while (m->slots[idx].used) {
        if (memcmp(&m->slots[idx].key, k, sizeof(*k)) == 0)
            return &m->slots[idx];
        idx = (idx + 1) & (m->cap - 1);
    }
    return NULL;
}

static SymMapSlot *symmap_insert(SymMap *m, const SymKey *k, bool *inserted) {
    if (m->cap == 0 || (m->count + 1) * 10 >= m->cap * 7) {
        if (symmap_grow(m, m->cap ? m->cap * 2 : 1024) != 0)
            return NULL;
    }
    uint64_t h = hash_symkey(k);
    size_t idx = (size_t)(h & (m->cap - 1));
    while (m->slots[idx].used) {
        if (memcmp(&m->slots[idx].key, k, sizeof(*k)) == 0) {
            if (inserted)
                *inserted = false;
            return &m->slots[idx];
        }
        idx = (idx + 1) & (m->cap - 1);
    }
    memset(&m->slots[idx], 0, sizeof(m->slots[idx]));
    m->slots[idx].used = true;
    m->slots[idx].key = *k;
    ++m->count;
    if (inserted)
        *inserted = true;
    return &m->slots[idx];
}

static unsigned char *read_whole_file(const char *path, size_t *out_size, char *err, size_t err_cap) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        set_err(err, err_cap, "cannot open %s: %s", path, strerror(errno));
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        set_err(err, err_cap, "seek failed for %s", path);
        return NULL;
    }
    long len = ftell(f);
    if (len < 64 || (uint64_t)len > MAX_ELF_BYTES || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        set_err(err, err_cap, "invalid file size (%ld bytes) for %s", len, path);
        return NULL;
    }
    unsigned char *buf = malloc((size_t)len);
    if (!buf) {
        fclose(f);
        set_err(err, err_cap, "out of memory reading %s (%ld bytes)", path, len);
        return NULL;
    }
    if (fread(buf, 1, (size_t)len, f) != (size_t)len) {
        free(buf);
        fclose(f);
        set_err(err, err_cap, "short read on %s", path);
        return NULL;
    }
    fclose(f);
    *out_size = (size_t)len;
    return buf;
}

typedef struct {
    uint64_t a, b;
} CovRange;

static bool range_covered(const CovRange *cov, size_t n, uint64_t off, uint64_t filesz) {
    uint64_t end = off + filesz;
    for (size_t i = 0; i < n; ++i) {
        if (cov[i].a <= off && end <= cov[i].b)
            return true;
    }
    return false;
}

static unsigned char *parse_self_or_elf(const unsigned char *src, size_t src_len,
                                        const char *path, BuildPhdr *ph_out,
                                        uint16_t *ph_num_out, uint64_t *e_entry_out,
                                        size_t *elf_len_out, char *err, size_t err_cap) {
    if (src_len < 64) {
        set_err(err, err_cap, "%s: truncated header", path);
        return NULL;
    }
    if (memcmp(src, "\x7f" "ELF", 4) == 0) {
        if (memcmp(src, "\x7f" "ELF\x02\x01\x01", 7) != 0 || rd_u16(src + 18) != 62) {
            set_err(err, err_cap, "%s: expected little-endian x86-64 ELF", path);
            return NULL;
        }
        uint64_t entry = rd_u64(src + 24);
        uint64_t phoff = rd_u64(src + 32);
        uint16_t phentsize = rd_u16(src + 54);
        uint16_t phnum = rd_u16(src + 56);
        if (phentsize != 56 || phnum == 0 || phnum >= 256 || !chk_span(phoff, (uint64_t)phnum * 56u, src_len)) {
            set_err(err, err_cap, "%s: unsupported ELF program headers", path);
            return NULL;
        }
        uint64_t end = phoff + (uint64_t)phnum * 56u;
        for (uint16_t i = 0; i < phnum; ++i) {
            const unsigned char *hp = src + phoff + (size_t)i * 56u;
            ph_out[i].type = rd_u32(hp + 0);
            ph_out[i].flags = rd_u32(hp + 4);
            ph_out[i].offset = rd_u64(hp + 8);
            ph_out[i].vaddr = rd_u64(hp + 16);
            ph_out[i].paddr = rd_u64(hp + 24);
            ph_out[i].filesz = rd_u64(hp + 32);
            ph_out[i].memsz = rd_u64(hp + 40);
            ph_out[i].align = rd_u64(hp + 48);
            if (!chk_span(ph_out[i].offset, ph_out[i].filesz, src_len)) {
                set_err(err, err_cap, "%s: ELF segment %u out of bounds", path, i);
                return NULL;
            }
            if (ph_out[i].offset + ph_out[i].filesz > end)
                end = ph_out[i].offset + ph_out[i].filesz;
        }
        if (end > MAX_ELF_BYTES) {
            set_err(err, err_cap, "%s: ELF exceeds 512 MiB limit", path);
            return NULL;
        }
        unsigned char *elf = malloc((size_t)end);
        if (!elf) {
            set_err(err, err_cap, "%s: out of memory allocating ELF", path);
            return NULL;
        }
        memcpy(elf, src, (size_t)end);
        *ph_num_out = phnum;
        *e_entry_out = entry;
        *elf_len_out = (size_t)end;
        return elf;
    }

    if (memcmp(src, "O\x15=\x1d", 4) != 0) {
        set_err(err, err_cap,
                "%s: expected PS4 SELF or ELF (not decrypted or damaged dump?)", path);
        return NULL;
    }
    uint16_t count = rd_u16(src + 24);
    uint64_t base = 32u + (uint64_t)count * 32u;
    if (!chk_span(base, 64u, src_len)) {
        set_err(err, err_cap, "%s: truncated SELF header", path);
        return NULL;
    }
    if (memcmp(src + base, "\x7f" "ELF\x02\x01\x01", 7) != 0 || rd_u16(src + base + 18) != 62) {
        set_err(err, err_cap, "%s: expected little-endian x86-64 ELF inside SELF", path);
        return NULL;
    }
    uint64_t entry = rd_u64(src + base + 24);
    uint64_t phoff = rd_u64(src + base + 32);
    uint16_t phentsize = rd_u16(src + base + 54);
    uint16_t phnum = rd_u16(src + base + 56);
    if (phentsize != 56 || phnum == 0 || phnum >= 256 || !chk_span(base + phoff, (uint64_t)phnum * 56u, src_len)) {
        set_err(err, err_cap, "%s: unsupported SELF program headers", path);
        return NULL;
    }
    uint64_t end = 0;
    for (uint16_t i = 0; i < phnum; ++i) {
        const unsigned char *hp = src + base + phoff + (size_t)i * 56u;
        ph_out[i].type = rd_u32(hp + 0);
        ph_out[i].flags = rd_u32(hp + 4);
        ph_out[i].offset = rd_u64(hp + 8);
        ph_out[i].vaddr = rd_u64(hp + 16);
        ph_out[i].paddr = rd_u64(hp + 24);
        ph_out[i].filesz = rd_u64(hp + 32);
        ph_out[i].memsz = rd_u64(hp + 40);
        ph_out[i].align = rd_u64(hp + 48);
        if (ph_out[i].offset > MAX_ELF_BYTES || ph_out[i].filesz > MAX_ELF_BYTES - ph_out[i].offset) {
            set_err(err, err_cap, "%s: ELF segment exceeds 512 MiB limit", path);
            return NULL;
        }
        if (ph_out[i].offset + ph_out[i].filesz > end)
            end = ph_out[i].offset + ph_out[i].filesz;
    }
    uint64_t header_end = phoff + (uint64_t)phnum * 56u;
    if (end < header_end)
        end = header_end;
    if (end > MAX_ELF_BYTES || !chk_span(base, header_end, src_len)) {
        set_err(err, err_cap, "%s: SELF image exceeds 512 MiB or truncated header", path);
        return NULL;
    }
    unsigned char *elf = calloc(1, (size_t)end);
    CovRange *cov = calloc((size_t)count + 1u, sizeof(*cov));
    if (!elf || !cov) {
        free(elf);
        free(cov);
        set_err(err, err_cap, "%s: out of memory unpacking SELF", path);
        return NULL;
    }
    memcpy(elf, src + base, (size_t)header_end);
    size_t cov_n = 0;
    cov[cov_n++] = (CovRange){0, header_end};
    for (uint16_t i = 0; i < count; ++i) {
        const unsigned char *sp = src + 32u + (size_t)i * 32u;
        uint64_t flags = rd_u64(sp + 0);
        uint64_t off = rd_u64(sp + 8);
        uint64_t size = rd_u64(sp + 16);
        uint64_t mem = rd_u64(sp + 24);
        if ((flags & 0x800u) == 0)
            continue;
        if ((flags & 10u) != 0) {
            free(elf);
            free(cov);
            set_err(err, err_cap, "%s: encrypted/compressed SELF segment is unsupported (re-dump decrypted)", path);
            return NULL;
        }
        uint16_t index = (uint16_t)((flags >> 20) & 4095u);
        if (index >= phnum) {
            free(elf);
            free(cov);
            set_err(err, err_cap, "%s: invalid SELF segment index", path);
            return NULL;
        }
        const BuildPhdr *p = &ph_out[index];
        if (size != p->filesz || size != mem || !chk_span(off, size, src_len)) {
            free(elf);
            free(cov);
            set_err(err, err_cap, "%s: unsupported blocked SELF segment layout", path);
            return NULL;
        }
        memcpy(elf + p->offset, src + off, (size_t)size);
        cov[cov_n++] = (CovRange){p->offset, p->offset + size};
    }
    for (uint16_t i = 0; i < phnum; ++i) {
        const BuildPhdr *p = &ph_out[i];
        if (p->filesz && !range_covered(cov, cov_n, p->offset, p->filesz)) {
            if (p->type == 1u || p->type == 2u || p->type == 0x61000000u || p->type == 0x61000010u) {
                free(elf);
                free(cov);
                set_err(err, err_cap, "%s: required segment %u is unavailable", path, i);
                return NULL;
            }
        }
    }
    free(cov);
    *ph_num_out = phnum;
    *e_entry_out = entry;
    *elf_len_out = (size_t)end;
    return elf;
}

static int is_libc_internal_alias(const char *nid) {
    return strcmp(nid, "eLdDw6l0-bU") == 0 ||
           strcmp(nid, "-hn1tcVHq5Q") == 0 ||
           strcmp(nid, "OJjm-QOIHlI") == 0;
}

int gr2_image_build_from_app0(const char *app0_root, const char *out_path,
                              char *err_buf, size_t err_cap) {
    if (!app0_root || !app0_root[0] || !out_path || !out_path[0]) {
        set_err(err_buf, err_cap, "invalid app0_root or out_path");
        return -1;
    }

    int rc = -1;
    ParsedMod mods[GR2_IMAGE_COUNT];
    memset(mods, 0, sizeof(mods));
    Gr2Image records[GR2_IMAGE_COUNT];
    memset(records, 0, sizeof(records));

    unsigned char *contents = NULL;
    size_t contents_len = 0;
    SymMap exports = {0};
    SymMap external = {0};
    Gr2Import *import_list = NULL;
    size_t import_cap = 0;
    ImageRelocation *out_relocs = NULL;
    size_t out_reloc_count = 0;
    size_t out_reloc_cap = 0;

    for (size_t mi = 0; mi < GR2_IMAGE_COUNT; ++mi) {
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", app0_root, kImagePaths[mi]);
        size_t src_len = 0;
        unsigned char *src = read_whole_file(path, &src_len, err_buf, err_cap);
        if (!src)
            goto fail;

        BuildPhdr ph[256];
        uint16_t phnum = 0;
        uint64_t e_entry = 0;
        size_t elf_len = 0;
        unsigned char *elf = parse_self_or_elf(src, src_len, path, ph, &phnum, &e_entry, &elf_len,
                                               err_buf, err_cap);
        free(src);
        if (!elf)
            goto fail;

        const BuildPhdr *dyn_ph = NULL;
        const BuildPhdr *dynlib_ph = NULL;
        const BuildPhdr *tls_ph = NULL;
        const BuildPhdr *code_ph = NULL;
        size_t code_count = 0;
        size_t load_count = 0;
        uint64_t span = 0;

        for (uint16_t i = 0; i < phnum; ++i) {
            if (ph[i].type == 2u && !dyn_ph) dyn_ph = &ph[i];
            if (ph[i].type == 0x61000000u && !dynlib_ph) dynlib_ph = &ph[i];
            if (ph[i].type == 7u && !tls_ph) tls_ph = &ph[i];
            if (ph[i].type == 1u || ph[i].type == 0x61000010u) {
                ++load_count;
                if (ph[i].vaddr + ph[i].memsz > span)
                    span = ph[i].vaddr + ph[i].memsz;
                if (ph[i].flags & 1u) {
                    code_ph = &ph[i];
                    ++code_count;
                }
            }
        }
        if (span == 0 || span > MAX_SPAN_BYTES || code_count != 1 || !dyn_ph || !dynlib_ph) {
            free(elf);
            set_err(err_buf, err_cap, "%s: missing dynamic/code segments or span > 128 MiB", path);
            goto fail;
        }

        uint64_t base = (uint64_t)contents_len;
        uint64_t padded = (span + (BUILD_ALIGN - 1u)) & ~(uint64_t)(BUILD_ALIGN - 1u);
        unsigned char *ncont = realloc(contents, contents_len + (size_t)padded);
        if (!ncont) {
            free(elf);
            set_err(err_buf, err_cap, "%s: out of memory allocating image arena", path);
            goto fail;
        }
        contents = ncont;
        memset(contents + contents_len, 0, (size_t)padded);
        contents_len += (size_t)padded;

        mods[mi].base = base;
        mods[mi].loads = calloc(load_count, sizeof(BuildPhdr));
        if (!mods[mi].loads) {
            free(elf);
            set_err(err_buf, err_cap, "out of memory storing load headers");
            goto fail;
        }
        size_t li = 0;
        for (uint16_t i = 0; i < phnum; ++i) {
            if (ph[i].type != 1u && ph[i].type != 0x61000010u)
                continue;
            if (ph[i].filesz > ph[i].memsz || !chk_span(ph[i].offset, ph[i].filesz, elf_len)) {
                free(elf);
                set_err(err_buf, err_cap, "%s: invalid load segment filesz/memsz", path);
                goto fail;
            }
            mods[mi].loads[li++] = ph[i];
            if (ph[i].filesz)
                memcpy(contents + base + ph[i].vaddr, elf + ph[i].offset, (size_t)ph[i].filesz);
        }
        mods[mi].load_count = load_count;

        /* Parse PT_DYNAMIC and PT_SCE_DYNLIBDATA. */
        if (!chk_span(dyn_ph->offset, dyn_ph->filesz, elf_len) ||
            !chk_span(dynlib_ph->offset, dynlib_ph->filesz, elf_len)) {
            free(elf);
            set_err(err_buf, err_cap, "%s: dynamic/dynlib segment out of bounds", path);
            goto fail;
        }
        const unsigned char *blob = elf + dynlib_ph->offset;
        size_t blob_sz = (size_t)dynlib_ph->filesz;

        uint64_t dt_init = 0, dt_fini = 0;
        uint64_t str_off = 0, str_sz = 0;
        uint64_t sym_off = 0, sym_sz = 0;
        uint64_t jmp_off = 0, jmp_sz = 0;
        uint64_t rela_off = 0, rela_sz = 0;
        bool has_str = false, has_strsz = false, has_sym = false, has_symsz = false;
        bool has_jmp = false, has_jmpsz = false, has_rela = false, has_relasz = false;

        for (uint64_t pos = 0; pos + 16u <= dyn_ph->filesz; pos += 16u) {
            uint64_t tag = rd_u64(elf + dyn_ph->offset + pos);
            uint64_t val = rd_u64(elf + dyn_ph->offset + pos + 8u);
            if (tag == 0)
                break;
            switch (tag) {
            case 12: dt_init = val; break;
            case 13: dt_fini = val; break;
            case 0x61000035u: str_off = val; has_str = true; break;
            case 0x61000037u: str_sz = val; has_strsz = true; break;
            case 0x61000039u: sym_off = val; has_sym = true; break;
            case 0x6100003fu: sym_sz = val; has_symsz = true; break;
            case 0x61000029u: jmp_off = val; has_jmp = true; break;
            case 0x6100002du: jmp_sz = val; has_jmpsz = true; break;
            case 0x6100002fu: rela_off = val; has_rela = true; break;
            case 0x61000031u: rela_sz = val; has_relasz = true; break;
            default: break;
            }
        }
        if (!has_str || !has_strsz || !has_sym || !has_symsz ||
            !has_jmp || !has_jmpsz || !has_rela || !has_relasz ||
            !chk_span(str_off, str_sz, blob_sz) ||
            !chk_span(sym_off, sym_sz, blob_sz) ||
            !chk_span(jmp_off, jmp_sz, blob_sz) ||
            !chk_span(rela_off, rela_sz, blob_sz)) {
            free(elf);
            set_err(err_buf, err_cap, "%s: missing or out-of-bounds SCE dynamic tables", path);
            goto fail;
        }
        const unsigned char *strings = blob + str_off;
        size_t strings_len = (size_t)str_sz;

        IdList libraries = {0}, modules = {0};
        for (uint64_t pos = 0; pos + 16u <= dyn_ph->filesz; pos += 16u) {
            uint64_t tag = rd_u64(elf + dyn_ph->offset + pos);
            uint64_t val = rd_u64(elf + dyn_ph->offset + pos + 8u);
            if (tag == 0)
                break;
            if (tag == 0x61000013u || tag == 0x61000015u ||
                tag == 0x6100000du || tag == 0x6100000fu) {
                uint64_t soff = val & 0xffffffffu;
                if (soff >= strings_len || !memchr(strings + soff, '\0', strings_len - (size_t)soff)) {
                    free(libraries.items);
                    free(modules.items);
                    free(elf);
                    set_err(err_buf, err_cap, "%s: unterminated library/module string", path);
                    goto fail;
                }
                char key[16];
                encode_sce_id(val >> 48, key);
                const char *s = (const char *)(strings + soff);
                uint16_t ver = (uint16_t)((val >> 32) & 0xffffu);
                IdList *target = (tag == 0x61000013u || tag == 0x61000015u) ? &libraries : &modules;
                if (idlist_put(target, key, s, ver, err_buf, err_cap) != 0) {
                    free(libraries.items);
                    free(modules.items);
                    free(elf);
                    goto fail;
                }
            }
        }

        const char *slash = strrchr(kImagePaths[mi], '/');
        const char *base_name = slash ? slash + 1 : kImagePaths[mi];
        if (strlen(base_name) >= sizeof(records[mi].name)) {
            free(libraries.items);
            free(modules.items);
            free(elf);
            set_err(err_buf, err_cap, "image name too long: %s", base_name);
            goto fail;
        }
        snprintf(records[mi].name, sizeof(records[mi].name), "%s", base_name);
        records[mi].offset = base;
        records[mi].span = span;
        records[mi].entry = (mi == 0) ? e_entry : dt_init;
        records[mi].code_offset = code_ph->vaddr;
        records[mi].code_size = code_ph->filesz;
        records[mi].tls_offset = tls_ph ? tls_ph->vaddr : 0;
        records[mi].tls_initial = tls_ph ? tls_ph->filesz : 0;
        records[mi].tls_size = tls_ph ? tls_ph->memsz : 0;
        records[mi].tls_align = tls_ph ? tls_ph->align : 0;
        records[mi].fini = dt_fini;

        size_t sym_n = (size_t)(sym_sz / 24u);
        mods[mi].syms = calloc(sym_n ? sym_n : 1u, sizeof(BuildSym));
        if (!mods[mi].syms) {
            free(libraries.items);
            free(modules.items);
            free(elf);
            set_err(err_buf, err_cap, "out of memory storing symbols");
            goto fail;
        }
        mods[mi].sym_count = sym_n;

        const unsigned char *symtab = blob + sym_off;
        for (size_t si = 0; si < sym_n; ++si) {
            const unsigned char *sp = symtab + si * 24u;
            uint32_t name_off = rd_u32(sp + 0);
            uint8_t info = sp[4];
            uint16_t section = rd_u16(sp + 6);
            uint64_t val = rd_u64(sp + 8);
            if (name_off >= strings_len || !memchr(strings + name_off, '\0', strings_len - name_off)) {
                free(libraries.items);
                free(modules.items);
                free(elf);
                set_err(err_buf, err_cap, "%s: unterminated symbol name", path);
                goto fail;
            }
            BuildSym *bs = &mods[mi].syms[si];
            bs->type = info & 15u;
            bs->binding = info >> 4;
            bs->section = section;
            bs->value = val;

            const char *sname = (const char *)(strings + name_off);
            if (sname[0] != '\0') {
                const char *h1 = strchr(sname, '#');
                const char *h2 = h1 ? strchr(h1 + 1, '#') : NULL;
                const char *h3 = h2 ? strchr(h2 + 1, '#') : NULL;
                if (h1 && h2 && !h3) {
                    size_t nlen = (size_t)(h1 - sname);
                    size_t llen = (size_t)(h2 - (h1 + 1));
                    if (nlen < sizeof(bs->nid) && llen < 16u && strlen(h2 + 1) < 16u) {
                        char lid[16], mid[16];
                        memcpy(lid, h1 + 1, llen);
                        lid[llen] = '\0';
                        snprintf(mid, sizeof(mid), "%s", h2 + 1);
                        const IdEntry *le = idlist_find(&libraries, lid);
                        const IdEntry *me = idlist_find(&modules, mid);
                        if (!le || !me) {
                            free(libraries.items);
                            free(modules.items);
                            free(elf);
                            set_err(err_buf, err_cap, "%s: missing lib/mod ID for %s", path, sname);
                            goto fail;
                        }
                        bs->has_identity = true;
                        memcpy(bs->nid, sname, nlen);
                        bs->nid[nlen] = '\0';
                        memcpy(bs->library, le->name, sizeof(bs->library));
                        memcpy(bs->module, me->name, sizeof(bs->module));
                        bs->library_version = le->version;
                        bs->module_version = me->version;
                    }
                }
            }

            if (bs->has_identity && bs->section != 0 && (bs->binding == 1u || bs->binding == 2u)) {
                SymKey ek;
                make_symkey(&ek, bs->nid, bs->library, bs->library_version,
                            bs->module, bs->module_version, bs->type);
                bool inserted = false;
                SymMapSlot *slot = symmap_insert(&exports, &ek, &inserted);
                if (!slot) {
                    free(libraries.items);
                    free(modules.items);
                    free(elf);
                    set_err(err_buf, err_cap, "out of memory building exports map");
                    goto fail;
                }
                if (inserted || bs->binding == 1u) {
                    slot->value = base + bs->value;
                    slot->binding = bs->binding;
                }
            }
        }
        free(libraries.items);
        free(modules.items);

        size_t jmp_n = (size_t)(jmp_sz / 24u);
        size_t rela_n = (size_t)(rela_sz / 24u);
        size_t tot_r = jmp_n + rela_n;
        mods[mi].relocs = calloc(tot_r ? tot_r : 1u, sizeof(RawReloc));
        if (!mods[mi].relocs) {
            free(elf);
            set_err(err_buf, err_cap, "out of memory storing relocations");
            goto fail;
        }
        mods[mi].reloc_count = tot_r;
        const unsigned char *jtab = blob + jmp_off;
        for (size_t ri = 0; ri < jmp_n; ++ri) {
            const unsigned char *rp = jtab + ri * 24u;
            uint64_t info = rd_u64(rp + 8);
            mods[mi].relocs[ri] = (RawReloc){
                .dest = rd_u64(rp + 0),
                .kind = (uint32_t)(info & 0xffffffffu),
                .sym_index = (uint32_t)(info >> 32),
                .addend = rd_i64(rp + 16),
            };
        }
        const unsigned char *rtab = blob + rela_off;
        for (size_t ri = 0; ri < rela_n; ++ri) {
            const unsigned char *rp = rtab + ri * 24u;
            uint64_t info = rd_u64(rp + 8);
            mods[mi].relocs[jmp_n + ri] = (RawReloc){
                .dest = rd_u64(rp + 0),
                .kind = (uint32_t)(info & 0xffffffffu),
                .sym_index = (uint32_t)(info >> 32),
                .addend = rd_i64(rp + 16),
            };
        }
        free(elf);
    }

    /* Second pass: resolve cross-module symbols and emit relocations + imports. */
    for (size_t mi = 0; mi < GR2_IMAGE_COUNT; ++mi) {
        const ParsedMod *m = &mods[mi];
        if (out_reloc_count + m->reloc_count > out_reloc_cap) {
            size_t ncap = out_reloc_cap ? out_reloc_cap : 65536u;
            while (ncap < out_reloc_count + m->reloc_count)
                ncap *= 2u;
            ImageRelocation *nr = realloc(out_relocs, ncap * sizeof(*nr));
            if (!nr) {
                set_err(err_buf, err_cap, "out of memory growing relocations");
                goto fail;
            }
            out_relocs = nr;
            out_reloc_cap = ncap;
        }
        for (size_t ri = 0; ri < m->reloc_count; ++ri) {
            const RawReloc *rr = &m->relocs[ri];
            bool ok_dest = false;
            for (size_t li = 0; li < m->load_count; ++li) {
                const BuildPhdr *p = &m->loads[li];
                if (p->memsz >= 8u && p->vaddr <= rr->dest && rr->dest <= p->vaddr + p->memsz - 8u) {
                    ok_dest = true;
                    break;
                }
            }
            if (!ok_dest) {
                set_err(err_buf, err_cap, "relocation outside mapped segments: %#llx",
                        (unsigned long long)rr->dest);
                goto fail;
            }
            ImageRelocation rec = {0};
            rec.target = m->base + rr->dest;
            if (rr->kind == 8u) {
                rec.value = (int64_t)(m->base + (uint64_t)rr->addend);
                rec.kind = 0u;
                rec.import_index = 0u;
            } else if (rr->kind == 16u) {
                rec.value = (int64_t)(mi + 1u);
                rec.kind = 1u;
                rec.import_index = 0u;
            } else if (rr->kind == 1u || rr->kind == 6u || rr->kind == 7u) {
                if (rr->sym_index >= m->sym_count) {
                    set_err(err_buf, err_cap, "relocation symbol index out of range");
                    goto fail;
                }
                const BuildSym *sym = &m->syms[rr->sym_index];
                int64_t eff_addend = (rr->kind == 1u) ? rr->addend : 0;
                if (sym->section != 0) {
                    rec.value = (int64_t)(m->base + sym->value + (uint64_t)eff_addend);
                    rec.kind = 0u;
                    rec.import_index = 0u;
                } else {
                    if (!sym->has_identity) {
                        set_err(err_buf, err_cap, "unresolved unnamed external symbol");
                        goto fail;
                    }
                    SymKey lk;
                    make_symkey(&lk, sym->nid, sym->library, sym->library_version,
                                sym->module, sym->module_version, sym->type);
                    if (sym->type == 2u && sym->library_version == 1u &&
                        sym->module_version == 257u &&
                        strcmp(sym->library, "libSceLibcInternal") == 0 &&
                        strcmp(sym->module, "libSceLibcInternal") == 0 &&
                        is_libc_internal_alias(sym->nid)) {
                        make_symkey(&lk, sym->nid, "libc", 1u, "libc", 257u, 2u);
                    }
                    SymMapSlot *es = symmap_find(&exports, &lk);
                    if (es) {
                        rec.value = (int64_t)(es->value + (uint64_t)eff_addend);
                        rec.kind = 0u;
                        rec.import_index = 0u;
                    } else {
                        SymKey orig_k;
                        make_symkey(&orig_k, sym->nid, sym->library, sym->library_version,
                                    sym->module, sym->module_version, sym->type);
                        bool inserted = false;
                        SymMapSlot *is = symmap_insert(&external, &orig_k, &inserted);
                        if (!is) {
                            set_err(err_buf, err_cap, "out of memory storing imports");
                            goto fail;
                        }
                        if (inserted) {
                            uint32_t new_slot = (uint32_t)(external.count - 1u);
                            is->slot = new_slot;
                            if (new_slot >= import_cap) {
                                size_t ncap = import_cap ? import_cap * 2u : 1024u;
                                Gr2Import *ni = realloc(import_list, ncap * sizeof(*ni));
                                if (!ni) {
                                    set_err(err_buf, err_cap, "out of memory growing import list");
                                    goto fail;
                                }
                                import_list = ni;
                                import_cap = ncap;
                            }
                            Gr2Import *imp = &import_list[new_slot];
                            memset(imp, 0, sizeof(*imp));
                            memcpy(imp->nid, orig_k.nid, sizeof(imp->nid));
                            memcpy(imp->library, orig_k.library, sizeof(imp->library));
                            memcpy(imp->module, orig_k.module, sizeof(imp->module));
                            imp->library_version = orig_k.library_version;
                            imp->module_version = orig_k.module_version;
                            imp->type = orig_k.type;
                        }
                        rec.value = eff_addend;
                        rec.kind = 2u;
                        rec.import_index = is->slot;
                    }
                }
            } else {
                set_err(err_buf, err_cap, "unsupported x86-64 relocation kind %u", rr->kind);
                goto fail;
            }
            out_relocs[out_reloc_count++] = rec;
        }
    }

    char part_path[1024];
    snprintf(part_path, sizeof(part_path), "%s.partial", out_path);
    FILE *out_f = fopen(part_path, "wb");
    if (!out_f) {
        set_err(err_buf, err_cap, "cannot create %s: %s", part_path, strerror(errno));
        goto fail;
    }
    ImageHeader hdr;
    memcpy(hdr.magic, "GR2IMG1", sizeof(hdr.magic));
    hdr.size = (uint64_t)contents_len;
    hdr.images = GR2_IMAGE_COUNT;
    hdr.imports = (uint32_t)external.count;
    hdr.relocations = (uint32_t)out_reloc_count;
    hdr.reserved = 0u;

    bool write_ok =
        fwrite(&hdr, sizeof(hdr), 1, out_f) == 1 &&
        fwrite(records, sizeof(Gr2Image), GR2_IMAGE_COUNT, out_f) == GR2_IMAGE_COUNT &&
        (external.count == 0 ||
         fwrite(import_list, sizeof(Gr2Import), external.count, out_f) == external.count) &&
        (out_reloc_count == 0 ||
         fwrite(out_relocs, sizeof(ImageRelocation), out_reloc_count, out_f) == out_reloc_count) &&
        (contents_len == 0 || fwrite(contents, contents_len, 1, out_f) == 1) &&
        fflush(out_f) == 0;
    if (fclose(out_f) != 0)
        write_ok = false;
    if (!write_ok) {
        remove(part_path);
        set_err(err_buf, err_cap, "write failed for %s: %s", part_path, strerror(errno));
        goto fail;
    }
    if (rename(part_path, out_path) != 0) {
        remove(out_path);
        if (rename(part_path, out_path) != 0) {
            remove(part_path);
            set_err(err_buf, err_cap, "rename failed (%s -> %s): %s", part_path, out_path, strerror(errno));
            goto fail;
        }
    }
    set_err(err_buf, err_cap, "%u images, %zu image bytes, %zu relocations, %zu unique external imports",
            (unsigned)GR2_IMAGE_COUNT, contents_len, out_reloc_count, external.count);
    rc = 0;

fail:
    for (size_t i = 0; i < GR2_IMAGE_COUNT; ++i) {
        free(mods[i].loads);
        free(mods[i].syms);
        free(mods[i].relocs);
    }
    free(contents);
    free(exports.slots);
    free(external.slots);
    free(import_list);
    free(out_relocs);
    return rc;
}
