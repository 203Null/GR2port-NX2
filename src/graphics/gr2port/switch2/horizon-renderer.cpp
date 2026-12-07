// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "graphics/gr2port/frame_stats.h"
#include "graphics/gr2port/renderer.h"
#include "graphics/gr2port/screenshot.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/upscaler.h"
#include "graphics/gr2port/switch2/horizon-log.h"
#include "graphics/gr2port/switch2/horizon-renderer.h"
#include "graphics/gr2port/switch2/horizon-window.h"

extern "C" {
typedef struct Gr2PowerTelemetry {
    uint32_t cpu_cur_mhz;
    uint32_t cpu_cap_mhz;
    uint32_t gpu_cur_mhz;
    uint32_t gpu_cap_mhz;
    uint32_t emc_cur_mhz;
    uint32_t emc_cap_mhz;
    float soc_temp_c;
    uint32_t battery_pct;
    uint8_t power_state;
    uint8_t charger_type;
    uint8_t thermal_throttled;
    uint8_t _pad;
} Gr2PowerTelemetry;
void gr2_wifi_get_telemetry_ex(Gr2PowerTelemetry* out) __attribute__((weak));
int gr2_wifi_get_power_state(void) __attribute__((weak));
int gr2_wifi_profile_get_cpu(int profile) __attribute__((weak));
void gr2_wifi_profile_set_cpu(int profile, int idx) __attribute__((weak));
int gr2_wifi_profile_get_gpu(int profile) __attribute__((weak));
void gr2_wifi_profile_set_gpu(int profile, int idx) __attribute__((weak));
int gr2_wifi_profile_get_emc(int profile) __attribute__((weak));
void gr2_wifi_profile_set_emc(int profile, int idx) __attribute__((weak));
bool gr2_wifi_profile_get_display(int profile, int* out_res, int* render_res,
                                  int* upscaler_aa, int* sharpen) __attribute__((weak));
void gr2_wifi_profile_set_display(int profile, int out_res, int render_res,
                                  int upscaler_aa, int sharpen) __attribute__((weak));
bool gr2_wifi_profile_get_display_ex(int profile, int* out_res, int* render_scale,
                                     int* upscaler, int* aa_enabled, int* sharpen,
                                     int* fps_cap) __attribute__((weak));
void gr2_wifi_profile_set_display_ex(int profile, int out_res, int render_scale,
                                     int upscaler, int aa_enabled, int sharpen,
                                     int fps_cap) __attribute__((weak));
typedef struct Gr2ProfileGraphics {
    int shadows;
    int fog;
    int ao;
    int fog_shadows;
    int glass_refraction;
    int motion_blur;
    int bloom;
    int outlines;
    int decals;
    int aniso;
    int distortion;
    int half_res_particles;
    int tex_budget_idx;
} Gr2ProfileGraphics;
typedef struct Gr2WorldExtrasConfig {
    int char_lod;
    int env_lod;
    int far_env_lod;
    int obj_distance;
    int more_items;
    int smoke_and_dust;
    int hud_gravity;
    int hud_health;
    int hud_crosshair;
    int exp_speedups;
    int skip_intro;
    int crowd_density;
    int shifter_costume;
    int inf_gravity;
    int inf_special;
    int invincible;
    int inf_gems;
    int stasis_15;
    int unlock_costumes;
    int unlock_gestures;
    int unlock_photo;
    int unlock_dusty;
    int unlock_dlc;
} Gr2WorldExtrasConfig;
bool gr2_wifi_profile_get_graphics(int profile, Gr2ProfileGraphics* out) __attribute__((weak));
void gr2_wifi_profile_set_graphics(int profile, const Gr2ProfileGraphics* in) __attribute__((weak));
void gr2_world_extras_load(void) __attribute__((weak));
void gr2_world_extras_get(Gr2WorldExtrasConfig* out) __attribute__((weak));
void gr2_world_extras_set(const Gr2WorldExtrasConfig* in) __attribute__((weak));
bool gr2_photo_ui_is_hidden(void) __attribute__((weak));
bool gr2_photo_ui_is_camera_out(void) __attribute__((weak));
void gr2_photo_ui_set_hidden(bool hidden) __attribute__((weak));
int gr2_wifi_gpu_clock_count(void) __attribute__((weak));
int gr2_wifi_gpu_clock_get_index(void) __attribute__((weak));
uint32_t gr2_wifi_gpu_clock_mhz_at(int idx) __attribute__((weak));
void gr2_wifi_gpu_clock_set_index(int idx) __attribute__((weak));
int gr2_wifi_cpu_clock_count(void) __attribute__((weak));
int gr2_wifi_cpu_clock_get_index(void) __attribute__((weak));
uint32_t gr2_wifi_cpu_clock_mhz_at(int idx) __attribute__((weak));
void gr2_wifi_cpu_clock_set_index(int idx) __attribute__((weak));
int gr2_wifi_emc_clock_count(void) __attribute__((weak));
int gr2_wifi_emc_clock_get_index(void) __attribute__((weak));
uint32_t gr2_wifi_emc_clock_mhz_at(int idx) __attribute__((weak));
void gr2_wifi_emc_clock_set_index(int idx) __attribute__((weak));
unsigned gr2_get_fps_cap(void) __attribute__((weak));
void gr2_set_fps_cap(unsigned cap) __attribute__((weak));
int gr2_horizon_hud_mode(void) __attribute__((weak));
void gr2_horizon_hud_set_mode(int mode) __attribute__((weak));
bool gr2_pad_ab_swapped(void) __attribute__((weak));
void gr2_pad_set_ab_swapped(bool swapped) __attribute__((weak));
bool gr2_confirm_is_cross(void) __attribute__((weak));
void gr2_set_confirm_cross(bool cross) __attribute__((weak));
int gr2_lang_get_override(char* out_tok, size_t cap) __attribute__((weak));
bool gr2_lang_set_override(const char* tok) __attribute__((weak));
int gr2_region_get_override(char* out_tok, size_t cap) __attribute__((weak));
bool gr2_region_set_override(const char* tok) __attribute__((weak));
}

namespace {
bool started;
bool ready;

const char* UpscalerName(Gr2Port::Settings::Upscaler u) {
    using U = Gr2Port::Settings::Upscaler;
    switch (u) {
    case U::Off: return "off";
    case U::Fsr3: return "fsr3";
    case U::Fsr4: return "fsr4";
    case U::Dlss: return "dlss";
    case U::Xess: return "xess";
    case U::Sgsr2: return "sgsr2";
    case U::Sgsr2TwoPass: return "sgsr2_2pass";
    case U::Bilinear: return "bilinear";
    case U::Fsr1: return "fsr1";
    case U::Nis: return "nis";
    }
    return "unknown";
}

const char* QualityName(Gr2Port::Settings::UpscaleQuality q) {
    using Q = Gr2Port::Settings::UpscaleQuality;
    switch (q) {
    case Q::Native: return "native";
    case Q::Quality: return "quality";
    case Q::Balanced: return "balanced";
    case Q::Performance: return "performance";
    case Q::UltraPerformance: return "ultra_performance";
    case Q::Scale75: return "scale_75";
    case Q::Scale83: return "scale_83";
    }
    return "unknown";
}

void ApplySavedGraphicsProfileOnBoot();
}

extern "C" bool gr2_renderer_open(FILE* log) {
    if (started) {
        return ready;
    }
    started = true;
    gr2_horizon_set_log(log);
    ApplySavedGraphicsProfileOnBoot();
    Gr2Port::Renderer::Start();
    ready = Gr2Port::Renderer::WaitReady();
    return ready;
}

extern "C" void gr2_renderer_set_scene_drawing_enabled(bool enabled) {
    Gr2Port::Renderer::SetSceneDrawingEnabled(enabled);
}

extern "C" void gr2_renderer_size(uint32_t* width, uint32_t* height) {
    gr2_horizon_size(width, height);
}

extern "C" int gr2_renderer_attach(uintptr_t image, Gr2GuestReadable readable, void* context) {
    return ready ? gr2_start_game_capture(image, readable, context) : -1;
}

extern "C" void gr2_renderer_close(void) {
    if (!started) {
        return;
    }
    Gr2Port::Renderer::Stop();
    gr2_horizon_set_log(nullptr);
    ready = false;
}

extern "C" void gr2_renderer_cycle_upscaler(void) {
    using U = Gr2Port::Settings::Upscaler;
    using Q = Gr2Port::Settings::UpscaleQuality;
    struct Preset {
        U upscaler;
        Q quality;
    };
    static constexpr Preset kPresets[] = {
        {U::Off, Q::Native},
        {U::Sgsr2, Q::Quality},
        {U::Sgsr2TwoPass, Q::Quality},
        {U::Fsr3, Q::Quality},
    };
    Gr2Port::Settings::Update([&](Gr2Port::Settings::Values& v) {
        size_t next = 0;
        for (size_t i = 0; i < std::size(kPresets); ++i) {
            if (v.graphics.upscaler == kPresets[i].upscaler) {
                next = (i + 1) % std::size(kPresets);
                break;
            }
        }
        v.graphics.upscaler = kPresets[next].upscaler;
        v.graphics.upscale_quality = kPresets[next].quality;
    });
    Gr2Port::Renderer::SettingsChanged();
}

extern "C" bool gr2_renderer_set_upscaler(const char* mode, const char* quality) {
    using U = Gr2Port::Settings::Upscaler;
    using Q = Gr2Port::Settings::UpscaleQuality;
    if (!mode || !mode[0]) {
        return false;
    }
    U chosen_u{};
    if (std::strcmp(mode, "off") == 0) {
        chosen_u = U::Off;
    } else if (std::strcmp(mode, "sgsr2") == 0 || std::strcmp(mode, "sgsr2_3pass") == 0) {
        chosen_u = U::Sgsr2;
    } else if (std::strcmp(mode, "sgsr2_2pass") == 0) {
        chosen_u = U::Sgsr2TwoPass;
    } else if (std::strcmp(mode, "fsr3") == 0 || std::strcmp(mode, "fsr3.1") == 0) {
        chosen_u = U::Fsr3;
    } else if (std::strcmp(mode, "fsr1") == 0) {
        chosen_u = U::Fsr1;
    } else if (std::strcmp(mode, "nis") == 0) {
        chosen_u = U::Nis;
    } else if (std::strcmp(mode, "bilinear") == 0 || std::strcmp(mode, "fast") == 0) {
        chosen_u = U::Bilinear;
    } else if (std::strcmp(mode, "900p") == 0) {
        chosen_u = U::Bilinear;
        quality = "scale_83";
    } else if (std::strcmp(mode, "810p") == 0) {
        chosen_u = U::Bilinear;
        quality = "scale_75";
    } else if (std::strcmp(mode, "720p") == 0) {
        chosen_u = U::Bilinear;
        quality = "quality";
    } else if (std::strcmp(mode, "540p") == 0) {
        chosen_u = U::Bilinear;
        quality = "performance";
    } else {
        return false;
    }
    bool have_q = false;
    Q chosen_q = Q::Quality;
    if (quality && quality[0]) {
        have_q = true;
        if (std::strcmp(quality, "native") == 0 || std::strcmp(quality, "100") == 0 ||
            std::strcmp(quality, "100%") == 0) {
            chosen_q = Q::Native;
        } else if (std::strcmp(quality, "scale_83") == 0 || std::strcmp(quality, "83") == 0 ||
                   std::strcmp(quality, "83%") == 0 || std::strcmp(quality, "900p") == 0) {
            chosen_q = Q::Scale83;
        } else if (std::strcmp(quality, "scale_75") == 0 || std::strcmp(quality, "75") == 0 ||
                   std::strcmp(quality, "75%") == 0 || std::strcmp(quality, "810p") == 0 ||
                   std::strcmp(quality, "ultra_quality") == 0) {
            chosen_q = Q::Scale75;
        } else if (std::strcmp(quality, "quality") == 0 || std::strcmp(quality, "67") == 0 ||
                   std::strcmp(quality, "67%") == 0) {
            chosen_q = Q::Quality;
        } else if (std::strcmp(quality, "balanced") == 0 || std::strcmp(quality, "59") == 0 ||
                   std::strcmp(quality, "59%") == 0) {
            chosen_q = Q::Balanced;
        } else if (std::strcmp(quality, "performance") == 0 || std::strcmp(quality, "50") == 0 ||
                   std::strcmp(quality, "50%") == 0) {
            chosen_q = Q::Performance;
        } else if (std::strcmp(quality, "ultra") == 0 ||
                   std::strcmp(quality, "ultra_performance") == 0 ||
                   std::strcmp(quality, "33") == 0 || std::strcmp(quality, "33%") == 0) {
            chosen_q = Q::UltraPerformance;
        } else {
            return false;
        }
    }
    Gr2Port::Settings::Update([&](Gr2Port::Settings::Values& v) {
        v.graphics.upscaler = chosen_u;
        if (have_q) {
            v.graphics.upscale_quality = chosen_q;
        }
    });
    Gr2Port::Renderer::SettingsChanged();
    return true;
}

