// SPDX-License-Identifier: GPL-2.0-or-later
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBIW_NO_STDIO
#include "stb_image_write.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Error codes ---- */
enum {
    PNG_ERR_INVALID_ADDR  = (int32_t)UINT32_C(0x80680001),
    PNG_ERR_INVALID_SIZE  = (int32_t)UINT32_C(0x80680002),
    PNG_ERR_INVALID_PARAM = (int32_t)UINT32_C(0x80680003),
    PNG_ERR_INVALID_DATA  = (int32_t)UINT32_C(0x80680010),
    PNG_ERR_DECODE_ERROR  = (int32_t)UINT32_C(0x80680012),

    JPEG_ERR_INVALID_ADDR   = (int32_t)UINT32_C(0x80650001),
    JPEG_ERR_INVALID_SIZE   = (int32_t)UINT32_C(0x80650002),
    JPEG_ERR_INVALID_PARAM  = (int32_t)UINT32_C(0x80650003),
    JPEG_ERR_INVALID_HANDLE = (int32_t)UINT32_C(0x80650004),
    JPEG_ERR_INVALID_DATA   = (int32_t)UINT32_C(0x80650010),
    JPEG_ERR_UNSUPPORT_DATA = (int32_t)UINT32_C(0x80650011),
    JPEG_ERR_DECODE_ERROR   = (int32_t)UINT32_C(0x80650012),
};

static int (*check_guest)(uintptr_t, size_t);

extern bool gr2_photo_read_pixels(void *dst, uint32_t dst_size, uint32_t expected_pitch,
                                  uint32_t expected_height,
                                  uint16_t pixel_format) __attribute__((weak));
extern bool gr2_photo_gallery_save(const uint8_t *jpeg, size_t size) __attribute__((weak));
extern void gr2_photo_gallery_drop_pending(void) __attribute__((weak));
extern void gr2_boot_log_msg(const char *msg) __attribute__((weak));

static void photo_logf(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (gr2_boot_log_msg) {
        gr2_boot_log_msg(buf);
    } else {
        fputs(buf, stderr);
    }
}

void gr2_image_codec_configure(int (*check)(uintptr_t, size_t)) {
    check_guest = check;
}

static bool valid(uintptr_t address, size_t bytes) {
    return check_guest && address && check_guest(address, bytes);
}

/* ---- PNG Decoder ---- */

typedef struct {
    uint32_t this_size;
    uint32_t attribute;
    uint32_t max_image_width;
} GrPngCreateParam;
_Static_assert(sizeof(GrPngCreateParam) == 12, "OrbisPngDecCreateParam size");

typedef struct {
    uint64_t png_mem_addr;
    uint32_t png_mem_size;
    uint32_t reserved;
} GrPngParseParam;
_Static_assert(sizeof(GrPngParseParam) == 16, "OrbisPngDecParseParam size");

typedef struct {
    uint32_t image_width;
    uint32_t image_height;
    uint16_t color_space;
    uint16_t bit_depth;
    uint32_t image_flag;
} GrPngImageInfo;
_Static_assert(sizeof(GrPngImageInfo) == 16, "OrbisPngDecImageInfo size");

typedef struct {
    uint64_t png_mem_addr;
    uint64_t image_mem_addr;
    uint32_t png_mem_size;
    uint32_t image_mem_size;
    uint16_t pixel_format;
    uint16_t alpha_value;
    uint32_t image_pitch;
} GrPngDecodeParam;
_Static_assert(sizeof(GrPngDecodeParam) == 32, "OrbisPngDecDecodeParam size");

typedef struct {
    uint64_t self;
    uint32_t max_width;
    uint32_t attribute;
} GrPngHandleInternal;

static int32_t png_query_memory_size(const GrPngCreateParam *param_ptr) {
    if (!valid((uintptr_t)param_ptr, sizeof(*param_ptr))) return PNG_ERR_INVALID_ADDR;
    GrPngCreateParam p;
    memcpy(&p, param_ptr, sizeof(p));
    if (p.this_size != sizeof(p)) return PNG_ERR_INVALID_SIZE;
    if (p.max_image_width == 0) return PNG_ERR_INVALID_PARAM;
    return 0x10000;
}

