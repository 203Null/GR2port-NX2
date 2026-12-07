// SPDX-License-Identifier: GPL-2.0-or-later
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_FONT_HANDLES = 64 };

typedef struct {
    uint16_t tag, pad16;
    uint32_t flags, subfont_index;
    int32_t unique_id;
    const void *reserved2, *reserved1;
} GrFontOpenParams;
_Static_assert(sizeof(GrFontOpenParams) == 32, "OrbisFontOpenParams size");

typedef struct {
    float width, height;
    struct {
        float bearingX, bearingY, advance;
    } Horizontal, Vertical;
} GrFontGlyphMetrics;
_Static_assert(sizeof(GrFontGlyphMetrics) == 32, "OrbisFontGlyphMetrics size");

typedef struct {
    float offsetX, offsetY, positionX, positionY;
} GrFontKerning;
_Static_assert(sizeof(GrFontKerning) == 16, "OrbisFontKerning size");

typedef struct {
    float baselineOffset, lineAdvance, decorationExtent;
} GrFontHorizontalLayout;
_Static_assert(sizeof(GrFontHorizontalLayout) == 12, "OrbisFontHorizontalLayout size");

typedef struct {
    void *buffer;
    int32_t widthByte;
    int8_t pixelSizeByte;
    uint8_t pad0, styleFlag, pad2;
    int32_t width, height;
    uint32_t sc_x0, sc_y0, sc_x1, sc_y1;
    uint64_t reserved_q[11];
} GrFontRenderSurface;
_Static_assert(sizeof(GrFontRenderSurface) == 128, "OrbisFontRenderSurface size");

typedef struct {
    float bearingX, bearingY, advance, stride;
    uint32_t width, height;
} GrFontGlyphImageMetrics;
_Static_assert(sizeof(GrFontGlyphImageMetrics) == 24, "OrbisFontGlyphImageMetrics size");

typedef struct {
    const void *stage;
    struct {
        uint8_t *address;
        uint32_t widthByte;
        uint8_t pixelSizeByte, pixelFormat;
        uint16_t pad16;
    } SurfaceImage;
    struct {
        uint32_t x, y, w, h;
    } UpdateRect;
    GrFontGlyphImageMetrics ImageMetrics;
} GrFontRenderOutput;
_Static_assert(sizeof(GrFontRenderOutput) == 64, "OrbisFontRenderOutput size");

typedef struct {
    bool used;
    FT_Face face;
    uint8_t *buffer;
    uint8_t *gpos_table;
    size_t gpos_size;
    uint32_t gpos_kern_feature;
    bool gpos_loaded;
    uint32_t dpi_x, dpi_y;
    float scale_w, scale_h;
    float render_scale_w, render_scale_h;
    void *renderer;
} GrFontSlot;

static int (*check_guest)(uintptr_t, size_t);
static pthread_mutex_t font_lock = PTHREAD_MUTEX_INITIALIZER;
static FT_Library ft_library;
static GrFontSlot font_slots[MAX_FONT_HANDLES];
static uint64_t ft_lib_selection;
static uint64_t ft_ren_selection;
static uint64_t font_lib_handle;
static uint64_t font_ren_handle;

void gr2_font_configure(int (*check)(uintptr_t, size_t)) {
    check_guest = check;
}

static bool valid(uintptr_t address, size_t bytes) {
    return check_guest && address && check_guest(address, bytes);
}

static GrFontSlot *lookup_font(void *handle) {
    uintptr_t p = (uintptr_t)handle;
    uintptr_t base = (uintptr_t)font_slots;
    if (p < base || p >= base + sizeof(font_slots)) return NULL;
    uintptr_t off = p - base;
    if (off % sizeof(*font_slots)) return NULL;
    GrFontSlot *s = &font_slots[off / sizeof(*font_slots)];
    return s->used ? s : NULL;
}

static void apply_char_size(FT_Face face, float w, float h, uint32_t dpi_x, uint32_t dpi_y) {
    const float eff_w = w > 0.0f ? w : 16.0f;
    const float eff_h = h > 0.0f ? h : eff_w;
    FT_Set_Char_Size(face, (FT_F26Dot6)(int32_t)(eff_w * 64.0f),
                     (FT_F26Dot6)(int32_t)(eff_h * 64.0f),
                     dpi_x ? dpi_x : 72u, dpi_y ? dpi_y : 72u);
}

/* ---- OpenType GPOS pair kerning (ported from font_gpos.cpp) ---- */

enum {
    GPOS_LOOKUP_PAIR_ADJ = 2,
    GPOS_LOOKUP_EXT = 9,
};

typedef struct {
    int16_t advance_x;
    int16_t advance_y;
    int16_t placement_x;
    int16_t placement_y;
} GposPairAdj;

static uint32_t gpos_read16(const uint8_t *t, size_t len, size_t off) {
    if (off + 2u > len) return 0u;
    return ((uint32_t)t[off] << 8) | (uint32_t)t[off + 1u];
}