extern "C" size_t gr2_renderer_get_upscaler(char* dst, size_t cap) {
    if (!dst || cap == 0) {
        return 0;
    }
    const auto& g = Gr2Port::Settings::Get().graphics;
    uint32_t out_w = 1920, out_h = 1080;
    gr2_horizon_size(&out_w, &out_h);
    const vk::Extent2D render = Gr2Port::Upscaler::RenderExtent({out_w, out_h});
    const std::string fallback = Gr2Port::Upscaler::FallbackReason();
    int n = 0;
    if (!fallback.empty()) {
        n = std::snprintf(
            dst, cap,
            "upscaler=%s requested=%s quality=%s active=%u render=%ux%u output=%ux%u fallback=%s\n",
            Gr2Port::Upscaler::ActiveKey(), Gr2Port::Upscaler::RequestedKey(),
            QualityName(g.upscale_quality), Gr2Port::Upscaler::Active() ? 1u : 0u, render.width,
            render.height, out_w, out_h, fallback.c_str());
    } else {
        n = std::snprintf(
            dst, cap,
            "upscaler=%s requested=%s quality=%s active=%u render=%ux%u output=%ux%u\n",
            Gr2Port::Upscaler::ActiveKey(), Gr2Port::Upscaler::RequestedKey(),
            QualityName(g.upscale_quality), Gr2Port::Upscaler::Active() ? 1u : 0u, render.width,
            render.height, out_w, out_h);
    }
    return n > 0 ? static_cast<size_t>(std::min<int>(n, static_cast<int>(cap - 1))) : 0;
}

