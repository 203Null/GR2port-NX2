// SPDX-License-Identifier: GPL-2.0-or-later
#include "wifi-debug.h"

#ifndef __SWITCH__

void gr2_wifi_debug_start(const Gr2WifiDebugHooks *hooks) {
    (void)hooks;
}

void gr2_wifi_debug_stop(void) {
}

void gr2_wifi_debug_emit_log(const char *data, size_t len) {
    (void)data;
    (void)len;
}

const char *gr2_wifi_debug_status(void) {
    return "WiFi: host";
}

const char *gr2_wifi_clocks_status(void) {
    return "";
}

const char *gr2_wifi_perf_status(void) {
    return "";
}

void gr2_wifi_gpu_clock_step(int delta) {
    (void)delta;
}

const char *gr2_wifi_cpu_perf_status(void) {
    return "";
}

void gr2_wifi_cpu_clock_step(int delta) {
    (void)delta;
}

void gr2_wifi_get_telemetry(uint32_t *cpu_mhz, uint32_t *gpu_mhz, uint32_t *emc_mhz,
                            float *soc_temp_c, bool *docked) {
    if (cpu_mhz) *cpu_mhz = 0;
    if (gpu_mhz) *gpu_mhz = 0;
    if (emc_mhz) *emc_mhz = 0;
    if (soc_temp_c) *soc_temp_c = 0.0f;
    if (docked) *docked = false;
}

void gr2_wifi_get_telemetry_ex(Gr2PowerTelemetry *out) {
    if (out) memset(out, 0, sizeof(*out));
}
int gr2_wifi_get_power_state(void) { return GR2_POWER_BATTERY; }
int gr2_wifi_profile_get_cpu(int profile) { (void)profile; return 0; }
void gr2_wifi_profile_set_cpu(int profile, int idx) { (void)profile; (void)idx; }
int gr2_wifi_profile_get_gpu(int profile) { (void)profile; return 0; }
void gr2_wifi_profile_set_gpu(int profile, int idx) { (void)profile; (void)idx; }
int gr2_wifi_profile_get_emc(int profile) { (void)profile; return 0; }
void gr2_wifi_profile_set_emc(int profile, int idx) { (void)profile; (void)idx; }
bool gr2_wifi_profile_get_display(int profile, int *out_res, int *render_res,
                                  int *upscaler_aa, int *sharpen) {
    (void)profile; (void)out_res; (void)render_res; (void)upscaler_aa; (void)sharpen; return false;
}
void gr2_wifi_profile_set_display(int profile, int out_res, int render_res,
                                  int upscaler_aa, int sharpen) {
    (void)profile; (void)out_res; (void)render_res; (void)upscaler_aa; (void)sharpen;
}
bool gr2_wifi_profile_get_display_ex(int profile, int *out_res, int *render_scale,
                                     int *upscaler, int *aa_enabled, int *sharpen,
                                     int *fps_cap) {
    (void)profile; (void)out_res; (void)render_scale; (void)upscaler;
    (void)aa_enabled; (void)sharpen; (void)fps_cap; return false;
}
void gr2_wifi_profile_set_display_ex(int profile, int out_res, int render_scale,
                                     int upscaler, int aa_enabled, int sharpen,
                                     int fps_cap) {
    (void)profile; (void)out_res; (void)render_scale; (void)upscaler;
    (void)aa_enabled; (void)sharpen; (void)fps_cap;
}
bool gr2_wifi_profile_get_graphics(int profile, Gr2ProfileGraphics *out) {
    (void)profile; (void)out; return false;
}
void gr2_wifi_profile_set_graphics(int profile, const Gr2ProfileGraphics *in) {
    (void)profile; (void)in;
}

int gr2_wifi_gpu_clock_count(void) { return 1; }
int gr2_wifi_gpu_clock_get_index(void) { return 0; }
uint32_t gr2_wifi_gpu_clock_mhz_at(int idx) { (void)idx; return 0; }
void gr2_wifi_gpu_clock_set_index(int idx) { (void)idx; }
int gr2_wifi_cpu_clock_count(void) { return 1; }
int gr2_wifi_cpu_clock_get_index(void) { return 0; }
uint32_t gr2_wifi_cpu_clock_mhz_at(int idx) { (void)idx; return 0; }
void gr2_wifi_cpu_clock_set_index(int idx) { (void)idx; }
int gr2_wifi_emc_clock_count(void) { return 1; }
int gr2_wifi_emc_clock_get_index(void) { return 0; }
uint32_t gr2_wifi_emc_clock_mhz_at(int idx) { (void)idx; return 0; }
void gr2_wifi_emc_clock_set_index(int idx) { (void)idx; }
void gr2_world_extras_load(void) {}
void gr2_world_extras_get(Gr2WorldExtrasConfig *out) {
    if (out) {
        memset(out, 0, sizeof(*out));
        out->char_lod = 3;
        out->env_lod = 3;
        out->obj_distance = 2;
        out->smoke_and_dust = 1;
        out->hud_gravity = 1;
        out->hud_health = 1;
        out->hud_crosshair = 1;
        out->exp_speedups = 1;
    }
}
void gr2_world_extras_set(const Gr2WorldExtrasConfig *in) { (void)in; }
bool gr2_live_smoke_dust_enabled(void) { return true; }
bool gr2_live_hud_gravity_enabled(void) { return true; }
bool gr2_live_hud_health_enabled(void) { return true; }
bool gr2_live_hud_crosshair_enabled(void) { return true; }
bool gr2_live_exp_speedups_enabled(void) { return true; }

#else

#ifndef GR2_BUILD_DEV
#define GR2_BUILD_DEV 1
#endif

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#if GR2_BUILD_DEV
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

enum {
    WifiConsolePort = 2828,
    WifiUdpPort = 2829,
    WifiGdbPort = 2345,
    MaxConsoleClients = 4,
    LogRingSize = 32768,
    ConsoleLineMax = 512,
    GdbRxMax = 4096,
    GdbReplyMax = 16384
};

#ifdef MSG_NOSIGNAL
#define SEND_FLAGS MSG_NOSIGNAL
#else
#define SEND_FLAGS 0
#endif
#endif

static Gr2WifiDebugHooks g_hooks;

extern void gr2_horizon_set_vrr(bool enable) __attribute__((weak));
extern bool gr2_horizon_vrr_requested(void) __attribute__((weak));
extern bool gr2_horizon_query_display(uint32_t *out_hz, bool *out_vrr) __attribute__((weak));
extern bool gr2_confirm_is_cross(void) __attribute__((weak));
extern void gr2_set_confirm_cross(bool cross) __attribute__((weak));
extern size_t gr2_app0_format_io_stats(char *buf, size_t cap) __attribute__((weak));
static pthread_t g_thread;
static atomic_bool g_started = false;
static atomic_bool g_stop = false;

#if GR2_BUILD_DEV
static char g_status_bufs[2][96] = {"WiFi: init", "WiFi: init"};
#else
static char g_status_bufs[2][96] = {"", ""};
#endif
static atomic_int g_status_active = 0;

static char g_clocks_bufs[2][128] = {"Clks: init", "Clks: init"};
static atomic_int g_clocks_active = 0;

static char g_perf_bufs[2][128] = {"GPU: Auto | - + </>", "GPU: Auto | - + </>"};
static atomic_int g_perf_active = 0;

static char g_cpu_perf_bufs[2][128] = {"CPU: Auto | - + ^/v", "CPU: Auto | - + ^/v"};
static atomic_int g_cpu_perf_active = 0;

static pthread_mutex_t g_perf_lock = PTHREAD_MUTEX_INITIALIZER;
enum { MaxGpuPerfRates = 32, MaxCpuPerfRates = 16, MaxEmcPerfRates = 8 };
static const u32 kDefaultCpuRates[] = {
    716800000u, 819200000u, 921600000u, 1024000000u, 1100800000u, 1203200000u,
    1305600000u, 1408000000u, 1510400000u, 1600000000u, 1702400000u,
};
static const u32 kDefaultGpuRates[] = {
    306000000u, 408000000u, 459000000u, 510000000u, 561000000u, 612000000u,
    663000000u, 714000000u, 765000000u, 816000000u, 867000000u, 918000000u,
    969000000u, 1007250000u, 1058250000u, 1109250000u, 1160250000u, 1211250000u,
    1262250000u, 1300500000u, 1351500000u, 1389750000u,
};
static const u32 kDefaultEmcRates[] = {
    2133000000u, 2750000000u, 3200000000u, 3750000000u,
};
static u32 g_gpu_rates[MaxGpuPerfRates];
static int g_gpu_rate_count = 0;
static u32 g_cpu_rates[MaxCpuPerfRates];
static int g_cpu_rate_count = 0;
static u32 g_emc_rates[MaxEmcPerfRates];
static int g_emc_rate_count = 0;
static int g_gpu_cur_idx = 0;
static int g_cpu_cur_idx = 0;
static int g_emc_cur_idx = 0;
static u32 g_cpu_cur_hz = 0;
static u32 g_gpu_cur_hz = 0;
static u32 g_emc_cur_hz = 0;
static u32 g_cpu_cap_hz = 0;
static u32 g_gpu_cap_hz = 0;
static u32 g_emc_cap_hz = 0;
static float g_soc_temp_c = 0.0f;
static u32 g_battery_pct = 100;
static int g_power_state = GR2_POWER_BATTERY;
static u8 g_charger_type = 0;
static bool g_is_docked = false;
static bool g_gpu_throttled = false;
static int g_profile_cpu_idx[GR2_POWER_PROFILE_COUNT] = {11, 11, 11};
static int g_profile_gpu_idx[GR2_POWER_PROFILE_COUNT] = {14, 14, 14};
static int g_profile_emc_idx[GR2_POWER_PROFILE_COUNT] = {3, 3, 3};
static bool g_profile_disp_valid[GR2_POWER_PROFILE_COUNT] = {true, true, true};
static int g_profile_out_res[GR2_POWER_PROFILE_COUNT] = {1, 1, 1};
static int g_profile_render_scale[GR2_POWER_PROFILE_COUNT] = {1, 5, 5};
static int g_profile_upscaler[GR2_POWER_PROFILE_COUNT] = {4, 3, 3};
static int g_profile_aa[GR2_POWER_PROFILE_COUNT] = {1, 1, 1};
static int g_profile_sharpen[GR2_POWER_PROFILE_COUNT] = {2, 2, 2};
static int g_profile_fps_cap[GR2_POWER_PROFILE_COUNT] = {60, 60, 60};
static bool g_profile_gfx_valid[GR2_POWER_PROFILE_COUNT] = {false, false, false};
static Gr2ProfileGraphics g_profile_gfx[GR2_POWER_PROFILE_COUNT] = {
    {3, 3, 2, 1, 1, 2, 1, 1, 1, 2, 1, 1, 4},
    {3, 3, 2, 1, 1, 2, 1, 1, 1, 2, 1, 1, 4},
    {3, 3, 2, 1, 1, 2, 1, 1, 1, 2, 1, 1, 4},
};
static bool g_profiles_loaded = false;

static Gr2WorldExtrasConfig g_world_extras = {
    .char_lod = 3,
    .env_lod = 3,
    .far_env_lod = 0,
    .obj_distance = 2,
    .more_items = 0,
    .smoke_and_dust = 1,
    .hud_gravity = 1,
    .hud_health = 1,
    .hud_crosshair = 1,
    .exp_speedups = 1,
    .skip_intro = 0,
    .crowd_density = 0,
    .shifter_costume = 0,
    .inf_gravity = 0,
    .inf_special = 0,
    .invincible = 0,
    .inf_gems = 0,
    .stasis_15 = 0,
    .unlock_costumes = 0,
    .unlock_gestures = 0,
    .unlock_photo = 0,
    .unlock_dusty = 0,
    .unlock_dlc = 0,
};
static bool g_world_extras_loaded = false;
static atomic_bool g_live_smoke_dust = true;
static atomic_bool g_live_hud_gravity = true;
static atomic_bool g_live_hud_health = true;
static atomic_bool g_live_hud_crosshair = true;
static atomic_bool g_live_exp_speedups = true;
static atomic_bool g_profile_dirty = false;
static atomic_int g_gpu_req_step = 0;
static atomic_int g_gpu_req_jump = -1;
static atomic_bool g_gpu_req_dirty = false;
static atomic_int g_cpu_req_step = 0;
static atomic_int g_cpu_req_jump = -1;
static atomic_bool g_cpu_req_dirty = false;
static atomic_int g_emc_req_step = 0;
static atomic_int g_emc_req_jump = -1;
static atomic_bool g_emc_req_dirty = false;

#define GR2_POWER_PROFILE_PATH "sdmc:/switch/gr2port/power-profiles.txt"
#define GR2_WORLD_EXTRAS_PATH "sdmc:/switch/gr2port/world-extras.txt"

static int clamp_profile_out_res(int profile, int out_res) {
    const int max_out = (profile == GR2_POWER_DOCKED) ? 3 : 1;
    if (out_res < 0) return 0;
    if (out_res > max_out) return max_out;
    return out_res;
}

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int sanitize_fps_cap(int cap) {
    if (cap == 0 || cap == 30 || cap == 40 || cap == 60 || cap == 90 || cap == 120)
        return cap;
    return 60;
}

static void clamp_profile_gfx(Gr2ProfileGraphics *g) {
    g->shadows = clamp_int(g->shadows, 0, 6);
    g->fog = clamp_int(g->fog, 0, 3);
    g->ao = clamp_int(g->ao, 0, 2);
    g->fog_shadows = g->fog_shadows ? 1 : 0;
    g->glass_refraction = g->glass_refraction ? 1 : 0;
    g->motion_blur = clamp_int(g->motion_blur, 0, 2);
    g->bloom = g->bloom ? 1 : 0;
    g->outlines = clamp_int(g->outlines, 0, 2);
    g->decals = g->decals ? 1 : 0;
    g->aniso = clamp_int(g->aniso, 0, 4);
    g->distortion = g->distortion ? 1 : 0;
    g->half_res_particles = g->half_res_particles ? 1 : 0;
    g->tex_budget_idx = clamp_int(g->tex_budget_idx, 0, 6);
}

static void clamp_world_extras(Gr2WorldExtrasConfig *w) {
    w->char_lod = clamp_int(w->char_lod, 0, 6);
    w->env_lod = clamp_int(w->env_lod, 0, 6);
    w->far_env_lod = clamp_int(w->far_env_lod, 0, 2);
    w->obj_distance = clamp_int(w->obj_distance, 0, 5);
    w->more_items = w->more_items ? 1 : 0;
    w->smoke_and_dust = w->smoke_and_dust ? 1 : 0;
    w->hud_gravity = w->hud_gravity ? 1 : 0;
    w->hud_health = w->hud_health ? 1 : 0;
    w->hud_crosshair = w->hud_crosshair ? 1 : 0;
    w->exp_speedups = w->exp_speedups ? 1 : 0;
    w->skip_intro = w->skip_intro ? 1 : 0;
    w->crowd_density = clamp_int(w->crowd_density, 0, 3);
    w->shifter_costume = clamp_int(w->shifter_costume, 0, 16);
    w->inf_gravity = w->inf_gravity ? 1 : 0;
    w->inf_special = w->inf_special ? 1 : 0;
    w->invincible = w->invincible ? 1 : 0;
    w->inf_gems = w->inf_gems ? 1 : 0;
    w->stasis_15 = w->stasis_15 ? 1 : 0;
    w->unlock_costumes = w->unlock_costumes ? 1 : 0;
    w->unlock_gestures = w->unlock_gestures ? 1 : 0;
    w->unlock_photo = w->unlock_photo ? 1 : 0;
    w->unlock_dusty = w->unlock_dusty ? 1 : 0;
    w->unlock_dlc = w->unlock_dlc ? 1 : 0;
}

static void sync_world_extras_atomics_locked(void) {
    atomic_store_explicit(&g_live_smoke_dust, g_world_extras.smoke_and_dust != 0, memory_order_release);
    atomic_store_explicit(&g_live_hud_gravity, g_world_extras.hud_gravity != 0, memory_order_release);
    atomic_store_explicit(&g_live_hud_health, g_world_extras.hud_health != 0, memory_order_release);
    atomic_store_explicit(&g_live_hud_crosshair, g_world_extras.hud_crosshair != 0, memory_order_release);
    atomic_store_explicit(&g_live_exp_speedups, g_world_extras.exp_speedups != 0, memory_order_release);
}