static uint32_t gpos_read32(const uint8_t *t, size_t len, size_t off) {
    return (gpos_read16(t, len, off) << 16) | gpos_read16(t, len, off + 2u);
}

static uint32_t gpos_tag(char a, char b, char c, char d) {
    return ((uint32_t)(uint8_t)a << 24) | ((uint32_t)(uint8_t)b << 16) |
           ((uint32_t)(uint8_t)c << 8) | (uint32_t)(uint8_t)d;
}

static int32_t gpos_coverage_index(const uint8_t *t, size_t len, size_t cov, uint32_t glyph) {
    const uint32_t format = gpos_read16(t, len, cov);
    int32_t low = 0;
    int32_t high = (int32_t)gpos_read16(t, len, cov + 2u) - 1;
    while (low <= high) {
        const int32_t mid = (low + high) / 2;
        if (format == 1u) {
            const uint32_t listed = gpos_read16(t, len, cov + 4u + (size_t)mid * 2u);
            if (glyph == listed) return mid;
            if (glyph < listed) high = mid - 1;
            else low = mid + 1;
        } else if (format == 2u) {
            const size_t range = cov + 4u + (size_t)mid * 6u;
            const uint32_t first = gpos_read16(t, len, range);
            if (glyph < first) high = mid - 1;
            else if (glyph > gpos_read16(t, len, range + 2u)) low = mid + 1;
            else return (int32_t)(gpos_read16(t, len, range + 4u) + glyph - first);
        } else {
            break;
        }
    }
    return -1;
}

static uint32_t gpos_class_of(const uint8_t *t, size_t len, size_t class_def, uint32_t glyph) {
    const uint32_t format = gpos_read16(t, len, class_def);
    if (format == 1u) {
        const uint32_t first = gpos_read16(t, len, class_def + 2u);
        if (glyph >= first && glyph - first < gpos_read16(t, len, class_def + 4u)) {
            return gpos_read16(t, len, class_def + 6u + (size_t)(glyph - first) * 2u);
        }
    } else if (format == 2u) {
        int32_t low = 0;
        int32_t high = (int32_t)gpos_read16(t, len, class_def + 2u) - 1;
        while (low <= high) {
            const int32_t mid = (low + high) / 2;
            const size_t range = class_def + 4u + (size_t)mid * 6u;
            if (glyph < gpos_read16(t, len, range)) high = mid - 1;
            else if (glyph > gpos_read16(t, len, range + 2u)) low = mid + 1;
            else return gpos_read16(t, len, range + 4u);
        }
    }
    return 0u;
}

static int gpos_popcount(uint32_t v) {
    return __builtin_popcount(v);
}

static int16_t gpos_next_val(const uint8_t *t, size_t len, size_t *rec, uint32_t present) {
    if (!present) return 0;
    const int16_t val = (int16_t)gpos_read16(t, len, *rec);
    *rec += 2u;
    return val;
}

static void gpos_read_pair_values(const uint8_t *t, size_t len, size_t rec,
                                  uint32_t f1, uint32_t f2, GposPairAdj *adj) {
    (void)gpos_next_val(t, len, &rec, f1 & 1u);
    (void)gpos_next_val(t, len, &rec, f1 & 2u);
    adj->advance_x = gpos_next_val(t, len, &rec, f1 & 4u);
    adj->advance_y = gpos_next_val(t, len, &rec, f1 & 8u);
    rec += (size_t)gpos_popcount(f1 & 0xf0u) * 2u;
    adj->placement_x = gpos_next_val(t, len, &rec, f2 & 1u);
    adj->placement_y = gpos_next_val(t, len, &rec, f2 & 2u);
}

static bool gpos_pair_subtable(const uint8_t *t, size_t len, size_t subtable,
                               uint32_t g1, uint32_t g2, GposPairAdj *adj) {
    const uint32_t format = gpos_read16(t, len, subtable);
    const uint32_t cov = gpos_read16(t, len, subtable + 2u);
    if ((format != 1u && format != 2u) || cov == 0u) return false;
    const int32_t idx = gpos_coverage_index(t, len, subtable + cov, g1);
    if (idx < 0) return false;
    const uint32_t f1 = gpos_read16(t, len, subtable + 4u);
    const uint32_t f2 = gpos_read16(t, len, subtable + 6u);
    const uint32_t vsz = (uint32_t)(gpos_popcount(f1) + gpos_popcount(f2)) * 2u;
    if (format == 1u) {
        if ((uint32_t)idx >= gpos_read16(t, len, subtable + 8u)) return false;
        const size_t pair_set = subtable + gpos_read16(t, len, subtable + 10u + (size_t)idx * 2u);
        const uint32_t count = gpos_read16(t, len, pair_set);
        for (uint32_t i = 0; i < count; ++i) {
            const size_t pair = pair_set + 2u + (size_t)i * (vsz + 2u);
            if (gpos_read16(t, len, pair) == g2) {
                gpos_read_pair_values(t, len, pair + 2u, f1, f2, adj);
                return true;
            }
        }
        return false;
    }
    const uint32_t cd1 = gpos_read16(t, len, subtable + 8u);
    const uint32_t cd2 = gpos_read16(t, len, subtable + 10u);
    const uint32_t c2_cnt = gpos_read16(t, len, subtable + 14u);
    const uint32_t c2 = cd2 ? gpos_class_of(t, len, subtable + cd2, g2) : 0u;
    const uint32_t c1 = cd1 ? gpos_class_of(t, len, subtable + cd1, g1) : 0u;
    if (c2 >= c2_cnt || c1 >= gpos_read16(t, len, subtable + 12u)) return false;
    gpos_read_pair_values(t, len, subtable + 16u + (size_t)(c1 * c2_cnt + c2) * vsz, f1, f2, adj);
    return true;
}