static int32_t png_create(const GrPngCreateParam *param_ptr, void *mem, uint32_t mem_size,
                          uint64_t *handle_out) {
    if (!valid((uintptr_t)param_ptr, sizeof(*param_ptr)) || !mem ||
        !valid((uintptr_t)handle_out, sizeof(*handle_out)))
        return PNG_ERR_INVALID_ADDR;
    const int32_t req = png_query_memory_size(param_ptr);
    if (req < 0) return req;
    if (mem_size < sizeof(GrPngHandleInternal) + 16u || !valid((uintptr_t)mem, mem_size))
        return PNG_ERR_INVALID_SIZE;
    GrPngCreateParam p;
    memcpy(&p, param_ptr, sizeof(p));
    const uintptr_t aligned = ((uintptr_t)mem + 15u) & ~(uintptr_t)15u;
    GrPngHandleInternal h = {(uint64_t)aligned, p.max_image_width, p.attribute};
    memcpy((void *)aligned, &h, sizeof(h));
    const uint64_t hv = (uint64_t)aligned;
    memcpy(handle_out, &hv, sizeof(hv));
    return 0;
}

static int32_t png_delete(void *handle) {
    (void)handle;
    return 0;
}

static uint16_t png_colorspace_from_comp(int comp) {
    switch (comp) {
    case 1: return 2;   /* Grayscale */
    case 2: return 18;  /* GrayscaleAlpha */
    case 3: return 3;   /* Rgb */
    default: return 19; /* Rgba */
    }
}

static int32_t png_parse_header(const GrPngParseParam *param_ptr, GrPngImageInfo *info_out) {
    if (!valid((uintptr_t)param_ptr, sizeof(*param_ptr)) ||
        !valid((uintptr_t)info_out, sizeof(*info_out)))
        return PNG_ERR_INVALID_ADDR;
    GrPngParseParam p;
    memcpy(&p, param_ptr, sizeof(p));
    if (!p.png_mem_size || !valid((uintptr_t)p.png_mem_addr, p.png_mem_size))
        return PNG_ERR_INVALID_DATA;
    int w = 0, h = 0, comp = 0;
    if (!stbi_info_from_memory((const stbi_uc *)(uintptr_t)p.png_mem_addr,
                               (int)p.png_mem_size, &w, &h, &comp))
        return PNG_ERR_INVALID_DATA;
    const GrPngImageInfo info = {
        .image_width = (uint32_t)w,
        .image_height = (uint32_t)h,
        .color_space = png_colorspace_from_comp(comp),
        .bit_depth = 8u,
        .image_flag = 0u,
    };
    memcpy(info_out, &info, sizeof(info));
    return 0;
}

static int32_t png_decode(void *handle, const GrPngDecodeParam *param_ptr,
                          GrPngImageInfo *info_out) {
    (void)handle;
    static _Atomic bool logged_png;
    if (!atomic_exchange_explicit(&logged_png, true, memory_order_relaxed))
        fprintf(stderr, "[Image] png_decode\n");
    if (!valid((uintptr_t)param_ptr, sizeof(*param_ptr))) return PNG_ERR_INVALID_ADDR;
    GrPngDecodeParam p;
    memcpy(&p, param_ptr, sizeof(p));
    if (!p.png_mem_size || !valid((uintptr_t)p.png_mem_addr, p.png_mem_size) ||
        !p.image_mem_size || !valid((uintptr_t)p.image_mem_addr, p.image_mem_size))
        return PNG_ERR_INVALID_DATA;

    int w = 0, h = 0, comp = 0;
    stbi_uc *pixels = stbi_load_from_memory((const stbi_uc *)(uintptr_t)p.png_mem_addr,
                                            (int)p.png_mem_size, &w, &h, &comp, 4);
    if (!pixels) return PNG_ERR_DECODE_ERROR;

    const uint32_t row_bytes = (uint32_t)w * 4u;
    const uint32_t pitch = p.image_pitch ? p.image_pitch : row_bytes;
    if (pitch < row_bytes || (uint64_t)pitch * (uint64_t)h > p.image_mem_size) {
        stbi_image_free(pixels);
        return PNG_ERR_INVALID_SIZE;
    }

    const bool bgr = (p.pixel_format == 1);
    const bool force_alpha = (comp == 1 || comp == 3);
    const uint8_t alpha = (uint8_t)(p.alpha_value & 0xffu);
    uint8_t *dst_base = (uint8_t *)(uintptr_t)p.image_mem_addr;
    for (int y = 0; y < h; ++y) {
        const uint8_t *src = pixels + (size_t)y * (size_t)row_bytes;
        uint8_t *dst = dst_base + (size_t)y * (size_t)pitch;
        for (int x = 0; x < w; ++x) {
            const uint8_t r = src[x * 4 + 0];
            const uint8_t g = src[x * 4 + 1];
            const uint8_t b = src[x * 4 + 2];
            const uint8_t a = force_alpha ? alpha : src[x * 4 + 3];
            dst[x * 4 + 0] = bgr ? b : r;
            dst[x * 4 + 1] = g;
            dst[x * 4 + 2] = bgr ? r : b;
            dst[x * 4 + 3] = a;
        }
    }
    stbi_image_free(pixels);

    if (info_out && valid((uintptr_t)info_out, sizeof(*info_out))) {
        const GrPngImageInfo info = {
            .image_width = (uint32_t)w,
            .image_height = (uint32_t)h,
            .color_space = png_colorspace_from_comp(comp),
            .bit_depth = 8u,
            .image_flag = 0u,
        };
        memcpy(info_out, &info, sizeof(info));
    }
    return 0;
}

