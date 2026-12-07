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
    int shadows;          // 0..4
    int fog;              // 0..3
    int ao;               // 0..2
    int fog_shadows;      // 0..1
    int glass_refraction; // 0..1
    int motion_blur;      // 0..2
    int bloom;            // 0..1
    int outlines;         // 0..1
    int decals;           // 0..1
    int aniso;            // 0..4
} Gr2ProfileGraphics;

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