namespace {
using U = Gr2Port::Settings::Upscaler;
using Q = Gr2Port::Settings::UpscaleQuality;
using GQual = Gr2Port::Settings::Quality;

struct UpscaleMenuPreset {
    U upscaler;
    Q quality;
    const char* label;
};

constexpr u32 kOutputWidths[] = {1280u, 1920u, 2560u, 3840u};
constexpr u32 kOutputHeights[] = {720u, 1080u, 1440u, 2160u};
constexpr const char* kOutputLabels[] = {
    "720p (1280x720)",
    "1080p (1920x1080)",
    "1440p (2560x1440)",
    "4K (3840x2160)",
};

constexpr const char* kRenderScaleNames[] = {
    "100% Native",
    "67% Quality",
    "59% Balanced",
    "50% Perf",
    "33% Ultra",
    "75% High",
    "83% Fine",
};

constexpr Q kRenderScaleQualities[] = {
    Q::Native,
    Q::Quality,
    Q::Balanced,
    Q::Performance,
    Q::UltraPerformance,
    Q::Scale75,
    Q::Scale83,
};

// Monotonic descending linear-scale order for UI stepping while keeping indices 0..4 compatible.
constexpr int kRenderScaleMenuOrder[] = {0, 6, 5, 1, 2, 3, 4};

constexpr const char* kUpscalerNames[] = {
    "Off (Bilinear)", "FSR 1 (EASU)", "NIS", "SGSR 2 (3-Pass)", "SGSR 2 (2-Pass)",
    "FSR 3.1",
};

constexpr const char* kPresetNames[] = {
    "Battery Saver", "Balanced", "PS4 Original", "Custom",
};

struct CodeLabel {
    const char* token;
    const char* label;
    int lang_id;
};

constexpr CodeLabel kLangChoices[] = {
    {"auto",   "Auto (System)",     -1},
    {"en",     "English (US)",       1},
    {"en-gb",  "English (UK)",      18},
    {"ja",     "Japanese",           0},
    {"zh-cn",  "Chinese (Simpl.)",  11},
    {"zh-tw",  "Chinese (Trad.)",   10},
    {"ko",     "Korean",             9},
    {"fr",     "French",             2},
    {"de",     "German",             4},
    {"es",     "Spanish",            3},
    {"it",     "Italian",            5},
    {"ru",     "Russian",            8},
    {"pt",     "Portuguese",         7},
    {"nl",     "Dutch",              6},
    {"pl",     "Polish",            16},
    {"pt-br",  "Portuguese (BR)",   17},
    {"es-419", "Spanish (LA)",      20},
};

struct RegionChoice {
    const char* token;
    const char* label;
};

constexpr RegionChoice kRegionChoices[] = {
    {"auto", "Auto (By Lang)"},
    {"E",    "Europe (E)"},
    {"U",    "Americas (U)"},
    {"J",    "Japan (J)"},
    {"Asia", "Asia"},
    {"Free", "China / Free"},
};

constexpr u32 kSharpenChoices[] = {0u, 10u, 20u, 30u, 40u, 50u, 60u, 70u, 80u, 90u, 100u};
constexpr unsigned kFpsCapChoices[] = {30u, 40u, 60u, 90u, 120u, 0u};
constexpr const char* kProfileNames[] = {"Handheld Battery", "Handheld AC", "Docked"};
constexpr GQual kShadowChoices[] = {GQual::Off, GQual::Lowest, GQual::Low, GQual::Medium,
                                    GQual::Original, GQual::High, GQual::Max};
constexpr GQual kAoChoices[] = {GQual::Off, GQual::Medium, GQual::Original};
constexpr GQual kFogChoices[] = {GQual::Off, GQual::Low, GQual::Medium, GQual::Original};
constexpr GQual kMotionBlurChoices[] = {GQual::Off, GQual::Low, GQual::Original};
constexpr u32 kAnisoChoices[] = {0u, 2u, 4u, 8u, 16u};
constexpr u32 kTexBudgetChoices[] = {768u, 1024u, 1536u, 2048u, 2304u, 2560u, 3072u};
constexpr int kDetailPctChoices[] = {400, 200, 150, 100, 75, 50, 25};
constexpr int kFarPctChoices[] = {100, 150, 200};
constexpr int kObjDistPctChoices[] = {200, 150, 100, 75, 50, 25};
constexpr const char* kCrowdDensityNames[] = {"Default", "50% (Half)", "25% (Quarter)", "None"};
constexpr const char* kShifterCostumeNames[] = {
    "Default (Kat)", "Queen Alua", "Raven 2.0", "Raven 1.0", "Night Gale", "The Other",
    "Elektricitie", "Lisa", "Lisa (Later)", "Cecie", "Kali", "Yunica",
    "Yunica (Unmasked)", "Permet", "Permet (Re-color)", "Durga", "Tenebria",
};

std::atomic<bool> g_restart_pending{false};
std::atomic<int> g_last_applied_power_state{-1};

struct MenuDraft {
    int lang_idx = 0;
    int region_idx = 0;
    bool ab_swapped = false;
    bool confirm_cross = true;
    int hud_pos = 0;
    bool logging_enabled = true;
    bool photo_hide_ui = false;
    int edit_profile = 0;
    int profile_out_res[3]{1, 1, 1};
    int profile_render_scale[3]{1, 5, 5};
    int profile_upscaler[3]{4, 3, 3};
    bool profile_aa[3]{true, true, true};
    int profile_sharpen[3]{2, 2, 2};
    int profile_fps_idx[3]{2, 2, 2};
    int profile_cpu_idx[3]{11, 11, 11};
    int profile_gpu_idx[3]{14, 14, 14};
    int profile_emc_idx[3]{3, 3, 3};
    int profile_shadow_idx[3]{3, 3, 3};
    int profile_ao_idx[3]{2, 2, 2};
    int profile_fog_idx[3]{3, 3, 3};
    bool profile_fog_shadows[3]{true, true, true};
    int profile_motion_blur_idx[3]{2, 2, 2};
    bool profile_bloom[3]{true, true, true};
    int profile_outlines[3]{1, 1, 1};
    bool profile_decals[3]{true, true, true};
    bool profile_glass_refraction[3]{true, true, true};
    int profile_aniso_idx[3]{2, 2, 2};
    bool profile_distortion[3]{true, true, true};
    bool profile_half_res_particles[3]{true, true, true};
    int profile_tex_budget_idx[3]{4, 4, 4};
    Gr2WorldExtrasConfig we{};
};

std::atomic<bool> g_settings_menu_open{false};
std::mutex g_settings_menu_mutex;
MenuDraft g_menu_orig{};
MenuDraft g_menu_cur{};
int32_t g_menu_tab = 0;
int32_t g_menu_tab_selected[5]{0, 0, 0, 0, 0};
int32_t g_menu_selected = 0;
int32_t g_menu_action_col = 0;
bool g_menu_need_sync = false;
uint64_t g_menu_prev_held = 0;
bool g_menu_prev_up = false;
bool g_menu_prev_down = false;
bool g_menu_prev_left = false;
bool g_menu_prev_right = false;

template <typename T, size_t N>
int FindIndex(const T (&arr)[N], T val, int fallback) {
    for (size_t i = 0; i < N; ++i) {
        if (arr[i] == val) return static_cast<int>(i);
    }
    return fallback;
}

int OutputResFromSize(u32 w, u32 h) {
    if (h >= 2100u || w >= 3800u) return 3;
    if (h >= 1400u || w >= 2500u) return 2;
    if (h <= 720u || w <= 1280u) return 0;
    return 1;
}

const char* GQualLabel(GQual q) {
    switch (q) {
    case GQual::Off: return "Off";
    case GQual::Lowest: return "Lowest";
    case GQual::Low: return "Low";
    case GQual::Medium: return "Medium";
    case GQual::Original: return "Original";
    case GQual::High: return "High";
    case GQual::Max: return "Max";
    }
    return "Original";
}

int UpscalerToIdx(U u) {
    switch (u) {
    case U::Fsr1: return 1;
    case U::Nis: return 2;
    case U::Sgsr2:
        return 3;
    case U::Sgsr2TwoPass:
        return 4;
    case U::Fsr3:
        return 5;
    default: return 0; // Off or Bilinear
    }
}

int QualityToRenderScaleIdx(U u, Q q) {
    if (u == U::Off) return 0;
    switch (q) {
    case Q::Native: return 0;
    case Q::Quality: return 1;
    case Q::Balanced: return 2;
    case Q::Performance: return 3;
    case Q::UltraPerformance: return 4;
    case Q::Scale75: return 5;
    case Q::Scale83: return 6;
    }
    return 0;
}

void ApplyActiveDisplayProfile(int power_profile, int out_res, int render_scale, int upscaler,
                               bool aa_enabled, int sharpen, int fps_cap,
                               bool force_settings_changed) {
    const int max_out = (power_profile == 2) ? 3 : 1;
    out_res = std::clamp(out_res, 0, max_out);
    render_scale = std::clamp(render_scale, 0, static_cast<int>(std::size(kRenderScaleQualities)) - 1);
    upscaler = std::clamp(upscaler, 0, static_cast<int>(std::size(kUpscalerNames)) - 1);
    sharpen = std::clamp(sharpen, 0, static_cast<int>(std::size(kSharpenChoices)) - 1);

    gr2_horizon_set_output_size(kOutputWidths[out_res], kOutputHeights[out_res]);

    U target_u = U::Off;
    switch (upscaler) {
    case 1: target_u = U::Fsr1; break;
    case 2: target_u = U::Nis; break;
    case 3: target_u = U::Sgsr2; break;
    case 4: target_u = U::Sgsr2TwoPass; break;
    case 5: target_u = U::Fsr3; break;
    default:
        target_u = (render_scale == 0 && sharpen == 0) ? U::Off : U::Bilinear;
        break;
    }
    const Q target_q = kRenderScaleQualities[render_scale];
    const bool is_temporal = (target_u == U::Sgsr2 || target_u == U::Sgsr2TwoPass ||
                              target_u == U::Fsr3);
    const bool target_aa = is_temporal ? false : aa_enabled;
    const u32 target_sharpen = kSharpenChoices[sharpen];

    const auto& cur_g = Gr2Port::Settings::Get().graphics;
    const bool disp_gfx_diff = (cur_g.upscaler != target_u) ||
                               (cur_g.upscale_quality != target_q) ||
                               (cur_g.antialiasing != target_aa) ||
                               (cur_g.upscale_sharpening != target_sharpen);
    if (disp_gfx_diff) {
        Gr2Port::Settings::Update([&](Gr2Port::Settings::Values& v) {
            v.graphics.upscaler = target_u;
            v.graphics.upscale_quality = target_q;
            v.graphics.antialiasing = target_aa;
            v.graphics.upscale_sharpening = target_sharpen;
        });
    }
    if (disp_gfx_diff || force_settings_changed) {
        Gr2Port::Renderer::SettingsChanged();
    }
    if (gr2_set_fps_cap != nullptr) {
        gr2_set_fps_cap(static_cast<unsigned>(fps_cap));
    }
}

int DetectLangIndex() {
    if (gr2_lang_get_override == nullptr) return 0;
    char tok[32]{};
    const int lid = gr2_lang_get_override(tok, sizeof(tok));
    for (size_t i = 0; i < std::size(kLangChoices); ++i) {
        if (std::strcmp(tok, kLangChoices[i].token) == 0) {
            return static_cast<int>(i);
        }
    }
    if (lid >= 0) {
        for (size_t i = 1; i < std::size(kLangChoices); ++i) {
            if (kLangChoices[i].lang_id == lid) {
                return static_cast<int>(i);
            }
        }
    }
    return 0;
}

int DetectRegionIndex() {
    if (gr2_region_get_override == nullptr) return 0;
    char tok[16]{};
    gr2_region_get_override(tok, sizeof(tok));
    for (size_t i = 0; i < std::size(kRegionChoices); ++i) {
        if (std::strcmp(tok, kRegionChoices[i].token) == 0) {
            return static_cast<int>(i);
        }
    }
    return 0;
}

int DetectGraphicsPreset(const MenuDraft& d, int ep) {
    // 0 = Battery Saver, 1 = Balanced, 2 = PS4 Original, 3 = Custom
    if (d.profile_shadow_idx[ep] == 2 && d.profile_fog_idx[ep] == 1 && d.profile_ao_idx[ep] == 0 &&
        !d.profile_fog_shadows[ep] && !d.profile_glass_refraction[ep] &&
        d.profile_motion_blur_idx[ep] == 0 && d.profile_bloom[ep] &&
        d.profile_outlines[ep] == 1 && !d.profile_decals[ep] && !d.profile_distortion[ep] &&
        d.profile_aniso_idx[ep] == 2) {
        return 0;
    }
    if (d.profile_shadow_idx[ep] == 3 && d.profile_fog_idx[ep] == 3 && d.profile_ao_idx[ep] == 2 &&
        d.profile_fog_shadows[ep] && d.profile_glass_refraction[ep] &&
        d.profile_motion_blur_idx[ep] == 2 && d.profile_bloom[ep] &&
        d.profile_outlines[ep] == 1 && d.profile_decals[ep] && d.profile_distortion[ep] &&
        d.profile_aniso_idx[ep] == 2) {
        return 1;
    }
    if (d.profile_shadow_idx[ep] == 4 && d.profile_fog_idx[ep] == 3 && d.profile_ao_idx[ep] == 2 &&
        d.profile_fog_shadows[ep] && d.profile_glass_refraction[ep] &&
        d.profile_motion_blur_idx[ep] == 2 && d.profile_bloom[ep] &&
        d.profile_outlines[ep] == 1 && d.profile_decals[ep] && d.profile_distortion[ep] &&
        d.profile_aniso_idx[ep] == 2) {
        return 2;
    }
    return 3;
}

void ApplyGraphicsPreset(MenuDraft& d, int ep, int preset_idx) {
    switch (preset_idx) {
    case 0: // Battery Saver
        d.profile_shadow_idx[ep] = 2; // Low
        d.profile_fog_idx[ep] = 1;    // Low
        d.profile_ao_idx[ep] = 0;     // Off
        d.profile_fog_shadows[ep] = false;
        d.profile_glass_refraction[ep] = false;
        d.profile_motion_blur_idx[ep] = 0; // Off
        d.profile_bloom[ep] = true;
        d.profile_outlines[ep] = 1;
        d.profile_decals[ep] = false;
        d.profile_distortion[ep] = false;
        d.profile_aniso_idx[ep] = 2; // 4x
        break;
    case 1: // Balanced (Optimal Switch 2)
        d.profile_shadow_idx[ep] = 3; // Medium
        d.profile_fog_idx[ep] = 3;    // Original
        d.profile_ao_idx[ep] = 2;     // Original
        d.profile_fog_shadows[ep] = true;
        d.profile_glass_refraction[ep] = true;
        d.profile_motion_blur_idx[ep] = 2; // Original
        d.profile_bloom[ep] = true;
        d.profile_outlines[ep] = 1;
        d.profile_decals[ep] = true;
        d.profile_distortion[ep] = true;
        d.profile_aniso_idx[ep] = 2; // 4x
        break;
    case 2: // PS4 Original
        d.profile_shadow_idx[ep] = 4; // Original
        d.profile_fog_idx[ep] = 3;    // Original
        d.profile_ao_idx[ep] = 2;     // Original
        d.profile_fog_shadows[ep] = true;
        d.profile_glass_refraction[ep] = true;
        d.profile_motion_blur_idx[ep] = 2; // Original
        d.profile_bloom[ep] = true;
        d.profile_outlines[ep] = 1;
        d.profile_decals[ep] = true;
        d.profile_distortion[ep] = true;
        d.profile_aniso_idx[ep] = 2; // 4x
        break;
    default:
        break;
    }
}

bool ApplyGraphicsStructToSettings(const Gr2ProfileGraphics& raw) {
    const int sh_i = std::clamp(raw.shadows, 0, static_cast<int>(std::size(kShadowChoices)) - 1);
    const int fg_i = std::clamp(raw.fog, 0, static_cast<int>(std::size(kFogChoices)) - 1);
    const int ao_i = std::clamp(raw.ao, 0, static_cast<int>(std::size(kAoChoices)) - 1);
    const bool fg_shd = (raw.fog_shadows != 0);
    const bool glass = (raw.glass_refraction != 0);
    const int mb_i =
        std::clamp(raw.motion_blur, 0, static_cast<int>(std::size(kMotionBlurChoices)) - 1);
    const bool bloom = (raw.bloom != 0);
    const auto outlines =
        static_cast<Gr2Port::Settings::Outlines>(std::clamp(raw.outlines, 0, 2));
    const bool decals = (raw.decals != 0);
    const int aniso_i = std::clamp(raw.aniso, 0, static_cast<int>(std::size(kAnisoChoices)) - 1);
    const bool dist = (raw.distortion != 0);
    const bool half_p = (raw.half_res_particles != 0);
    const int txb_i =
        std::clamp(raw.tex_budget_idx, 0, static_cast<int>(std::size(kTexBudgetChoices)) - 1);
    const u32 txb_mb = kTexBudgetChoices[txb_i];

    const auto& cur = Gr2Port::Settings::Get().graphics;
    const bool changed = (cur.shadows != kShadowChoices[sh_i]) ||
                         (cur.fog != kFogChoices[fg_i]) ||
                         (cur.ambient_occlusion != kAoChoices[ao_i]) ||
                         (cur.fog_shadows != fg_shd) ||
                         (cur.glass_refraction != glass) ||
                         (cur.motion_blur != kMotionBlurChoices[mb_i]) ||
                         (cur.bloom != bloom) ||
                         (cur.outlines != outlines) ||
                         (cur.decals != decals) ||
                         (cur.anisotropic_filtering != kAnisoChoices[aniso_i]) ||
                         (cur.distortion != dist) ||
                         (cur.half_resolution_particles != half_p) ||
                         (cur.texture_streaming_mb != txb_mb);
    if (changed) {
        Gr2Port::Settings::Update([&](Gr2Port::Settings::Values& v) {
            v.graphics.shadows = kShadowChoices[sh_i];
            v.graphics.fog = kFogChoices[fg_i];
            v.graphics.ambient_occlusion = kAoChoices[ao_i];
            v.graphics.fog_shadows = fg_shd;
            v.graphics.glass_refraction = glass;
            v.graphics.motion_blur = kMotionBlurChoices[mb_i];
            v.graphics.bloom = bloom;
            v.graphics.outlines = outlines;
            v.graphics.decals = decals;
            v.graphics.anisotropic_filtering = kAnisoChoices[aniso_i];
            v.graphics.distortion = dist;
            v.graphics.half_resolution_particles = half_p;
            v.graphics.texture_streaming_mb = txb_mb;
        });
    }
    return changed;
}

void ApplySavedGraphicsProfileOnBoot() {
    if (gr2_world_extras_load != nullptr) {
        gr2_world_extras_load();
    }
    if (gr2_world_extras_get != nullptr) {
        Gr2WorldExtrasConfig w{};
        gr2_world_extras_get(&w);
        Gr2Port::Settings::Update([&](Gr2Port::Settings::Values& v) {
            v.graphics.smoke_and_dust = (w.smoke_and_dust != 0);
            v.graphics.hud_gravity_meter = (w.hud_gravity != 0);
            v.graphics.hud_health_bar = (w.hud_health != 0);
            v.graphics.hud_crosshair = (w.hud_crosshair != 0);
            v.display.experimental_speedups = (w.exp_speedups != 0);
        });
    }
    if (gr2_wifi_get_power_state == nullptr || gr2_wifi_profile_get_graphics == nullptr) {
        return;
    }
    const int pwr = std::clamp(gr2_wifi_get_power_state(), 0, 2);
    Gr2ProfileGraphics pg{};
    if (gr2_wifi_profile_get_graphics(pwr, &pg)) {
        ApplyGraphicsStructToSettings(pg);
    }
}

MenuDraft CaptureLiveMenuDraft() {
    const auto& g = Gr2Port::Settings::Get().graphics;
    MenuDraft d{};
    d.lang_idx = DetectLangIndex();
    d.region_idx = DetectRegionIndex();
    d.ab_swapped = gr2_pad_ab_swapped ? gr2_pad_ab_swapped() : false;
    d.confirm_cross = gr2_confirm_is_cross ? gr2_confirm_is_cross() : true;
    d.hud_pos = gr2_horizon_hud_position();
    d.logging_enabled = gr2_logging_enabled();
    d.photo_hide_ui = gr2_photo_ui_is_hidden ? gr2_photo_ui_is_hidden() : false;
    if (gr2_world_extras_get != nullptr) {
        gr2_world_extras_get(&d.we);
    } else {
        d.we.char_lod = 3;
        d.we.env_lod = 3;
        d.we.obj_distance = 2;
        d.we.smoke_and_dust = 1;
        d.we.hud_gravity = 1;
        d.we.hud_health = 1;
        d.we.hud_crosshair = 1;
        d.we.exp_speedups = 1;
    }

    uint32_t out_w = 1920u, out_h = 1080u;
    gr2_horizon_get_output_size(&out_w, &out_h);
    const int live_out = OutputResFromSize(out_w, out_h);
    const int live_up = UpscalerToIdx(g.upscaler);
    const int live_rscale = QualityToRenderScaleIdx(g.upscaler, g.upscale_quality);
    const int live_shp = std::clamp(static_cast<int>(g.upscale_sharpening / 10u), 0,
                                    static_cast<int>(std::size(kSharpenChoices)) - 1);
    const unsigned live_cap = gr2_get_fps_cap ? gr2_get_fps_cap() : 60u;

    const int live_sh = FindIndex(kShadowChoices, g.shadows, 3);
    const int live_ao = FindIndex(kAoChoices, g.ambient_occlusion, 2);
    const int live_fg = FindIndex(kFogChoices, g.fog, 3);
    const int live_mb = FindIndex(kMotionBlurChoices, g.motion_blur, 2);
    const int live_an = FindIndex(kAnisoChoices, g.anisotropic_filtering, 2);
    const int live_txb = FindIndex(kTexBudgetChoices, g.texture_streaming_mb, 4);

    d.edit_profile = gr2_wifi_get_power_state ? std::clamp(gr2_wifi_get_power_state(), 0, 2) : 0;
    for (int p = 0; p < 3; ++p) {
        d.profile_cpu_idx[p] =
            gr2_wifi_profile_get_cpu ? std::max(0, gr2_wifi_profile_get_cpu(p)) : 11;
        d.profile_gpu_idx[p] =
            gr2_wifi_profile_get_gpu ? std::max(0, gr2_wifi_profile_get_gpu(p)) : 14;
        d.profile_emc_idx[p] =
            gr2_wifi_profile_get_emc ? std::max(0, gr2_wifi_profile_get_emc(p)) : 3;
        int ores = 1, rscale = (p == 0 ? 1 : 5), up = (p == 0 ? 4 : 3), aa = 1, shp = 2, fps = 60;
        if (gr2_wifi_profile_get_display_ex &&
            gr2_wifi_profile_get_display_ex(p, &ores, &rscale, &up, &aa, &shp, &fps)) {
            d.profile_out_res[p] = std::clamp(ores, 0, (p == 2) ? 3 : 1);
            d.profile_render_scale[p] =
                std::clamp(rscale, 0, static_cast<int>(std::size(kRenderScaleQualities)) - 1);
            d.profile_upscaler[p] =
                std::clamp(up, 0, static_cast<int>(std::size(kUpscalerNames)) - 1);
            d.profile_aa[p] = (aa != 0);
            d.profile_sharpen[p] = std::clamp(shp, 0, 10);
            d.profile_fps_idx[p] = FindIndex(kFpsCapChoices, static_cast<unsigned>(fps), 2);
        } else {
            d.profile_out_res[p] = std::clamp(live_out, 0, (p == 2) ? 3 : 1);
            d.profile_render_scale[p] = live_rscale;
            d.profile_upscaler[p] = live_up;
            d.profile_aa[p] = g.antialiasing;
            d.profile_sharpen[p] = live_shp;
            d.profile_fps_idx[p] = FindIndex(kFpsCapChoices, live_cap, 2);
        }

        Gr2ProfileGraphics pg{};
        if (gr2_wifi_profile_get_graphics && gr2_wifi_profile_get_graphics(p, &pg)) {
            d.profile_shadow_idx[p] =
                std::clamp(pg.shadows, 0, static_cast<int>(std::size(kShadowChoices)) - 1);
            d.profile_fog_idx[p] =
                std::clamp(pg.fog, 0, static_cast<int>(std::size(kFogChoices)) - 1);
            d.profile_ao_idx[p] =
                std::clamp(pg.ao, 0, static_cast<int>(std::size(kAoChoices)) - 1);
            d.profile_fog_shadows[p] = (pg.fog_shadows != 0);
            d.profile_glass_refraction[p] = (pg.glass_refraction != 0);
            d.profile_motion_blur_idx[p] =
                std::clamp(pg.motion_blur, 0, static_cast<int>(std::size(kMotionBlurChoices)) - 1);
            d.profile_bloom[p] = (pg.bloom != 0);
            d.profile_outlines[p] = std::clamp(pg.outlines, 0, 2);
            d.profile_decals[p] = (pg.decals != 0);
            d.profile_aniso_idx[p] =
                std::clamp(pg.aniso, 0, static_cast<int>(std::size(kAnisoChoices)) - 1);
            d.profile_distortion[p] = (pg.distortion != 0);
            d.profile_half_res_particles[p] = (pg.half_res_particles != 0);
            d.profile_tex_budget_idx[p] =
                std::clamp(pg.tex_budget_idx, 0, static_cast<int>(std::size(kTexBudgetChoices)) - 1);
        } else {
            d.profile_shadow_idx[p] = live_sh;
            d.profile_ao_idx[p] = live_ao;
            d.profile_fog_idx[p] = live_fg;
            d.profile_fog_shadows[p] = g.fog_shadows;
            d.profile_motion_blur_idx[p] = live_mb;
            d.profile_bloom[p] = g.bloom;
            d.profile_outlines[p] = std::clamp(static_cast<int>(g.outlines), 0, 2);
            d.profile_decals[p] = g.decals;
            d.profile_glass_refraction[p] = g.glass_refraction;
            d.profile_aniso_idx[p] = live_an;
            d.profile_distortion[p] = g.distortion;
            d.profile_half_res_particles[p] = g.half_resolution_particles;
            d.profile_tex_budget_idx[p] = live_txb;
        }
    }
    return d;
}

int WrapStep(int cur, int count, int delta) {
    if (count <= 1) return 0;
    return ((cur + delta) % count + count) % count;
}

int32_t TabRowCount(int32_t tab) {
    switch (tab) {
    case 0: return 11; // Performance
    case 1: return 16; // Graphics
    case 2: return 12; // World & Photo
    case 3: return 14; // Extras
    case 4: return 7;  // System
    default: return 11;
    }
}

bool IsMenuRowDisabled(int32_t tab, int32_t row) {
    if (tab == 0 && row == 4) {
        const int ep = std::clamp(g_menu_cur.edit_profile, 0, 2);
        return g_menu_cur.profile_upscaler[ep] >= 3; // Temporal upscalers handle AA themselves.
    }
    if (tab == 2 && row == 0) {
        return !(gr2_photo_ui_is_camera_out && gr2_photo_ui_is_camera_out());
    }
    return false;
}

bool IsProfileDirty(int p) {
    return (g_menu_cur.profile_out_res[p] != g_menu_orig.profile_out_res[p]) ||
           (g_menu_cur.profile_render_scale[p] != g_menu_orig.profile_render_scale[p]) ||
           (g_menu_cur.profile_upscaler[p] != g_menu_orig.profile_upscaler[p]) ||
           (g_menu_cur.profile_aa[p] != g_menu_orig.profile_aa[p]) ||
           (g_menu_cur.profile_sharpen[p] != g_menu_orig.profile_sharpen[p]) ||
           (g_menu_cur.profile_fps_idx[p] != g_menu_orig.profile_fps_idx[p]) ||
           (g_menu_cur.profile_cpu_idx[p] != g_menu_orig.profile_cpu_idx[p]) ||
           (g_menu_cur.profile_gpu_idx[p] != g_menu_orig.profile_gpu_idx[p]) ||
           (g_menu_cur.profile_emc_idx[p] != g_menu_orig.profile_emc_idx[p]) ||
           (g_menu_cur.profile_shadow_idx[p] != g_menu_orig.profile_shadow_idx[p]) ||
           (g_menu_cur.profile_ao_idx[p] != g_menu_orig.profile_ao_idx[p]) ||
           (g_menu_cur.profile_fog_idx[p] != g_menu_orig.profile_fog_idx[p]) ||
           (g_menu_cur.profile_fog_shadows[p] != g_menu_orig.profile_fog_shadows[p]) ||
           (g_menu_cur.profile_motion_blur_idx[p] != g_menu_orig.profile_motion_blur_idx[p]) ||
           (g_menu_cur.profile_bloom[p] != g_menu_orig.profile_bloom[p]) ||
           (g_menu_cur.profile_outlines[p] != g_menu_orig.profile_outlines[p]) ||
           (g_menu_cur.profile_decals[p] != g_menu_orig.profile_decals[p]) ||
           (g_menu_cur.profile_glass_refraction[p] != g_menu_orig.profile_glass_refraction[p]) ||
           (g_menu_cur.profile_aniso_idx[p] != g_menu_orig.profile_aniso_idx[p]) ||
           (g_menu_cur.profile_distortion[p] != g_menu_orig.profile_distortion[p]) ||
           (g_menu_cur.profile_half_res_particles[p] != g_menu_orig.profile_half_res_particles[p]) ||
           (g_menu_cur.profile_tex_budget_idx[p] != g_menu_orig.profile_tex_budget_idx[p]);
}

void StepMenuRow(int32_t tab, int32_t row, int delta) {
    const int32_t count = TabRowCount(tab);
    if (row == count - 1) {
        g_menu_action_col = (g_menu_action_col == 0) ? 1 : 0;
        return;
    }
    if (IsMenuRowDisabled(tab, row)) {
        return;
    }
    if (tab == 0) {
        const int gpu_n = gr2_wifi_gpu_clock_count ? std::max(1, gr2_wifi_gpu_clock_count()) : 1;
        const int cpu_n = gr2_wifi_cpu_clock_count ? std::max(1, gr2_wifi_cpu_clock_count()) : 1;
        const int emc_n = gr2_wifi_emc_clock_count ? std::max(1, gr2_wifi_emc_clock_count()) : 1;
        const int ep = std::clamp(g_menu_cur.edit_profile, 0, 2);
        const int out_count = (ep == 2) ? 4 : 2;
        switch (row) {
        case 0:
            g_menu_cur.edit_profile = WrapStep(g_menu_cur.edit_profile, 3, delta);
            break;
        case 1:
            g_menu_cur.profile_out_res[ep] =
                WrapStep(g_menu_cur.profile_out_res[ep], out_count, delta);
            break;
        case 2: {
            // Strictly independent: never alters Upscaler or Anti-Aliasing.
            const int cur_pos = FindIndex(kRenderScaleMenuOrder, g_menu_cur.profile_render_scale[ep], 0);
            const int nxt_pos = WrapStep(cur_pos, static_cast<int>(std::size(kRenderScaleMenuOrder)), delta);
            g_menu_cur.profile_render_scale[ep] = kRenderScaleMenuOrder[nxt_pos];
            break;
        }
        case 3:
            // Strictly independent: never alters Render Scale or saved Anti-Aliasing.
            g_menu_cur.profile_upscaler[ep] = WrapStep(
                g_menu_cur.profile_upscaler[ep], static_cast<int>(std::size(kUpscalerNames)), delta);
            break;
        case 4:
            g_menu_cur.profile_aa[ep] = !g_menu_cur.profile_aa[ep];
            break;
        case 5:
            g_menu_cur.profile_sharpen[ep] = WrapStep(
                g_menu_cur.profile_sharpen[ep], static_cast<int>(std::size(kSharpenChoices)), delta);
            break;
        case 6:
            g_menu_cur.profile_fps_idx[ep] = WrapStep(
                g_menu_cur.profile_fps_idx[ep], static_cast<int>(std::size(kFpsCapChoices)), delta);
            break;
        case 7:
            g_menu_cur.profile_cpu_idx[ep] = WrapStep(g_menu_cur.profile_cpu_idx[ep], cpu_n, delta);
            break;
        case 8:
            g_menu_cur.profile_gpu_idx[ep] = WrapStep(g_menu_cur.profile_gpu_idx[ep], gpu_n, delta);
            break;
        case 9:
            g_menu_cur.profile_emc_idx[ep] = WrapStep(g_menu_cur.profile_emc_idx[ep], emc_n, delta);
            break;
        default:
            break;
        }
    } else if (tab == 1) {
        const int ep = std::clamp(g_menu_cur.edit_profile, 0, 2);
        switch (row) {
        case 0:
            g_menu_cur.edit_profile = WrapStep(g_menu_cur.edit_profile, 3, delta);
            break;
        case 1: {
            int cur_p = DetectGraphicsPreset(g_menu_cur, ep);
            if (cur_p >= 3) {
                cur_p = (delta >= 0) ? 0 : 2;
            } else {
                cur_p = WrapStep(cur_p, 3, delta);
            }
            ApplyGraphicsPreset(g_menu_cur, ep, cur_p);
            break;
        }
        case 2:
            g_menu_cur.profile_shadow_idx[ep] = WrapStep(
                g_menu_cur.profile_shadow_idx[ep], static_cast<int>(std::size(kShadowChoices)),
                delta);
            break;
        case 3:
            g_menu_cur.profile_fog_idx[ep] = WrapStep(
                g_menu_cur.profile_fog_idx[ep], static_cast<int>(std::size(kFogChoices)), delta);
            break;
        case 4:
            g_menu_cur.profile_ao_idx[ep] = WrapStep(
                g_menu_cur.profile_ao_idx[ep], static_cast<int>(std::size(kAoChoices)), delta);
            break;
        case 5:
            g_menu_cur.profile_fog_shadows[ep] = !g_menu_cur.profile_fog_shadows[ep];
            break;
        case 6:
            g_menu_cur.profile_glass_refraction[ep] = !g_menu_cur.profile_glass_refraction[ep];
            break;
        case 7:
            g_menu_cur.profile_motion_blur_idx[ep] =
                WrapStep(g_menu_cur.profile_motion_blur_idx[ep],
                         static_cast<int>(std::size(kMotionBlurChoices)), delta);
            break;
        case 8:
            g_menu_cur.profile_bloom[ep] = !g_menu_cur.profile_bloom[ep];
            break;
        case 9:
            g_menu_cur.profile_outlines[ep] =
                WrapStep(g_menu_cur.profile_outlines[ep], 3, delta);
            break;
        case 10:
            g_menu_cur.profile_decals[ep] = !g_menu_cur.profile_decals[ep];
            break;
        case 11:
            g_menu_cur.profile_distortion[ep] = !g_menu_cur.profile_distortion[ep];
            break;
        case 12:
            g_menu_cur.profile_half_res_particles[ep] = !g_menu_cur.profile_half_res_particles[ep];
            break;
        case 13:
            g_menu_cur.profile_aniso_idx[ep] = WrapStep(
                g_menu_cur.profile_aniso_idx[ep], static_cast<int>(std::size(kAnisoChoices)),
                delta);
            break;
        case 14:
            g_menu_cur.profile_tex_budget_idx[ep] = WrapStep(
                g_menu_cur.profile_tex_budget_idx[ep],
                static_cast<int>(std::size(kTexBudgetChoices)), delta);
            break;
        default:
            break;
        }
    } else if (tab == 2) {
        switch (row) {
        case 0:
            g_menu_cur.photo_hide_ui = !g_menu_cur.photo_hide_ui;
            break;
        case 1:
            g_menu_cur.we.hud_gravity = g_menu_cur.we.hud_gravity ? 0 : 1;
            break;
        case 2:
            g_menu_cur.we.hud_health = g_menu_cur.we.hud_health ? 0 : 1;
            break;
        case 3:
            g_menu_cur.we.hud_crosshair = g_menu_cur.we.hud_crosshair ? 0 : 1;
            break;
        case 4:
            g_menu_cur.we.smoke_and_dust = g_menu_cur.we.smoke_and_dust ? 0 : 1;
            break;
        case 5:
            g_menu_cur.we.char_lod = WrapStep(
                g_menu_cur.we.char_lod, static_cast<int>(std::size(kDetailPctChoices)), delta);
            break;
        case 6:
            g_menu_cur.we.env_lod = WrapStep(
                g_menu_cur.we.env_lod, static_cast<int>(std::size(kDetailPctChoices)), delta);
            break;
        case 7:
            g_menu_cur.we.far_env_lod = WrapStep(
                g_menu_cur.we.far_env_lod, static_cast<int>(std::size(kFarPctChoices)), delta);
            break;
        case 8:
            g_menu_cur.we.obj_distance = WrapStep(
                g_menu_cur.we.obj_distance, static_cast<int>(std::size(kObjDistPctChoices)),
                delta);
            break;
        case 9:
            g_menu_cur.we.more_items = g_menu_cur.we.more_items ? 0 : 1;
            break;
        case 10:
            g_menu_cur.we.exp_speedups = g_menu_cur.we.exp_speedups ? 0 : 1;
            break;
        default:
            break;
        }
    } else if (tab == 3) {
        switch (row) {
        case 0:
            g_menu_cur.we.skip_intro = g_menu_cur.we.skip_intro ? 0 : 1;
            break;
        case 1:
            g_menu_cur.we.crowd_density = WrapStep(g_menu_cur.we.crowd_density, 4, delta);
            break;
        case 2:
            g_menu_cur.we.shifter_costume = WrapStep(
                g_menu_cur.we.shifter_costume,
                static_cast<int>(std::size(kShifterCostumeNames)), delta);
            break;
        case 3:
            g_menu_cur.we.inf_gravity = g_menu_cur.we.inf_gravity ? 0 : 1;
            break;
        case 4:
            g_menu_cur.we.inf_special = g_menu_cur.we.inf_special ? 0 : 1;
            break;
        case 5:
            g_menu_cur.we.invincible = g_menu_cur.we.invincible ? 0 : 1;
            break;
        case 6:
            g_menu_cur.we.inf_gems = g_menu_cur.we.inf_gems ? 0 : 1;
            break;
        case 7:
            g_menu_cur.we.stasis_15 = g_menu_cur.we.stasis_15 ? 0 : 1;
            break;
        case 8:
            g_menu_cur.we.unlock_costumes = g_menu_cur.we.unlock_costumes ? 0 : 1;
            break;
        case 9:
            g_menu_cur.we.unlock_gestures = g_menu_cur.we.unlock_gestures ? 0 : 1;
            break;
        case 10:
            g_menu_cur.we.unlock_photo = g_menu_cur.we.unlock_photo ? 0 : 1;
            break;
        case 11:
            g_menu_cur.we.unlock_dusty = g_menu_cur.we.unlock_dusty ? 0 : 1;
            break;
        case 12:
            g_menu_cur.we.unlock_dlc = g_menu_cur.we.unlock_dlc ? 0 : 1;
            break;
        default:
            break;
        }
    } else if (tab == 4) {
        switch (row) {
        case 0:
            g_menu_cur.lang_idx =
                WrapStep(g_menu_cur.lang_idx, static_cast<int>(std::size(kLangChoices)), delta);
            break;
        case 1:
            g_menu_cur.region_idx =
                WrapStep(g_menu_cur.region_idx, static_cast<int>(std::size(kRegionChoices)), delta);
            break;
        case 2:
            g_menu_cur.ab_swapped = !g_menu_cur.ab_swapped;
            break;
        case 3:
            g_menu_cur.confirm_cross = !g_menu_cur.confirm_cross;
            break;
        case 4:
            g_menu_cur.hud_pos = (g_menu_cur.hud_pos == 0) ? 1 : 0;
            break;
        case 5:
            g_menu_cur.logging_enabled = !g_menu_cur.logging_enabled;
            break;
        default:
            break;
        }
    }
}

void ApplyMenuDraft() {
    const int live_pwr =
        gr2_wifi_get_power_state ? std::clamp(gr2_wifi_get_power_state(), 0, 2) : 0;

    bool need_restart = false;
    if (g_menu_cur.lang_idx != g_menu_orig.lang_idx && gr2_lang_set_override != nullptr) {
        const int idx = std::clamp(g_menu_cur.lang_idx, 0,
                                   static_cast<int>(std::size(kLangChoices)) - 1);
        gr2_lang_set_override(kLangChoices[idx].token);
        need_restart = true;
    }
    if (g_menu_cur.region_idx != g_menu_orig.region_idx && gr2_region_set_override != nullptr) {
        const int idx = std::clamp(g_menu_cur.region_idx, 0,
                                   static_cast<int>(std::size(kRegionChoices)) - 1);
        gr2_region_set_override(kRegionChoices[idx].token);
        need_restart = true;
    }
    const bool we_restart_changed =
        (g_menu_cur.we.char_lod != g_menu_orig.we.char_lod) ||
        (g_menu_cur.we.env_lod != g_menu_orig.we.env_lod) ||
        (g_menu_cur.we.far_env_lod != g_menu_orig.we.far_env_lod) ||
        (g_menu_cur.we.obj_distance != g_menu_orig.we.obj_distance) ||
        (g_menu_cur.we.more_items != g_menu_orig.we.more_items) ||
        (g_menu_cur.we.exp_speedups != g_menu_orig.we.exp_speedups) ||
        (g_menu_cur.we.skip_intro != g_menu_orig.we.skip_intro) ||
        (g_menu_cur.we.crowd_density != g_menu_orig.we.crowd_density) ||
        (g_menu_cur.we.shifter_costume != g_menu_orig.we.shifter_costume) ||
        (g_menu_cur.we.inf_gravity != g_menu_orig.we.inf_gravity) ||
        (g_menu_cur.we.inf_special != g_menu_orig.we.inf_special) ||
        (g_menu_cur.we.invincible != g_menu_orig.we.invincible) ||
        (g_menu_cur.we.inf_gems != g_menu_orig.we.inf_gems) ||
        (g_menu_cur.we.stasis_15 != g_menu_orig.we.stasis_15) ||
        (g_menu_cur.we.unlock_costumes != g_menu_orig.we.unlock_costumes) ||
        (g_menu_cur.we.unlock_gestures != g_menu_orig.we.unlock_gestures) ||
        (g_menu_cur.we.unlock_photo != g_menu_orig.we.unlock_photo) ||
        (g_menu_cur.we.unlock_dusty != g_menu_orig.we.unlock_dusty) ||
        (g_menu_cur.we.unlock_dlc != g_menu_orig.we.unlock_dlc);
    if (g_menu_cur.profile_half_res_particles[live_pwr] !=
            g_menu_orig.profile_half_res_particles[live_pwr] ||
        we_restart_changed) {
        need_restart = true;
    }
    if (need_restart) {
        g_restart_pending.store(true, std::memory_order_release);
    }

    if (g_menu_cur.photo_hide_ui != g_menu_orig.photo_hide_ui &&
        gr2_photo_ui_set_hidden != nullptr) {
        gr2_photo_ui_set_hidden(g_menu_cur.photo_hide_ui);
    }

    const bool we_changed =
        (std::memcmp(&g_menu_cur.we, &g_menu_orig.we, sizeof(g_menu_cur.we)) != 0);
    if (we_changed) {
        if (gr2_world_extras_set != nullptr) {
            gr2_world_extras_set(&g_menu_cur.we);
        }
        Gr2Port::Settings::Update([&](Gr2Port::Settings::Values& v) {
            v.graphics.smoke_and_dust = (g_menu_cur.we.smoke_and_dust != 0);
            v.graphics.hud_gravity_meter = (g_menu_cur.we.hud_gravity != 0);
            v.graphics.hud_health_bar = (g_menu_cur.we.hud_health != 0);
            v.graphics.hud_crosshair = (g_menu_cur.we.hud_crosshair != 0);
            v.display.experimental_speedups = (g_menu_cur.we.exp_speedups != 0);
        });
    }

    if (g_menu_cur.ab_swapped != g_menu_orig.ab_swapped && gr2_pad_set_ab_swapped != nullptr) {
        gr2_pad_set_ab_swapped(g_menu_cur.ab_swapped);
    }
    if (g_menu_cur.confirm_cross != g_menu_orig.confirm_cross && gr2_set_confirm_cross != nullptr) {
        gr2_set_confirm_cross(g_menu_cur.confirm_cross);
    }
    if (g_menu_cur.hud_pos != g_menu_orig.hud_pos) {
        gr2_horizon_hud_set_position(g_menu_cur.hud_pos);
    }
    if (g_menu_cur.logging_enabled != g_menu_orig.logging_enabled) {
        gr2_set_logging_enabled(g_menu_cur.logging_enabled);
    }

    auto profile_gfx_dirty = [&](int p) {
        return (g_menu_cur.profile_shadow_idx[p] != g_menu_orig.profile_shadow_idx[p]) ||
               (g_menu_cur.profile_ao_idx[p] != g_menu_orig.profile_ao_idx[p]) ||
               (g_menu_cur.profile_fog_idx[p] != g_menu_orig.profile_fog_idx[p]) ||
               (g_menu_cur.profile_fog_shadows[p] != g_menu_orig.profile_fog_shadows[p]) ||
               (g_menu_cur.profile_motion_blur_idx[p] != g_menu_orig.profile_motion_blur_idx[p]) ||
               (g_menu_cur.profile_bloom[p] != g_menu_orig.profile_bloom[p]) ||
               (g_menu_cur.profile_outlines[p] != g_menu_orig.profile_outlines[p]) ||
               (g_menu_cur.profile_decals[p] != g_menu_orig.profile_decals[p]) ||
               (g_menu_cur.profile_glass_refraction[p] !=
                g_menu_orig.profile_glass_refraction[p]) ||
               (g_menu_cur.profile_aniso_idx[p] != g_menu_orig.profile_aniso_idx[p]) ||
               (g_menu_cur.profile_distortion[p] != g_menu_orig.profile_distortion[p]) ||
               (g_menu_cur.profile_half_res_particles[p] !=
                g_menu_orig.profile_half_res_particles[p]) ||
               (g_menu_cur.profile_tex_budget_idx[p] != g_menu_orig.profile_tex_budget_idx[p]);
    };

    for (int p = 0; p < 3; ++p) {
        if (g_menu_cur.profile_cpu_idx[p] != g_menu_orig.profile_cpu_idx[p] &&
            gr2_wifi_profile_set_cpu) {
            gr2_wifi_profile_set_cpu(p, g_menu_cur.profile_cpu_idx[p]);
        }
        if (g_menu_cur.profile_gpu_idx[p] != g_menu_orig.profile_gpu_idx[p] &&
            gr2_wifi_profile_set_gpu) {
            gr2_wifi_profile_set_gpu(p, g_menu_cur.profile_gpu_idx[p]);
        }
        if (g_menu_cur.profile_emc_idx[p] != g_menu_orig.profile_emc_idx[p] &&
            gr2_wifi_profile_set_emc) {
            gr2_wifi_profile_set_emc(p, g_menu_cur.profile_emc_idx[p]);
        }
        const bool p_disp_dirty =
            (g_menu_cur.profile_out_res[p] != g_menu_orig.profile_out_res[p]) ||
            (g_menu_cur.profile_render_scale[p] != g_menu_orig.profile_render_scale[p]) ||
            (g_menu_cur.profile_upscaler[p] != g_menu_orig.profile_upscaler[p]) ||
            (g_menu_cur.profile_aa[p] != g_menu_orig.profile_aa[p]) ||
            (g_menu_cur.profile_sharpen[p] != g_menu_orig.profile_sharpen[p]) ||
            (g_menu_cur.profile_fps_idx[p] != g_menu_orig.profile_fps_idx[p]);
        if (p_disp_dirty && gr2_wifi_profile_set_display_ex != nullptr) {
            gr2_wifi_profile_set_display_ex(
                p, g_menu_cur.profile_out_res[p], g_menu_cur.profile_render_scale[p],
                g_menu_cur.profile_upscaler[p], g_menu_cur.profile_aa[p] ? 1 : 0,
                g_menu_cur.profile_sharpen[p],
                static_cast<int>(kFpsCapChoices[g_menu_cur.profile_fps_idx[p]]));
        }
        if (profile_gfx_dirty(p) && gr2_wifi_profile_set_graphics != nullptr) {
            const Gr2ProfileGraphics pg{
                .shadows = g_menu_cur.profile_shadow_idx[p],
                .fog = g_menu_cur.profile_fog_idx[p],
                .ao = g_menu_cur.profile_ao_idx[p],
                .fog_shadows = g_menu_cur.profile_fog_shadows[p] ? 1 : 0,
                .glass_refraction = g_menu_cur.profile_glass_refraction[p] ? 1 : 0,
                .motion_blur = g_menu_cur.profile_motion_blur_idx[p],
                .bloom = g_menu_cur.profile_bloom[p] ? 1 : 0,
                .outlines = std::clamp(g_menu_cur.profile_outlines[p], 0, 2),
                .decals = g_menu_cur.profile_decals[p] ? 1 : 0,
                .aniso = g_menu_cur.profile_aniso_idx[p],
                .distortion = g_menu_cur.profile_distortion[p] ? 1 : 0,
                .half_res_particles = g_menu_cur.profile_half_res_particles[p] ? 1 : 0,
                .tex_budget_idx = g_menu_cur.profile_tex_budget_idx[p],
            };
            gr2_wifi_profile_set_graphics(p, &pg);
        }
    }

    g_last_applied_power_state.store(live_pwr, std::memory_order_release);

    const bool quality_changed = profile_gfx_dirty(live_pwr);
    if (quality_changed) {
        Gr2Port::Settings::Update([&](Gr2Port::Settings::Values& v) {
            v.graphics.shadows = kShadowChoices[g_menu_cur.profile_shadow_idx[live_pwr]];
            v.graphics.ambient_occlusion = kAoChoices[g_menu_cur.profile_ao_idx[live_pwr]];
            v.graphics.fog = kFogChoices[g_menu_cur.profile_fog_idx[live_pwr]];
            v.graphics.fog_shadows = g_menu_cur.profile_fog_shadows[live_pwr];
            v.graphics.motion_blur =
                kMotionBlurChoices[g_menu_cur.profile_motion_blur_idx[live_pwr]];
            v.graphics.bloom = g_menu_cur.profile_bloom[live_pwr];
            v.graphics.outlines = static_cast<Gr2Port::Settings::Outlines>(
                std::clamp(g_menu_cur.profile_outlines[live_pwr], 0, 2));
            v.graphics.decals = g_menu_cur.profile_decals[live_pwr];
            v.graphics.glass_refraction = g_menu_cur.profile_glass_refraction[live_pwr];
            v.graphics.anisotropic_filtering =
                kAnisoChoices[g_menu_cur.profile_aniso_idx[live_pwr]];
            v.graphics.distortion = g_menu_cur.profile_distortion[live_pwr];
            v.graphics.half_resolution_particles =
                g_menu_cur.profile_half_res_particles[live_pwr];
            v.graphics.texture_streaming_mb =
                kTexBudgetChoices[g_menu_cur.profile_tex_budget_idx[live_pwr]];
        });
    }

    const bool live_disp_dirty =
        (g_menu_cur.profile_out_res[live_pwr] != g_menu_orig.profile_out_res[live_pwr]) ||
        (g_menu_cur.profile_render_scale[live_pwr] != g_menu_orig.profile_render_scale[live_pwr]) ||
        (g_menu_cur.profile_upscaler[live_pwr] != g_menu_orig.profile_upscaler[live_pwr]) ||
        (g_menu_cur.profile_aa[live_pwr] != g_menu_orig.profile_aa[live_pwr]) ||
        (g_menu_cur.profile_sharpen[live_pwr] != g_menu_orig.profile_sharpen[live_pwr]) ||
        (g_menu_cur.profile_fps_idx[live_pwr] != g_menu_orig.profile_fps_idx[live_pwr]);
    if (live_disp_dirty) {
        ApplyActiveDisplayProfile(
            live_pwr, g_menu_cur.profile_out_res[live_pwr],
            g_menu_cur.profile_render_scale[live_pwr], g_menu_cur.profile_upscaler[live_pwr],
            g_menu_cur.profile_aa[live_pwr], g_menu_cur.profile_sharpen[live_pwr],
            static_cast<int>(kFpsCapChoices[g_menu_cur.profile_fps_idx[live_pwr]]), quality_changed);
    } else if (quality_changed) {
        Gr2Port::Renderer::SettingsChanged();
    }
}
} // namespace