/* ---- JPEG Decoder ---- */

#define JPEG_DEC_MAX_SCAN (16u * 1024u * 1024u)

typedef struct {
    uint64_t handle;
    uint32_t handle_size;
    uint32_t max_width;
    uint32_t reserved;
    uint32_t _pad;
} GrJpegDecHandleInternal;
_Static_assert(sizeof(GrJpegDecHandleInternal) == 0x18, "OrbisJpegDecHandleInternal layout");

typedef struct {
    uint32_t size;
    uint32_t attr;
    uint32_t max_width;
} GrJpegDecCreateParam;
_Static_assert(sizeof(GrJpegDecCreateParam) == 0x0c, "OrbisJpegDecCreateParam layout");

typedef struct {
    uint64_t jpeg_addr;
    uint32_t jpeg_size;
    uint16_t unk3;
    uint16_t unk4;
} GrJpegDecParseParam;
_Static_assert(sizeof(GrJpegDecParseParam) == 0x10, "OrbisJpegDecParseParam layout");

typedef struct {
    uint32_t img_width;
    uint32_t img_height;
    uint16_t color_space;
    uint16_t sampling_type;
    uint32_t num_components;
    uint32_t output_format;
    uint32_t coef_buffer_size;
    uint32_t reserved;
    uint32_t out_img_width;
    uint32_t out_img_height;
} GrJpegDecImageInfo;
_Static_assert(sizeof(GrJpegDecImageInfo) == 0x24, "OrbisJpegDecImageInfo layout");

typedef struct {
    uint64_t jpeg_addr;
    uint64_t image_addr;
    uint64_t coef_addr;
    uint32_t jpeg_size;
    uint32_t image_size;
    uint32_t coef_size;
    uint16_t output_mode;
    uint16_t color_space;
    uint16_t down_scale;
    uint16_t alpha_value;
    uint32_t image_pitch;
} GrJpegDecDecodeParam;
_Static_assert(sizeof(GrJpegDecDecodeParam) == 0x30, "OrbisJpegDecDecodeParam layout");

static size_t jpeg_find_size(const uint8_t *jpeg, size_t max_scan) {
    if (!valid((uintptr_t)jpeg, 2u) || jpeg[0] != 0xFFu || jpeg[1] != 0xD8u) {
        return 0;
    }
    for (size_t i = 2; i + 1 < max_scan; ++i) {
        if (!valid((uintptr_t)(jpeg + i), 2u)) {
            return 0;
        }
        if (jpeg[i] == 0xFFu && jpeg[i + 1] == 0xD9u) {
            return i + 2;
        }
    }
    return 0;
}

static void jpeg_fill_image_info(GrJpegDecImageInfo *info, uint32_t width, uint32_t height,
                                 int components) {
    if (!info) return;
    memset(info, 0, sizeof(*info));
    info->img_width = width;
    info->img_height = height;
    info->out_img_width = width;
    info->out_img_height = height;
    if (components == 1) {
        info->color_space = 2u;   /* GRAYSCALE */
        info->sampling_type = 0u; /* 4:4:4 */
        info->num_components = 1u;
    } else {
        info->color_space = 1u;   /* YCBCR */
        info->sampling_type = 2u; /* 4:2:0 */
        info->num_components = 3u;
    }
    info->output_format = 0u;
    info->coef_buffer_size = 0u;
    info->reserved = 0u;
}

static int32_t jpeg_dec_query_memory_size(const GrJpegDecCreateParam *param_ptr) {
    if (param_ptr && !valid((uintptr_t)param_ptr, sizeof(*param_ptr))) {
        photo_logf("[Image] jpeg_dec_query_memory_size INVALID_ADDR\n");
        return JPEG_ERR_INVALID_ADDR;
    }
    return 0x800;
}