static void load_world_extras_locked(void) {
    if (g_world_extras_loaded)
        return;
    g_world_extras_loaded = true;
    FILE *f = fopen(GR2_WORLD_EXTRAS_PATH, "r");
    if (f) {
        char line[128];
        while (fgets(line, sizeof(line), f)) {
            char key[48] = {0};
            int val = 0;
            if (sscanf(line, "%47s %d", key, &val) != 2)
                continue;
            if (strcmp(key, "char_lod") == 0) g_world_extras.char_lod = val;
            else if (strcmp(key, "env_lod") == 0) g_world_extras.env_lod = val;
            else if (strcmp(key, "far_env_lod") == 0) g_world_extras.far_env_lod = val;
            else if (strcmp(key, "obj_distance") == 0) g_world_extras.obj_distance = val;
            else if (strcmp(key, "more_items") == 0) g_world_extras.more_items = val;
            else if (strcmp(key, "smoke_and_dust") == 0) g_world_extras.smoke_and_dust = val;
            else if (strcmp(key, "hud_gravity") == 0) g_world_extras.hud_gravity = val;
            else if (strcmp(key, "hud_health") == 0) g_world_extras.hud_health = val;
            else if (strcmp(key, "hud_crosshair") == 0) g_world_extras.hud_crosshair = val;
            else if (strcmp(key, "exp_speedups") == 0) g_world_extras.exp_speedups = val;
            else if (strcmp(key, "skip_intro") == 0) g_world_extras.skip_intro = val;
            else if (strcmp(key, "crowd_density") == 0) g_world_extras.crowd_density = val;
            else if (strcmp(key, "shifter_costume") == 0) g_world_extras.shifter_costume = val;
            else if (strcmp(key, "inf_gravity") == 0) g_world_extras.inf_gravity = val;
            else if (strcmp(key, "inf_special") == 0) g_world_extras.inf_special = val;
            else if (strcmp(key, "invincible") == 0) g_world_extras.invincible = val;
            else if (strcmp(key, "inf_gems") == 0) g_world_extras.inf_gems = val;
            else if (strcmp(key, "stasis_15") == 0) g_world_extras.stasis_15 = val;
            else if (strcmp(key, "unlock_costumes") == 0) g_world_extras.unlock_costumes = val;
            else if (strcmp(key, "unlock_gestures") == 0) g_world_extras.unlock_gestures = val;
            else if (strcmp(key, "unlock_photo") == 0) g_world_extras.unlock_photo = val;
            else if (strcmp(key, "unlock_dusty") == 0) g_world_extras.unlock_dusty = val;
            else if (strcmp(key, "unlock_dlc") == 0) g_world_extras.unlock_dlc = val;
        }
        fclose(f);
    }
    clamp_world_extras(&g_world_extras);
    sync_world_extras_atomics_locked();
}

static void save_world_extras_locked(void) {
    clamp_world_extras(&g_world_extras);
    sync_world_extras_atomics_locked();
    FILE *f = fopen(GR2_WORLD_EXTRAS_PATH, "w");
    if (!f)
        return;
    fprintf(f, "char_lod %d\n", g_world_extras.char_lod);
    fprintf(f, "env_lod %d\n", g_world_extras.env_lod);
    fprintf(f, "far_env_lod %d\n", g_world_extras.far_env_lod);
    fprintf(f, "obj_distance %d\n", g_world_extras.obj_distance);
    fprintf(f, "more_items %d\n", g_world_extras.more_items);
    fprintf(f, "smoke_and_dust %d\n", g_world_extras.smoke_and_dust);
    fprintf(f, "hud_gravity %d\n", g_world_extras.hud_gravity);
    fprintf(f, "hud_health %d\n", g_world_extras.hud_health);
    fprintf(f, "hud_crosshair %d\n", g_world_extras.hud_crosshair);
    fprintf(f, "exp_speedups %d\n", g_world_extras.exp_speedups);
    fprintf(f, "skip_intro %d\n", g_world_extras.skip_intro);
    fprintf(f, "crowd_density %d\n", g_world_extras.crowd_density);
    fprintf(f, "shifter_costume %d\n", g_world_extras.shifter_costume);
    fprintf(f, "inf_gravity %d\n", g_world_extras.inf_gravity);
    fprintf(f, "inf_special %d\n", g_world_extras.inf_special);
    fprintf(f, "invincible %d\n", g_world_extras.invincible);
    fprintf(f, "inf_gems %d\n", g_world_extras.inf_gems);
    fprintf(f, "stasis_15 %d\n", g_world_extras.stasis_15);
    fprintf(f, "unlock_costumes %d\n", g_world_extras.unlock_costumes);
    fprintf(f, "unlock_gestures %d\n", g_world_extras.unlock_gestures);
    fprintf(f, "unlock_photo %d\n", g_world_extras.unlock_photo);
    fprintf(f, "unlock_dusty %d\n", g_world_extras.unlock_dusty);
    fprintf(f, "unlock_dlc %d\n", g_world_extras.unlock_dlc);
    fclose(f);
}

static void ensure_default_clock_tables_locked(void) {
    if (g_cpu_rate_count == 0) {
        g_cpu_rate_count = (int)(sizeof(kDefaultCpuRates) / sizeof(kDefaultCpuRates[0]));
        memcpy(g_cpu_rates, kDefaultCpuRates, sizeof(kDefaultCpuRates));
    }
    if (g_gpu_rate_count == 0) {
        g_gpu_rate_count = (int)(sizeof(kDefaultGpuRates) / sizeof(kDefaultGpuRates[0]));
        memcpy(g_gpu_rates, kDefaultGpuRates, sizeof(kDefaultGpuRates));
    }
    if (g_emc_rate_count == 0) {
        g_emc_rate_count = (int)(sizeof(kDefaultEmcRates) / sizeof(kDefaultEmcRates[0]));
        memcpy(g_emc_rates, kDefaultEmcRates, sizeof(kDefaultEmcRates));
    }
}

static uint32_t rate_mhz_at_locked(const u32 *rates, int count, int idx) {
    if (idx <= 0 || idx > count)
        return 0u;
    return (rates[idx - 1] + 500000u) / 1000000u;
}

static int nearest_rate_idx_locked(const u32 *rates, int count, int target_mhz) {
    if (target_mhz <= 0 || count <= 0)
        return 0;
    const u32 target_hz = (u32)target_mhz * 1000000u;
    int best_idx = 0;
    u32 best_diff = UINT32_MAX;
    for (int i = 0; i < count; ++i) {
        const u32 r = rates[i];
        const u32 diff = r > target_hz ? r - target_hz : target_hz - r;
        if (diff < best_diff) {
            best_diff = diff;
            best_idx = i + 1;
        }
    }
    return best_idx;
}

static void save_power_profiles_locked(void) {
    ensure_default_clock_tables_locked();
    FILE *f = fopen(GR2_POWER_PROFILE_PATH, "w");
    if (!f)
        return;
    for (int i = 0; i < GR2_POWER_PROFILE_COUNT; ++i) {
        const unsigned cm = (unsigned)rate_mhz_at_locked(g_cpu_rates, g_cpu_rate_count, g_profile_cpu_idx[i]);
        const unsigned gm = (unsigned)rate_mhz_at_locked(g_gpu_rates, g_gpu_rate_count, g_profile_gpu_idx[i]);
        const unsigned em = (unsigned)rate_mhz_at_locked(g_emc_rates, g_emc_rate_count, g_profile_emc_idx[i]);
        fprintf(f, "clk2 %d %u %u %u\n", i, cm, gm, em);
    }
    for (int i = 0; i < GR2_POWER_PROFILE_COUNT; ++i) {
        if (g_profile_disp_valid[i]) {
            fprintf(f, "disp2 %d %d %d %d %d %d %d\n", i,
                    clamp_profile_out_res(i, g_profile_out_res[i]),
                    clamp_int(g_profile_render_scale[i], 0, 6),
                    clamp_int(g_profile_upscaler[i], 0, 5),
                    g_profile_aa[i] ? 1 : 0,
                    clamp_int(g_profile_sharpen[i], 0, 10),
                    sanitize_fps_cap(g_profile_fps_cap[i]));
        }
    }
    for (int i = 0; i < GR2_POWER_PROFILE_COUNT; ++i) {
        if (g_profile_gfx_valid[i]) {
            Gr2ProfileGraphics g = g_profile_gfx[i];
            clamp_profile_gfx(&g);
            fprintf(f, "gfx2 %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", i,
                    g.shadows, g.fog, g.ao, g.fog_shadows, g.glass_refraction,
                    g.motion_blur, g.bloom, g.outlines, g.decals, g.aniso,
                    g.distortion, g.half_res_particles, g.tex_budget_idx);
        }
    }
    fclose(f);
}

static void load_power_profiles_locked(int max_cpu_idx, int max_gpu_idx, int max_emc_idx) {
    ensure_default_clock_tables_locked();
    if (!g_profiles_loaded) {
        g_profiles_loaded = true;
        FILE *f = fopen(GR2_POWER_PROFILE_PATH, "r");
        if (f) {
            char line[128];
            bool saw_clk2 = false;
            int legacy_cs[3] = {0, 0, 0};
            int legacy_gs[3] = {0, 0, 0};
            bool saw_legacy_clks = false;
            while (fgets(line, sizeof(line), f)) {
                int p = 0, ores = 0, rres = 0, up = 0, aa = 1, shp = 0, fps = 60;
                int c0 = 0, g0 = 0, c1 = 0, g1 = 0, c2 = 0, g2 = 0;
                int cmhz = 0, gmhz = 0, emhz = 0;
                Gr2ProfileGraphics gx = {0};
                if (sscanf(line, "gfx2 %d %d %d %d %d %d %d %d %d %d %d %d %d %d", &p,
                           &gx.shadows, &gx.fog, &gx.ao, &gx.fog_shadows, &gx.glass_refraction,
                           &gx.motion_blur, &gx.bloom, &gx.outlines, &gx.decals, &gx.aniso,
                           &gx.distortion, &gx.half_res_particles, &gx.tex_budget_idx) == 14) {
                    if (p >= 0 && p < GR2_POWER_PROFILE_COUNT) {
                        clamp_profile_gfx(&gx);
                        g_profile_gfx[p] = gx;
                        g_profile_gfx_valid[p] = true;
                    }
                } else if (sscanf(line, "gfx1 %d %d %d %d %d %d %d %d %d %d %d", &p,
                           &gx.shadows, &gx.fog, &gx.ao, &gx.fog_shadows, &gx.glass_refraction,
                           &gx.motion_blur, &gx.bloom, &gx.outlines, &gx.decals, &gx.aniso) == 11) {
                    if (p >= 0 && p < GR2_POWER_PROFILE_COUNT) {
                        gx.distortion = 1;
                        gx.half_res_particles = 1;
                        gx.tex_budget_idx = 4;
                        clamp_profile_gfx(&gx);
                        g_profile_gfx[p] = gx;
                        g_profile_gfx_valid[p] = true;
                    }
                } else if (sscanf(line, "clk2 %d %d %d %d", &p, &cmhz, &gmhz, &emhz) == 4) {
                } else if (sscanf(line, "disp2 %d %d %d %d %d %d %d", &p, &ores, &rres, &up, &aa, &shp, &fps) == 7) {
                    if (p >= 0 && p < GR2_POWER_PROFILE_COUNT) {
                        g_profile_disp_valid[p] = true;
                        g_profile_out_res[p] = clamp_profile_out_res(p, ores);
                        g_profile_render_scale[p] = clamp_int(rres, 0, 6);
                        g_profile_upscaler[p] = clamp_int(up, 0, 5);
                        g_profile_aa[p] = (aa != 0) ? 1 : 0;
                        g_profile_sharpen[p] = clamp_int(shp, 0, 10);
                        g_profile_fps_cap[p] = sanitize_fps_cap(fps);
                    }
                } else if (sscanf(line, "disp %d %d %d %d %d", &p, &ores, &rres, &up, &shp) == 5) {
                    if (p >= 0 && p < GR2_POWER_PROFILE_COUNT) {
                        g_profile_disp_valid[p] = true;
                        g_profile_out_res[p] = clamp_profile_out_res(p, ores);
                        g_profile_render_scale[p] = (rres == 0) ? 1 : clamp_int(rres - 1, 0, 6);
                        if (up == 3 || up == 4) {
                            g_profile_upscaler[p] = 3; // SGSR 2 (3-Pass)
                            g_profile_aa[p] = 1;
                        } else if (up == 1) {
                            g_profile_upscaler[p] = 0; // Off (Bilinear) + Native TAA
                            g_profile_aa[p] = 1;
                        } else {
                            g_profile_upscaler[p] = 0; // Off (Bilinear)
                            g_profile_aa[p] = 0;
                        }
                        g_profile_sharpen[p] = clamp_int(shp, 0, 10);
                        g_profile_fps_cap[p] = 60;
                    }
                } else if (sscanf(line, "%d %d %d %d %d %d", &c0, &g0, &c1, &g1, &c2, &g2) == 6) {
                    legacy_cs[0] = c0; legacy_cs[1] = c1; legacy_cs[2] = c2;
                    legacy_gs[0] = g0; legacy_gs[1] = g1; legacy_gs[2] = g2;
                    saw_legacy_clks = true;
                }
            }
            fclose(f);
            if (!saw_clk2 && saw_legacy_clks) {
                static const int kLegacyCpuMhz[] = {0, 1101, 1510, 1702};
                static const int kLegacyGpuMhz[] = {0, 306, 459, 561, 765, 918, 1007};
                for (int i = 0; i < GR2_POWER_PROFILE_COUNT; ++i) {
                    const int lc = clamp_int(legacy_cs[i], 0, 3);
                    const int lg = clamp_int(legacy_gs[i], 0, 6);
                    g_profile_cpu_idx[i] = nearest_rate_idx_locked(g_cpu_rates, g_cpu_rate_count, kLegacyCpuMhz[lc]);
                    g_profile_gpu_idx[i] = nearest_rate_idx_locked(g_gpu_rates, g_gpu_rate_count, kLegacyGpuMhz[lg]);
                    const int emc_mhz = (lc >= 2 || lg >= 4) ? 3200 : 0;
                    g_profile_emc_idx[i] = nearest_rate_idx_locked(g_emc_rates, g_emc_rate_count, emc_mhz);
                }
            }
        }
    }
    const int eff_cpu_max = max_cpu_idx > 0 ? max_cpu_idx : g_cpu_rate_count;
    const int eff_gpu_max = max_gpu_idx > 0 ? max_gpu_idx : g_gpu_rate_count;
    const int eff_emc_max = max_emc_idx > 0 ? max_emc_idx : g_emc_rate_count;
    for (int i = 0; i < GR2_POWER_PROFILE_COUNT; ++i) {
        g_profile_cpu_idx[i] = clamp_int(g_profile_cpu_idx[i], 0, eff_cpu_max);
        g_profile_gpu_idx[i] = clamp_int(g_profile_gpu_idx[i], 0, eff_gpu_max);
        g_profile_emc_idx[i] = clamp_int(g_profile_emc_idx[i], 0, eff_emc_max);
    }
}

#if GR2_BUILD_DEV
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_log_ring[LogRingSize];
static uint64_t g_log_write_seq = 0;

typedef struct {
    int fd;
    bool tail_active;
    uint64_t tail_seq;
    size_t line_len;
    char line[ConsoleLineMax];
    atomic_bool in_screenshot;
    atomic_bool screenshot_close;
} ConsoleClient;

static atomic_bool g_screenshot_busy = false;
static atomic_int g_screenshot_workers = 0;

typedef struct {
    ConsoleClient *client;
    int fd;
} ScreenshotJob;

typedef struct {
    int fd;
    bool no_ack;
    unsigned selected_tid;
    size_t rx_len;
    char rx_buf[GdbRxMax];
} GdbClient;
#endif

static void set_status(const char *text) {
#if GR2_BUILD_DEV
    const int cur = atomic_load_explicit(&g_status_active, memory_order_relaxed);
    const int nxt = cur ^ 1;
    snprintf(g_status_bufs[nxt], sizeof(g_status_bufs[nxt]), "%s", text ? text : "");
    atomic_store_explicit(&g_status_active, nxt, memory_order_release);
#else
    (void)text;
#endif
}

const char *gr2_wifi_debug_status(void) {
#if GR2_BUILD_DEV
    const int cur = atomic_load_explicit(&g_status_active, memory_order_acquire);
    return g_status_bufs[cur];
#else
    return "";
#endif
}

static void set_clocks_status(const char *text) {
    const int cur = atomic_load_explicit(&g_clocks_active, memory_order_relaxed);
    const int nxt = cur ^ 1;
    snprintf(g_clocks_bufs[nxt], sizeof(g_clocks_bufs[nxt]), "%s", text ? text : "");
    atomic_store_explicit(&g_clocks_active, nxt, memory_order_release);
}

const char *gr2_wifi_clocks_status(void) {
    const int cur = atomic_load_explicit(&g_clocks_active, memory_order_acquire);
    return g_clocks_bufs[cur];
}

static void set_perf_status(const char *text) {
    const int cur = atomic_load_explicit(&g_perf_active, memory_order_relaxed);
    const int nxt = cur ^ 1;
    snprintf(g_perf_bufs[nxt], sizeof(g_perf_bufs[nxt]), "%s", text ? text : "");
    atomic_store_explicit(&g_perf_active, nxt, memory_order_release);
}

