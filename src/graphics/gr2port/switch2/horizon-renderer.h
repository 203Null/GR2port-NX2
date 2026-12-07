// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdio.h>
#include "frame-hook.h"

#ifdef __cplusplus
extern "C" {
#endif

// True when the renderer and pipelines are ready. The caller owns the report stream.
bool gr2_renderer_open(FILE *log);
void gr2_renderer_set_scene_drawing_enabled(bool enabled);
// Reports the current Horizon native-window pixel size.
void gr2_renderer_size(uint32_t *width, uint32_t *height);
// Bind the original game capture after opening the renderer and before creating draw threads.
int gr2_renderer_attach(uintptr_t image, Gr2GuestReadable readable, void *context);
// Call once the guest stops publishing frames, before returning to the USB loader.
void gr2_renderer_close(void);
// Live Switch 2 upscaler controls (thread-safe; takes effect on the next frame).
void gr2_renderer_cycle_upscaler(void);
bool gr2_renderer_set_upscaler(const char *mode, const char *quality);
size_t gr2_renderer_get_upscaler(char *dst, size_t cap);

#ifndef GR2_SETTINGS_MENU_SNAP_DEFINED
#define GR2_SETTINGS_MENU_SNAP_DEFINED
typedef struct Gr2SettingsMenuRow {
    char label[40];
    char value[48];
    char badge[16];
    char desc[128];
    uint8_t dirty;
    uint8_t is_action;
    uint8_t is_section;
    uint8_t restart_req;
    uint8_t is_profile_bar;
    uint8_t disabled;
} Gr2SettingsMenuRow;

typedef struct Gr2SettingsMenuSnap {
    bool open;
    bool ab_swapped;
    bool has_changes;
    bool restart_required;
    int32_t active_tab;
    int32_t edit_profile;
    bool profile_dirty[3];
    int32_t selected;
    int32_t action_col;
    int32_t count;
    int32_t power_state;
    uint32_t battery_pct;
    uint32_t cpu_cur_mhz;
    uint32_t gpu_cur_mhz;
    Gr2SettingsMenuRow rows[20];
} Gr2SettingsMenuSnap;
#endif

void gr2_settings_menu_toggle(void);
bool gr2_settings_menu_is_open(void);
void gr2_settings_menu_feed_pad(uint64_t raw_held, int32_t lx, int32_t ly, bool ab_swapped);
bool gr2_settings_menu_get_snapshot(Gr2SettingsMenuSnap *out);
void gr2_horizon_poll_power_profile_display(void);
int gr2_horizon_hud_position(void);
void gr2_horizon_hud_set_position(int pos);
bool gr2_logging_enabled(void);
void gr2_set_logging_enabled(bool enabled);

#ifndef GR2_SCREENSHOT_RESULT_DEFINED
#define GR2_SCREENSHOT_RESULT_DEFINED
typedef struct Gr2ScreenshotResult {
    uint8_t *png_bytes;
    size_t png_size;
    uint64_t frame_id;
    char build_id[64];
    char upscaler[32];
    char requested_upscaler[32];
    char fallback_reason[128];
    char quality[32];
    uint32_t render_width;
    uint32_t render_height;
    uint32_t output_width;
    uint32_t output_height;
    char antialiasing[32];
    uint32_t sharpening;
    char error_code[32];
    char error_msg[128];
} Gr2ScreenshotResult;
#endif

bool gr2_renderer_capture_screenshot(Gr2ScreenshotResult *out, uint32_t timeout_ms);
void gr2_renderer_free_screenshot(Gr2ScreenshotResult *res);

#ifdef __cplusplus
}
#endif