static int32_t jpeg_dec_create(const GrJpegDecCreateParam *param_ptr, void *mem,
                               uint32_t mem_size, uint64_t *handle_out) {
    if (!valid((uintptr_t)param_ptr, sizeof(*param_ptr)) || !mem ||
        !valid((uintptr_t)handle_out, sizeof(*handle_out))) {
        photo_logf("[Image] jpeg_dec_create INVALID_ADDR\n");
        return JPEG_ERR_INVALID_ADDR;
    }
    GrJpegDecCreateParam p;
    memcpy(&p, param_ptr, sizeof(p));
    const uintptr_t base = (uintptr_t)mem;
    const uintptr_t aligned = (base + 15u) & ~(uintptr_t)15u;
    const size_t offset = (size_t)(aligned - base);
    if (mem_size < offset + sizeof(GrJpegDecHandleInternal) || !valid(base, mem_size)) {
        photo_logf("[Image] jpeg_dec_create INVALID_SIZE mem_size=%u\n", mem_size);
        return JPEG_ERR_INVALID_SIZE;
    }
    const GrJpegDecHandleInternal h = {
        .handle = (uint64_t)aligned,
        .handle_size = (uint32_t)sizeof(GrJpegDecHandleInternal),
        .max_width = p.max_width,
        .reserved = 0u,
        ._pad = 0u,
    };
    memcpy((void *)aligned, &h, sizeof(h));
    const uint64_t hv = (uint64_t)aligned;
    memcpy(handle_out, &hv, sizeof(hv));
    return 0;
}

static int32_t jpeg_dec_delete(uint64_t handle) {
    return handle ? 0 : JPEG_ERR_INVALID_HANDLE;
}

static int32_t jpeg_dec_parse_header(const GrJpegDecParseParam *param_ptr,
                                     GrJpegDecImageInfo *info_out) {
    if (!valid((uintptr_t)param_ptr, sizeof(*param_ptr)) ||
        !valid((uintptr_t)info_out, sizeof(*info_out))) {
        photo_logf("[Image] jpeg_dec_parse_header INVALID_ADDR\n");
        return JPEG_ERR_INVALID_ADDR;
    }
    GrJpegDecParseParam p;
    memcpy(&p, param_ptr, sizeof(p));
    if (!p.jpeg_addr || !valid((uintptr_t)p.jpeg_addr, 2u)) {
        photo_logf("[Image] jpeg_dec_parse_header INVALID_DATA addr=0x%llx\n",
                   (unsigned long long)p.jpeg_addr);
        return JPEG_ERR_INVALID_DATA;
    }
    const uint8_t *jpeg = (const uint8_t *)(uintptr_t)p.jpeg_addr;
    size_t size = p.jpeg_size;
    if (size == 0u || size > JPEG_DEC_MAX_SCAN || !valid((uintptr_t)p.jpeg_addr, size)) {
        size = jpeg_find_size(jpeg, JPEG_DEC_MAX_SCAN);
    }
    int w = 0, h = 0, comp = 0;
    if (size == 0u || !valid((uintptr_t)p.jpeg_addr, size) ||
        !stbi_info_from_memory((const stbi_uc *)jpeg, (int)size, &w, &h, &comp)) {
        photo_logf("[Image] jpeg_dec_parse_header stbi_info failed req_sz=%u resolved=%zu\n",
                   p.jpeg_size, size);
        return JPEG_ERR_INVALID_DATA;
    }

    GrJpegDecImageInfo info;
    jpeg_fill_image_info(&info, (uint32_t)w, (uint32_t)h, comp);
    memcpy(info_out, &info, sizeof(info));
    return 0;
}