const char *gr2_wifi_perf_status(void) {
    const int cur = atomic_load_explicit(&g_perf_active, memory_order_acquire);
    return g_perf_bufs[cur];
}

void gr2_wifi_gpu_clock_step(int delta) {
    if (!delta)
        return;
    atomic_fetch_add_explicit(&g_gpu_req_step, delta, memory_order_acq_rel);
    atomic_store_explicit(&g_gpu_req_dirty, true, memory_order_release);
}

static void set_cpu_perf_status(const char *text) {
    const int cur = atomic_load_explicit(&g_cpu_perf_active, memory_order_relaxed);
    const int nxt = cur ^ 1;
    snprintf(g_cpu_perf_bufs[nxt], sizeof(g_cpu_perf_bufs[nxt]), "%s", text ? text : "");
    atomic_store_explicit(&g_cpu_perf_active, nxt, memory_order_release);
}

const char *gr2_wifi_cpu_perf_status(void) {
    const int cur = atomic_load_explicit(&g_cpu_perf_active, memory_order_acquire);
    return g_cpu_perf_bufs[cur];
}

void gr2_wifi_cpu_clock_step(int delta) {
    if (!delta)
        return;
    atomic_fetch_add_explicit(&g_cpu_req_step, delta, memory_order_acq_rel);
    atomic_store_explicit(&g_cpu_req_dirty, true, memory_order_release);
}

void gr2_wifi_get_telemetry(uint32_t *cpu_mhz, uint32_t *gpu_mhz, uint32_t *emc_mhz,
                            float *soc_temp_c, bool *docked) {
    pthread_mutex_lock(&g_perf_lock);
    if (cpu_mhz) *cpu_mhz = (g_cpu_cur_hz + 500000u) / 1000000u;
    if (gpu_mhz) *gpu_mhz = (g_gpu_cur_hz + 500000u) / 1000000u;
    if (emc_mhz) *emc_mhz = (g_emc_cur_hz + 500000u) / 1000000u;
    if (soc_temp_c) *soc_temp_c = g_soc_temp_c;
    if (docked) *docked = g_is_docked;
    pthread_mutex_unlock(&g_perf_lock);
}

void gr2_wifi_get_telemetry_ex(Gr2PowerTelemetry *out) {
    if (!out)
        return;
    pthread_mutex_lock(&g_perf_lock);
    out->cpu_cur_mhz = (g_cpu_cur_hz + 500000u) / 1000000u;
    out->cpu_cap_mhz = g_cpu_cap_hz ? ((g_cpu_cap_hz + 500000u) / 1000000u) : 0u;
    out->gpu_cur_mhz = (g_gpu_cur_hz + 500000u) / 1000000u;
    out->gpu_cap_mhz = g_gpu_cap_hz ? ((g_gpu_cap_hz + 500000u) / 1000000u) : 0u;
    out->emc_cur_mhz = (g_emc_cur_hz + 500000u) / 1000000u;
    out->emc_cap_mhz = g_emc_cap_hz ? ((g_emc_cap_hz + 500000u) / 1000000u) : 0u;
    out->soc_temp_c = g_soc_temp_c;
    out->battery_pct = g_battery_pct;
    out->power_state = (uint8_t)g_power_state;
    out->charger_type = g_charger_type;
    out->thermal_throttled = g_gpu_throttled ? 1u : 0u;
    out->_pad = 0u;
    pthread_mutex_unlock(&g_perf_lock);
}

int gr2_wifi_get_power_state(void) {
    pthread_mutex_lock(&g_perf_lock);
    const int st = g_power_state;
    pthread_mutex_unlock(&g_perf_lock);
    return st;
}

int gr2_wifi_profile_get_cpu(int profile) {
    if (profile < 0 || profile >= GR2_POWER_PROFILE_COUNT)
        return 0;
    pthread_mutex_lock(&g_perf_lock);
    load_power_profiles_locked(g_cpu_rate_count, g_gpu_rate_count, g_emc_rate_count);
    const int idx = g_profile_cpu_idx[profile];
    pthread_mutex_unlock(&g_perf_lock);
    return idx;
}

void gr2_wifi_profile_set_cpu(int profile, int idx) {
    if (profile < 0 || profile >= GR2_POWER_PROFILE_COUNT)
        return;
    if (idx < 0) idx = 0;
    pthread_mutex_lock(&g_perf_lock);
    load_power_profiles_locked(g_cpu_rate_count, g_gpu_rate_count, g_emc_rate_count);
    if (g_cpu_rate_count > 0 && idx > g_cpu_rate_count)
        idx = g_cpu_rate_count;
    g_profile_cpu_idx[profile] = idx;
    save_power_profiles_locked();
    pthread_mutex_unlock(&g_perf_lock);
    atomic_store_explicit(&g_profile_dirty, true, memory_order_release);
}

int gr2_wifi_profile_get_gpu(int profile) {
    if (profile < 0 || profile >= GR2_POWER_PROFILE_COUNT)
        return 0;
    pthread_mutex_lock(&g_perf_lock);
    load_power_profiles_locked(g_cpu_rate_count, g_gpu_rate_count, g_emc_rate_count);
    const int idx = g_profile_gpu_idx[profile];
    pthread_mutex_unlock(&g_perf_lock);
    return idx;
}

void gr2_wifi_profile_set_gpu(int profile, int idx) {
    if (profile < 0 || profile >= GR2_POWER_PROFILE_COUNT)
        return;
    if (idx < 0) idx = 0;
    pthread_mutex_lock(&g_perf_lock);
    load_power_profiles_locked(g_cpu_rate_count, g_gpu_rate_count, g_emc_rate_count);
    if (g_gpu_rate_count > 0 && idx > g_gpu_rate_count)
        idx = g_gpu_rate_count;
    g_profile_gpu_idx[profile] = idx;
    save_power_profiles_locked();
    pthread_mutex_unlock(&g_perf_lock);
    atomic_store_explicit(&g_profile_dirty, true, memory_order_release);
}

int gr2_wifi_profile_get_emc(int profile) {
    if (profile < 0 || profile >= GR2_POWER_PROFILE_COUNT)
        return 0;
    pthread_mutex_lock(&g_perf_lock);
    load_power_profiles_locked(g_cpu_rate_count, g_gpu_rate_count, g_emc_rate_count);
    const int idx = g_profile_emc_idx[profile];
    pthread_mutex_unlock(&g_perf_lock);
    return idx;
}

void gr2_wifi_profile_set_emc(int profile, int idx) {
    if (profile < 0 || profile >= GR2_POWER_PROFILE_COUNT)
        return;
    if (idx < 0) idx = 0;
    pthread_mutex_lock(&g_perf_lock);
    load_power_profiles_locked(g_cpu_rate_count, g_gpu_rate_count, g_emc_rate_count);
    if (g_emc_rate_count > 0 && idx > g_emc_rate_count)
        idx = g_emc_rate_count;
    g_profile_emc_idx[profile] = idx;
    save_power_profiles_locked();
    pthread_mutex_unlock(&g_perf_lock);
    atomic_store_explicit(&g_profile_dirty, true, memory_order_release);
}

bool gr2_wifi_profile_get_display_ex(int profile, int *out_res, int *render_scale,
                                     int *upscaler, int *aa_enabled, int *sharpen,
                                     int *fps_cap) {
    if (profile < 0 || profile >= GR2_POWER_PROFILE_COUNT)
        return false;
    pthread_mutex_lock(&g_perf_lock);
    load_power_profiles_locked(g_cpu_rate_count, g_gpu_rate_count, g_emc_rate_count);
    const bool valid = g_profile_disp_valid[profile];
    if (out_res) *out_res = clamp_profile_out_res(profile, g_profile_out_res[profile]);
    if (render_scale) *render_scale = clamp_int(g_profile_render_scale[profile], 0, 6);
    if (upscaler) *upscaler = clamp_int(g_profile_upscaler[profile], 0, 5);
    if (aa_enabled) *aa_enabled = g_profile_aa[profile] ? 1 : 0;
    if (sharpen) *sharpen = clamp_int(g_profile_sharpen[profile], 0, 10);
    if (fps_cap) *fps_cap = sanitize_fps_cap(g_profile_fps_cap[profile]);
    pthread_mutex_unlock(&g_perf_lock);
    return valid;
}

void gr2_wifi_profile_set_display_ex(int profile, int out_res, int render_scale,
                                     int upscaler, int aa_enabled, int sharpen,
                                     int fps_cap) {
    if (profile < 0 || profile >= GR2_POWER_PROFILE_COUNT)
        return;
    pthread_mutex_lock(&g_perf_lock);
    load_power_profiles_locked(g_cpu_rate_count, g_gpu_rate_count, g_emc_rate_count);
    g_profile_disp_valid[profile] = true;
    g_profile_out_res[profile] = clamp_profile_out_res(profile, out_res);
    g_profile_render_scale[profile] = clamp_int(render_scale, 0, 6);
    g_profile_upscaler[profile] = clamp_int(upscaler, 0, 5);
    g_profile_aa[profile] = (aa_enabled != 0) ? 1 : 0;
    g_profile_sharpen[profile] = clamp_int(sharpen, 0, 10);
    g_profile_fps_cap[profile] = sanitize_fps_cap(fps_cap);
    save_power_profiles_locked();
    pthread_mutex_unlock(&g_perf_lock);
}

bool gr2_wifi_profile_get_display(int profile, int *out_res, int *render_res,
                                  int *upscaler_aa, int *sharpen) {
    int rscale = 1, up = 1, aa = 1, fps = 60;
    if (!gr2_wifi_profile_get_display_ex(profile, out_res, &rscale, &up, &aa, sharpen, &fps))
        return false;
    if (render_res) *render_res = rscale + 1;
    if (upscaler_aa) *upscaler_aa = up;
    return true;
}

void gr2_wifi_profile_set_display(int profile, int out_res, int render_res,
                                  int upscaler_aa, int sharpen) {
    const int rscale = (render_res <= 0) ? 1 : clamp_int(render_res - 1, 0, 6);
    const int cur_aa = (upscaler_aa == 0) ? 0 : 1;
    gr2_wifi_profile_set_display_ex(profile, out_res, rscale, clamp_int(upscaler_aa, 0, 6),
                                    cur_aa, sharpen, 60);
}

bool gr2_wifi_profile_get_graphics(int profile, Gr2ProfileGraphics *out) {
    if (profile < 0 || profile >= GR2_POWER_PROFILE_COUNT || !out)
        return false;
    pthread_mutex_lock(&g_perf_lock);
    load_power_profiles_locked(g_cpu_rate_count, g_gpu_rate_count, g_emc_rate_count);
    const bool valid = g_profile_gfx_valid[profile];
    *out = g_profile_gfx[profile];
    pthread_mutex_unlock(&g_perf_lock);
    return valid;
}

void gr2_wifi_profile_set_graphics(int profile, const Gr2ProfileGraphics *in) {
    if (profile < 0 || profile >= GR2_POWER_PROFILE_COUNT || !in)
        return;
    Gr2ProfileGraphics sanitized = *in;
    clamp_profile_gfx(&sanitized);
    pthread_mutex_lock(&g_perf_lock);
    load_power_profiles_locked(g_cpu_rate_count, g_gpu_rate_count, g_emc_rate_count);
    g_profile_gfx[profile] = sanitized;
    g_profile_gfx_valid[profile] = true;
    save_power_profiles_locked();
    pthread_mutex_unlock(&g_perf_lock);
}

void gr2_world_extras_load(void) {
    pthread_mutex_lock(&g_perf_lock);
    load_world_extras_locked();
    pthread_mutex_unlock(&g_perf_lock);
}

void gr2_world_extras_get(Gr2WorldExtrasConfig *out) {
    if (!out)
        return;
    pthread_mutex_lock(&g_perf_lock);
    load_world_extras_locked();
    *out = g_world_extras;
    pthread_mutex_unlock(&g_perf_lock);
}

void gr2_world_extras_set(const Gr2WorldExtrasConfig *in) {
    if (!in)
        return;
    pthread_mutex_lock(&g_perf_lock);
    load_world_extras_locked();
    g_world_extras = *in;
    save_world_extras_locked();
    pthread_mutex_unlock(&g_perf_lock);
}

bool gr2_live_smoke_dust_enabled(void) {
    return atomic_load_explicit(&g_live_smoke_dust, memory_order_acquire);
}

bool gr2_live_hud_gravity_enabled(void) {
    return atomic_load_explicit(&g_live_hud_gravity, memory_order_acquire);
}

bool gr2_live_hud_health_enabled(void) {
    return atomic_load_explicit(&g_live_hud_health, memory_order_acquire);
}

bool gr2_live_hud_crosshair_enabled(void) {
    return atomic_load_explicit(&g_live_hud_crosshair, memory_order_acquire);
}

bool gr2_live_exp_speedups_enabled(void) {
    return atomic_load_explicit(&g_live_exp_speedups, memory_order_acquire);
}

int gr2_wifi_gpu_clock_count(void) {
    pthread_mutex_lock(&g_perf_lock);
    ensure_default_clock_tables_locked();
    const int n = g_gpu_rate_count + 1;
    pthread_mutex_unlock(&g_perf_lock);
    return n;
}

int gr2_wifi_gpu_clock_get_index(void) {
    pthread_mutex_lock(&g_perf_lock);
    const int idx = g_gpu_cur_idx;
    pthread_mutex_unlock(&g_perf_lock);
    return idx;
}

uint32_t gr2_wifi_gpu_clock_mhz_at(int idx) {
    if (idx <= 0) return 0;
    pthread_mutex_lock(&g_perf_lock);
    ensure_default_clock_tables_locked();
    const uint32_t mhz = rate_mhz_at_locked(g_gpu_rates, g_gpu_rate_count, idx);
    pthread_mutex_unlock(&g_perf_lock);
    return mhz;
}

void gr2_wifi_gpu_clock_set_index(int idx) {
    if (idx < 0) idx = 0;
    atomic_store_explicit(&g_gpu_req_step, 0, memory_order_release);
    atomic_store_explicit(&g_gpu_req_jump, idx, memory_order_release);
    atomic_store_explicit(&g_gpu_req_dirty, true, memory_order_release);
}

int gr2_wifi_cpu_clock_count(void) {
    pthread_mutex_lock(&g_perf_lock);
    ensure_default_clock_tables_locked();
    const int n = g_cpu_rate_count + 1;
    pthread_mutex_unlock(&g_perf_lock);
    return n;
}

int gr2_wifi_cpu_clock_get_index(void) {
    pthread_mutex_lock(&g_perf_lock);
    const int idx = g_cpu_cur_idx;
    pthread_mutex_unlock(&g_perf_lock);
    return idx;
}

uint32_t gr2_wifi_cpu_clock_mhz_at(int idx) {
    if (idx <= 0) return 0;
    pthread_mutex_lock(&g_perf_lock);
    ensure_default_clock_tables_locked();
    const uint32_t mhz = rate_mhz_at_locked(g_cpu_rates, g_cpu_rate_count, idx);
    pthread_mutex_unlock(&g_perf_lock);
    return mhz;
}

void gr2_wifi_cpu_clock_set_index(int idx) {
    if (idx < 0) idx = 0;
    atomic_store_explicit(&g_cpu_req_step, 0, memory_order_release);
    atomic_store_explicit(&g_cpu_req_jump, idx, memory_order_release);
    atomic_store_explicit(&g_cpu_req_dirty, true, memory_order_release);
}

int gr2_wifi_emc_clock_count(void) {
    pthread_mutex_lock(&g_perf_lock);
    ensure_default_clock_tables_locked();
    const int n = g_emc_rate_count + 1;
    pthread_mutex_unlock(&g_perf_lock);
    return n;
}

int gr2_wifi_emc_clock_get_index(void) {
    pthread_mutex_lock(&g_perf_lock);
    const int idx = g_emc_cur_idx;
    pthread_mutex_unlock(&g_perf_lock);
    return idx;
}

uint32_t gr2_wifi_emc_clock_mhz_at(int idx) {
    if (idx <= 0) return 0;
    pthread_mutex_lock(&g_perf_lock);
    ensure_default_clock_tables_locked();
    const uint32_t mhz = rate_mhz_at_locked(g_emc_rates, g_emc_rate_count, idx);
    pthread_mutex_unlock(&g_perf_lock);
    return mhz;
}

void gr2_wifi_emc_clock_set_index(int idx) {
    if (idx < 0) idx = 0;
    atomic_store_explicit(&g_emc_req_step, 0, memory_order_release);
    atomic_store_explicit(&g_emc_req_jump, idx, memory_order_release);
    atomic_store_explicit(&g_emc_req_dirty, true, memory_order_release);
}