extern "C" void gr2_settings_menu_toggle(void) {
    std::lock_guard<std::mutex> lock(g_settings_menu_mutex);
    const bool next = !g_settings_menu_open.load(std::memory_order_acquire);
    if (next) {
        g_menu_orig = CaptureLiveMenuDraft();
        g_menu_cur = g_menu_orig;
        g_menu_tab = 0;
        for (int i = 0; i < 5; ++i) {
            g_menu_tab_selected[i] = 0;
        }
        g_menu_selected = 0;
        g_menu_action_col = 0;
        g_menu_need_sync = true;
    }
    g_settings_menu_open.store(next, std::memory_order_release);
}

extern "C" bool gr2_settings_menu_is_open(void) {
    return g_settings_menu_open.load(std::memory_order_acquire);
}

extern "C" void gr2_settings_menu_feed_pad(uint64_t raw_held, int32_t lx, int32_t ly,
                                            bool ab_swapped) {
    constexpr uint64_t kBtnA = uint64_t{1} << 0;
    constexpr uint64_t kBtnB = uint64_t{1} << 1;
    constexpr uint64_t kBtnL = uint64_t{1} << 6;
    constexpr uint64_t kBtnR = uint64_t{1} << 7;
    constexpr uint64_t kBtnZL = uint64_t{1} << 8;
    constexpr uint64_t kBtnZR = uint64_t{1} << 9;
    constexpr uint64_t kBtnPlus = uint64_t{1} << 10;
    constexpr uint64_t kBtnLeft = uint64_t{1} << 12;
    constexpr uint64_t kBtnUp = uint64_t{1} << 13;
    constexpr uint64_t kBtnRight = uint64_t{1} << 14;
    constexpr uint64_t kBtnDown = uint64_t{1} << 15;

    std::lock_guard<std::mutex> lock(g_settings_menu_mutex);
    if (!g_settings_menu_open.load(std::memory_order_relaxed)) {
        return;
    }
    const bool s_up = ly > 18000;
    const bool s_down = ly < -18000;
    const bool s_left = lx < -18000;
    const bool s_right = lx > 18000;
    if (g_menu_need_sync) {
        g_menu_prev_held = raw_held;
        g_menu_prev_up = s_up;
        g_menu_prev_down = s_down;
        g_menu_prev_left = s_left;
        g_menu_prev_right = s_right;
        g_menu_need_sync = false;
        return;
    }

    const uint64_t pressed = raw_held & ~g_menu_prev_held;
    g_menu_prev_held = raw_held;
    const bool up_e = ((pressed & kBtnUp) != 0) || (s_up && !g_menu_prev_up);
    const bool down_e = ((pressed & kBtnDown) != 0) || (s_down && !g_menu_prev_down);
    const bool left_e = ((pressed & kBtnLeft) != 0) || (s_left && !g_menu_prev_left);
    const bool right_e = ((pressed & kBtnRight) != 0) || (s_right && !g_menu_prev_right);
    g_menu_prev_up = s_up;
    g_menu_prev_down = s_down;
    g_menu_prev_left = s_left;
    g_menu_prev_right = s_right;

    // L / R: switch top tabs (0=Performance, 1=Graphics, 2=World & Photo, 3=Extras, 4=System).
    if ((pressed & kBtnL) != 0) {
        g_menu_tab_selected[g_menu_tab] = g_menu_selected;
        g_menu_tab = (g_menu_tab + 4) % 5;
        g_menu_selected = std::clamp(g_menu_tab_selected[g_menu_tab], 0, TabRowCount(g_menu_tab) - 1);
        while (IsMenuRowDisabled(g_menu_tab, g_menu_selected)) {
            g_menu_selected = (g_menu_selected + 1) % TabRowCount(g_menu_tab);
        }
        return;
    }
    if ((pressed & kBtnR) != 0) {
        g_menu_tab_selected[g_menu_tab] = g_menu_selected;
        g_menu_tab = (g_menu_tab + 1) % 5;
        g_menu_selected = std::clamp(g_menu_tab_selected[g_menu_tab], 0, TabRowCount(g_menu_tab) - 1);
        while (IsMenuRowDisabled(g_menu_tab, g_menu_selected)) {
            g_menu_selected = (g_menu_selected + 1) % TabRowCount(g_menu_tab);
        }
        return;
    }

    // ZL / ZR: switch pinned Power Profile when on Performance or Graphics tab.
    if (g_menu_tab == 0 || g_menu_tab == 1) {
        if ((pressed & kBtnZL) != 0) {
            g_menu_cur.edit_profile = WrapStep(g_menu_cur.edit_profile, 3, -1);
            if (IsMenuRowDisabled(g_menu_tab, g_menu_selected)) {
                g_menu_selected = 3;
            }
            return;
        }
        if ((pressed & kBtnZR) != 0) {
            g_menu_cur.edit_profile = WrapStep(g_menu_cur.edit_profile, 3, 1);
            if (IsMenuRowDisabled(g_menu_tab, g_menu_selected)) {
                g_menu_selected = 3;
            }
            return;
        }
    }

    const int32_t row_count = TabRowCount(g_menu_tab);
    if (up_e) {
        do {
            g_menu_selected = (g_menu_selected + row_count - 1) % row_count;
        } while (IsMenuRowDisabled(g_menu_tab, g_menu_selected));
    } else if (down_e) {
        do {
            g_menu_selected = (g_menu_selected + 1) % row_count;
        } while (IsMenuRowDisabled(g_menu_tab, g_menu_selected));
    }
    if (left_e) {
        StepMenuRow(g_menu_tab, g_menu_selected, -1);
    } else if (right_e) {
        StepMenuRow(g_menu_tab, g_menu_selected, 1);
    }

    const uint64_t confirm_mask = ab_swapped ? kBtnA : kBtnB;
    const uint64_t cancel_mask = ab_swapped ? kBtnB : kBtnA;
    if ((pressed & cancel_mask) != 0) {
        g_settings_menu_open.store(false, std::memory_order_release);
        return;
    }
    if ((pressed & kBtnPlus) != 0) {
        ApplyMenuDraft();
        g_settings_menu_open.store(false, std::memory_order_release);
        return;
    }
    if ((pressed & confirm_mask) != 0) {
        if (g_menu_selected == row_count - 1) {
            if (g_menu_action_col == 0) {
                ApplyMenuDraft();
            }
            g_settings_menu_open.store(false, std::memory_order_release);
        } else {
            StepMenuRow(g_menu_tab, g_menu_selected, 1);
        }
    }
}