static uint32_t gpos_find_kern_feature(const uint8_t *t, size_t len) {
    const uint32_t script_list = gpos_read16(t, len, 4u);
    const uint32_t feat_list = gpos_read16(t, len, 6u);
    const uint32_t feat_count = gpos_read16(t, len, feat_list);
    const uint32_t kern_tag = gpos_tag('k', 'e', 'r', 'n');
    const uint32_t latn_tag = gpos_tag('l', 'a', 't', 'n');
    const uint32_t script_count = gpos_read16(t, len, script_list);
    for (uint32_t i = 0; i < script_count; ++i) {
        const size_t rec = script_list + 2u + (size_t)i * 6u;
        if (gpos_read32(t, len, rec) != latn_tag) continue;
        const size_t script = script_list + gpos_read16(t, len, rec + 4u);
        uint32_t lang_sys = gpos_read16(t, len, script);
        if (lang_sys == 0u) {
            if (gpos_read16(t, len, script + 2u) == 0u) return 0u;
            lang_sys = gpos_read16(t, len, script + 8u);
        }
        const size_t lang = script + lang_sys;
        const uint32_t req = gpos_read16(t, len, lang + 2u);
        if (req < feat_count) {
            const size_t frec = feat_list + 2u + (size_t)req * 6u;
            if (gpos_read32(t, len, frec) == kern_tag) {
                return feat_list + gpos_read16(t, len, frec + 4u);
            }
        }
        const uint32_t idx_cnt = gpos_read16(t, len, lang + 4u);
        for (uint32_t j = 0; j < idx_cnt; ++j) {
            const uint32_t idx = gpos_read16(t, len, lang + 6u + (size_t)j * 2u);
            if (idx < feat_count) {
                const size_t frec = feat_list + 2u + (size_t)idx * 6u;
                if (gpos_read32(t, len, frec) == kern_tag) {
                    return feat_list + gpos_read16(t, len, frec + 4u);
                }
            }
        }
        return 0u;
    }
    return 0u;
}

static bool gpos_get_pair_adj(const uint8_t *t, size_t len, uint32_t feat,
                              uint32_t g1, uint32_t g2, GposPairAdj *adj) {
    const uint32_t lookup_list = gpos_read16(t, len, 8u);
    const uint32_t lookup_total = gpos_read16(t, len, lookup_list);
    const uint32_t lookup_cnt = gpos_read16(t, len, feat + 2u);
    for (uint32_t i = 0; i < lookup_cnt; ++i) {
        const uint32_t idx = gpos_read16(t, len, feat + 4u + (size_t)i * 2u);
        const uint32_t l_off = gpos_read16(t, len, lookup_list + 2u + (size_t)idx * 2u);
        if (idx >= lookup_total || l_off == 0u) return false;
        const size_t lookup = lookup_list + l_off;
        const uint32_t l_type = gpos_read16(t, len, lookup);
        const uint32_t st_cnt = gpos_read16(t, len, lookup + 4u);
        for (uint32_t j = 0; j < st_cnt; ++j) {
            const uint32_t st_off = gpos_read16(t, len, lookup + 6u + (size_t)j * 2u);
            if (st_off == 0u) break;
            size_t subtable = lookup + st_off;
            uint32_t type = l_type;
            if (type == GPOS_LOOKUP_EXT) {
                if (gpos_read16(t, len, subtable) != 1u) continue;
                type = gpos_read16(t, len, subtable + 2u);
                subtable += gpos_read32(t, len, subtable + 4u);
            }
            if (type == GPOS_LOOKUP_PAIR_ADJ &&
                gpos_pair_subtable(t, len, subtable, g1, g2, adj)) {
                return true;
            }
        }
    }
    return false;
}

static void ensure_gpos_loaded(GrFontSlot *s) {
    if (s->gpos_loaded) return;
    s->gpos_loaded = true;
    FT_ULong sz = 0;
    const FT_ULong tag = FT_MAKE_TAG('G', 'P', 'O', 'S');
    if (FT_Load_Sfnt_Table(s->face, tag, 0, NULL, &sz) == 0 && sz > 0 && sz <= (64u << 20)) {
        uint8_t *buf = malloc((size_t)sz);
        if (buf && FT_Load_Sfnt_Table(s->face, tag, 0, buf, &sz) == 0) {
            s->gpos_table = buf;
            s->gpos_size = (size_t)sz;
            s->gpos_kern_feature = gpos_find_kern_feature(buf, (size_t)sz);
        } else {
            free(buf);
        }
    }
}