static int32_t jpeg_dec_decode(uint64_t handle, const GrJpegDecDecodeParam *param_ptr,
                               GrJpegDecImageInfo *info_out) {
    static _Atomic bool logged_jdec;
    if (!handle || !valid((uintptr_t)param_ptr, sizeof(*param_ptr))) {
        photo_logf("[Image] jpeg_dec_decode INVALID_PARAM/ADDR handle=0x%llx\n",
                   (unsigned long long)handle);
        return handle ? JPEG_ERR_INVALID_ADDR : JPEG_ERR_INVALID_HANDLE;
    }
    GrJpegDecDecodeParam p;
    memcpy(&p, param_ptr, sizeof(p));
    if (!p.jpeg_addr || !p.image_addr || !valid((uintptr_t)p.jpeg_addr, 2u)) {
        photo_logf("[Image] jpeg_dec_decode INVALID_DATA jpeg=0x%llx img=0x%llx\n",
                   (unsigned long long)p.jpeg_addr, (unsigned long long)p.image_addr);
        return JPEG_ERR_INVALID_DATA;
    }
    const uint8_t *jpeg = (const uint8_t *)(uintptr_t)p.jpeg_addr;
    size_t size = p.jpeg_size;
    if (size == 0u || size > JPEG_DEC_MAX_SCAN || !valid((uintptr_t)p.jpeg_addr, size)) {
        size = jpeg_find_size(jpeg, JPEG_DEC_MAX_SCAN);
    }

    int w = 0, h = 0, comp = 0;
    stbi_uc *pixels = (size == 0u || !valid((uintptr_t)p.jpeg_addr, size))
                          ? NULL
                          : stbi_load_from_memory((const stbi_uc *)jpeg, (int)size, &w, &h, &comp, 4);
    if (!pixels) {
        photo_logf("[Image] jpeg_dec_decode stbi_load failed req_sz=%u resolved=%zu\n",
                   p.jpeg_size, size);
        return JPEG_ERR_DECODE_ERROR;
    }

    const uint32_t row_size = (uint32_t)w * 4u;
    uint32_t pitch = p.image_pitch;
    if (pitch < row_size || pitch > row_size + 0x10000u || (pitch % 4u) != 0u) {
        pitch = row_size;
    }
    const uint32_t out_h = (uint32_t)h;
    const uint64_t required_bytes = (uint64_t)out_h * (uint64_t)pitch;
    if (w <= 0 || h <= 0 || pitch < row_size ||
        (p.image_size > 0u && required_bytes > (uint64_t)p.image_size) ||
        required_bytes > (uint64_t)SIZE_MAX ||
        !valid((uintptr_t)p.image_addr, (size_t)required_bytes)) {
        stbi_image_free(pixels);
        photo_logf("[Image] jpeg_dec_decode INVALID_SIZE w=%d h=%d pitch=%u req=%llu img_sz=%u\n",
                   w, h, pitch, (unsigned long long)required_bytes, p.image_size);
        return JPEG_ERR_INVALID_SIZE;
    }

    uint8_t alpha = (uint8_t)(p.alpha_value <= 0xFFu ? p.alpha_value : (p.alpha_value >> 8));
    if (alpha == 0u) {
        alpha = 0xFFu;
    }
    uint8_t *dst_base = (uint8_t *)(uintptr_t)p.image_addr;
    for (uint32_t y = 0; y < out_h; ++y) {
        uint8_t *dst = dst_base + (size_t)y * (size_t)pitch;
        memcpy(dst, pixels + (size_t)y * (size_t)row_size, row_size);
        if (alpha != 0xFFu) {
            for (uint32_t x = 0; x < (uint32_t)w; ++x) {
                dst[x * 4u + 3u] = alpha;
            }
        }
    }
    stbi_image_free(pixels);

    if (info_out && valid((uintptr_t)info_out, sizeof(*info_out))) {
        GrJpegDecImageInfo info;
        jpeg_fill_image_info(&info, (uint32_t)w, (uint32_t)h, comp);
        memcpy(info_out, &info, sizeof(info));
    }
    if (!atomic_exchange_explicit(&logged_jdec, true, memory_order_relaxed)) {
        photo_logf("[Image] jpeg_dec_decode ok %dx%d pitch=%u (req=%u) alpha=0x%02x sz=%zu\n",
                   w, h, pitch, p.image_pitch, alpha, size);
    }
    return 0;
}

/* ---- JPEG Encoder ---- */

typedef struct {
    uint64_t handle;
    uint32_t handle_size;
} GrJpegEncHandleInternal;

typedef struct {
    uint32_t size;
    uint32_t attr;
} GrJpegEncCreateParam;
_Static_assert(sizeof(GrJpegEncCreateParam) == 0x08, "OrbisJpegEncCreateParam layout");

typedef struct {
    uint64_t image;
    uint64_t jpeg;
    uint32_t image_size;
    uint32_t jpeg_size;
    uint32_t image_width;
    uint32_t image_height;
    uint32_t image_pitch;
    uint16_t pixel_format;
    uint16_t encode_mode;
    uint16_t color_space;
    uint8_t sampling_type;
    uint8_t compression_ratio;
    int32_t restart_interval;
} GrJpegEncEncodeParam;
_Static_assert(sizeof(GrJpegEncEncodeParam) == 0x30, "OrbisJpegEncEncodeParam layout");

typedef struct {
    uint32_t size;
    uint32_t height;
} GrJpegEncOutputInfo;
_Static_assert(sizeof(GrJpegEncOutputInfo) == 0x08, "OrbisJpegEncOutputInfo layout");

typedef struct {
    uint8_t *dst;
    uint32_t capacity;
    uint32_t written;
    bool overflow;
} JpegEncSink;

static void jpeg_enc_write_cb(void *context, void *data, int size) {
    JpegEncSink *s = context;
    if (size <= 0 || s->overflow) return;
    const uint32_t len = (uint32_t)size;
    if (len > s->capacity - s->written) {
        s->overflow = true;
        return;
    }
    memcpy(s->dst + s->written, data, len);
    s->written += len;
}