extern "C" bool gr2_settings_menu_get_snapshot(Gr2SettingsMenuSnap* out) {
    if (!out) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_settings_menu_mutex);
    const bool open = g_settings_menu_open.load(std::memory_order_relaxed);
    std::memset(out, 0, sizeof(*out));
    out->open = open;
    if (!open) {
        return false;
    }
    out->ab_swapped = g_menu_orig.ab_swapped;
    out->active_tab = g_menu_tab;
    out->edit_profile = std::clamp(g_menu_cur.edit_profile, 0, 2);
    for (int p = 0; p < 3; ++p) {
        out->profile_dirty[p] = IsProfileDirty(p);
    }
    out->selected = g_menu_selected;
    out->action_col = g_menu_action_col;
    out->count = TabRowCount(g_menu_tab);

    Gr2PowerTelemetry pt{};
    if (gr2_wifi_get_telemetry_ex) {
        gr2_wifi_get_telemetry_ex(&pt);
    }
    out->power_state = static_cast<int32_t>(pt.power_state);
    out->battery_pct = pt.battery_pct;
    out->cpu_cur_mhz = pt.cpu_cur_mhz;
    out->gpu_cur_mhz = pt.gpu_cur_mhz;

    const bool we_any_change =
        (std::memcmp(&g_menu_cur.we, &g_menu_orig.we, sizeof(g_menu_cur.we)) != 0);
    const bool any_change =
        IsProfileDirty(0) || IsProfileDirty(1) || IsProfileDirty(2) ||
        we_any_change ||
        (g_menu_cur.photo_hide_ui != g_menu_orig.photo_hide_ui) ||
        (g_menu_cur.lang_idx != g_menu_orig.lang_idx) ||
        (g_menu_cur.region_idx != g_menu_orig.region_idx) ||
        (g_menu_cur.ab_swapped != g_menu_orig.ab_swapped) ||
        (g_menu_cur.confirm_cross != g_menu_orig.confirm_cross) ||
        (g_menu_cur.hud_pos != g_menu_orig.hud_pos) ||
        (g_menu_cur.logging_enabled != g_menu_orig.logging_enabled);
    out->has_changes = any_change;

    const int ep = out->edit_profile;
    const int live_pwr = std::clamp(out->power_state, 0, 2);
    const bool draft_restart =
        (g_menu_cur.profile_half_res_particles[live_pwr] !=
         g_menu_orig.profile_half_res_particles[live_pwr]) ||
        (g_menu_cur.we.char_lod != g_menu_orig.we.char_lod) ||
        (g_menu_cur.we.env_lod != g_menu_orig.we.env_lod) ||
        (g_menu_cur.we.far_env_lod != g_menu_orig.we.far_env_lod) ||
        (g_menu_cur.we.obj_distance != g_menu_orig.we.obj_distance) ||
        (g_menu_cur.we.more_items != g_menu_orig.we.more_items) ||
        (g_menu_cur.we.exp_speedups != g_menu_orig.we.exp_speedups) ||
        (g_menu_cur.we.skip_intro != g_menu_orig.we.skip_intro) ||
        (g_menu_cur.we.crowd_density != g_menu_orig.we.crowd_density) ||
        (g_menu_cur.we.shifter_costume != g_menu_orig.we.shifter_costume) ||
        (g_menu_cur.we.inf_gravity != g_menu_orig.we.inf_gravity) ||
        (g_menu_cur.we.inf_special != g_menu_orig.we.inf_special) ||
        (g_menu_cur.we.invincible != g_menu_orig.we.invincible) ||
        (g_menu_cur.we.inf_gems != g_menu_orig.we.inf_gems) ||
        (g_menu_cur.we.stasis_15 != g_menu_orig.we.stasis_15) ||
        (g_menu_cur.we.unlock_costumes != g_menu_orig.we.unlock_costumes) ||
        (g_menu_cur.we.unlock_gestures != g_menu_orig.we.unlock_gestures) ||
        (g_menu_cur.we.unlock_photo != g_menu_orig.we.unlock_photo) ||
        (g_menu_cur.we.unlock_dusty != g_menu_orig.we.unlock_dusty) ||
        (g_menu_cur.we.unlock_dlc != g_menu_orig.we.unlock_dlc) ||
        (g_menu_cur.lang_idx != g_menu_orig.lang_idx) ||
        (g_menu_cur.region_idx != g_menu_orig.region_idx);
    out->restart_required =
        g_restart_pending.load(std::memory_order_acquire) || draft_restart;

    auto set_row = [&](int idx, const char* label, const char* value, const char* badge,
                       const char* desc, bool dirty, bool is_act, bool restart_req,
                       bool is_prof_bar, bool disabled) {
        Gr2SettingsMenuRow& r = out->rows[idx];
        std::snprintf(r.label, sizeof(r.label), "%s", label);
        std::snprintf(r.value, sizeof(r.value), "%s", value);
        std::snprintf(r.badge, sizeof(r.badge), "%s", badge ? badge : "");
        std::snprintf(r.desc, sizeof(r.desc), "%s", desc ? desc : "");
        r.dirty = dirty ? 1u : 0u;
        r.is_action = is_act ? 1u : 0u;
        r.is_section = 0u;
        r.restart_req = restart_req ? 1u : 0u;
        r.is_profile_bar = is_prof_bar ? 1u : 0u;
        r.disabled = disabled ? 1u : 0u;
    };

    char val[48];

    if (g_menu_tab == 0) {
        const int out_res = std::clamp(g_menu_cur.profile_out_res[ep], 0, (ep == 2) ? 3 : 1);
        const int ren_scale = std::clamp(
            g_menu_cur.profile_render_scale[ep], 0, static_cast<int>(std::size(kRenderScaleQualities)) - 1);
        const int up_idx = std::clamp(
            g_menu_cur.profile_upscaler[ep], 0, static_cast<int>(std::size(kUpscalerNames)) - 1);
        const int shp_idx = std::clamp(g_menu_cur.profile_sharpen[ep], 0,
                                       static_cast<int>(std::size(kSharpenChoices)) - 1);
        const int fps_idx = std::clamp(g_menu_cur.profile_fps_idx[ep], 0,
                                       static_cast<int>(std::size(kFpsCapChoices)) - 1);

        std::snprintf(val, sizeof(val), "%s%s", kProfileNames[ep],
                      (ep == live_pwr) ? " [ACTIVE]" : "");
        set_row(0, "Power Profile", val, (ep == live_pwr) ? "ACTIVE" : "",
                "ZL/ZR: Edit Battery, Handheld AC, or Docked power/display profile independently.",
                out->profile_dirty[ep], false, false, true, false);

        set_row(1, "Output Resolution", kOutputLabels[out_res], "",
                "Target output canvas resolution (1440p/4K available in Docked profile).",
                g_menu_cur.profile_out_res[ep] != g_menu_orig.profile_out_res[ep], false, false,
                false, false);

        const u32 scene_cap_w = std::min<u32>(kOutputWidths[out_res], 1920u);
        const u32 scene_cap_h = std::min<u32>(kOutputHeights[out_res], 1080u);
        const float ratio = Gr2Port::Settings::UpscaleRatio(kRenderScaleQualities[ren_scale]);
        const unsigned rw =
            std::max(1u, static_cast<unsigned>(std::lround(scene_cap_w / ratio)));
        const unsigned rh =
            std::max(1u, static_cast<unsigned>(std::lround(scene_cap_h / ratio)));
        std::snprintf(val, sizeof(val), "%s (%ux%u)", kRenderScaleNames[ren_scale], rw, rh);
        set_row(2, "Render Scale", val, ren_scale == 0 ? "Native" : "Scaled",
                "Internal 3D resolution before upscaling (100/83/75/67/59/50/33%).",
                g_menu_cur.profile_render_scale[ep] != g_menu_orig.profile_render_scale[ep],
                false, false, false, false);

        const char* up_badges[] = {"Fastest", "Spatial", "Spatial", "Temporal", "Temporal",
                                   "Temporal"};
        const char* up_descs[] = {
            "Hardware-style bilinear scaling. Zero extra VRAM and zero color shift.",
            "AMD FSR 1.0 EASU edge-adaptive scaling: crisp edges, no ringing, zero ghosting.",
            "NVIDIA NIS directional scaling + single-pass sharpening; adjustable via Sharpening.",
            "Snapdragon GSR 2 (3-Pass): YCoCg + activate + temporal upscale, replaces Native TAA.",
            "Snapdragon GSR 2 (2-Pass): Official lighter fragment temporal path, replaces Native TAA.",
            "AMD FSR 3.1 (FidelityFX Vulkan): temporal reconstruction, replaces Native TAA.",
        };
        set_row(3, "Upscaler", kUpscalerNames[up_idx], up_badges[up_idx], up_descs[up_idx],
                g_menu_cur.profile_upscaler[ep] != g_menu_orig.profile_upscaler[ep], false, false,
                false, false);

        const bool aa_disabled = (up_idx >= 3);
        set_row(4, "Anti-Aliasing",
                aa_disabled ? "Built-in (Temporal)"
                            : (g_menu_cur.profile_aa[ep] ? "Native TAA" : "Off"),
                aa_disabled ? "Locked" : "",
                aa_disabled
                    ? "Temporal upscalers handle AA themselves; saved Native TAA choice is preserved."
                    : "Game Native TAA at render resolution before spatial scaling (zero color shift).",
                !aa_disabled && (g_menu_cur.profile_aa[ep] != g_menu_orig.profile_aa[ep]), false,
                false, false, aa_disabled);

        if (kSharpenChoices[shp_idx] == 0u) {
            std::snprintf(val, sizeof(val), "Off");
        } else {
            std::snprintf(val, sizeof(val), "%u%%", static_cast<unsigned>(kSharpenChoices[shp_idx]));
        }
        set_row(5, "Sharpening", val, "",
                (up_idx == 2)
                    ? "NIS built-in directional sharpening in the same pass (recommended 10%-40%)."
                    : "RCAS sharpening pass strength (recommended 10%-30% with FSR 1 or SGSR 2).",
                g_menu_cur.profile_sharpen[ep] != g_menu_orig.profile_sharpen[ep], false, false,
                false, false);

        const unsigned cap = kFpsCapChoices[fps_idx];
        if (cap == 0) std::snprintf(val, sizeof(val), "Uncapped");
        else std::snprintf(val, sizeof(val), "%u FPS", cap);
        set_row(6, "FPS Cap", val, "",
                "Frame rate limiter for this power profile (30/40/60/90/120 FPS or Uncapped).",
                g_menu_cur.profile_fps_idx[ep] != g_menu_orig.profile_fps_idx[ep], false, false,
                false, false);

        if (g_menu_cur.profile_cpu_idx[ep] == 0) {
            std::snprintf(val, sizeof(val), "Auto");
        } else {
            const uint32_t mhz = gr2_wifi_cpu_clock_mhz_at
                                     ? gr2_wifi_cpu_clock_mhz_at(g_menu_cur.profile_cpu_idx[ep])
                                     : 0u;
            std::snprintf(val, sizeof(val), "%u MHz", static_cast<unsigned>(mhz));
        }
        set_row(7, "CPU Clock", val, "",
                "Switch 2 CPU clock ceiling (717-1702 MHz; auto-throttles at >=75C).",
                g_menu_cur.profile_cpu_idx[ep] != g_menu_orig.profile_cpu_idx[ep], false, false,
                false, false);

        const char* gpu_badge = "";
        if (g_menu_cur.profile_gpu_idx[ep] == 0) {
            std::snprintf(val, sizeof(val), "Auto");
        } else {
            const uint32_t mhz = gr2_wifi_gpu_clock_mhz_at
                                     ? gr2_wifi_gpu_clock_mhz_at(g_menu_cur.profile_gpu_idx[ep])
                                     : 0u;
            if (mhz > 1010u) {
                gpu_badge = "OC";
                std::snprintf(val, sizeof(val), "%u MHz (OC)", static_cast<unsigned>(mhz));
            } else {
                std::snprintf(val, sizeof(val), "%u MHz", static_cast<unsigned>(mhz));
            }
        }
        set_row(8, "GPU Clock", val, gpu_badge,
                "Switch 2 GPU clock ceiling (306-1390 MHz; >1007 MHz is OC; auto-throttles at >=75C).",
                g_menu_cur.profile_gpu_idx[ep] != g_menu_orig.profile_gpu_idx[ep], false, false,
                false, false);

        const char* emc_badge = "";
        if (g_menu_cur.profile_emc_idx[ep] == 0) {
            std::snprintf(val, sizeof(val), "Auto");
        } else {
            const uint32_t mhz = gr2_wifi_emc_clock_mhz_at
                                     ? gr2_wifi_emc_clock_mhz_at(g_menu_cur.profile_emc_idx[ep])
                                     : 0u;
            if (mhz > 3200u) {
                emc_badge = "OC";
            }
            std::snprintf(val, sizeof(val), "%u MHz", static_cast<unsigned>(mhz));
        }
        set_row(9, "EMC Memory", val, emc_badge,
                "Switch 2 LPDDR5X EMC memory clock (2133/2750/3200/3750 MHz).",
                g_menu_cur.profile_emc_idx[ep] != g_menu_orig.profile_emc_idx[ep], false, false,
                false, false);

        set_row(10, "Apply / Cancel", "", "",
                "Apply and save all tab changes, or Cancel to discard.",
                false, true, false, false, false);
    } else if (g_menu_tab == 1) {
        std::snprintf(val, sizeof(val), "%s%s", kProfileNames[ep],
                      (ep == live_pwr) ? " [ACTIVE]" : "");
        set_row(0, "Power Profile", val, (ep == live_pwr) ? "ACTIVE" : "",
                "ZL/ZR: Edit Battery, Handheld AC, or Docked graphics quality profile independently.",
                out->profile_dirty[ep], false, false, true, false);
        const int preset_idx = DetectGraphicsPreset(g_menu_cur, ep);
        set_row(1, "Graphics Preset", kPresetNames[preset_idx], "",
                "Quickly set quality options for Battery Saver, Balanced, or PS4 Original.",
                false, false, false, false, false);
        set_row(2, "Shadows", GQualLabel(kShadowChoices[g_menu_cur.profile_shadow_idx[ep]]),
                "High GPU",
                "Cascade shadow resolution and draw distance; Medium gives best perf/quality.",
                g_menu_cur.profile_shadow_idx[ep] != g_menu_orig.profile_shadow_idx[ep], false,
                false, false, false);
        set_row(3, "Volumetric Fog", GQualLabel(kFogChoices[g_menu_cur.profile_fog_idx[ep]]),
                "Med",
                "Volumetric atmosphere grid resolution (switches live per power profile).",
                g_menu_cur.profile_fog_idx[ep] != g_menu_orig.profile_fog_idx[ep], false, false,
                false, false);
        set_row(4, "Ambient Occlusion", GQualLabel(kAoChoices[g_menu_cur.profile_ao_idx[ep]]),
                "Med", "Screen-space contact shadows around buildings and characters.",
                g_menu_cur.profile_ao_idx[ep] != g_menu_orig.profile_ao_idx[ep], false, false,
                false, false);
        set_row(5, "Fog Shadows", g_menu_cur.profile_fog_shadows[ep] ? "On" : "Off", "Med",
                "Volumetric god-rays / light shafts cast through atmospheric fog.",
                g_menu_cur.profile_fog_shadows[ep] != g_menu_orig.profile_fog_shadows[ep], false,
                false, false, false);
        set_row(6, "Glass Refraction", g_menu_cur.profile_glass_refraction[ep] ? "On" : "Off",
                "Med", "Refracts scene behind glass windows (needs full-scene copy pass).",
                g_menu_cur.profile_glass_refraction[ep] != g_menu_orig.profile_glass_refraction[ep],
                false, false, false, false);
        set_row(7, "Motion Blur",
                GQualLabel(kMotionBlurChoices[g_menu_cur.profile_motion_blur_idx[ep]]), "Low",
                "Per-object and camera velocity blur during high-speed gravity falls.",
                g_menu_cur.profile_motion_blur_idx[ep] != g_menu_orig.profile_motion_blur_idx[ep],
                false, false, false, false);
        set_row(8, "Bloom", g_menu_cur.profile_bloom[ep] ? "On" : "Off", "Low",
                "HDR glow and light bloom pass over bright highlights and Kat's aura.",
                g_menu_cur.profile_bloom[ep] != g_menu_orig.profile_bloom[ep], false, false, false,
                false);
        static constexpr const char* kOutlineNames[] = {"Off", "Original", "Comic"};
        set_row(9, "Outlines",
                kOutlineNames[std::clamp(g_menu_cur.profile_outlines[ep], 0, 2)], "Low",
                "Cel-shaded comic ink contours (Comic strengthens silhouettes at all distances).",
                g_menu_cur.profile_outlines[ep] != g_menu_orig.profile_outlines[ep], false, false,
                false, false);
        set_row(10, "Decals", g_menu_cur.profile_decals[ep] ? "On" : "Off", "Low",
                "Surface posters, street markings, cracks, and environmental details.",
                g_menu_cur.profile_decals[ep] != g_menu_orig.profile_decals[ep], false, false,
                false, false);
        set_row(11, "Heat Distortion", g_menu_cur.profile_distortion[ep] ? "On" : "Off",
                "Low", "Air ripple/heat refraction behind jet streams and gravity explosions.",
                g_menu_cur.profile_distortion[ep] != g_menu_orig.profile_distortion[ep], false,
                false, false, false);
        set_row(12, "Particle Resolution",
                g_menu_cur.profile_half_res_particles[ep] ? "Half (Fast)" : "Full", "Restart",
                "Draw post-fog particle effects at half scene resolution (restart required).",
                g_menu_cur.profile_half_res_particles[ep] !=
                    g_menu_orig.profile_half_res_particles[ep],
                false, true, false, false);
        if (kAnisoChoices[g_menu_cur.profile_aniso_idx[ep]] == 0u) {
            std::snprintf(val, sizeof(val), "Off");
        } else {
            std::snprintf(val, sizeof(val), "%ux",
                          static_cast<unsigned>(kAnisoChoices[g_menu_cur.profile_aniso_idx[ep]]));
        }
        set_row(13, "Anisotropic Filter", val, "Free",
                "Sharpens textures viewed at oblique angles (virtually free on Switch 2).",
                g_menu_cur.profile_aniso_idx[ep] != g_menu_orig.profile_aniso_idx[ep], false,
                false, false, false);
        const u32 tx_mb = kTexBudgetChoices[g_menu_cur.profile_tex_budget_idx[ep]];
        std::snprintf(val, sizeof(val), "%u MB", static_cast<unsigned>(tx_mb));
        set_row(14, "Texture Budget", val, tx_mb > 2304u ? "High RAM" : "Live",
                "Vulkan streaming texture pool cap (default 2304 MB; lower saves memory).",
                g_menu_cur.profile_tex_budget_idx[ep] != g_menu_orig.profile_tex_budget_idx[ep],
                false, false, false, false);
        set_row(15, "Apply / Cancel", "", "",
                "Apply and save all tab changes, or Cancel to discard.",
                false, true, false, false, false);
    } else if (g_menu_tab == 2) {
        const bool cam_out = gr2_photo_ui_is_camera_out && gr2_photo_ui_is_camera_out();
        set_row(0, "Photo Hide UI",
                !cam_out ? "Camera Closed" : (g_menu_cur.photo_hide_ui ? "Hidden (L3+ZR)" : "Shown (L3+ZR)"),
                "Live",
                "Hides HUD overlays in Photo Mode cleanly; also toggleable via L3 + ZR.",
                g_menu_cur.photo_hide_ui != g_menu_orig.photo_hide_ui, false, false, false,
                !cam_out);
        set_row(1, "Gravity & Special HUD", g_menu_cur.we.hud_gravity ? "On" : "Off", "Live",
                "Show or hide Gravity Energy gauge and Special Attack gauge.",
                g_menu_cur.we.hud_gravity != g_menu_orig.we.hud_gravity, false, false, false,
                false);
        set_row(2, "Health Bar HUD", g_menu_cur.we.hud_health ? "On" : "Off", "Live",
                "Show or hide Kat's HP bar on the HUD.",
                g_menu_cur.we.hud_health != g_menu_orig.we.hud_health, false, false, false, false);
        set_row(3, "Crosshair HUD", g_menu_cur.we.hud_crosshair ? "On" : "Off", "Live",
                "Show or hide the aiming reticle during gravity shifting.",
                g_menu_cur.we.hud_crosshair != g_menu_orig.we.hud_crosshair, false, false, false,
                false);
        set_row(4, "Smoke & Dust FX", g_menu_cur.we.smoke_and_dust ? "On" : "Off", "Live",
                "Draw fog wisps and ground dust clouds (Off disables new particle spawns).",
                g_menu_cur.we.smoke_and_dust != g_menu_orig.we.smoke_and_dust, false, false, false,
                false);
        std::snprintf(val, sizeof(val), "%d%%",
                      kDetailPctChoices[std::clamp(g_menu_cur.we.char_lod, 0, 6)]);
        set_row(5, "Character Detail", val, "Restart",
                "Distance before characters switch to lower-detail meshes (100% = PS4).",
                g_menu_cur.we.char_lod != g_menu_orig.we.char_lod, false, true, false, false);
        std::snprintf(val, sizeof(val), "%d%%",
                      kDetailPctChoices[std::clamp(g_menu_cur.we.env_lod, 0, 6)]);
        set_row(6, "Near Env Detail", val, "Restart",
                "Distance before nearby buildings/props switch LOD (100% = PS4).",
                g_menu_cur.we.env_lod != g_menu_orig.we.env_lod, false, true, false, false);
        const int far_pct = kFarPctChoices[std::clamp(g_menu_cur.we.far_env_lod, 0, 2)];
        std::snprintf(val, sizeof(val), "%d%%", far_pct);
        set_row(7, "Far Env Detail", val, far_pct > 100 ? "High RAM" : "Restart",
                "Distance to keep far island models detailed (>100% uses significant RAM).",
                g_menu_cur.we.far_env_lod != g_menu_orig.we.far_env_lod, false, true, false, false);
        std::snprintf(val, sizeof(val), "%d%%",
                      kObjDistPctChoices[std::clamp(g_menu_cur.we.obj_distance, 0, 5)]);
        set_row(8, "Object Distance", val, "Restart",
                "Prop & distant culling reach (100% = PS4; 200% doubles prop draw distance).",
                g_menu_cur.we.obj_distance != g_menu_orig.we.obj_distance, false, true, false,
                false);
        set_row(9, "Extra Object Buffers", g_menu_cur.we.more_items ? "On (4x Pools)" : "Off",
                "Restart",
                "Quadruples draw item & crowd skinning pools when pushing LOD >100%.",
                g_menu_cur.we.more_items != g_menu_orig.we.more_items, false, true, false, false);
        set_row(10, "Experimental Speedups", g_menu_cur.we.exp_speedups ? "On" : "Off", "Restart",
                "GPU frame speedups (disable only if debugging visual glitches; restart).",
                g_menu_cur.we.exp_speedups != g_menu_orig.we.exp_speedups, false, true, false,
                false);
        set_row(11, "Apply / Cancel", "", "",
                "Apply and save all tab changes, or Cancel to discard.",
                false, true, false, false, false);
    } else if (g_menu_tab == 3) {
        set_row(0, "Skip Intro", g_menu_cur.we.skip_intro ? "On" : "Off", "Restart",
                "Skips startup logos and notice screens directly to title/load.",
                g_menu_cur.we.skip_intro != g_menu_orig.we.skip_intro, false, true, false, false);
        set_row(1, "Crowd Density",
                kCrowdDensityNames[std::clamp(g_menu_cur.we.crowd_density, 0, 3)], "Restart",
                "Reduces ambient pedestrians/birds/robots to boost city CPU/GPU FPS.",
                g_menu_cur.we.crowd_density != g_menu_orig.we.crowd_density, false, true, false,
                false);
        set_row(2, "Shifter 1.0 Swap",
                kShifterCostumeNames[std::clamp(g_menu_cur.we.shifter_costume, 0, 16)], "Restart",
                "Equipping Shifter 1.0 costume swaps in this NPC/character model.",
                g_menu_cur.we.shifter_costume != g_menu_orig.we.shifter_costume, false, true,
                false, false);
        set_row(3, "Infinite Gravity Energy", g_menu_cur.we.inf_gravity ? "On" : "Off", "Restart",
                "Cheat: Unlimited gravity gauge while shifting/floating.",
                g_menu_cur.we.inf_gravity != g_menu_orig.we.inf_gravity, false, true, false, false);
        set_row(4, "Infinite Special Attack", g_menu_cur.we.inf_special ? "On" : "Off", "Restart",
                "Cheat: Special attack gauge stays full.",
                g_menu_cur.we.inf_special != g_menu_orig.we.inf_special, false, true, false, false);
        set_row(5, "Invincible Player", g_menu_cur.we.invincible ? "On" : "Off", "Restart",
                "Cheat: Kat takes no damage from enemy attacks.",
                g_menu_cur.we.invincible != g_menu_orig.we.invincible, false, true, false, false);
        set_row(6, "Infinite Precious Gems", g_menu_cur.we.inf_gems ? "On" : "Off", "Restart",
                "Cheat: Precious Gems always read 999,999 (persisted when saved).",
                g_menu_cur.we.inf_gems != g_menu_orig.we.inf_gems, false, true, false, false);
        set_row(7, "Stasis Limit 15", g_menu_cur.we.stasis_15 ? "On" : "Off", "Restart",
                "Raises Stasis Field held object limit up to 15 items.",
                g_menu_cur.we.stasis_15 != g_menu_orig.we.stasis_15, false, true, false, false);
        set_row(8, "Unlock All Costumes", g_menu_cur.we.unlock_costumes ? "On" : "Off", "Restart",
                "Unlocks all outfits in the closet menu.",
                g_menu_cur.we.unlock_costumes != g_menu_orig.we.unlock_costumes, false, true,
                false, false);
        set_row(9, "Unlock All Gestures", g_menu_cur.we.unlock_gestures ? "On" : "Off", "Restart",
                "Unlocks all Photo Mode / Free Roam gestures.",
                g_menu_cur.we.unlock_gestures != g_menu_orig.we.unlock_gestures, false, true,
                false, false);
        set_row(10, "Unlock Photo Items", g_menu_cur.we.unlock_photo ? "On" : "Off", "Restart",
                "Unlocks all Photo Mode props and studio items.",
                g_menu_cur.we.unlock_photo != g_menu_orig.we.unlock_photo, false, true, false,
                false);
        set_row(11, "Unlock Dusty Rewards", g_menu_cur.we.unlock_dusty ? "On" : "Off", "Restart",
                "Grants all Dusty Token costumes, talismans, gestures, and photo items.",
                g_menu_cur.we.unlock_dusty != g_menu_orig.we.unlock_dusty, false, true, false,
                false);
        set_row(12, "Unlock All DLC", g_menu_cur.we.unlock_dlc ? "On" : "Off", "Restart",
                "Unlocks DLC entitlements and bonus content.",
                g_menu_cur.we.unlock_dlc != g_menu_orig.we.unlock_dlc, false, true, false, false);
        set_row(13, "Apply / Cancel", "", "",
                "Apply and save all tab changes, or Cancel to discard.",
                false, true, false, false, false);
    } else {
        set_row(0, "Game Language",
                kLangChoices[std::clamp(g_menu_cur.lang_idx, 0,
                                        static_cast<int>(std::size(kLangChoices)) - 1)]
                    .label,
                "Restart",
                "Overrides in-game text/audio language (requires restart to take effect).",
                g_menu_cur.lang_idx != g_menu_orig.lang_idx, false, true, false, false);
        set_row(1, "Game Region",
                kRegionChoices[std::clamp(g_menu_cur.region_idx, 0,
                                          static_cast<int>(std::size(kRegionChoices)) - 1)]
                    .label,
                "Restart",
                "Selects regional button prompts and assets (requires restart).",
                g_menu_cur.region_idx != g_menu_orig.region_idx, false, true, false, false);
        set_row(2, "Button Layout (A/B)",
                g_menu_cur.ab_swapped ? "Switch (A=X, B=O)" : "PS4 (B=X, A=O)", "",
                "Maps Switch A/B face buttons to PlayStation Cross/Circle.",
                g_menu_cur.ab_swapped != g_menu_orig.ab_swapped, false, false, false, false);
        set_row(3, "Confirm Button (X/O)",
                g_menu_cur.confirm_cross ? "Cross (US/EU)" : "Circle (Asia/JP)", "",
                "Sets PS4 firmware confirm/cancel convention for system/save dialogs.",
                g_menu_cur.confirm_cross != g_menu_orig.confirm_cross, false, false, false, false);
        set_row(4, "HUD Position",
                g_menu_cur.hud_pos == 1 ? "Top Right" : "Top Left", "",
                "Places the performance overlay card in Top Left or Top Right corner.",
                g_menu_cur.hud_pos != g_menu_orig.hud_pos, false, false, false, false);
        set_row(5, "Debug Logging",
                g_menu_cur.logging_enabled ? "On" : "Off", "",
                "Writes runtime diagnostic logs to SD card (Off eliminates SD log I/O).",
                g_menu_cur.logging_enabled != g_menu_orig.logging_enabled, false, false, false,
                false);
        set_row(6, "Apply / Cancel", "", "",
                "Apply and save all tab changes, or Cancel to discard.",
                false, true, false, false, false);
    }
    return true;
}