static const void *font_select_library_ft(int32_t value) {
    return value == 0 ? &ft_lib_selection : NULL;
}

static const void *font_select_renderer_ft(int32_t value) {
    return value == 0 ? &ft_ren_selection : NULL;
}

static int32_t font_memory_init(void *mem, void *region, uint32_t size, const void *iface,
                                void *mspace, void *destroy_cb, void *destroy_ctx) {
    (void)region; (void)size; (void)iface; (void)mspace; (void)destroy_cb; (void)destroy_ctx;
    if (!valid((uintptr_t)mem, 64)) return (int32_t)UINT32_C(0x80460001);
    memset(mem, 0, 64);
    return 0;
}

static int32_t font_memory_term(void *mem) {
    (void)mem;
    return 0;
}

static int32_t font_create_library_edition(const void *mem, const void *params, uint64_t edition,
                                           void **out_lib) {
    (void)mem; (void)params; (void)edition;
    static _Atomic bool logged_create;
    if (!atomic_exchange_explicit(&logged_create, true, memory_order_relaxed))
        fprintf(stderr, "[Font] font_create_library_edition\n");
    if (!valid((uintptr_t)out_lib, sizeof(*out_lib))) return (int32_t)UINT32_C(0x80460001);
    pthread_mutex_lock(&font_lock);
    if (!ft_library && FT_Init_FreeType(&ft_library) != 0) {
        pthread_mutex_unlock(&font_lock);
        return (int32_t)UINT32_C(0x80460003);
    }
    void *h = &font_lib_handle;
    memcpy(out_lib, &h, sizeof(h));
    pthread_mutex_unlock(&font_lock);
    return 0;
}

static int32_t font_destroy_library(void **pLib) {
    if (pLib && valid((uintptr_t)pLib, sizeof(*pLib))) {
        void *nil = NULL;
        memcpy(pLib, &nil, sizeof(nil));
    }
    return 0;
}

static int32_t font_support_external(void *lib, uint32_t font_max, uint32_t formats) {
    (void)lib; (void)font_max; (void)formats;
    return 0;
}

static int32_t font_create_renderer_edition(const void *mem, const void *params, uint64_t edition,
                                            void **out_ren) {
    (void)mem; (void)params; (void)edition;
    if (!valid((uintptr_t)out_ren, sizeof(*out_ren))) return (int32_t)UINT32_C(0x80460001);
    void *h = &font_ren_handle;
    memcpy(out_ren, &h, sizeof(h));
    return 0;
}

static int32_t font_destroy_renderer(void **pRen) {
    if (pRen && valid((uintptr_t)pRen, sizeof(*pRen))) {
        void *nil = NULL;
        memcpy(pRen, &nil, sizeof(nil));
    }
    return 0;
}

static int32_t font_open_memory(void *lib, const void *addr, uint32_t size,
                                const GrFontOpenParams *params_ptr, void **out_handle) {
    (void)lib;
    if (!size || !valid((uintptr_t)addr, size) || !valid((uintptr_t)out_handle, sizeof(*out_handle)))
        return (int32_t)UINT32_C(0x80460001);
    FT_Long face_index = 0;
    if (params_ptr) {
        if (!valid((uintptr_t)params_ptr, sizeof(*params_ptr)))
            return (int32_t)UINT32_C(0x80460001);
        GrFontOpenParams p;
        memcpy(&p, params_ptr, sizeof(p));
        face_index = (FT_Long)p.subfont_index;
    }

    uint8_t *copy = malloc(size);
    if (!copy) return (int32_t)UINT32_C(0x80460003);
    memcpy(copy, addr, size);

    pthread_mutex_lock(&font_lock);
    if (!ft_library && FT_Init_FreeType(&ft_library) != 0) {
        pthread_mutex_unlock(&font_lock);
        free(copy);
        return (int32_t)UINT32_C(0x80460003);
    }
    int idx = -1;
    for (int i = 0; i < MAX_FONT_HANDLES; ++i) {
        if (!font_slots[i].used) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        pthread_mutex_unlock(&font_lock);
        free(copy);
        return (int32_t)UINT32_C(0x80460003);
    }
    FT_Face face = NULL;
    if (FT_New_Memory_Face(ft_library, copy, (FT_Long)size, face_index, &face) != 0) {
        pthread_mutex_unlock(&font_lock);
        free(copy);
        return (int32_t)UINT32_C(0x80460004);
    }
    GrFontSlot *slot = &font_slots[idx];
    *slot = (GrFontSlot){
        .used = true, .face = face, .buffer = copy,
        .dpi_x = 72u, .dpi_y = 72u,
        .scale_w = 16.0f, .scale_h = 16.0f,
        .render_scale_w = 16.0f, .render_scale_h = 16.0f,
    };
    apply_char_size(face, slot->scale_w, slot->scale_h, slot->dpi_x, slot->dpi_y);
    void *h = slot;
    memcpy(out_handle, &h, sizeof(h));
    pthread_mutex_unlock(&font_lock);
    static _Atomic bool logged_open;
    if (!atomic_exchange_explicit(&logged_open, true, memory_order_relaxed))
        fprintf(stderr, "[Font] font_open_memory size=%u -> 0\n", size);
    return 0;
}