static int32_t jpeg_enc_query_memory_size(const GrJpegEncCreateParam *param_ptr) {
    if (!valid((uintptr_t)param_ptr, sizeof(*param_ptr))) return JPEG_ERR_INVALID_ADDR;
    GrJpegEncCreateParam p;
    memcpy(&p, param_ptr, sizeof(p));
    if (p.size != sizeof(p)) return JPEG_ERR_INVALID_SIZE;
    return 0x800;
}

static int32_t jpeg_enc_create(const GrJpegEncCreateParam *param_ptr, void *mem,
                               uint32_t mem_size, uint64_t *handle_out) {
    if (!valid((uintptr_t)param_ptr, sizeof(*param_ptr)) || !mem ||
        !valid((uintptr_t)handle_out, sizeof(*handle_out))) {
        photo_logf("[Image] jpeg_enc_create INVALID_ADDR\n");
        return JPEG_ERR_INVALID_ADDR;
    }
    const int32_t req = jpeg_enc_query_memory_size(param_ptr);
    if (req < 0) {
        photo_logf("[Image] jpeg_enc_create query failed=%d\n", req);
        return req;
    }
    if (mem_size < (uint32_t)req || !valid((uintptr_t)mem, mem_size)) {
        photo_logf("[Image] jpeg_enc_create INVALID_SIZE mem_size=%u req=%d\n", mem_size, req);
        return JPEG_ERR_INVALID_SIZE;
    }
    const uintptr_t aligned = ((uintptr_t)mem + 0x1fu) & ~(uintptr_t)0x1fu;
    const GrJpegEncHandleInternal h = {(uint64_t)aligned, sizeof(GrJpegEncHandleInternal)};
    memcpy((void *)aligned, &h, sizeof(h));
    const uint64_t hv = (uint64_t)aligned;
    memcpy(handle_out, &hv, sizeof(hv));
    photo_logf("[Image] jpeg_enc_create ok handle=0x%llx mem_size=%u\n",
               (unsigned long long)hv, mem_size);
    return 0;
}

static int32_t jpeg_enc_delete(uint64_t handle) {
    (void)handle;
    return 0;
}