extern "C" void gr2_horizon_poll_power_profile_display(void) {
    if (gr2_wifi_get_power_state == nullptr ||
        (gr2_wifi_profile_get_display_ex == nullptr && gr2_wifi_profile_get_graphics == nullptr)) {
        return;
    }
    const int pwr = std::clamp(gr2_wifi_get_power_state(), 0, 2);
    int prev = g_last_applied_power_state.load(std::memory_order_acquire);
    if (pwr == prev) {
        return;
    }
    if (!g_last_applied_power_state.compare_exchange_strong(prev, pwr,
                                                            std::memory_order_acq_rel)) {
        return;
    }
    bool gfx_changed = false;
    Gr2ProfileGraphics pg{};
    if (gr2_wifi_profile_get_graphics != nullptr && gr2_wifi_profile_get_graphics(pwr, &pg)) {
        gfx_changed = ApplyGraphicsStructToSettings(pg);
    }
    int ores = 1, rscale = (pwr == 0 ? 1 : 5), up = (pwr == 0 ? 4 : 3), aa = 1, shp = 2, fps = 60;
    if (gr2_wifi_profile_get_display_ex != nullptr &&
        gr2_wifi_profile_get_display_ex(pwr, &ores, &rscale, &up, &aa, &shp, &fps)) {
        ApplyActiveDisplayProfile(pwr, ores, rscale, up, aa != 0, shp, fps, gfx_changed);
    } else if (gfx_changed) {
        Gr2Port::Renderer::SettingsChanged();
    }
}