void gr2_wifi_debug_emit_log(const char *data, size_t len) {
#if GR2_BUILD_DEV
    if (!data || !len || !atomic_load_explicit(&g_started, memory_order_acquire))
        return;
    if (pthread_mutex_trylock(&g_log_lock) != 0)
        return;
    if (len >= LogRingSize) {
        data += len - LogRingSize;
        len = LogRingSize;
    }
    const size_t pos = (size_t)(g_log_write_seq % LogRingSize);
    const size_t first = (LogRingSize - pos < len) ? (LogRingSize - pos) : len;
    memcpy(g_log_ring + pos, data, first);
    if (len > first)
        memcpy(g_log_ring, data + first, len - first);
    g_log_write_seq += len;
    pthread_mutex_unlock(&g_log_lock);
#else
    (void)data;
    (void)len;
#endif
}

#if GR2_BUILD_DEV
static size_t copy_log_since(uint64_t *cursor, char *dst, size_t cap) {
    if (!cap)
        return 0;
    pthread_mutex_lock(&g_log_lock);
    const uint64_t head = g_log_write_seq;
    uint64_t from = *cursor;
    if (head < from || head - from > LogRingSize)
        from = (head > LogRingSize) ? (head - LogRingSize) : 0;
    size_t avail = (size_t)(head - from);
    if (avail > cap)
        avail = cap;
    if (avail) {
        const size_t start = (size_t)(from % LogRingSize);
        const size_t first = (LogRingSize - start < avail) ? (LogRingSize - start) : avail;
        memcpy(dst, g_log_ring + start, first);
        if (avail > first)
            memcpy(dst + first, g_log_ring, avail - first);
        from += avail;
    }
    *cursor = from;
    pthread_mutex_unlock(&g_log_lock);
    return avail;
}

static int set_nonblocking(int fd) {
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0)
        return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static bool send_all(int fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    size_t sent = 0;
    unsigned retries = 0;
    while (sent < len) {
        const ssize_t n = send(fd, p + sent, len - sent, SEND_FLAGS);
        if (n > 0) {
            sent += (size_t)n;
            retries = 0;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            if (++retries > 250)
                return false;
            svcSleepThread(2000000ULL);
            continue;
        }
        return false;
    }
    return true;
}

static bool send_all_binary(int fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    size_t sent = 0;
    while (sent < len) {
        const ssize_t n = send(fd, p + sent, len - sent, SEND_FLAGS);
        if (n > 0) {
            sent += (size_t)n;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(fd, &wfds);
            struct timeval tv = {.tv_sec = 15, .tv_usec = 0};
            const int r = select(fd + 1, NULL, &wfds, NULL, &tv);
            if (r <= 0)
                return false;
            continue;
        }
        return false;
    }
    return true;
}

static void json_escape(const char *src, char *dst, size_t cap) {
    if (!dst || cap == 0)
        return;
    size_t pos = 0;
    if (src) {
        for (const unsigned char *p = (const unsigned char *)src; *p && pos + 2 < cap; ++p) {
            const unsigned char c = *p;
            if (c == '"' || c == '\\') {
                if (pos + 2 >= cap) break;
                dst[pos++] = '\\';
                dst[pos++] = (char)c;
            } else if (c == '\n') {
                if (pos + 2 >= cap) break;
                dst[pos++] = '\\';
                dst[pos++] = 'n';
            } else if (c == '\r') {
                if (pos + 2 >= cap) break;
                dst[pos++] = '\\';
                dst[pos++] = 'r';
            } else if (c == '\t') {
                if (pos + 2 >= cap) break;
                dst[pos++] = '\\';
                dst[pos++] = 't';
            } else if (c >= 0x20) {
                dst[pos++] = (char)c;
            }
        }
    }
    dst[pos] = '\0';
}

static void *screenshot_worker(void *arg) {
    ScreenshotJob *job = (ScreenshotJob *)arg;
    Gr2WifiScreenshotResult res;
    memset(&res, 0, sizeof(res));

    const bool ok = g_hooks.capture_screenshot(&res, 5000u);
    bool tx_ok = true;
    if (!ok || !res.png_bytes || res.png_size == 0) {
        const char *code = res.error_code[0] ? res.error_code : "readback_failed";
        char safe_msg[128];
        size_t j = 0;
        for (const char *s = res.error_msg[0] ? res.error_msg : "screenshot failed";
             *s && j + 1 < sizeof(safe_msg); ++s) {
            safe_msg[j++] = (*s == '\r' || *s == '\n') ? ' ' : *s;
        }
        safe_msg[j] = '\0';
        char line[256];
        const int n = snprintf(line, sizeof(line), "ERR %s %s\n", code, safe_msg);
        if (n > 0)
            tx_ok = send_all_binary(job->fd, line, (size_t)n);
    } else {
        char e_build[96], e_up[64], e_req[64], e_fb[192], e_q[64], e_aa[64];
        json_escape(res.build_id, e_build, sizeof(e_build));
        json_escape(res.upscaler, e_up, sizeof(e_up));
        json_escape(res.requested_upscaler, e_req, sizeof(e_req));
        json_escape(res.fallback_reason, e_fb, sizeof(e_fb));
        json_escape(res.quality, e_q, sizeof(e_q));
        json_escape(res.antialiasing, e_aa, sizeof(e_aa));
        char hdr[1024];
        const int hlen = snprintf(
            hdr, sizeof(hdr),
            "OK {\"bytes\":%zu,\"frame_id\":%llu,\"build_id\":\"%s\",\"upscaler\":\"%s\","
            "\"requested_upscaler\":\"%s\",\"fallback_reason\":\"%s\",\"quality\":\"%s\","
            "\"render_width\":%u,\"render_height\":%u,\"output_width\":%u,\"output_height\":%u,"
            "\"antialiasing\":\"%s\",\"sharpening\":%u}\n",
            res.png_size, (unsigned long long)res.frame_id, e_build, e_up, e_req, e_fb, e_q,
            res.render_width, res.render_height, res.output_width, res.output_height, e_aa,
            res.sharpening);
        if (hlen <= 0 || (size_t)hlen >= sizeof(hdr)) {
            const char *err = "ERR readback_failed screenshot header overflow\n";
            tx_ok = send_all_binary(job->fd, err, strlen(err));
        } else {
            tx_ok = send_all_binary(job->fd, hdr, (size_t)hlen) &&
                    send_all_binary(job->fd, res.png_bytes, res.png_size);
        }
    }

    g_hooks.free_screenshot(&res);
    if (!tx_ok)
        atomic_store_explicit(&job->client->screenshot_close, true, memory_order_release);
    atomic_store_explicit(&g_screenshot_busy, false, memory_order_release);
    atomic_store_explicit(&job->client->in_screenshot, false, memory_order_release);
    atomic_fetch_sub_explicit(&g_screenshot_workers, 1, memory_order_acq_rel);
    free(job);
    return NULL;
}

static void send_str(int fd, const char *s) {
    if (s && *s)
        send_all(fd, s, strlen(s));
}

