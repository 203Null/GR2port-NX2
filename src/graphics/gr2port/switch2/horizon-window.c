// SPDX-License-Identifier: GPL-2.0-or-later
#include <stdatomic.h>
#include <string.h>
#include <switch.h>
#include <switch/crypto/sha256.h>
#include "horizon-window.h"

static atomic_bool g_vrr_requested = true;
static atomic_uint g_output_w = 1920;
static atomic_uint g_output_h = 1080;
static atomic_bool g_output_dirty = false;

static void configure_native_1080p(NWindow *nw) {
    static bool configured = false;
    if (nw != NULL && !configured) {
        const uint32_t w = atomic_load_explicit(&g_output_w, memory_order_relaxed);
        const uint32_t h = atomic_load_explicit(&g_output_h, memory_order_relaxed);
        nwindowSetDimensions(nw, w, h);
        nwindowSetCrop(nw, 0, 0, (s32)w, (s32)h);
#ifdef __SWITCH2__
        nwindowSetFrameRates(nw, 0, 0, atomic_load_explicit(&g_vrr_requested, memory_order_relaxed));
#endif
        configured = true;
    }
}

void gr2_horizon_set_output_size(uint32_t width, uint32_t height) {
    if (!((width == 1280u && height == 720u) || (width == 1920u && height == 1080u) ||
          (width == 2560u && height == 1440u) || (width == 3840u && height == 2160u))) {
        width = 1920u;
        height = 1080u;
    }
    const uint32_t prev_w = atomic_load_explicit(&g_output_w, memory_order_relaxed);
    const uint32_t prev_h = atomic_load_explicit(&g_output_h, memory_order_relaxed);
    if (prev_w == width && prev_h == height) return;
    atomic_store_explicit(&g_output_w, width, memory_order_relaxed);
    atomic_store_explicit(&g_output_h, height, memory_order_relaxed);
    atomic_store_explicit(&g_output_dirty, true, memory_order_release);
}

void gr2_horizon_get_output_size(uint32_t *width, uint32_t *height) {
    if (width) *width = atomic_load_explicit(&g_output_w, memory_order_relaxed);
    if (height) *height = atomic_load_explicit(&g_output_h, memory_order_relaxed);
}

bool gr2_horizon_output_resize_pending(void) {
    return atomic_load_explicit(&g_output_dirty, memory_order_acquire);
}

void gr2_horizon_apply_output_resize(void) {
    atomic_store_explicit(&g_output_dirty, false, memory_order_release);
    NWindow *nw = nwindowGetDefault();
    if (nw != NULL) {
        const uint32_t w = atomic_load_explicit(&g_output_w, memory_order_relaxed);
        const uint32_t h = atomic_load_explicit(&g_output_h, memory_order_relaxed);
        nwindowSetDimensions(nw, w, h);
        nwindowSetCrop(nw, 0, 0, (s32)w, (s32)h);
    }
}

void gr2_horizon_set_vrr(bool enable) {
    atomic_store_explicit(&g_vrr_requested, enable, memory_order_relaxed);
#ifdef __SWITCH2__
    NWindow *nw = nwindowGetDefault();
    if (nw != NULL) {
        if (enable) {
            nwindowSetFrameRates(nw, 0, 0, true);
        } else {
            nwindowSetFrameRates(nw, 60, 60, false);
        }
    }
#endif
}

bool gr2_horizon_vrr_requested(void) {
    return atomic_load_explicit(&g_vrr_requested, memory_order_relaxed);
}

bool gr2_horizon_query_display(uint32_t *out_hz, bool *out_vrr) {
    uint32_t hz = 60;
    bool vrr = false;
    bool ok = false;
#ifdef __SWITCH2__
    NWindow *nw = nwindowGetDefault();
    Vi2Display *disp = NULL;
    if (nw != NULL && R_SUCCEEDED(nwindowGetVi2Display(nw, &disp)) && disp != NULL) {
        u32 q_hz = 60;
        bool q_vrr = false;
        const Result rc = vi2QueryDisplayRefreshRate(disp, &q_hz, &q_vrr);
        if (R_SUCCEEDED(rc)) {
            hz = q_hz;
            vrr = q_vrr;
            ok = true;
        } else if (rc == 0x1472) {
            vrr = q_vrr;
        }
    }
#endif
    if (out_hz) *out_hz = hz;
    if (out_vrr) *out_vrr = vrr;
    return ok;
}

bool gr2_horizon_get_shared_font(int font_type, const void **out_data, size_t *out_size) {
    if (out_data) *out_data = NULL;
    if (out_size) *out_size = 0;
#ifdef __SWITCH__
    static bool pl_ready = false;
    static bool pl_tried = false;
    if (!pl_tried) {
        pl_tried = true;
        pl_ready = R_SUCCEEDED(plInitialize(PlServiceType_User));
    }
    if (!pl_ready || font_type < 0 || font_type >= PlSharedFontType_Total) {
        return false;
    }
    PlFontData font;
    memset(&font, 0, sizeof(font));
    if (R_SUCCEEDED(plGetSharedFontByType(&font, (PlSharedFontType)font_type)) &&
        font.address != NULL && font.size > 0) {
        if (out_data) *out_data = font.address;
        if (out_size) *out_size = font.size;
        return true;
    }
#else
    (void)font_type;
#endif
    return false;
}

void *gr2_horizon_window(void) {
    NWindow *nw = nwindowGetDefault();
    configure_native_1080p(nw);
    return nw;
}

void gr2_horizon_size(uint32_t *width, uint32_t *height) {
    NWindow *nw = nwindowGetDefault();
    configure_native_1080p(nw);
    if (atomic_load_explicit(&g_output_dirty, memory_order_acquire)) {
        *width = atomic_load_explicit(&g_output_w, memory_order_relaxed);
        *height = atomic_load_explicit(&g_output_h, memory_order_relaxed);
        return;
    }
    if (R_FAILED(nwindowGetDimensions(nw, width, height)) || !*width || !*height) {
        *width = atomic_load_explicit(&g_output_w, memory_order_relaxed);
        *height = atomic_load_explicit(&g_output_h, memory_order_relaxed);
    }
}

uint64_t gr2_horizon_memory_bytes(void) {
    uint64_t bytes = 0;
    if (R_FAILED(svcGetInfo(&bytes, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0))) return 0;
    return bytes;
}

uint64_t gr2_horizon_used_memory_bytes(void) {
    uint64_t bytes = 0;
    if (R_FAILED(svcGetInfo(&bytes, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0))) return 0;
    return bytes;
}

void gr2_horizon_sha256(void *digest, const void *input, size_t size) {
    sha256CalculateHash(digest, input, size);
}

void gr2_horizon_preview(void) {
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    const uint64_t start = armGetSystemTick();
    while (appletMainLoop() && armTicksToNs(armGetSystemTick() - start) < 1500000000) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        svcSleepThread(16000000);
    }
}