extern "C" size_t gr2_horizon_format_perf(char* dst, size_t cap) {
    if (!dst || !cap) {
        return 0;
    }
    const Gr2Port::FrameStats::Values fs = Gr2Port::FrameStats::Get();
    const Gr2Port::Settings::Graphics gfx = Gr2Port::Settings::Get().graphics;
    const char* active = Gr2Port::Upscaler::ActiveKey();
    const char* req = Gr2Port::Upscaler::RequestedKey();
    const std::string& fb = Gr2Port::Upscaler::FallbackReason();
    const unsigned fps_cap = gr2_get_fps_cap != nullptr ? gr2_get_fps_cap() : 0u;
    const int n = std::snprintf(
        dst, cap,
        "perf: drawn=%llu upscaler=%s req=%s%s%s game_fps=%.1f present_fps=%.1f "
        "present=%.2fms gpu=%.2fms (shd=%.2f wld=%.2f lgt=%.2f post=%.2f pic=%.2f up=%.2f) "
        "rdr=%.2fms wait=%.2fms cap=%.2fms q=%d aa=%d sharp=%u fl=%u shd_q=%d fog=%d ao=%d\n",
        static_cast<unsigned long long>(fs.drawn_frames), active, req,
        fb.empty() ? "" : " fallback=", fb.empty() ? "" : fb.c_str(), fs.game_fps,
        fs.present_fps, fs.present_interval_ms, fs.gpu_ms, fs.gpu_shadows_ms, fs.gpu_world_ms,
        fs.gpu_light_ms, fs.gpu_post_ms, fs.gpu_picture_ms, fs.gpu_upscaler_ms, fs.render_ms,
        fs.wait_ms, fs.capture_ms, static_cast<int>(gfx.upscale_quality),
        gfx.antialiasing ? 1 : 0, static_cast<unsigned>(gfx.upscale_sharpening), fps_cap,
        static_cast<int>(gfx.shadows), static_cast<int>(gfx.fog),
        static_cast<int>(gfx.ambient_occlusion));
    return n > 0 ? (static_cast<size_t>(n) < cap ? static_cast<size_t>(n) : cap - 1) : 0;
}