static int32_t jpeg_enc_encode(uint64_t handle, const GrJpegEncEncodeParam *param_ptr,
                               GrJpegEncOutputInfo *out_ptr) {
    (void)handle;
    if (!valid((uintptr_t)param_ptr, sizeof(*param_ptr)) ||
        (out_ptr && !valid((uintptr_t)out_ptr, sizeof(*out_ptr)))) {
        photo_logf("[Image] jpeg_enc_encode INVALID_ADDR param=%p out=%p\n", param_ptr, out_ptr);
        return JPEG_ERR_INVALID_ADDR;
    }
    GrJpegEncEncodeParam p;
    memcpy(&p, param_ptr, sizeof(p));
    const bool is_photo = (p.image_width == 1024u && p.image_height == 1024u);
    if (!p.image_width || !p.image_height || !p.jpeg_size ||
        !valid((uintptr_t)p.jpeg, p.jpeg_size)) {
        photo_logf("[Image] jpeg_enc_encode INVALID_PARAM %ux%u jpeg_sz=%u\n",
                   p.image_width, p.image_height, p.jpeg_size);
        return JPEG_ERR_INVALID_PARAM;
    }

    const int out_comp = (p.pixel_format == 11u) ? 1 : 3;
    const uint32_t src_bpp = (p.pixel_format == 11u) ? 1u : (p.pixel_format == 10u ? 2u : 4u);
    const uint32_t pitch = p.image_pitch ? p.image_pitch : p.image_width * src_bpp;
    const bool img_valid = (p.image_size > 0u && valid((uintptr_t)p.image, p.image_size) &&
                            (uint64_t)pitch * (uint64_t)p.image_height <= p.image_size);

    uint8_t *photo_rgba = NULL;
    bool read_ok = false;
    if (is_photo && gr2_photo_read_pixels) {
        const size_t rgba_bytes = 1024u * 1024u * 4u;
        photo_rgba = malloc(rgba_bytes);
        if (photo_rgba) {
            read_ok = gr2_photo_read_pixels(photo_rgba, (uint32_t)rgba_bytes, 1024u * 4u, 1024u, 0u);
        }
    }

    if (!read_ok && !img_valid) {
        free(photo_rgba);
        photo_logf("[Image] jpeg_enc_encode missing valid source %ux%u fmt=%u pitch=%u img_sz=%u photo=%d\n",
                   p.image_width, p.image_height, p.pixel_format, pitch, p.image_size, is_photo ? 1 : 0);
        return (p.image_size && valid((uintptr_t)p.image, p.image_size)) ? JPEG_ERR_INVALID_SIZE
                                                                          : JPEG_ERR_INVALID_PARAM;
    }

    uint8_t *packed = malloc((size_t)p.image_width * (size_t)p.image_height * (size_t)out_comp);
    if (!packed) {
        free(photo_rgba);
        return JPEG_ERR_DECODE_ERROR;
    }

    if (read_ok && photo_rgba) {
        for (uint32_t y = 0; y < p.image_height; ++y) {
            const uint8_t *src = photo_rgba + (size_t)y * (1024u * 4u);
            uint8_t *dst = packed + (size_t)y * (size_t)p.image_width * (size_t)out_comp;
            if (out_comp == 1) {
                for (uint32_t x = 0; x < p.image_width; ++x) {
                    dst[x] = (uint8_t)((src[x * 4 + 0] * 77u + src[x * 4 + 1] * 150u +
                                        src[x * 4 + 2] * 29u) >> 8);
                }
            } else {
                for (uint32_t x = 0; x < p.image_width; ++x) {
                    dst[x * 3 + 0] = src[x * 4 + 0];
                    dst[x * 3 + 1] = src[x * 4 + 1];
                    dst[x * 3 + 2] = src[x * 4 + 2];
                }
            }
        }
        if (img_valid && (p.pixel_format == 0u || p.pixel_format == 1u)) {
            uint8_t *guest_dst = (uint8_t *)(uintptr_t)p.image;
            const bool swap_rb = (p.pixel_format == 1u);
            for (uint32_t y = 0; y < p.image_height; ++y) {
                const uint8_t *src = photo_rgba + (size_t)y * (1024u * 4u);
                uint8_t *gdst = guest_dst + (size_t)y * (size_t)pitch;
                if (!swap_rb) {
                    memcpy(gdst, src, 1024u * 4u);
                } else {
                    for (uint32_t x = 0; x < p.image_width; ++x) {
                        gdst[x * 4 + 0] = src[x * 4 + 2];
                        gdst[x * 4 + 1] = src[x * 4 + 1];
                        gdst[x * 4 + 2] = src[x * 4 + 0];
                        gdst[x * 4 + 3] = src[x * 4 + 3];
                    }
                }
            }
        }
        free(photo_rgba);
        photo_rgba = NULL;
    } else {
        free(photo_rgba);
        photo_rgba = NULL;
        const uint8_t *src_base = (const uint8_t *)(uintptr_t)p.image;
        const bool bgr = (p.pixel_format == 1u);
        const bool yuyv = (p.pixel_format == 10u);
        for (uint32_t y = 0; y < p.image_height; ++y) {
            const uint8_t *src = src_base + (size_t)y * (size_t)pitch;
            uint8_t *dst = packed + (size_t)y * (size_t)p.image_width * (size_t)out_comp;
            if (out_comp == 1) {
                memcpy(dst, src, p.image_width);
            } else if (yuyv) {
                for (uint32_t x = 0; x + 1 < p.image_width; x += 2) {
                    const int y0 = (int)src[x * 2 + 0] - 16;
                    const int u = (int)src[x * 2 + 1] - 128;
                    const int y1 = (int)src[x * 2 + 2] - 16;
                    const int v = (int)src[x * 2 + 3] - 128;
                    const int c0 = 298 * (y0 < 0 ? 0 : y0);
                    const int c1 = 298 * (y1 < 0 ? 0 : y1);
                    int r0 = (c0 + 409 * v + 128) >> 8;
                    int g0 = (c0 - 100 * u - 208 * v + 128) >> 8;
                    int b0 = (c0 + 516 * u + 128) >> 8;
                    int r1 = (c1 + 409 * v + 128) >> 8;
                    int g1 = (c1 - 100 * u - 208 * v + 128) >> 8;
                    int b1 = (c1 + 516 * u + 128) >> 8;
                    dst[x * 3 + 0] = (uint8_t)(r0 < 0 ? 0 : (r0 > 255 ? 255 : r0));
                    dst[x * 3 + 1] = (uint8_t)(g0 < 0 ? 0 : (g0 > 255 ? 255 : g0));
                    dst[x * 3 + 2] = (uint8_t)(b0 < 0 ? 0 : (b0 > 255 ? 255 : b0));
                    dst[(x + 1) * 3 + 0] = (uint8_t)(r1 < 0 ? 0 : (r1 > 255 ? 255 : r1));
                    dst[(x + 1) * 3 + 1] = (uint8_t)(g1 < 0 ? 0 : (g1 > 255 ? 255 : g1));
                    dst[(x + 1) * 3 + 2] = (uint8_t)(b1 < 0 ? 0 : (b1 > 255 ? 255 : b1));
                }
                if (p.image_width & 1u) {
                    const uint32_t x = p.image_width - 1u;
                    const uint8_t luma = src[x * 2];
                    dst[x * 3 + 0] = luma;
                    dst[x * 3 + 1] = luma;
                    dst[x * 3 + 2] = luma;
                }
            } else {
                for (uint32_t x = 0; x < p.image_width; ++x) {
                    dst[x * 3 + 0] = bgr ? src[x * 4 + 2] : src[x * 4 + 0];
                    dst[x * 3 + 1] = src[x * 4 + 1];
                    dst[x * 3 + 2] = bgr ? src[x * 4 + 0] : src[x * 4 + 2];
                }
            }
        }
    }

    int quality = (p.compression_ratio >= 1u && p.compression_ratio <= 100u)
                      ? (int)p.compression_ratio
                      : 75;

    JpegEncSink sink = {(uint8_t *)(uintptr_t)p.jpeg, p.jpeg_size, 0u, false};
    int ok = stbi_write_jpg_to_func(jpeg_enc_write_cb, &sink,
                                    (int)p.image_width, (int)p.image_height,
                                    out_comp, packed, quality);
    if ((!ok || sink.overflow) && quality > 35) {
        sink.written = 0u;
        sink.overflow = false;
        ok = stbi_write_jpg_to_func(jpeg_enc_write_cb, &sink,
                                    (int)p.image_width, (int)p.image_height,
                                    out_comp, packed, 35);
    }
    free(packed);
    if (!ok || sink.overflow || sink.written == 0u) {
        photo_logf("[Image] jpeg_enc_encode failed ok=%d ovf=%d written=%u cap=%u\n",
                   ok, sink.overflow ? 1 : 0, sink.written, p.jpeg_size);
        return JPEG_ERR_DECODE_ERROR;
    }

    if (out_ptr) {
        const GrJpegEncOutputInfo out = {sink.written, p.image_height};
        memcpy(out_ptr, &out, sizeof(out));
    }

    if (is_photo) {
        int saved = 0;
        if (!read_ok && sink.written < 4096u) {
            if (gr2_photo_gallery_drop_pending) gr2_photo_gallery_drop_pending();
        } else if (gr2_photo_gallery_save) {
            saved = gr2_photo_gallery_save((const uint8_t *)(uintptr_t)p.jpeg, sink.written) ? 1 : 0;
        }
        photo_logf("[Image] photo encode %ux%u fmt=%u pitch=%u img_valid=%d read_ok=%d jpeg=%u saved=%d\n",
                   p.image_width, p.image_height, p.pixel_format, pitch,
                   img_valid ? 1 : 0, read_ok ? 1 : 0, sink.written, saved);
    }

    /* Firmware returns encoded JPEG size; GR2 treats <= 0 as failed photo encode. */
    return (int32_t)sink.written;
}