static int make_tcp_listener(uint16_t port) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    set_nonblocking(fd);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 4) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int make_udp_listener(uint16_t port) {
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    set_nonblocking(fd);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void handle_console_command(ConsoleClient *client, char *cmd, char *scratch, size_t scratch_cap) {
    while (*cmd == ' ' || *cmd == '\t')
        ++cmd;
    size_t len = strlen(cmd);
    while (len > 0 && (cmd[len - 1] == '\r' || cmd[len - 1] == '\n' ||
                       cmd[len - 1] == ' ' || cmd[len - 1] == '\t')) {
        cmd[--len] = '\0';
    }
    if (!len)
        return;

    if (strcmp(cmd, "help") == 0) {
        send_str(client->fd,
                 "GR2port Switch 2 WiFi Debug Console\n"
                 "Commands:\n"
                 "  help                 Show commands\n"
                 "  info                 Runtime / CPU core / base / memory summary\n"
                 "  io                   SD/PSARC streaming I/O throughput and cache stats\n"
                 "  threads              Dump guest thread flight slots\n"
                 "  sample               Sample live guest/host PCs for 150ms\n"
                 "  log                  Dump buffered runtime-live.log (up to 112 KB)\n"
                 "  tail                 Toggle live log stream\n"
                 "  mem <hex_addr> <len> Hex+ASCII dump from guest memory (max 4096)\n"
                 "  readfile <path>      Stream SD file (up to 2 MB)\n"
                 "  clocks               Probe APM mode, CPU/GPU/EMC clocks and SoC temp\n"
                 "  gpuclk [auto|MHz|list] Get/set Switch 2 GPU clock preset\n"
                 "  cpuclk [auto|MHz|list] Get/set Switch 2 CPU clock preset\n"
                 "  emcclk [auto|MHz|list] Get/set Switch 2 EMC memory clock preset\n"
                 "  fpscap [N]           Get/set flip FPS cap (30=exact 30fps, 0=uncapped)\n"
                 "  upscaler [M [Q]]     Get/set upscaler (off|bilinear|fsr1|nis|sgsr2|sgsr2_2pass|fsr3 [native|83|75|quality|balanced|performance|ultra])\n"
                 "  screenshot           Capture lossless PNG frame (OK <JSON>\\n + raw PNG bytes)\n"
                 "  vrr [on|off]         Get/set Switch 2 VRR + 120Hz display mode\n"
                 "  confirm [cross|circle] Get/set menu confirm button (Cross=US, Circle=Asia)\n"
                 "  return               Gracefully stop workers and return to Wi-Fi Launcher\n"
                 "  quit                 Close connection\n");
    } else if (strcmp(cmd, "info") == 0) {
        if (g_hooks.format_info) {
            const size_t n = g_hooks.format_info(scratch, scratch_cap);
            if (n)
                send_all(client->fd, scratch, n);
        } else {
            send_str(client->fd, "info unavailable\n");
        }
    } else if (strcmp(cmd, "io") == 0) {
        if (gr2_app0_format_io_stats) {
            const size_t n = gr2_app0_format_io_stats(scratch, scratch_cap);
            if (n)
                send_all(client->fd, scratch, n);
        } else {
            send_str(client->fd, "io stats unavailable\n");
        }
    } else if (strcmp(cmd, "threads") == 0) {
        if (g_hooks.format_threads) {
            const size_t n = g_hooks.format_threads(scratch, scratch_cap);
            if (n)
                send_all(client->fd, scratch, n);
        } else {
            send_str(client->fd, "threads unavailable\n");
        }
    } else if (strcmp(cmd, "sample") == 0) {
        if (g_hooks.sample_threads) {
            const size_t n = g_hooks.sample_threads(scratch, scratch_cap);
            if (n)
                send_all(client->fd, scratch, n);
        } else {
            send_str(client->fd, "sample unavailable\n");
        }
    } else if (strcmp(cmd, "log") == 0) {
        if (g_hooks.read_live_log) {
            const size_t n = g_hooks.read_live_log(scratch, scratch_cap);
            if (n) {
                send_all(client->fd, scratch, n);
                if (scratch[n - 1] != '\n')
                    send_str(client->fd, "\n");
            } else {
                send_str(client->fd, "(empty live log)\n");
            }
        }
    } else if (strcmp(cmd, "tail") == 0) {
        client->tail_active = !client->tail_active;
        if (client->tail_active) {
            pthread_mutex_lock(&g_log_lock);
            client->tail_seq = g_log_write_seq;
            pthread_mutex_unlock(&g_log_lock);
            send_str(client->fd, "[tail enabled]\n");
        } else {
            send_str(client->fd, "[tail disabled]\n");
        }
    } else if (strncmp(cmd, "mem ", 4) == 0) {
        unsigned long long addr = 0;
        unsigned req_len = 0;
        if (sscanf(cmd + 4, "%llx %u", &addr, &req_len) < 1) {
            send_str(client->fd, "Usage: mem <hex_addr> [len]\n");
            return;
        }
        if (req_len == 0)
            req_len = 64;
        if (req_len > 4096)
            req_len = 4096;
        uint8_t buf[4096];
        if (!g_hooks.read_guest_mem || !g_hooks.read_guest_mem((uint64_t)addr, buf, req_len)) {
            send_str(client->fd, "error: unmapped or invalid guest address range\n");
            return;
        }
        for (unsigned off = 0; off < req_len; off += 16) {
            char row[128];
            int pos = snprintf(row, sizeof(row), "%012llx: ", addr + off);
            for (unsigned i = 0; i < 16; ++i) {
                if (off + i < req_len)
                    pos += snprintf(row + pos, sizeof(row) - (size_t)pos, "%02x ", buf[off + i]);
                else
                    pos += snprintf(row + pos, sizeof(row) - (size_t)pos, "   ");
            }
            row[pos++] = '|';
            for (unsigned i = 0; i < 16 && off + i < req_len; ++i) {
                const uint8_t c = buf[off + i];
                row[pos++] = (c >= 32 && c < 127) ? (char)c : '.';
            }
            row[pos++] = '|';
            row[pos++] = '\n';
            send_all(client->fd, row, (size_t)pos);
        }
    } else if (strncmp(cmd, "readfile ", 9) == 0) {
        const char *path = cmd + 9;
        while (*path == ' ')
            ++path;
        FILE *f = fopen(path, "rb");
        if (!f) {
            char msg[160];
            snprintf(msg, sizeof(msg), "error: cannot open '%s' (errno=%d)\n", path, errno);
            send_str(client->fd, msg);
            return;
        }
        size_t total = 0;
        const size_t limit = 2u * 1024u * 1024u;
        while (total < limit) {
            const size_t chunk = (limit - total < scratch_cap) ? (limit - total) : scratch_cap;
            const size_t got = fread(scratch, 1, chunk, f);
            if (!got)
                break;
            if (!send_all(client->fd, scratch, got))
                break;
            total += got;
        }
        fclose(f);
        send_str(client->fd, "\n[EOF]\n");
    } else if (strcmp(cmd, "clocks") == 0) {
        char out[768];
        int pos = 0;
        const Result apm_rc = apmInitialize();
        ApmPerformanceMode apm_mode = ApmPerformanceMode_Invalid;
        Result apm_mode_rc = apm_rc;
        u32 apm_cfg = 0;
        Result apm_cfg_rc = apm_rc;
        if (R_SUCCEEDED(apm_rc)) {
            apm_mode_rc = apmGetPerformanceMode(&apm_mode);
            if (R_SUCCEEDED(apm_mode_rc))
                apm_cfg_rc = apmGetPerformanceConfiguration(apm_mode, &apm_cfg);
            apmExit();
        }
        pos += snprintf(out + pos, sizeof(out) - (size_t)pos,
                        "apm: init=%#x mode=%d (rc=%#x) cfg=%#x (rc=%#x)\n",
                        apm_rc, (int)apm_mode, apm_mode_rc, apm_cfg, apm_cfg_rc);
        const Result clk_rc = clkrstInitialize();
        pos += snprintf(out + pos, sizeof(out) - (size_t)pos, "clkrst_init=%#x\n", clk_rc);
        if (R_SUCCEEDED(clk_rc)) {
            static const struct { const char *name; PcvModuleId id; } mods[] = {
                {"cpu", PcvModuleId_CpuBus},
                {"gpu", PcvModuleId_GPU},
                {"emc", PcvModuleId_EMC},
            };
            for (size_t i = 0; i < 3 && pos + 64 < (int)sizeof(out); ++i) {
                ClkrstSession s = {0};
                u32 hz = 0;
                const Result orc = clkrstOpenSession(&s, mods[i].id, 3);
                Result grc = orc;
                if (R_SUCCEEDED(orc)) {
                    grc = clkrstGetClockRate(&s, &hz);
                    clkrstCloseSession(&s);
                }
                pos += snprintf(out + pos, sizeof(out) - (size_t)pos,
                                "%s: hz=%u (%.2f MHz) open=%#x get=%#x\n",
                                mods[i].name, hz, (double)hz / 1000000.0, orc, grc);
            }
            clkrstExit();
        }
        const Result ts_rc = tsInitialize();
        float soc_temp = 0.0f;
        Result ts_open_rc = ts_rc, ts_get_rc = ts_rc;
        if (R_SUCCEEDED(ts_rc)) {
            TsSession ts_s = {0};
            ts_open_rc = tsOpenSession(&ts_s, TsDeviceCode_LocationExternal);
            if (R_SUCCEEDED(ts_open_rc)) {
                ts_get_rc = tsSessionGetTemperature(&ts_s, &soc_temp);
                tsSessionClose(&ts_s);
            } else {
                s32 ti = 0;
                ts_get_rc = tsGetTemperature(TsLocation_External, &ti);
                soc_temp = (float)ti;
            }
            tsExit();
        }
        snprintf(out + pos, sizeof(out) - (size_t)pos,
                 "soc_temp=%.1f C (ts_init=%#x open=%#x get=%#x)\n",
                 soc_temp, ts_rc, ts_open_rc, ts_get_rc);
        send_str(client->fd, out);
    } else if (strcmp(cmd, "gpuclk") == 0 || strncmp(cmd, "gpuclk ", 7) == 0) {
        if (cmd[6] == '\0') {
            char msg[192];
            pthread_mutex_lock(&g_perf_lock);
            snprintf(msg, sizeof(msg), "%s\nidx=%d count=%d gpu_hz=%u emc_hz=%u throttled=%u\n",
                     gr2_wifi_perf_status(), g_gpu_cur_idx, g_gpu_rate_count,
                     g_gpu_cur_hz, g_emc_cur_hz, g_gpu_throttled ? 1u : 0u);
            pthread_mutex_unlock(&g_perf_lock);
            send_str(client->fd, msg);
        } else {
            const char *arg = cmd + 7;
            while (*arg == ' ') ++arg;
            if (strcmp(arg, "list") == 0) {
                char msg[1024];
                pthread_mutex_lock(&g_perf_lock);
                int pos = snprintf(msg, sizeof(msg), "cur_idx=%d count=%d\n[0] auto\n",
                                   g_gpu_cur_idx, g_gpu_rate_count);
                for (int i = 0; i < g_gpu_rate_count && pos + 40 < (int)sizeof(msg); ++i) {
                    pos += snprintf(msg + pos, sizeof(msg) - (size_t)pos, "[%d] %.2f MHz (%u)\n",
                                    i + 1, (double)g_gpu_rates[i] / 1000000.0, g_gpu_rates[i]);
                }
                pthread_mutex_unlock(&g_perf_lock);
                send_str(client->fd, msg);
            } else if (strcmp(arg, "auto") == 0 || strcmp(arg, "0") == 0) {
                atomic_store_explicit(&g_gpu_req_step, 0, memory_order_release);
                atomic_store_explicit(&g_gpu_req_jump, 0, memory_order_release);
                atomic_store_explicit(&g_gpu_req_dirty, true, memory_order_release);
                send_str(client->fd, "OK gpuclk=auto\n");
            } else {
                const double mhz = strtod(arg, NULL);
                if (mhz >= 200.0 && mhz <= 1500.0) {
                    const u32 target_hz = (u32)(mhz * 1000000.0 + 0.5);
                    int best_idx = 0;
                    u32 best_diff = UINT32_MAX;
                    pthread_mutex_lock(&g_perf_lock);
                    for (int i = 0; i < g_gpu_rate_count; ++i) {
                        const u32 r = g_gpu_rates[i];
                        const u32 diff = r > target_hz ? r - target_hz : target_hz - r;
                        if (diff < best_diff) {
                            best_diff = diff;
                            best_idx = i + 1;
                        }
                    }
                    const u32 chosen_hz = best_idx > 0 ? g_gpu_rates[best_idx - 1] : 0;
                    pthread_mutex_unlock(&g_perf_lock);
                    if (best_idx > 0) {
                        atomic_store_explicit(&g_gpu_req_step, 0, memory_order_release);
                        atomic_store_explicit(&g_gpu_req_jump, best_idx, memory_order_release);
                        atomic_store_explicit(&g_gpu_req_dirty, true, memory_order_release);
                        char msg[96];
                        snprintf(msg, sizeof(msg), "OK gpuclk=%.2f MHz (idx=%d)\n",
                                 (double)chosen_hz / 1000000.0, best_idx);
                        send_str(client->fd, msg);
                    } else {
                        send_str(client->fd, "ERR no gpu clock rates discovered\n");
                    }
                } else {
                    send_str(client->fd, "Usage: gpuclk [auto|MHz|list]\n");
                }
            }
        }
    } else if (strcmp(cmd, "cpuclk") == 0 || strncmp(cmd, "cpuclk ", 7) == 0) {
        if (cmd[6] == '\0') {
            char msg[192];
            pthread_mutex_lock(&g_perf_lock);
            snprintf(msg, sizeof(msg), "%s\nidx=%d count=%d cpu_hz=%u emc_hz=%u throttled=%u\n",
                     gr2_wifi_cpu_perf_status(), g_cpu_cur_idx, g_cpu_rate_count,
                     g_cpu_cur_hz, g_emc_cur_hz, g_gpu_throttled ? 1u : 0u);
            pthread_mutex_unlock(&g_perf_lock);
            send_str(client->fd, msg);
        } else {
            const char *arg = cmd + 7;
            while (*arg == ' ') ++arg;
            if (strcmp(arg, "list") == 0) {
                char msg[768];
                pthread_mutex_lock(&g_perf_lock);
                int pos = snprintf(msg, sizeof(msg), "cur_idx=%d count=%d\n[0] auto\n",
                                   g_cpu_cur_idx, g_cpu_rate_count);
                for (int i = 0; i < g_cpu_rate_count && pos + 40 < (int)sizeof(msg); ++i) {
                    pos += snprintf(msg + pos, sizeof(msg) - (size_t)pos, "[%d] %.2f MHz (%u)\n",
                                    i + 1, (double)g_cpu_rates[i] / 1000000.0, g_cpu_rates[i]);
                }
                pthread_mutex_unlock(&g_perf_lock);
                send_str(client->fd, msg);
            } else if (strcmp(arg, "auto") == 0 || strcmp(arg, "0") == 0) {
                atomic_store_explicit(&g_cpu_req_step, 0, memory_order_release);
                atomic_store_explicit(&g_cpu_req_jump, 0, memory_order_release);
                atomic_store_explicit(&g_cpu_req_dirty, true, memory_order_release);
                send_str(client->fd, "OK cpuclk=auto\n");
            } else {
                const double mhz = strtod(arg, NULL);
                if (mhz >= 500.0 && mhz <= 2500.0) {
                    const u32 target_hz = (u32)(mhz * 1000000.0 + 0.5);
                    int best_idx = 0;
                    u32 best_diff = UINT32_MAX;
                    pthread_mutex_lock(&g_perf_lock);
                    for (int i = 0; i < g_cpu_rate_count; ++i) {
                        const u32 r = g_cpu_rates[i];
                        const u32 diff = r > target_hz ? r - target_hz : target_hz - r;
                        if (diff < best_diff) {
                            best_diff = diff;
                            best_idx = i + 1;
                        }
                    }
                    const u32 chosen_hz = best_idx > 0 ? g_cpu_rates[best_idx - 1] : 0;
                    pthread_mutex_unlock(&g_perf_lock);
                    if (best_idx > 0) {
                        atomic_store_explicit(&g_cpu_req_step, 0, memory_order_release);
                        atomic_store_explicit(&g_cpu_req_jump, best_idx, memory_order_release);
                        atomic_store_explicit(&g_cpu_req_dirty, true, memory_order_release);
                        char msg[96];
                        snprintf(msg, sizeof(msg), "OK cpuclk=%.2f MHz (idx=%d)\n",
                                 (double)chosen_hz / 1000000.0, best_idx);
                        send_str(client->fd, msg);
                    } else {
                        send_str(client->fd, "ERR no cpu clock rates discovered\n");
                    }
                } else {
                    send_str(client->fd, "Usage: cpuclk [auto|MHz|list]\n");
                }
            }
        }
    } else if (strcmp(cmd, "emcclk") == 0 || strncmp(cmd, "emcclk ", 7) == 0) {
        if (cmd[6] == '\0') {
            char msg[192];
            pthread_mutex_lock(&g_perf_lock);
            snprintf(msg, sizeof(msg), "idx=%d count=%d emc_hz=%u cap_hz=%u throttled=%u\n",
                     g_emc_cur_idx, g_emc_rate_count, g_emc_cur_hz, g_emc_cap_hz,
                     g_gpu_throttled ? 1u : 0u);
            pthread_mutex_unlock(&g_perf_lock);
            send_str(client->fd, msg);
        } else {
            const char *arg = cmd + 7;
            while (*arg == ' ') ++arg;
            if (strcmp(arg, "list") == 0) {
                char msg[512];
                pthread_mutex_lock(&g_perf_lock);
                int pos = snprintf(msg, sizeof(msg), "cur_idx=%d count=%d\n[0] auto\n",
                                   g_emc_cur_idx, g_emc_rate_count);
                for (int i = 0; i < g_emc_rate_count && pos + 40 < (int)sizeof(msg); ++i) {
                    pos += snprintf(msg + pos, sizeof(msg) - (size_t)pos, "[%d] %.2f MHz (%u)\n",
                                    i + 1, (double)g_emc_rates[i] / 1000000.0, g_emc_rates[i]);
                }
                pthread_mutex_unlock(&g_perf_lock);
                send_str(client->fd, msg);
            } else if (strcmp(arg, "auto") == 0 || strcmp(arg, "0") == 0) {
                atomic_store_explicit(&g_emc_req_step, 0, memory_order_release);
                atomic_store_explicit(&g_emc_req_jump, 0, memory_order_release);
                atomic_store_explicit(&g_emc_req_dirty, true, memory_order_release);
                send_str(client->fd, "OK emcclk=auto\n");
            } else {
                const double mhz = strtod(arg, NULL);
                if (mhz >= 200.0 && mhz <= 4500.0) {
                    const u32 target_hz = (u32)(mhz * 1000000.0 + 0.5);
                    int best_idx = 0;
                    u32 best_diff = UINT32_MAX;
                    pthread_mutex_lock(&g_perf_lock);
                    for (int i = 0; i < g_emc_rate_count; ++i) {
                        const u32 r = g_emc_rates[i];
                        const u32 diff = r > target_hz ? r - target_hz : target_hz - r;
                        if (diff < best_diff) {
                            best_diff = diff;
                            best_idx = i + 1;
                        }
                    }
                    const u32 chosen_hz = best_idx > 0 ? g_emc_rates[best_idx - 1] : 0;
                    pthread_mutex_unlock(&g_perf_lock);
                    if (best_idx > 0) {
                        atomic_store_explicit(&g_emc_req_step, 0, memory_order_release);
                        atomic_store_explicit(&g_emc_req_jump, best_idx, memory_order_release);
                        atomic_store_explicit(&g_emc_req_dirty, true, memory_order_release);
                        char msg[96];
                        snprintf(msg, sizeof(msg), "OK emcclk=%.2f MHz (idx=%d)\n",
                                 (double)chosen_hz / 1000000.0, best_idx);
                        send_str(client->fd, msg);
                    } else {
                        send_str(client->fd, "ERR no emc clock rates discovered\n");
                    }
                } else {
                    send_str(client->fd, "Usage: emcclk [auto|MHz|list]\n");
                }
            }
        }
    } else if (strcmp(cmd, "fpscap") == 0 || strncmp(cmd, "fpscap ", 7) == 0) {
        if (cmd[6] == '\0') {
            char msg[96];
            const unsigned cur = g_hooks.get_fps_cap ? g_hooks.get_fps_cap() : 0;
            snprintf(msg, sizeof(msg), "fps_cap=%u\n", cur);
            send_str(client->fd, msg);
        } else {
            unsigned long val = strtoul(cmd + 7, NULL, 10);
            if (val > 240ul) val = 240ul;
            if (g_hooks.set_fps_cap)
                g_hooks.set_fps_cap((unsigned)val);
            char msg[96];
            const unsigned cur = g_hooks.get_fps_cap ? g_hooks.get_fps_cap() : (unsigned)val;
            snprintf(msg, sizeof(msg), "OK fps_cap=%u\n", cur);
            send_str(client->fd, msg);
        }
    } else if (strcmp(cmd, "upscaler") == 0 || strncmp(cmd, "upscaler ", 9) == 0) {
        if (cmd[8] == '\0') {
            if (g_hooks.get_upscaler) {
                const size_t n = g_hooks.get_upscaler(scratch, scratch_cap);
                if (n)
                    send_all(client->fd, scratch, n);
            } else {
                send_str(client->fd, "upscaler hook unavailable\n");
            }
        } else {
            char mode[32] = {0};
            char qual[32] = {0};
            const int parts = sscanf(cmd + 9, "%31s %31s", mode, qual);
            if (parts >= 1 && g_hooks.set_upscaler &&
                g_hooks.set_upscaler(mode, parts >= 2 ? qual : NULL)) {
                send_str(client->fd, "OK ");
                if (g_hooks.get_upscaler) {
                    const size_t n = g_hooks.get_upscaler(scratch, scratch_cap);
                    if (n)
                        send_all(client->fd, scratch, n);
                } else {
                    send_str(client->fd, "\n");
                }
            } else {
                send_str(client->fd, "Usage: upscaler [off|bilinear|fsr1|nis|sgsr2|sgsr2_2pass|fsr3 [native|83|75|quality|balanced|performance|ultra]]\n");
            }
        }
    } else if (strcmp(cmd, "vrr") == 0 || strncmp(cmd, "vrr ", 4) == 0) {
        if (cmd[3] == '\0') {
            uint32_t hz = 60;
            bool active = false;
            if (gr2_horizon_query_display)
                gr2_horizon_query_display(&hz, &active);
            const bool req = gr2_horizon_vrr_requested ? gr2_horizon_vrr_requested() : true;
            char msg[96];
            snprintf(msg, sizeof(msg), "vrr_req=%u active=%u hz=%u\n",
                     req ? 1u : 0u, active ? 1u : 0u, (unsigned)hz);
            send_str(client->fd, msg);
        } else {
            const char *arg = cmd + 4;
            while (*arg == ' ') ++arg;
            bool en = true;
            if (strcmp(arg, "on") == 0 || strcmp(arg, "1") == 0) {
                en = true;
            } else if (strcmp(arg, "off") == 0 || strcmp(arg, "0") == 0) {
                en = false;
            } else {
                send_str(client->fd, "Usage: vrr [on|off]\n");
                return;
            }
            if (gr2_horizon_set_vrr)
                gr2_horizon_set_vrr(en);
            uint32_t hz = 60;
            bool active = false;
            if (gr2_horizon_query_display)
                gr2_horizon_query_display(&hz, &active);
            char msg[96];
            snprintf(msg, sizeof(msg), "OK vrr_req=%u active=%u hz=%u\n",
                     en ? 1u : 0u, active ? 1u : 0u, (unsigned)hz);
            send_str(client->fd, msg);
        }
    } else if (strcmp(cmd, "confirm") == 0 || strncmp(cmd, "confirm ", 8) == 0) {
        if (cmd[7] == '\0') {
            const bool is_cross = gr2_confirm_is_cross ? gr2_confirm_is_cross() : true;
            char msg[64];
            snprintf(msg, sizeof(msg), "confirm=%s\n", is_cross ? "cross" : "circle");
            send_str(client->fd, msg);
        } else {
            const char *arg = cmd + 8;
            while (*arg == ' ') ++arg;
            bool is_cross = true;
            if (strcmp(arg, "cross") == 0 || strcmp(arg, "x") == 0 || strcmp(arg, "X") == 0 ||
                strcmp(arg, "us") == 0) {
                is_cross = true;
            } else if (strcmp(arg, "circle") == 0 || strcmp(arg, "o") == 0 || strcmp(arg, "O") == 0 ||
                       strcmp(arg, "asia") == 0) {
                is_cross = false;
            } else {
                send_str(client->fd, "Usage: confirm [cross|circle]\n");
                return;
            }
            if (gr2_set_confirm_cross)
                gr2_set_confirm_cross(is_cross);
            char msg[64];
            snprintf(msg, sizeof(msg), "OK confirm=%s\n", is_cross ? "cross" : "circle");
            send_str(client->fd, msg);
        }
    } else if (strcmp(cmd, "screenshot") == 0) {
        if (!g_hooks.capture_screenshot || !g_hooks.free_screenshot) {
            send_str(client->fd, "ERR unsupported screenshot hook unavailable\n");
            return;
        }
        if (atomic_exchange_explicit(&g_screenshot_busy, true, memory_order_acq_rel)) {
            send_str(client->fd, "ERR busy another screenshot is in progress\n");
            return;
        }
        ScreenshotJob *job = (ScreenshotJob *)malloc(sizeof(*job));
        if (!job) {
            atomic_store_explicit(&g_screenshot_busy, false, memory_order_release);
            send_str(client->fd, "ERR readback_failed out of memory\n");
            return;
        }
        job->client = client;
        job->fd = client->fd;
        atomic_store_explicit(&client->screenshot_close, false, memory_order_release);
        atomic_store_explicit(&client->in_screenshot, true, memory_order_release);
        atomic_fetch_add_explicit(&g_screenshot_workers, 1, memory_order_acq_rel);
        pthread_t th;
        if (pthread_create(&th, NULL, screenshot_worker, job) != 0) {
            atomic_fetch_sub_explicit(&g_screenshot_workers, 1, memory_order_acq_rel);
            atomic_store_explicit(&client->in_screenshot, false, memory_order_release);
            atomic_store_explicit(&g_screenshot_busy, false, memory_order_release);
            free(job);
            send_str(client->fd, "ERR readback_failed failed to spawn screenshot worker\n");
            return;
        }
        pthread_detach(th);
    } else if (strcmp(cmd, "return") == 0) {
        if (g_hooks.request_return) {
            g_hooks.request_return();
            send_str(client->fd, "OK graceful return to launcher scheduled\n");
        } else {
            send_str(client->fd, "error: return hook unavailable\n");
        }
    } else if (strcmp(cmd, "quit") == 0 || strcmp(cmd, "exit") == 0) {
        send_str(client->fd, "bye\n");
        close(client->fd);
        client->fd = -1;
    } else {
        send_str(client->fd, "unknown command (try 'help')\n");
    }
}

static unsigned hex_val(char c) {
    if (c >= '0' && c <= '9') return (unsigned)(c - '0');
    if (c >= 'a' && c <= 'f') return (unsigned)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (unsigned)(c - 'A' + 10);
    return 0xFFu;
}

static size_t hex_encode(const uint8_t *src, size_t len, char *dst, size_t dst_cap) {
    static const char hex[] = "0123456789abcdef";
    size_t out = 0;
    for (size_t i = 0; i < len && out + 2 < dst_cap; ++i) {
        dst[out++] = hex[(src[i] >> 4) & 0xf];
        dst[out++] = hex[src[i] & 0xf];
    }
    dst[out] = '\0';
    return out;
}

static bool hex_decode(const char *src, size_t hex_len, uint8_t *dst, size_t max_bytes, size_t *out_bytes) {
    if ((hex_len & 1u) != 0 || hex_len / 2 > max_bytes)
        return false;
    for (size_t i = 0; i < hex_len; i += 2) {
        const unsigned hi = hex_val(src[i]);
        const unsigned lo = hex_val(src[i + 1]);
        if (hi > 15u || lo > 15u)
            return false;
        dst[i / 2] = (uint8_t)((hi << 4) | lo);
    }
    *out_bytes = hex_len / 2;
    return true;
}

static void gdb_send_packet(GdbClient *gdb, const char *payload) {
    const size_t len = strlen(payload);
    uint8_t csum = 0;
    for (size_t i = 0; i < len; ++i)
        csum = (uint8_t)(csum + (uint8_t)payload[i]);
    char *pkt = (char *)malloc(len + 8);
    if (!pkt)
        return;
    pkt[0] = '$';
    memcpy(pkt + 1, payload, len);
    snprintf(pkt + 1 + len, 6, "#%02x", csum);
    send_all(gdb->fd, pkt, len + 4);
    free(pkt);
}

static void gdb_handle_packet(GdbClient *gdb, const char *pkt, char *reply, size_t reply_cap,
                              char *scratch, size_t scratch_cap) {
    if (strcmp(pkt, "?") == 0) {
        gdb_send_packet(gdb, "S05");
    } else if (strncmp(pkt, "qSupported", 10) == 0) {
        gdb_send_packet(gdb, "PacketSize=4000;QStartNoAckMode+");
    } else if (strcmp(pkt, "QStartNoAckMode") == 0) {
        gdb->no_ack = true;
        gdb_send_packet(gdb, "OK");
    } else if (strcmp(pkt, "qAttached") == 0) {
        gdb_send_packet(gdb, "1");
    } else if (strcmp(pkt, "qC") == 0) {
        snprintf(reply, reply_cap, "QC%x", gdb->selected_tid ? gdb->selected_tid : 1u);
        gdb_send_packet(gdb, reply);
    } else if (strcmp(pkt, "qfThreadInfo") == 0) {
        unsigned n = g_hooks.thread_count ? g_hooks.thread_count() : 1u;
        if (n == 0) n = 1;
        if (n > 64) n = 64;
        size_t pos = 0;
        reply[pos++] = 'm';
        for (unsigned i = 1; i <= n && pos + 8 < reply_cap; ++i) {
            pos += (size_t)snprintf(reply + pos, reply_cap - pos, "%s%x", i > 1 ? "," : "", i);
        }
        gdb_send_packet(gdb, reply);
    } else if (strcmp(pkt, "qsThreadInfo") == 0) {
        gdb_send_packet(gdb, "l");
    } else if (strncmp(pkt, "qThreadExtraInfo,", 17) == 0) {
        unsigned tid = 1;
        sscanf(pkt + 17, "%x", &tid);
        Gr2WifiThreadInfo info;
        memset(&info, 0, sizeof(info));
        char desc[128];
        if (tid >= 1 && g_hooks.thread_info && g_hooks.thread_info(tid - 1, &info)) {
            const uint64_t base = g_hooks.image_base ? g_hooks.image_base() : 0;
            const uint64_t rva = (base && info.last_guest >= base) ? (info.last_guest - base) : info.last_guest;
            snprintf(desc, sizeof(desc), "%s rva=0x%llx calls=%llu",
                     info.name[0] ? info.name : "thread",
                     (unsigned long long)rva, (unsigned long long)info.calls);
        } else {
            snprintf(desc, sizeof(desc), "thread-%u", tid);
        }
        hex_encode((const uint8_t *)desc, strlen(desc), reply, reply_cap);
        gdb_send_packet(gdb, reply);
    } else if (pkt[0] == 'T') {
        unsigned tid = 1;
        sscanf(pkt + 1, "%x", &tid);
        const unsigned n = g_hooks.thread_count ? g_hooks.thread_count() : 1u;
        gdb_send_packet(gdb, (tid >= 1 && tid <= (n ? n : 1u)) ? "OK" : "E01");
    } else if (pkt[0] == 'H' && (pkt[1] == 'g' || pkt[1] == 'c')) {
        long tid = strtol(pkt + 2, NULL, 16);
        if (tid > 0)
            gdb->selected_tid = (unsigned)tid;
        gdb_send_packet(gdb, "OK");
    } else if (strcmp(pkt, "g") == 0) {
        /* x86-64 GDB g-packet prefix: 16 GPRs (128 bytes) + rip (offset 128) + flags/segs, 160 bytes = 320 hex chars */
        uint8_t regs[160];
        memset(regs, 0, sizeof(regs));
        Gr2WifiThreadInfo info;
        memset(&info, 0, sizeof(info));
        const unsigned idx = gdb->selected_tid > 0 ? gdb->selected_tid - 1 : 0;
        if (g_hooks.thread_info && g_hooks.thread_info(idx, &info)) {
            memcpy(regs + 128, &info.last_guest, sizeof(uint64_t));
        }
        hex_encode(regs, sizeof(regs), reply, reply_cap);
        gdb_send_packet(gdb, reply);
    } else if (pkt[0] == 'p') {
        unsigned reg = 0;
        sscanf(pkt + 1, "%x", &reg);
        uint64_t val = 0;
        if (reg == 16) {
            Gr2WifiThreadInfo info;
            const unsigned idx = gdb->selected_tid > 0 ? gdb->selected_tid - 1 : 0;
            if (g_hooks.thread_info && g_hooks.thread_info(idx, &info))
                val = info.last_guest;
        }
        hex_encode((const uint8_t *)&val, sizeof(val), reply, reply_cap);
        gdb_send_packet(gdb, reply);
    } else if (pkt[0] == 'm') {
        unsigned long long addr = 0;
        unsigned len = 0;
        if (sscanf(pkt + 1, "%llx,%x", &addr, &len) != 2 || len == 0) {
            gdb_send_packet(gdb, "E16");
            return;
        }
        if (len > 4096)
            len = 4096;
        uint8_t *buf = (uint8_t *)scratch;
        if (len > scratch_cap || !g_hooks.read_guest_mem ||
            !g_hooks.read_guest_mem((uint64_t)addr, buf, len)) {
            gdb_send_packet(gdb, "E14");
            return;
        }
        hex_encode(buf, len, reply, reply_cap);
        gdb_send_packet(gdb, reply);
    } else if (pkt[0] == 'M') {
        unsigned long long addr = 0;
        unsigned len = 0;
        const char *colon = strchr(pkt, ':');
        if (!colon || sscanf(pkt + 1, "%llx,%x", &addr, &len) != 2 || len > 2048) {
            gdb_send_packet(gdb, "E16");
            return;
        }
        size_t decoded = 0;
        if (!hex_decode(colon + 1, strlen(colon + 1), (uint8_t *)scratch, scratch_cap, &decoded) ||
            decoded != len || !g_hooks.write_guest_mem ||
            !g_hooks.write_guest_mem((uint64_t)addr, scratch, len)) {
            gdb_send_packet(gdb, "E14");
            return;
        }
        gdb_send_packet(gdb, "OK");
    } else if (strncmp(pkt, "qRcmd,", 6) == 0) {
        char cmd[256];
        size_t cmd_len = 0;
        if (!hex_decode(pkt + 6, strlen(pkt + 6), (uint8_t *)cmd, sizeof(cmd) - 1, &cmd_len)) {
            gdb_send_packet(gdb, "E16");
            return;
        }
        cmd[cmd_len] = '\0';
        size_t out_n = 0;
        if (strcmp(cmd, "info") == 0 && g_hooks.format_info)
            out_n = g_hooks.format_info(scratch, scratch_cap);
        else if (strcmp(cmd, "threads") == 0 && g_hooks.format_threads)
            out_n = g_hooks.format_threads(scratch, scratch_cap);
        else if (strcmp(cmd, "log") == 0 && g_hooks.read_live_log)
            out_n = g_hooks.read_live_log(scratch, scratch_cap);
        else
            out_n = (size_t)snprintf(scratch, scratch_cap, "commands: info, threads, log\n");
        const size_t max_raw = (reply_cap - 1) / 2;
        if (out_n > max_raw)
            out_n = max_raw;
        hex_encode((const uint8_t *)scratch, out_n, reply, reply_cap);
        gdb_send_packet(gdb, reply);
    } else if (pkt[0] == 'D' || pkt[0] == 'k') {
        gdb_send_packet(gdb, "OK");
        close(gdb->fd);
        gdb->fd = -1;
    } else if (pkt[0] == 'c' || pkt[0] == 's') {
        gdb_send_packet(gdb, "S05");
    } else {
        gdb_send_packet(gdb, "");
    }
}

static void pump_gdb_rx(GdbClient *gdb, char *reply, size_t reply_cap,
                        char *scratch, size_t scratch_cap) {
    size_t consumed = 0;
    while (consumed < gdb->rx_len && gdb->fd >= 0) {
        const char ch = gdb->rx_buf[consumed];
        if (ch == '+' || ch == '-') {
            ++consumed;
            continue;
        }
        if (ch == '\x03') {
            ++consumed;
            gdb_send_packet(gdb, "S05");
            continue;
        }
        if (ch != '$') {
            ++consumed;
            continue;
        }
        const char *hash = (const char *)memchr(gdb->rx_buf + consumed + 1, '#',
                                                gdb->rx_len - consumed - 1);
        if (!hash)
            break;
        const size_t hash_off = (size_t)(hash - gdb->rx_buf);
        if (hash_off + 2 >= gdb->rx_len)
            break;
        const size_t payload_len = hash_off - (consumed + 1);
        if (payload_len >= GdbRxMax) {
            consumed = hash_off + 3;
            continue;
        }
        char pkt[GdbRxMax];
        memcpy(pkt, gdb->rx_buf + consumed + 1, payload_len);
        pkt[payload_len] = '\0';
        consumed = hash_off + 3;
        if (!gdb->no_ack)
            send_all(gdb->fd, "+", 1);
        gdb_handle_packet(gdb, pkt, reply, reply_cap, scratch, scratch_cap);
    }
    if (consumed > 0) {
        gdb->rx_len -= consumed;
        if (gdb->rx_len > 0)
            memmove(gdb->rx_buf, gdb->rx_buf + consumed, gdb->rx_len);
    }
}
#endif

static void bind_off_core0(void) {
    u64 host_cores = 0;
    if (R_FAILED(svcGetInfo(&host_cores, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)))
        return;
    u32 allowed[32];
    u32 count = 0;
    u32 mask = 0;
    for (u32 i = 0; i < 32; ++i) {
        if (host_cores & (UINT64_C(1) << i)) {
            allowed[count++] = i;
            mask |= UINT32_C(1) << i;
        }
    }
    if (count > 1) {
        svcSetThreadCoreMask(threadGetSelf()->handle, (s32)allowed[count - 1], mask);
    }
}

static void *wifi_worker_main(void *unused) {
    (void)unused;
    bind_off_core0();

#if GR2_BUILD_DEV
    const Result nifm_rc = nifmInitialize(NifmServiceType_User);
#endif
    const Result apm_mon_rc = apmInitialize();
    const Result psm_mon_rc = psmInitialize();
    const Result clk_mon_rc = clkrstInitialize();
    ClkrstSession cpu_clk_s = {0}, gpu_clk_s = {0}, emc_clk_s = {0};
    const bool cpu_clk_ok = R_SUCCEEDED(clk_mon_rc) && R_SUCCEEDED(clkrstOpenSession(&cpu_clk_s, PcvModuleId_CpuBus, 3));
    const bool gpu_clk_ok = R_SUCCEEDED(clk_mon_rc) && R_SUCCEEDED(clkrstOpenSession(&gpu_clk_s, PcvModuleId_GPU, 3));
    const bool emc_clk_ok = R_SUCCEEDED(clk_mon_rc) && R_SUCCEEDED(clkrstOpenSession(&emc_clk_s, PcvModuleId_EMC, 3));
    const Result ts_mon_rc = tsInitialize();
    TsSession soc_ts_s = {0};
    const bool ts_sess_ok = R_SUCCEEDED(ts_mon_rc) && R_SUCCEEDED(tsOpenSession(&soc_ts_s, TsDeviceCode_LocationExternal));
    u64 last_clocks_ms = 0;

    u32 local_gpu_rates[MaxGpuPerfRates] = {0};
    int local_rate_count = 0;
    if (gpu_clk_ok) {
        u32 raw_rates[32] = {0};
        PcvClockRatesListType ltype = 0;
        s32 rcnt = 0;
        if (R_SUCCEEDED(clkrstGetPossibleClockRates(&gpu_clk_s, raw_rates, 32, &ltype, &rcnt)) &&
            rcnt > 0) {
            if (ltype == PcvClockRatesListType_Range && rcnt >= 2) {
                const u32 lo = raw_rates[0];
                const u32 hi = raw_rates[1];
                const int n_def = (int)(sizeof(kDefaultGpuRates) / sizeof(kDefaultGpuRates[0]));
                for (int i = 0; i < n_def && local_rate_count < MaxGpuPerfRates; ++i) {
                    if (kDefaultGpuRates[i] >= lo && kDefaultGpuRates[i] <= hi)
                        local_gpu_rates[local_rate_count++] = kDefaultGpuRates[i];
                }
            } else if (ltype == PcvClockRatesListType_Discrete) {
                if (rcnt > 32) rcnt = 32;
                for (s32 i = 0; i < rcnt; ++i) {
                    const u32 hz = raw_rates[i];
                    if (hz < 306000000u || hz > 1500000000u)
                        continue;
                    bool dup = false;
                    for (int j = 0; j < local_rate_count; ++j) {
                        if (local_gpu_rates[j] == hz) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup && local_rate_count < MaxGpuPerfRates)
                        local_gpu_rates[local_rate_count++] = hz;
                }
                for (int i = 0; i + 1 < local_rate_count; ++i) {
                    for (int j = i + 1; j < local_rate_count; ++j) {
                        if (local_gpu_rates[j] < local_gpu_rates[i]) {
                            const u32 tmp = local_gpu_rates[i];
                            local_gpu_rates[i] = local_gpu_rates[j];
                            local_gpu_rates[j] = tmp;
                        }
                    }
                }
            }
        }
    }
    if (local_rate_count == 0) {
        local_rate_count = (int)(sizeof(kDefaultGpuRates) / sizeof(kDefaultGpuRates[0]));
        memcpy(local_gpu_rates, kDefaultGpuRates, sizeof(kDefaultGpuRates));
    }

    u32 local_emc_rates[MaxEmcPerfRates] = {0};
    int local_emc_rate_count = 0;
    if (emc_clk_ok) {
        u32 emc_raw[32] = {0};
        PcvClockRatesListType etype = 0;
        s32 ecnt = 0;
        if (R_SUCCEEDED(clkrstGetPossibleClockRates(&emc_clk_s, emc_raw, 32, &etype, &ecnt)) &&
            ecnt > 0) {
            if (etype == PcvClockRatesListType_Range && ecnt >= 2) {
                const u32 lo = emc_raw[0];
                const u32 hi = emc_raw[1];
                const int n_def = (int)(sizeof(kDefaultEmcRates) / sizeof(kDefaultEmcRates[0]));
                for (int i = 0; i < n_def && local_emc_rate_count < MaxEmcPerfRates; ++i) {
                    if (kDefaultEmcRates[i] >= lo && kDefaultEmcRates[i] <= hi)
                        local_emc_rates[local_emc_rate_count++] = kDefaultEmcRates[i];
                }
            } else if (etype == PcvClockRatesListType_Discrete) {
                if (ecnt > 32) ecnt = 32;
                for (s32 i = 0; i < ecnt; ++i) {
                    const u32 hz = emc_raw[i];
                    if (hz < 1600000000u || hz > 4500000000u)
                        continue;
                    bool dup = false;
                    for (int j = 0; j < local_emc_rate_count; ++j) {
                        if (local_emc_rates[j] == hz) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup && local_emc_rate_count < MaxEmcPerfRates)
                        local_emc_rates[local_emc_rate_count++] = hz;
                }
                for (int i = 0; i + 1 < local_emc_rate_count; ++i) {
                    for (int j = i + 1; j < local_emc_rate_count; ++j) {
                        if (local_emc_rates[j] < local_emc_rates[i]) {
                            const u32 tmp = local_emc_rates[i];
                            local_emc_rates[i] = local_emc_rates[j];
                            local_emc_rates[j] = tmp;
                        }
                    }
                }
            }
        }
    }
    if (local_emc_rate_count == 0) {
        local_emc_rate_count = (int)(sizeof(kDefaultEmcRates) / sizeof(kDefaultEmcRates[0]));
        memcpy(local_emc_rates, kDefaultEmcRates, sizeof(kDefaultEmcRates));
    }

    u32 local_cpu_rates[MaxCpuPerfRates] = {0};
    int local_cpu_rate_count = 0;
    if (cpu_clk_ok) {
        u32 cpu_raw[32] = {0};
        PcvClockRatesListType ctype = 0;
        s32 ccnt = 0;
        if (R_SUCCEEDED(clkrstGetPossibleClockRates(&cpu_clk_s, cpu_raw, 32, &ctype, &ccnt)) &&
            ccnt > 0) {
            if (ctype == PcvClockRatesListType_Range && ccnt >= 2) {
                const u32 lo = cpu_raw[0];
                const u32 hi = cpu_raw[1];
                const int n_def = (int)(sizeof(kDefaultCpuRates) / sizeof(kDefaultCpuRates[0]));
                for (int i = 0; i < n_def && local_cpu_rate_count < MaxCpuPerfRates; ++i) {
                    if (kDefaultCpuRates[i] >= lo && kDefaultCpuRates[i] <= hi)
                        local_cpu_rates[local_cpu_rate_count++] = kDefaultCpuRates[i];
                }
            } else if (ctype == PcvClockRatesListType_Discrete) {
                if (ccnt > 32) ccnt = 32;
                for (s32 i = 0; i < ccnt; ++i) {
                    const u32 hz = cpu_raw[i];
                    if (hz < 700000000u || hz > 2400000000u)
                        continue;
                    bool dup = false;
                    for (int j = 0; j < local_cpu_rate_count; ++j) {
                        if (local_cpu_rates[j] == hz) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup && local_cpu_rate_count < MaxCpuPerfRates)
                        local_cpu_rates[local_cpu_rate_count++] = hz;
                }
                for (int i = 0; i + 1 < local_cpu_rate_count; ++i) {
                    for (int j = i + 1; j < local_cpu_rate_count; ++j) {
                        if (local_cpu_rates[j] < local_cpu_rates[i]) {
                            const u32 tmp = local_cpu_rates[i];
                            local_cpu_rates[i] = local_cpu_rates[j];
                            local_cpu_rates[j] = tmp;
                        }
                    }
                }
            }
        }
    }
    if (local_cpu_rate_count == 0) {
        local_cpu_rate_count = (int)(sizeof(kDefaultCpuRates) / sizeof(kDefaultCpuRates[0]));
        memcpy(local_cpu_rates, kDefaultCpuRates, sizeof(kDefaultCpuRates));
    }

    pthread_mutex_lock(&g_perf_lock);
    memcpy(g_gpu_rates, local_gpu_rates, sizeof(local_gpu_rates));
    g_gpu_rate_count = local_rate_count;
    memcpy(g_cpu_rates, local_cpu_rates, sizeof(local_cpu_rates));
    g_cpu_rate_count = local_cpu_rate_count;
    memcpy(g_emc_rates, local_emc_rates, sizeof(local_emc_rates));
    g_emc_rate_count = local_emc_rate_count;
    load_power_profiles_locked(local_cpu_rate_count, local_rate_count, local_emc_rate_count);
    pthread_mutex_unlock(&g_perf_lock);

    int active_power_state = GR2_POWER_BATTERY;
    u32 cur_battery_pct = 100;
    u8 cur_charger_type = 0;
    bool cur_docked = false;
    {
        if (R_SUCCEEDED(apm_mon_rc)) {
            ApmPerformanceMode pm = ApmPerformanceMode_Invalid;
            if (R_SUCCEEDED(apmGetPerformanceMode(&pm))) {
                cur_docked = (pm == ApmPerformanceMode_Boost);
            }
        }
        if (R_SUCCEEDED(psm_mon_rc)) {
            PsmChargerType ct = PsmChargerType_Unconnected;
            u32 bp = 100;
            if (R_SUCCEEDED(psmGetChargerType(&ct))) cur_charger_type = (u8)ct;
            if (R_SUCCEEDED(psmGetBatteryChargePercentage(&bp))) cur_battery_pct = bp;
        }
        active_power_state = cur_docked ? GR2_POWER_DOCKED
                             : (cur_charger_type != PsmChargerType_Unconnected ? GR2_POWER_HANDHELD_AC
                                                                              : GR2_POWER_BATTERY);
    }
    int perf_idx = 0;
    int cpu_perf_idx = 0;
    int emc_perf_idx = 0;
    pthread_mutex_lock(&g_perf_lock);
    g_power_state = active_power_state;
    g_is_docked = cur_docked;
    g_charger_type = cur_charger_type;
    g_battery_pct = cur_battery_pct;
    perf_idx = g_profile_gpu_idx[active_power_state];
    cpu_perf_idx = g_profile_cpu_idx[active_power_state];
    emc_perf_idx = g_profile_emc_idx[active_power_state];
    g_gpu_cur_idx = perf_idx;
    g_cpu_cur_idx = cpu_perf_idx;
    g_emc_cur_idx = emc_perf_idx;
    g_gpu_cap_hz = (perf_idx > 0 && perf_idx <= local_rate_count) ? local_gpu_rates[perf_idx - 1] : 0u;
    g_cpu_cap_hz = (cpu_perf_idx > 0 && cpu_perf_idx <= local_cpu_rate_count) ? local_cpu_rates[cpu_perf_idx - 1] : 0u;
    g_emc_cap_hz = (emc_perf_idx > 0 && emc_perf_idx <= local_emc_rate_count) ? local_emc_rates[emc_perf_idx - 1] : 0u;
    pthread_mutex_unlock(&g_perf_lock);
    bool perf_throttled = false;
    bool gpu_overridden = false;
    bool cpu_overridden = false;
    bool emc_overridden = false;
    u32 base_gpu_hz = 0;
    u32 base_cpu_hz = 0;
    u32 base_emc_hz = 0;
    u32 cur_cpu_hz = 0;
    u32 cur_gpu_hz = 0;
    u32 cur_emc_hz = 0;
    float cur_temp_c = 0.0f;
    if (perf_idx != 0 || cpu_perf_idx != 0 || emc_perf_idx != 0) {
        atomic_store_explicit(&g_profile_dirty, true, memory_order_release);
    }
#if GR2_BUILD_DEV
    const SocketInitConfig sock_cfg = {
        .tcp_tx_buf_size = 0x8000,
        .tcp_rx_buf_size = 0x8000,
        .tcp_tx_buf_max_size = 0x10000,
        .tcp_rx_buf_max_size = 0x10000,
        .udp_tx_buf_size = 0x2400,
        .udp_rx_buf_size = 0x2400,
        .sb_efficiency = 2,
        .num_bsd_sessions = 4,
        .bsd_service_type = BsdServiceType_User,
    };

    bool sock_ready = false;
    int tcp_console = -1;
    int tcp_gdb = -1;
    int udp_disc = -1;

    ConsoleClient clients[MaxConsoleClients];
    for (int i = 0; i < MaxConsoleClients; ++i) {
        memset(&clients[i], 0, sizeof(clients[i]));
        clients[i].fd = -1;
    }
    GdbClient gdb;
    memset(&gdb, 0, sizeof(gdb));
    gdb.fd = -1;
    gdb.selected_tid = 1;

    const size_t scratch_cap = 114688;
    char *scratch = (char *)malloc(scratch_cap);
    char *gdb_reply = (char *)malloc(GdbReplyMax);
    if (!scratch || !gdb_reply) {
        free(scratch);
        free(gdb_reply);
        if (R_SUCCEEDED(nifm_rc))
            nifmExit();
        set_status("WiFi: oom");
        return NULL;
    }

    u32 last_ip = 0;
    u64 last_ip_check_ms = 0;
#endif

    while (!atomic_load_explicit(&g_stop, memory_order_acquire)) {
        const u64 now_ms = armTicksToNs(armGetSystemTick()) / 1000000ULL;
#if GR2_BUILD_DEV
        if (!sock_ready) {
            if (R_SUCCEEDED(socketInitialize(&sock_cfg))) {
                sock_ready = true;
                tcp_console = make_tcp_listener(WifiConsolePort);
                tcp_gdb = make_tcp_listener(WifiGdbPort);
                udp_disc = make_udp_listener(WifiUdpPort);
            } else {
                set_status("WiFi: offline");
                svcSleepThread(1000000000ULL);
                continue;
            }
        }

        if (now_ms - last_ip_check_ms >= 3000ULL || last_ip == 0) {
            last_ip_check_ms = now_ms;
            u32 ip = 0;
            if (R_SUCCEEDED(nifm_rc) && R_SUCCEEDED(nifmGetCurrentIpAddress(&ip)) && ip != 0) {
                if (ip != last_ip) {
                    last_ip = ip;
                    const u8 *b = (const u8 *)&ip;
                    char msg[96];
                    snprintf(msg, sizeof(msg), "WiFi: %u.%u.%u.%u :%d GDB:%d",
                             b[0], b[1], b[2], b[3], WifiConsolePort, WifiGdbPort);
                    set_status(msg);
                }
            } else if (last_ip != 0 || now_ms < 4000ULL) {
                last_ip = 0;
                set_status("WiFi: offline");
            }
        }
#endif

        if (last_clocks_ms == 0 || now_ms - last_clocks_ms >= 1000ULL ||
            atomic_load_explicit(&g_gpu_req_dirty, memory_order_acquire) ||
            atomic_load_explicit(&g_cpu_req_dirty, memory_order_acquire) ||
            atomic_load_explicit(&g_emc_req_dirty, memory_order_acquire) ||
            atomic_load_explicit(&g_profile_dirty, memory_order_acquire)) {
            const bool periodic = (last_clocks_ms == 0 || now_ms - last_clocks_ms >= 1000ULL);
            bool power_state_changed = false;
            if (periodic) {
                last_clocks_ms = now_ms;
                u32 cpu_hz = 0, gpu_hz = 0, emc_hz = 0;
                if (cpu_clk_ok) clkrstGetClockRate(&cpu_clk_s, &cpu_hz);
                if (gpu_clk_ok) clkrstGetClockRate(&gpu_clk_s, &gpu_hz);
                if (emc_clk_ok) clkrstGetClockRate(&emc_clk_s, &emc_hz);
                cur_cpu_hz = cpu_hz;
                cur_gpu_hz = gpu_hz;
                cur_emc_hz = emc_hz;
                float temp_c = 0.0f;
                if (ts_sess_ok) {
                    tsSessionGetTemperature(&soc_ts_s, &temp_c);
                } else if (R_SUCCEEDED(ts_mon_rc)) {
                    s32 ti = 0;
                    if (R_SUCCEEDED(tsGetTemperature(TsLocation_External, &ti)))
                        temp_c = (float)ti;
                }
                cur_temp_c = temp_c;
                if (temp_c >= 75.0f && (perf_idx != 0 || cpu_perf_idx != 0 || emc_perf_idx != 0 ||
                                        gpu_overridden || cpu_overridden || emc_overridden)) {
                    if (gpu_overridden && gpu_clk_ok && base_gpu_hz)
                        clkrstSetClockRate(&gpu_clk_s, base_gpu_hz);
                    if (cpu_overridden && cpu_clk_ok && base_cpu_hz)
                        clkrstSetClockRate(&cpu_clk_s, base_cpu_hz);
                    if (emc_overridden && emc_clk_ok && base_emc_hz)
                        clkrstSetClockRate(&emc_clk_s, base_emc_hz);
                    gpu_overridden = false;
                    cpu_overridden = false;
                    emc_overridden = false;
                    perf_idx = 0;
                    cpu_perf_idx = 0;
                    emc_perf_idx = 0;
                    perf_throttled = true;
                } else if (perf_throttled && temp_c > 0.0f && temp_c < 65.0f) {
                    perf_throttled = false;
                }
                const char *mode_str = "?";
                if (R_SUCCEEDED(apm_mon_rc)) {
                    ApmPerformanceMode pm = ApmPerformanceMode_Invalid;
                    if (R_SUCCEEDED(apmGetPerformanceMode(&pm))) {
                        cur_docked = (pm == ApmPerformanceMode_Boost);
                    }
                }
                if (R_SUCCEEDED(psm_mon_rc)) {
                    PsmChargerType ct = PsmChargerType_Unconnected;
                    u32 bp = 0;
                    if (R_SUCCEEDED(psmGetChargerType(&ct))) cur_charger_type = (u8)ct;
                    if (R_SUCCEEDED(psmGetBatteryChargePercentage(&bp))) cur_battery_pct = bp;
                }
                const int new_power_state = cur_docked ? GR2_POWER_DOCKED
                    : (cur_charger_type != PsmChargerType_Unconnected ? GR2_POWER_HANDHELD_AC
                                                                     : GR2_POWER_BATTERY);
                mode_str = new_power_state == GR2_POWER_DOCKED ? "Dock"
                         : (new_power_state == GR2_POWER_HANDHELD_AC ? "AC" : "Bat");
                if (new_power_state != active_power_state) {
                    active_power_state = new_power_state;
                    power_state_changed = true;
                    if (!gpu_overridden) base_gpu_hz = cpu_hz ? cur_gpu_hz : 0;
                    if (!cpu_overridden) base_cpu_hz = cpu_hz ? cur_cpu_hz : 0;
                    if (!emc_overridden) base_emc_hz = cpu_hz ? cur_emc_hz : 0;
                }
                pthread_mutex_lock(&g_perf_lock);
                g_soc_temp_c = cur_temp_c;
                g_is_docked = cur_docked;
                g_power_state = active_power_state;
                g_charger_type = cur_charger_type;
                g_battery_pct = cur_battery_pct;
                pthread_mutex_unlock(&g_perf_lock);
                char clk_msg[128];
                snprintf(clk_msg, sizeof(clk_msg),
                         "CPU %u | GPU %u | EMC %u MHz | %.1fC [%s %u%%]",
                         (unsigned)(cpu_hz / 1000000u),
                         (unsigned)(gpu_hz / 1000000u),
                         (unsigned)(emc_hz / 1000000u),
                         temp_c, mode_str, (unsigned)cur_battery_pct);
                set_clocks_status(clk_msg);
            }

            const bool prof_dirty = atomic_exchange_explicit(&g_profile_dirty, false, memory_order_acq_rel);
            const bool gpu_dirty = atomic_exchange_explicit(&g_gpu_req_dirty, false, memory_order_acq_rel);
            const bool cpu_dirty = atomic_exchange_explicit(&g_cpu_req_dirty, false, memory_order_acq_rel);
            const bool emc_dirty = atomic_exchange_explicit(&g_emc_req_dirty, false, memory_order_acq_rel);
            if (power_state_changed || prof_dirty || gpu_dirty || cpu_dirty || emc_dirty) {
                pthread_mutex_lock(&g_perf_lock);
                if (power_state_changed || prof_dirty) {
                    perf_idx = g_profile_gpu_idx[active_power_state];
                    cpu_perf_idx = g_profile_cpu_idx[active_power_state];
                    emc_perf_idx = g_profile_emc_idx[active_power_state];
                }
                if (gpu_dirty) {
                    const int jump = atomic_exchange_explicit(&g_gpu_req_jump, -1, memory_order_acq_rel);
                    const int step = atomic_exchange_explicit(&g_gpu_req_step, 0, memory_order_acq_rel);
                    const int total_modes = local_rate_count + 1;
                    if (jump >= 0 && jump < total_modes) {
                        perf_idx = jump;
                    } else if (step != 0 && total_modes > 1) {
                        perf_idx = ((perf_idx + step) % total_modes + total_modes) % total_modes;
                    }
                    g_profile_gpu_idx[active_power_state] = perf_idx;
                }
                if (cpu_dirty) {
                    const int jump = atomic_exchange_explicit(&g_cpu_req_jump, -1, memory_order_acq_rel);
                    const int step = atomic_exchange_explicit(&g_cpu_req_step, 0, memory_order_acq_rel);
                    const int total_modes = local_cpu_rate_count + 1;
                    if (jump >= 0 && jump < total_modes) {
                        cpu_perf_idx = jump;
                    } else if (step != 0 && total_modes > 1) {
                        cpu_perf_idx = ((cpu_perf_idx + step) % total_modes + total_modes) % total_modes;
                    }
                    g_profile_cpu_idx[active_power_state] = cpu_perf_idx;
                }
                if (emc_dirty) {
                    const int jump = atomic_exchange_explicit(&g_emc_req_jump, -1, memory_order_acq_rel);
                    const int step = atomic_exchange_explicit(&g_emc_req_step, 0, memory_order_acq_rel);
                    const int total_modes = local_emc_rate_count + 1;
                    if (jump >= 0 && jump < total_modes) {
                        emc_perf_idx = jump;
                    } else if (step != 0 && total_modes > 1) {
                        emc_perf_idx = ((emc_perf_idx + step) % total_modes + total_modes) % total_modes;
                    }
                    g_profile_emc_idx[active_power_state] = emc_perf_idx;
                }
                if (gpu_dirty || cpu_dirty || emc_dirty) {
                    save_power_profiles_locked();
                }
                pthread_mutex_unlock(&g_perf_lock);

                if (perf_throttled || cur_temp_c >= 75.0f) {
                    if (perf_idx != 0 || cpu_perf_idx != 0 || emc_perf_idx != 0)
                        perf_throttled = true;
                    perf_idx = 0;
                    cpu_perf_idx = 0;
                    emc_perf_idx = 0;
                }
                if (perf_idx == 0) {
                    if (gpu_overridden && gpu_clk_ok && base_gpu_hz)
                        clkrstSetClockRate(&gpu_clk_s, base_gpu_hz);
                    gpu_overridden = false;
                } else if (gpu_clk_ok) {
                    const u32 target_gpu = local_gpu_rates[perf_idx - 1];
                    if (!gpu_overridden) {
                        u32 g = 0;
                        if (R_SUCCEEDED(clkrstGetClockRate(&gpu_clk_s, &g)) && g != 0)
                            base_gpu_hz = g;
                        gpu_overridden = true;
                    }
                    clkrstSetClockRate(&gpu_clk_s, target_gpu);
                }
                if (cpu_perf_idx == 0) {
                    if (cpu_overridden && cpu_clk_ok && base_cpu_hz)
                        clkrstSetClockRate(&cpu_clk_s, base_cpu_hz);
                    cpu_overridden = false;
                } else if (cpu_clk_ok) {
                    const u32 target_cpu = local_cpu_rates[cpu_perf_idx - 1];
                    if (!cpu_overridden) {
                        u32 c = 0;
                        if (R_SUCCEEDED(clkrstGetClockRate(&cpu_clk_s, &c)) && c != 0)
                            base_cpu_hz = c;
                        cpu_overridden = true;
                    }
                    clkrstSetClockRate(&cpu_clk_s, target_cpu);
                }
                if (emc_perf_idx == 0) {
                    if (emc_overridden && emc_clk_ok && base_emc_hz)
                        clkrstSetClockRate(&emc_clk_s, base_emc_hz);
                    emc_overridden = false;
                } else if (emc_clk_ok) {
                    const u32 target_emc = local_emc_rates[emc_perf_idx - 1];
                    if (!emc_overridden) {
                        u32 e = 0;
                        if (R_SUCCEEDED(clkrstGetClockRate(&emc_clk_s, &e)) && e != 0)
                            base_emc_hz = e;
                        emc_overridden = true;
                    }
                    clkrstSetClockRate(&emc_clk_s, target_emc);
                }
                if (cpu_clk_ok) clkrstGetClockRate(&cpu_clk_s, &cur_cpu_hz);
                if (gpu_clk_ok) clkrstGetClockRate(&gpu_clk_s, &cur_gpu_hz);
                if (emc_clk_ok) clkrstGetClockRate(&emc_clk_s, &cur_emc_hz);
            } else if (periodic && !perf_throttled) {
                if (perf_idx > 0 && gpu_clk_ok) {
                    const u32 target_gpu = local_gpu_rates[perf_idx - 1];
                    if (cur_gpu_hz != target_gpu) {
                        clkrstSetClockRate(&gpu_clk_s, target_gpu);
                        clkrstGetClockRate(&gpu_clk_s, &cur_gpu_hz);
                    }
                }
                if (cpu_perf_idx > 0 && cpu_clk_ok) {
                    const u32 target_cpu = local_cpu_rates[cpu_perf_idx - 1];
                    if (cur_cpu_hz != target_cpu) {
                        clkrstSetClockRate(&cpu_clk_s, target_cpu);
                        clkrstGetClockRate(&cpu_clk_s, &cur_cpu_hz);
                    }
                }
                if (emc_perf_idx > 0 && emc_clk_ok) {
                    const u32 target_emc = local_emc_rates[emc_perf_idx - 1];
                    if (cur_emc_hz != target_emc) {
                        clkrstSetClockRate(&emc_clk_s, target_emc);
                        clkrstGetClockRate(&emc_clk_s, &cur_emc_hz);
                    }
                }
            }

            pthread_mutex_lock(&g_perf_lock);
            g_gpu_cur_idx = perf_idx;
            g_cpu_cur_idx = cpu_perf_idx;
            g_emc_cur_idx = emc_perf_idx;
            g_cpu_cur_hz = cur_cpu_hz;
            g_gpu_cur_hz = cur_gpu_hz;
            g_emc_cur_hz = cur_emc_hz;
            g_gpu_cap_hz = (perf_idx > 0 && perf_idx <= local_rate_count) ? local_gpu_rates[perf_idx - 1] : 0u;
            g_cpu_cap_hz = (cpu_perf_idx > 0 && cpu_perf_idx <= local_cpu_rate_count) ? local_cpu_rates[cpu_perf_idx - 1] : 0u;
            g_emc_cap_hz = (emc_perf_idx > 0 && emc_perf_idx <= local_emc_rate_count) ? local_emc_rates[emc_perf_idx - 1] : 0u;
            g_gpu_throttled = perf_throttled;
            pthread_mutex_unlock(&g_perf_lock);

            char perf_msg[128];
            if (perf_throttled) {
                snprintf(perf_msg, sizeof(perf_msg),
                         "THROTTLED (>=75C, %u MHz)",
                         (unsigned)(cur_gpu_hz / 1000000u));
            } else if (perf_idx == 0) {
                snprintf(perf_msg, sizeof(perf_msg),
                         "GPU: Auto (%u MHz) [0/%d]",
                         (unsigned)(cur_gpu_hz / 1000000u), local_rate_count);
            } else {
                const unsigned req_mhz = (unsigned)((local_gpu_rates[perf_idx - 1] + 500000u) / 1000000u);
                snprintf(perf_msg, sizeof(perf_msg),
                         "GPU: %u MHz [%d/%d]",
                         req_mhz, perf_idx, local_rate_count);
            }
            set_perf_status(perf_msg);

            char cpu_perf_msg[128];
            if (perf_throttled) {
                snprintf(cpu_perf_msg, sizeof(cpu_perf_msg),
                         "THROTTLED (>=75C, %u MHz)",
                         (unsigned)(cur_cpu_hz / 1000000u));
            } else if (cpu_perf_idx == 0) {
                snprintf(cpu_perf_msg, sizeof(cpu_perf_msg),
                         "CPU: Auto (%u MHz) [0/%d]",
                         (unsigned)(cur_cpu_hz / 1000000u), local_cpu_rate_count);
            } else {
                const unsigned req_cpu = (unsigned)((local_cpu_rates[cpu_perf_idx - 1] + 500000u) / 1000000u);
                snprintf(cpu_perf_msg, sizeof(cpu_perf_msg),
                         "CPU: %u MHz [%d/%d]",
                         req_cpu, cpu_perf_idx, local_cpu_rate_count);
            }
            set_cpu_perf_status(cpu_perf_msg);
        }

#if GR2_BUILD_DEV
        fd_set rfds;
        FD_ZERO(&rfds);
        int max_fd = -1;
        if (tcp_console >= 0) {
            FD_SET(tcp_console, &rfds);
            if (tcp_console > max_fd) max_fd = tcp_console;
        }
        if (tcp_gdb >= 0) {
            FD_SET(tcp_gdb, &rfds);
            if (tcp_gdb > max_fd) max_fd = tcp_gdb;
        }
        if (udp_disc >= 0) {
            FD_SET(udp_disc, &rfds);
            if (udp_disc > max_fd) max_fd = udp_disc;
        }
        for (int i = 0; i < MaxConsoleClients; ++i) {
            if (clients[i].fd >= 0 &&
                !atomic_load_explicit(&clients[i].in_screenshot, memory_order_acquire)) {
                if (atomic_exchange_explicit(&clients[i].screenshot_close, false,
                                             memory_order_acq_rel)) {
                    close(clients[i].fd);
                    clients[i].fd = -1;
                    continue;
                }
                FD_SET(clients[i].fd, &rfds);
                if (clients[i].fd > max_fd) max_fd = clients[i].fd;
            }
        }
        if (gdb.fd >= 0) {
            FD_SET(gdb.fd, &rfds);
            if (gdb.fd > max_fd) max_fd = gdb.fd;
        }

        if (max_fd < 0) {
            svcSleepThread(200000000ULL);
            continue;
        }

        struct timeval tv = {.tv_sec = 0, .tv_usec = 80000};
        const int ready = select(max_fd + 1, &rfds, NULL, NULL, &tv);

        if (ready > 0) {
            if (udp_disc >= 0 && FD_ISSET(udp_disc, &rfds)) {
                char pkt[64];
                struct sockaddr_in peer;
                socklen_t peer_len = sizeof(peer);
                const ssize_t got = recvfrom(udp_disc, pkt, sizeof(pkt) - 1, 0,
                                             (struct sockaddr *)&peer, &peer_len);
                if (got > 0) {
                    pkt[got] = '\0';
                    if (strncmp(pkt, "GR2DISCOVER", 11) == 0) {
                        const u8 *b = (const u8 *)&last_ip;
                        char resp[96];
                        const int rlen = snprintf(resp, sizeof(resp),
                                                  "GR2PORT ip=%u.%u.%u.%u tcp=%d gdb=%d\n",
                                                  b[0], b[1], b[2], b[3],
                                                  WifiConsolePort, WifiGdbPort);
                        sendto(udp_disc, resp, (size_t)rlen, 0,
                               (struct sockaddr *)&peer, peer_len);
                    }
                }
            }

            if (tcp_console >= 0 && FD_ISSET(tcp_console, &rfds)) {
                const int cfd = accept(tcp_console, NULL, NULL);
                if (cfd >= 0) {
                    set_nonblocking(cfd);
                    int slot = -1;
                    for (int i = 0; i < MaxConsoleClients; ++i) {
                        if (clients[i].fd < 0) {
                            slot = i;
                            break;
                        }
                    }
                    if (slot >= 0) {
                        memset(&clients[slot], 0, sizeof(clients[slot]));
                        clients[slot].fd = cfd;
                        atomic_init(&clients[slot].in_screenshot, false);
                        atomic_init(&clients[slot].screenshot_close, false);
                        send_str(cfd, "GR2port Switch 2 WiFi Debug (type 'help')\n");
                    } else {
                        close(cfd);
                    }
                }
            }

            if (tcp_gdb >= 0 && FD_ISSET(tcp_gdb, &rfds)) {
                const int gfd = accept(tcp_gdb, NULL, NULL);
                if (gfd >= 0) {
                    if (gdb.fd >= 0)
                        close(gdb.fd);
                    set_nonblocking(gfd);
                    int one = 1;
                    setsockopt(gfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
                    memset(&gdb, 0, sizeof(gdb));
                    gdb.fd = gfd;
                    gdb.selected_tid = 1;
                }
            }

            for (int i = 0; i < MaxConsoleClients; ++i) {
                ConsoleClient *c = &clients[i];
                if (c->fd < 0 ||
                    atomic_load_explicit(&c->in_screenshot, memory_order_acquire) ||
                    !FD_ISSET(c->fd, &rfds))
                    continue;
                char tmp[256];
                const ssize_t n = recv(c->fd, tmp, sizeof(tmp), 0);
                if (n <= 0) {
                    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
                        continue;
                    close(c->fd);
                    c->fd = -1;
                    continue;
                }
                for (ssize_t k = 0; k < n && c->fd >= 0; ++k) {
                    const char ch = tmp[k];
                    if (ch == '\n') {
                        c->line[c->line_len] = '\0';
                        handle_console_command(c, c->line, scratch, scratch_cap);
                        c->line_len = 0;
                    } else if (c->line_len + 1 < sizeof(c->line)) {
                        c->line[c->line_len++] = ch;
                    }
                }
            }

            if (gdb.fd >= 0 && FD_ISSET(gdb.fd, &rfds)) {
                const size_t avail = sizeof(gdb.rx_buf) - gdb.rx_len;
                if (avail == 0) {
                    gdb.rx_len = 0;
                } else {
                    const ssize_t n = recv(gdb.fd, gdb.rx_buf + gdb.rx_len, avail, 0);
                    if (n > 0) {
                        gdb.rx_len += (size_t)n;
                        pump_gdb_rx(&gdb, gdb_reply, GdbReplyMax, scratch, scratch_cap);
                    } else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                        close(gdb.fd);
                        gdb.fd = -1;
                    }
                }
            }
        }

        for (int i = 0; i < MaxConsoleClients; ++i) {
            ConsoleClient *c = &clients[i];
            if (c->fd >= 0 && c->tail_active &&
                !atomic_load_explicit(&c->in_screenshot, memory_order_acquire)) {
                const size_t n = copy_log_since(&c->tail_seq, scratch, scratch_cap);
                if (n && !send_all(c->fd, scratch, n)) {
                    close(c->fd);
                    c->fd = -1;
                }
            }
        }
#else
        svcSleepThread(200000000ULL);
#endif
    }

#if GR2_BUILD_DEV
    for (int w = 0; w < 600 && atomic_load_explicit(&g_screenshot_workers, memory_order_acquire) > 0; ++w) {
        svcSleepThread(10000000ULL);
    }
    for (int i = 0; i < MaxConsoleClients; ++i) {
        if (clients[i].fd >= 0)
            close(clients[i].fd);
    }
    if (gdb.fd >= 0)
        close(gdb.fd);
    if (tcp_console >= 0)
        close(tcp_console);
    if (tcp_gdb >= 0)
        close(tcp_gdb);
    if (udp_disc >= 0)
        close(udp_disc);
    if (sock_ready)
        socketExit();
#endif
    if (ts_sess_ok)
        tsSessionClose(&soc_ts_s);
    if (R_SUCCEEDED(ts_mon_rc))
        tsExit();
    if (gpu_overridden && gpu_clk_ok && base_gpu_hz)
        clkrstSetClockRate(&gpu_clk_s, base_gpu_hz);
    if (cpu_overridden && cpu_clk_ok && base_cpu_hz)
        clkrstSetClockRate(&cpu_clk_s, base_cpu_hz);
    if (emc_overridden && emc_clk_ok && base_emc_hz)
        clkrstSetClockRate(&emc_clk_s, base_emc_hz);
    if (cpu_clk_ok) clkrstCloseSession(&cpu_clk_s);
    if (gpu_clk_ok) clkrstCloseSession(&gpu_clk_s);
    if (emc_clk_ok) clkrstCloseSession(&emc_clk_s);
    if (R_SUCCEEDED(clk_mon_rc))
        clkrstExit();
    if (R_SUCCEEDED(apm_mon_rc))
        apmExit();
    if (R_SUCCEEDED(psm_mon_rc))
        psmExit();
#if GR2_BUILD_DEV
    if (R_SUCCEEDED(nifm_rc))
        nifmExit();
    free(scratch);
    free(gdb_reply);
#endif
    set_status("WiFi: stopped");
    return NULL;
}

void gr2_wifi_debug_start(const Gr2WifiDebugHooks *hooks) {
    if (atomic_load_explicit(&g_started, memory_order_acquire))
        return;
    if (hooks)
        g_hooks = *hooks;
    else
        memset(&g_hooks, 0, sizeof(g_hooks));
    atomic_store_explicit(&g_stop, false, memory_order_release);
    set_status("WiFi: starting");
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) == 0) {
        pthread_attr_setstacksize(&attr, 0x20000);
        if (pthread_create(&g_thread, &attr, wifi_worker_main, NULL) == 0)
            atomic_store_explicit(&g_started, true, memory_order_release);
        else
            set_status("WiFi: thread err");
        pthread_attr_destroy(&attr);
    }
}

void gr2_wifi_debug_stop(void) {
    if (!atomic_exchange_explicit(&g_started, false, memory_order_acq_rel))
        return;
    atomic_store_explicit(&g_stop, true, memory_order_release);
    pthread_join(g_thread, NULL);
}

#endif