namespace {
void CopyCString(char* dst, size_t cap, const std::string& src) {
    if (!dst || cap == 0) {
        return;
    }
    const size_t n = std::min(src.size(), cap - 1);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}
} // namespace

extern "C" bool gr2_renderer_capture_screenshot(Gr2ScreenshotResult* out, uint32_t timeout_ms) {
    if (!out) {
        return false;
    }
    std::memset(out, 0, sizeof(*out));
#ifndef GR2_BUILD_ID
#define GR2_BUILD_ID "switch2-local"
#endif
    CopyCString(out->build_id, sizeof(out->build_id), GR2_BUILD_ID);

    Gr2Port::Screenshot::DevCaptureResult res =
        Gr2Port::Screenshot::CaptureSilent(timeout_ms > 0 ? timeout_ms : 5000u);
    out->frame_id = res.meta.frame_id;
    out->render_width = res.meta.render_width;
    out->render_height = res.meta.render_height;
    out->output_width = res.meta.output_width;
    out->output_height = res.meta.output_height;
    out->sharpening = res.meta.sharpening;
    CopyCString(out->upscaler, sizeof(out->upscaler), res.meta.active_upscaler);
    CopyCString(out->requested_upscaler, sizeof(out->requested_upscaler),
                res.meta.requested_upscaler);
    CopyCString(out->fallback_reason, sizeof(out->fallback_reason), res.meta.fallback_reason);
    CopyCString(out->quality, sizeof(out->quality), res.meta.quality);
    CopyCString(out->antialiasing, sizeof(out->antialiasing), res.meta.antialiasing);

    if (!res.error_code.empty() || res.png_bytes.empty()) {
        CopyCString(out->error_code, sizeof(out->error_code),
                    res.error_code.empty() ? "readback_failed" : res.error_code);
        CopyCString(out->error_msg, sizeof(out->error_msg),
                    res.error_msg.empty() ? "screenshot readback failed" : res.error_msg);
        return false;
    }

    auto* buf = static_cast<uint8_t*>(std::malloc(res.png_bytes.size()));
    if (!buf) {
        CopyCString(out->error_code, sizeof(out->error_code), "readback_failed");
        CopyCString(out->error_msg, sizeof(out->error_msg), "out of memory allocating PNG buffer");
        return false;
    }
    std::memcpy(buf, res.png_bytes.data(), res.png_bytes.size());
    out->png_bytes = buf;
    out->png_size = res.png_bytes.size();
    return true;
}

extern "C" void gr2_renderer_free_screenshot(Gr2ScreenshotResult* res) {
    if (!res) {
        return;
    }
    std::free(res->png_bytes);
    res->png_bytes = nullptr;
    res->png_size = 0;
}