static int32_t font_close(void *handle) {
    pthread_mutex_lock(&font_lock);
    GrFontSlot *s = lookup_font(handle);
    if (s) {
        if (s->face) FT_Done_Face(s->face);
        free(s->gpos_table);
        free(s->buffer);
        memset(s, 0, sizeof(*s));
    }
    pthread_mutex_unlock(&font_lock);
    return s ? 0 : (int32_t)UINT32_C(0x80460002);
}

static int32_t font_bind_renderer(void *handle, void *renderer) {
    pthread_mutex_lock(&font_lock);
    GrFontSlot *s = lookup_font(handle);
    if (s) s->renderer = renderer;
    pthread_mutex_unlock(&font_lock);
    return s ? 0 : (int32_t)UINT32_C(0x80460002);
}

static int32_t font_unbind_renderer(void *handle) {
    pthread_mutex_lock(&font_lock);
    GrFontSlot *s = lookup_font(handle);
    if (s) s->renderer = NULL;
    pthread_mutex_unlock(&font_lock);
    return s ? 0 : (int32_t)UINT32_C(0x80460002);
}

static int32_t font_get_pixel_resolution(void *lib, uint32_t *out_dpi) {
    (void)lib;
    if (!valid((uintptr_t)out_dpi, sizeof(*out_dpi))) return (int32_t)UINT32_C(0x80460001);
    const uint32_t dpi = 72u;
    memcpy(out_dpi, &dpi, sizeof(dpi));
    return 0;
}

static int32_t font_set_scale_pixel(void *handle, float w, float h) {
    pthread_mutex_lock(&font_lock);
    GrFontSlot *s = lookup_font(handle);
    if (s) {
        s->scale_w = w;
        s->scale_h = h;
        apply_char_size(s->face, w, h, s->dpi_x, s->dpi_y);
    }
    pthread_mutex_unlock(&font_lock);
    return s ? 0 : (int32_t)UINT32_C(0x80460002);
}

static int32_t font_setup_render_scale_pixel(void *handle, float w, float h) {
    pthread_mutex_lock(&font_lock);
    GrFontSlot *s = lookup_font(handle);
    if (s) {
        s->render_scale_w = w;
        s->render_scale_h = h;
    }
    pthread_mutex_unlock(&font_lock);
    return s ? 0 : (int32_t)UINT32_C(0x80460002);
}

static int32_t round_mul_16x16_to_s32(int64_t value, int64_t fixed_16_16) {
    const int64_t prod = value * fixed_16_16;
    const int64_t sign_adj = ((~value) >> 63) * -INT64_C(0x10000);
    const int64_t base = sign_adj + prod;
    int64_t tmp = base - INT64_C(0x8000);
    if (tmp < 0) {
        tmp = base + INT64_C(0x7FFF);
    }
    return (int32_t)((uint64_t)tmp >> 16);
}

static int32_t font_get_horizontal_layout(void *handle, GrFontHorizontalLayout *out) {
    if (!valid((uintptr_t)out, sizeof(*out))) return (int32_t)UINT32_C(0x80460001);
    pthread_mutex_lock(&font_lock);
    GrFontSlot *s = lookup_font(handle);
    if (!s) {
        pthread_mutex_unlock(&font_lock);
        return (int32_t)UINT32_C(0x80460002);
    }
    apply_char_size(s->face, s->scale_w, s->scale_h, s->dpi_x, s->dpi_y);
    const FT_Size_Metrics *m = &s->face->size->metrics;
    const int32_t y_min_px = round_mul_16x16_to_s32((int64_t)s->face->bbox.yMin, (int64_t)m->y_scale);
    const int32_t y_max_px = round_mul_16x16_to_s32((int64_t)s->face->bbox.yMax, (int64_t)m->y_scale);
    const GrFontHorizontalLayout layout = {
        .baselineOffset = (float)y_max_px / 64.0f,
        .lineAdvance = (float)(y_max_px - y_min_px) / 64.0f,
        .decorationExtent = 0.0f,
    };
    memcpy(out, &layout, sizeof(layout));
    pthread_mutex_unlock(&font_lock);
    return 0;
}

