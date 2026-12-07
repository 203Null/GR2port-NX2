// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char name[24];
    uint64_t calls;
    uint64_t last_guest;
    uint64_t last_caller;
    uint64_t last_host;
} Gr2WifiThreadInfo;

#ifndef GR2_WIFI_SCREENSHOT_RESULT_DEFINED
#define GR2_WIFI_SCREENSHOT_RESULT_DEFINED
typedef struct Gr2WifiScreenshotResult {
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
} Gr2WifiScreenshotResult;
#endif

typedef struct {
    size_t (*read_live_log)(char *dst, size_t cap);
    size_t (*format_info)(char *dst, size_t cap);
    size_t (*format_threads)(char *dst, size_t cap);
    unsigned (*thread_count)(void);
    bool (*thread_info)(unsigned idx, Gr2WifiThreadInfo *out);
    bool (*read_guest_mem)(uint64_t addr, void *dst, size_t len);
    bool (*write_guest_mem)(uint64_t addr, const void *src, size_t len);
    uint64_t (*image_base)(void);
    void (*request_return)(void);
    unsigned (*get_fps_cap)(void);
    void (*set_fps_cap)(unsigned fps);
    size_t (*get_upscaler)(char *dst, size_t cap);
    bool (*set_upscaler)(const char *mode, const char *quality);
    size_t (*sample_threads)(char *dst, size_t cap);
    bool (*capture_screenshot)(Gr2WifiScreenshotResult *out, uint32_t timeout_ms);
    void (*free_screenshot)(Gr2WifiScreenshotResult *res);
} Gr2WifiDebugHooks;

void gr2_wifi_debug_start(const Gr2WifiDebugHooks *hooks);
void gr2_wifi_debug_stop(void);
void gr2_wifi_debug_emit_log(const char *data, size_t len);
const char *gr2_wifi_debug_status(void);
const char *gr2_wifi_clocks_status(void);
const char *gr2_wifi_perf_status(void);
void gr2_wifi_gpu_clock_step(int delta);
const char *gr2_wifi_cpu_perf_status(void);
void gr2_wifi_cpu_clock_step(int delta);
void gr2_wifi_get_telemetry(uint32_t *cpu_mhz, uint32_t *gpu_mhz, uint32_t *emc_mhz,
                            float *soc_temp_c, bool *docked);
enum {
    GR2_POWER_BATTERY = 0,
    GR2_POWER_HANDHELD_AC = 1,
    GR2_POWER_DOCKED = 2,
    GR2_POWER_PROFILE_COUNT = 3,
};

typedef struct Gr2PowerTelemetry {
    uint32_t cpu_cur_mhz;
    uint32_t cpu_cap_mhz; // 0 = Auto
    uint32_t gpu_cur_mhz;
    uint32_t gpu_cap_mhz; // 0 = Auto
    uint32_t emc_cur_mhz;
    uint32_t emc_cap_mhz; // 0 = Auto
    float soc_temp_c;
    uint32_t battery_pct; // 0..100
    uint8_t power_state;  // GR2_POWER_*
    uint8_t charger_type; // PsmChargerType
    uint8_t thermal_throttled;
    uint8_t _pad;
} Gr2PowerTelemetry;

void gr2_wifi_get_telemetry_ex(Gr2PowerTelemetry *out);
int gr2_wifi_get_power_state(void);
int gr2_wifi_profile_get_cpu(int profile);
void gr2_wifi_profile_set_cpu(int profile, int idx);
int gr2_wifi_profile_get_gpu(int profile);
void gr2_wifi_profile_set_gpu(int profile, int idx);
int gr2_wifi_profile_get_emc(int profile);
void gr2_wifi_profile_set_emc(int profile, int idx);
bool gr2_wifi_profile_get_display(int profile, int *out_res, int *render_res,
                                  int *upscaler_aa, int *sharpen);
void gr2_wifi_profile_set_display(int profile, int out_res, int render_res,
                                  int upscaler_aa, int sharpen);