uintptr_t gr2_image_codec_import(const char *library, const char *nid) {
    if (strcmp(library, "libScePngDec") == 0) {
        static const struct { const char *nid; uintptr_t address; } bindings[] = {
            {"-6srIGbLTIU", (uintptr_t)png_query_memory_size},
            {"m0uW+8pFyaw", (uintptr_t)png_create},
            {"QbD+eENEwo8", (uintptr_t)png_delete},
            {"U6h4e5JRPaQ", (uintptr_t)png_parse_header},
            {"WC216DD3El4", (uintptr_t)png_decode},
        };
        for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
            if (strcmp(nid, bindings[i].nid) == 0) return bindings[i].address;
    } else if (strcmp(library, "libSceJpegDec") == 0) {
        static const struct { const char *nid; uintptr_t address; } bindings[] = {
            {"uNAUmANZMEw", (uintptr_t)jpeg_dec_query_memory_size},
            {"JPh3Zgg0Zwc", (uintptr_t)jpeg_dec_create},
            {"Hwh11+m5KoI", (uintptr_t)jpeg_dec_delete},
            {"LSinoSQH790", (uintptr_t)jpeg_dec_parse_header},
            {"1kzQRoWEgSA", (uintptr_t)jpeg_dec_decode},
        };
        for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
            if (strcmp(nid, bindings[i].nid) == 0) return bindings[i].address;
    } else if (strcmp(library, "libSceJpegEnc") == 0) {
        static const struct { const char *nid; uintptr_t address; } bindings[] = {
            {"o6ZgXfFdWXQ", (uintptr_t)jpeg_enc_query_memory_size},
            {"K+rocojkr-I", (uintptr_t)jpeg_enc_create},
            {"j1LyMdaM+C0", (uintptr_t)jpeg_enc_delete},
            {"QbrU0cUghEM", (uintptr_t)jpeg_enc_encode},
        };
        for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
            if (strcmp(nid, bindings[i].nid) == 0) return bindings[i].address;
    }
    return 0;
}