static void fill_metrics(FT_Face face, GrFontGlyphMetrics *out) {
    const FT_Glyph_Metrics *gm = &face->glyph->metrics;
    const GrFontGlyphMetrics m = {
        .width = (float)gm->width / 64.0f,
        .height = (float)gm->height / 64.0f,
        .Horizontal = {
            .bearingX = (float)gm->horiBearingX / 64.0f,
            .bearingY = (float)gm->horiBearingY / 64.0f,
            .advance = (float)gm->horiAdvance / 64.0f,
        },
        .Vertical = {
            .bearingX = (float)gm->vertBearingX / 64.0f,
            .bearingY = (float)gm->vertBearingY / 64.0f,
            .advance = (float)gm->vertAdvance / 64.0f,
        },
    };
    memcpy(out, &m, sizeof(m));
}

static int32_t font_get_char_glyph_metrics(void *handle, uint32_t code, GrFontGlyphMetrics *out) {
    if (!valid((uintptr_t)out, sizeof(*out))) return (int32_t)UINT32_C(0x80460001);
    pthread_mutex_lock(&font_lock);
    GrFontSlot *s = lookup_font(handle);
    if (!s) {
        pthread_mutex_unlock(&font_lock);
        return (int32_t)UINT32_C(0x80460002);
    }
    apply_char_size(s->face, s->scale_w, s->scale_h, s->dpi_x, s->dpi_y);
    if (FT_Load_Char(s->face, code, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP | FT_LOAD_VERTICAL_LAYOUT) != 0) {
        GrFontGlyphMetrics zero = {0};
        memcpy(out, &zero, sizeof(zero));
        pthread_mutex_unlock(&font_lock);
        return 0;
    }
    fill_metrics(s->face, out);
    pthread_mutex_unlock(&font_lock);
    return 0;
}

static int32_t font_get_kerning_impl(void *handle, uint32_t pre, uint32_t code,
                                     GrFontKerning *out, bool render_scale) {
    if (!valid((uintptr_t)out, sizeof(*out))) return (int32_t)UINT32_C(0x80460001);
    GrFontKerning k = {0};
    pthread_mutex_lock(&font_lock);
    GrFontSlot *s = lookup_font(handle);
    if (s) {
        const float w = render_scale ? (s->render_scale_w > 0.0f ? s->render_scale_w : s->scale_w)
                                     : s->scale_w;
        const float h = render_scale ? (s->render_scale_h > 0.0f ? s->render_scale_h : s->scale_h)
                                     : s->scale_h;
        apply_char_size(s->face, w, h, s->dpi_x, s->dpi_y);
        FT_UInt left = FT_Get_Char_Index(s->face, pre);
        FT_UInt right = FT_Get_Char_Index(s->face, code);
        if (left && right) {
            if (FT_HAS_KERNING(s->face)) {
                FT_Vector delta = {0, 0};
                if (FT_Get_Kerning(s->face, left, right, FT_KERNING_UNFITTED, &delta) == 0) {
                    k.offsetX = (float)delta.x / 64.0f;
                    k.offsetY = (float)delta.y / 64.0f;
                }
            } else {
                ensure_gpos_loaded(s);
                GposPairAdj pair = {0};
                if (s->gpos_table && s->gpos_kern_feature &&
                    gpos_get_pair_adj(s->gpos_table, s->gpos_size, s->gpos_kern_feature,
                                      left, right, &pair)) {
                    const FT_Size_Metrics *m = &s->face->size->metrics;
                    k.offsetX = (float)FT_MulFix(pair.advance_x, m->x_scale) / 64.0f;
                    k.offsetY = (float)FT_MulFix(pair.advance_y, m->y_scale) / 64.0f;
                    k.positionX = (float)FT_MulFix(pair.placement_x, m->x_scale) / 64.0f;
                    k.positionY = (float)FT_MulFix(pair.placement_y, m->y_scale) / 64.0f;
                }
            }
        }
    }
    pthread_mutex_unlock(&font_lock);
    memcpy(out, &k, sizeof(k));
    return s ? 0 : (int32_t)UINT32_C(0x80460002);
}

static int32_t font_get_kerning(void *handle, uint32_t pre, uint32_t code, GrFontKerning *out) {
    return font_get_kerning_impl(handle, pre, code, out, false);
}

static int32_t font_get_render_scaled_kerning(void *handle, uint32_t pre, uint32_t code,
                                             GrFontKerning *out) {
    return font_get_kerning_impl(handle, pre, code, out, true);
}

static void font_render_surface_init(GrFontRenderSurface *surf, void *buffer, int32_t width_byte,
                                     int32_t pixel_size_byte, int32_t width_px, int32_t height_px) {
    if (!valid((uintptr_t)surf, sizeof(*surf))) return;
    GrFontRenderSurface s = {0};
    s.buffer = buffer;
    s.widthByte = width_byte;
    s.pixelSizeByte = (int8_t)pixel_size_byte;
    s.width = width_px;
    s.height = height_px;
    s.sc_x0 = 0;
    s.sc_y0 = 0;
    s.sc_x1 = width_px > 0 ? (uint32_t)width_px : 0u;
    s.sc_y1 = height_px > 0 ? (uint32_t)height_px : 0u;
    memcpy(surf, &s, sizeof(s));
}