bool gr2_wifi_profile_get_display_ex(int profile, int *out_res, int *render_scale,
                                     int *upscaler, int *aa_enabled, int *sharpen,
                                     int *fps_cap);
void gr2_wifi_profile_set_display_ex(int profile, int out_res, int render_scale,
                                     int upscaler, int aa_enabled, int sharpen,
                                     int fps_cap);

typedef struct Gr2ProfileGraphics {
    int shadows;            // 0..6 (Off, Lowest, Low, Medium, Original, High, Max)
    int fog;                // 0..3 (Off, Low, Medium, Original)
    int ao;                 // 0..2 (Off, Medium, Original)
    int fog_shadows;        // 0..1
    int glass_refraction;   // 0..1
    int motion_blur;        // 0..2 (Off, Low, Original)
    int bloom;              // 0..1
    int outlines;           // 0..2 (Off, Original, Comic)
    int decals;             // 0..1
    int aniso;              // 0..4
    int distortion;         // 0..1
    int half_res_particles; // 0..1 (restart required)
    int tex_budget_idx;     // 0..6 (768..3072 MB)
} Gr2ProfileGraphics;

typedef struct Gr2WorldExtrasConfig {
    // World & Photo
    int char_lod;        // 0..6 (400,200,150,100,75,50,25; default 3 = 100%)
    int env_lod;         // 0..6 (400,200,150,100,75,50,25; default 3 = 100%)
    int far_env_lod;     // 0..2 (100,150,200; default 0 = 100%)
    int obj_distance;    // 0..5 (200,150,100,75,50,25; default 2 = 100%)
    int more_items;      // 0..1 (default 0)
    int smoke_and_dust;  // 0..1 (live; default 1)
    int hud_gravity;     // 0..1 (live; default 1)
    int hud_health;      // 0..1 (live; default 1)
    int hud_crosshair;   // 0..1 (live; default 1)
    int exp_speedups;    // 0..1 (restart; default 1)
    // Extras (all restart-required patches)
    int skip_intro;      // 0..1 (default 0)
    int crowd_density;   // 0..3 (0=Default, 1=Half, 2=Quarter, 3=None)
    int shifter_costume; // 0..16 (0=Default, 1..16=Shifter 1.0 swap)
    int inf_gravity;     // 0..1
    int inf_special;     // 0..1
    int invincible;      // 0..1
    int inf_gems;        // 0..1
    int stasis_15;       // 0..1
    int unlock_costumes; // 0..1
    int unlock_gestures; // 0..1
    int unlock_photo;    // 0..1
    int unlock_dusty;    // 0..1
    int unlock_dlc;      // 0..1
} Gr2WorldExtrasConfig;

void gr2_world_extras_load(void);
void gr2_world_extras_get(Gr2WorldExtrasConfig *out);
void gr2_world_extras_set(const Gr2WorldExtrasConfig *in);
bool gr2_live_smoke_dust_enabled(void);
bool gr2_live_hud_gravity_enabled(void);
bool gr2_live_hud_health_enabled(void);
bool gr2_live_hud_crosshair_enabled(void);
bool gr2_live_exp_speedups_enabled(void);

bool gr2_wifi_profile_get_graphics(int profile, Gr2ProfileGraphics *out);
void gr2_wifi_profile_set_graphics(int profile, const Gr2ProfileGraphics *in);
int gr2_wifi_gpu_clock_count(void);
int gr2_wifi_gpu_clock_get_index(void);
uint32_t gr2_wifi_gpu_clock_mhz_at(int idx);
void gr2_wifi_gpu_clock_set_index(int idx);
int gr2_wifi_cpu_clock_count(void);
int gr2_wifi_cpu_clock_get_index(void);
uint32_t gr2_wifi_cpu_clock_mhz_at(int idx);
void gr2_wifi_cpu_clock_set_index(int idx);
int gr2_wifi_emc_clock_count(void);
int gr2_wifi_emc_clock_get_index(void);
uint32_t gr2_wifi_emc_clock_mhz_at(int idx);
void gr2_wifi_emc_clock_set_index(int idx);

#ifdef __cplusplus
}
#endif