static int32_t font_render_char_horizontal(void *handle, uint32_t code, GrFontRenderSurface *surf_ptr,
                                           float x, float y, GrFontGlyphMetrics *metrics_ptr,
                                           GrFontRenderOutput *result_ptr) {
    static _Atomic bool logged_render;
    if (!atomic_exchange_explicit(&logged_render, true, memory_order_relaxed))
        fprintf(stderr, "[Font] font_render_char_horizontal code=%#x\n", code);
    if (!valid((uintptr_t)surf_ptr, sizeof(*surf_ptr)))
        return (int32_t)UINT32_C(0x80460001);
    GrFontRenderSurface surf;
    memcpy(&surf, surf_ptr, sizeof(surf));

    pthread_mutex_lock(&font_lock);
    GrFontSlot *s = lookup_font(handle);
    if (!s) {
        pthread_mutex_unlock(&font_lock);
        return (int32_t)UINT32_C(0x80460002);
    }
    const float rw = s->render_scale_w > 0.0f ? s->render_scale_w : s->scale_w;
    const float rh = s->render_scale_h > 0.0f ? s->render_scale_h : s->scale_h;
    apply_char_size(s->face, rw, rh, s->dpi_x, s->dpi_y);
    const float frac_x = x - floorf(x);
    const float frac_y = y - floorf(y);
    FT_Vector sub_delta = {
        .x = (FT_Pos)(int32_t)(frac_x * 64.0f),
        .y = (FT_Pos)(-(int32_t)(frac_y * 64.0f)),
    };
    FT_Set_Transform(s->face, NULL, &sub_delta);
    if (FT_Load_Char(s->face, code,
                     FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP | FT_LOAD_VERTICAL_LAYOUT | FT_LOAD_RENDER) != 0) {
        FT_Set_Transform(s->face, NULL, NULL);
        pthread_mutex_unlock(&font_lock);
        return 0;
    }
    FT_Set_Transform(s->face, NULL, NULL);
    GrFontGlyphMetrics gm = {0};
    fill_metrics(s->face, &gm);
    if (metrics_ptr && valid((uintptr_t)metrics_ptr, sizeof(*metrics_ptr)))
        memcpy(metrics_ptr, &gm, sizeof(gm));

    const FT_GlyphSlot slot = s->face->glyph;
    const FT_Bitmap *bm = &slot->bitmap;
    const int dst_x0 = (int)floorf(x) + slot->bitmap_left;
    const int dst_y0 = (int)floorf(y) - slot->bitmap_top;

    int min_x = (int)surf.sc_x0;
    int min_y = (int)surf.sc_y0;
    int max_x = surf.sc_x1 < (uint32_t)surf.width ? (int)surf.sc_x1 : surf.width;
    int max_y = surf.sc_y1 < (uint32_t)surf.height ? (int)surf.sc_y1 : surf.height;
    if (min_x < 0) min_x = 0;
    if (min_y < 0) min_y = 0;

    uint32_t upd_x = 0, upd_y = 0, upd_w = 0, upd_h = 0;
    if (surf.buffer && surf.widthByte > 0 && surf.height > 0 &&
        (surf.pixelSizeByte == 1 || surf.pixelSizeByte == 4) &&
        valid((uintptr_t)surf.buffer, (size_t)surf.widthByte * (size_t)surf.height)) {
        const int clip_x0 = dst_x0 > min_x ? dst_x0 : min_x;
        const int clip_y0 = dst_y0 > min_y ? dst_y0 : min_y;
        const int clip_x1 = (dst_x0 + (int)bm->width) < max_x ? (dst_x0 + (int)bm->width) : max_x;
        const int clip_y1 = (dst_y0 + (int)bm->rows) < max_y ? (dst_y0 + (int)bm->rows) : max_y;
        if (clip_x1 > clip_x0 && clip_y1 > clip_y0) {
            upd_x = (uint32_t)clip_x0;
            upd_y = (uint32_t)clip_y0;
            upd_w = (uint32_t)(clip_x1 - clip_x0);
            upd_h = (uint32_t)(clip_y1 - clip_y0);
            uint8_t *dst_base = (uint8_t *)surf.buffer;
            const int pitch = bm->pitch >= 0 ? bm->pitch : -bm->pitch;
            for (int py = clip_y0; py < clip_y1; ++py) {
                const int sy = py - dst_y0;
                const uint8_t *src_row = bm->buffer + (size_t)sy * (size_t)pitch;
                uint8_t *dst_row = dst_base + (size_t)py * (size_t)surf.widthByte;
                for (int px = clip_x0; px < clip_x1; ++px) {
                    const uint8_t alpha = src_row[px - dst_x0];
                    if (surf.pixelSizeByte == 1) {
                        if (alpha > dst_row[px]) dst_row[px] = alpha;
                    } else {
                        uint8_t *rgba = dst_row + (size_t)px * 4u;
                        rgba[0] = 255;
                        rgba[1] = 255;
                        rgba[2] = 255;
                        if (alpha > rgba[3]) rgba[3] = alpha;
                    }
                }
            }
        }
    }

    if (result_ptr && valid((uintptr_t)result_ptr, sizeof(*result_ptr))) {
        const float left_f = x + gm.Horizontal.bearingX;
        const float top_f = y + gm.Horizontal.bearingY;
        const float right_f = left_f + gm.width;
        const float bottom_f = top_f - gm.height;
        const int left_i = (int)floorf(left_f);
        const int top_i = (int)ceilf(top_f);
        const int right_i = (int)ceilf(right_f);
        const int bottom_i = (int)floorf(bottom_f);
        const float adv_f = x + gm.Horizontal.advance;
        const int adv_i = (int)ceilf(adv_f);
        int stride_i = adv_i;
        if (adv_f != (float)adv_i) {
            const int tmp_i = (int)((float)right_i - right_f + adv_f);
            stride_i = right_i + 1;
            if (adv_f <= right_f || stride_i < tmp_i) stride_i = tmp_i;
        }
        GrFontRenderOutput ro = {0};
        if (surf.buffer && surf.widthByte > 0 &&
            (surf.pixelSizeByte == 1 || surf.pixelSizeByte == 4)) {
            ro.SurfaceImage.address =
                (uint8_t *)surf.buffer +
                (size_t)upd_y * (size_t)surf.widthByte +
                (size_t)upd_x * (size_t)surf.pixelSizeByte;
        } else {
            ro.SurfaceImage.address = (uint8_t *)surf.buffer;
        }
        ro.SurfaceImage.widthByte = (uint32_t)surf.widthByte;
        ro.SurfaceImage.pixelSizeByte = (uint8_t)surf.pixelSizeByte;
        ro.UpdateRect.x = upd_x;
        ro.UpdateRect.y = upd_y;
        ro.UpdateRect.w = upd_w;
        ro.UpdateRect.h = upd_h;
        ro.ImageMetrics.bearingX = (float)left_i - x;
        ro.ImageMetrics.bearingY = (float)top_i - y;
        ro.ImageMetrics.advance = (float)adv_i - x;
        ro.ImageMetrics.stride = (float)stride_i - x;
        ro.ImageMetrics.width = (uint32_t)(right_i > left_i ? right_i - left_i : 0);
        ro.ImageMetrics.height = (uint32_t)(top_i > bottom_i ? top_i - bottom_i : 0);
        memcpy(result_ptr, &ro, sizeof(ro));
    }
    pthread_mutex_unlock(&font_lock);
    return 0;
}

uintptr_t gr2_font_import(const char *library, const char *nid) {
    if (strcmp(library, "libSceFontFt") == 0) {
        if (strcmp(nid, "oM+XCzVG3oM") == 0) return (uintptr_t)font_select_library_ft;
        if (strcmp(nid, "Xx974EW-QFY") == 0) return (uintptr_t)font_select_renderer_ft;
        return 0;
    }
    if (strcmp(library, "libSceFont") != 0)
        return 0;
    static const struct { const char *nid; uintptr_t address; } bindings[] = {
        {"whrS4oksXc4", (uintptr_t)font_memory_init},
        {"h6hIgxXEiEc", (uintptr_t)font_memory_term},
        {"n590hj5Oe-k", (uintptr_t)font_create_library_edition},
        {"FXP359ygujs", (uintptr_t)font_destroy_library},
        {"mz2iTY0MK4A", (uintptr_t)font_support_external},
        {"WaSFJoRWXaI", (uintptr_t)font_create_renderer_edition},
        {"exAxkyVLt0s", (uintptr_t)font_destroy_renderer},
        {"KXUpebrFk1U", (uintptr_t)font_open_memory},
        {"vzHs3C8lWJk", (uintptr_t)font_close},
        {"3OdRkSjOcog", (uintptr_t)font_bind_renderer},
        {"1QjhKxrsOB8", (uintptr_t)font_unbind_renderer},
        {"BozJej5T6fs", (uintptr_t)font_get_pixel_resolution},
        {"N1EBMeGhf7E", (uintptr_t)font_set_scale_pixel},
        {"6vGCkkQJOcI", (uintptr_t)font_setup_render_scale_pixel},
        {"imxVx8lm+KM", (uintptr_t)font_get_horizontal_layout},
        {"L97d+3OgMlE", (uintptr_t)font_get_char_glyph_metrics},
        {"sDuhHGNhHvE", (uintptr_t)font_get_kerning},
        {"ryPlnDDI3rU", (uintptr_t)font_get_render_scaled_kerning},
        {"gdUCnU0gHdI", (uintptr_t)font_render_surface_init},
        {"kAenWy1Zw5o", (uintptr_t)font_render_char_horizontal},
    };
    for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
        if (strcmp(nid, bindings[i].nid) == 0)
            return bindings[i].address;
    return 0;
}
