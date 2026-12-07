// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/gr2port/device.h"

struct ImDrawData;
union SDL_Event;

namespace ImGui {
struct Texture;
}

namespace Gr2Port {
class Memory;
}

// ImGui's windows (save and load prompts, messages, notices) over the renderer's picture. Each
// ImGui frame's draw lists are copied on the present thread, with the pixels of the textures they
// sample, and the renderer draws them last, scaled from ImGui's canvas to the window.
namespace Gr2Port::ImGuiRelay {

/// Present thread, after ImGui::Render: copies the frame and answers ImGui's texture requests, as
/// its renderer backend.
void Capture(ImDrawData& draw_data);

/// Any thread: the RGBA8 pixels of a texture a layer decodes itself, width * height of them.
void KeepPixels(const ImGui::Texture* texture, const void* pixels, u32 width, u32 height);

/// Any thread: the layer's texture is gone.
void Forget(const ImGui::Texture* texture);

/// Main thread, for the ImGui backend: a mouse event of the window with the mouse in the
/// canvas's coordinates, in copy. Other events come back as they are.
const SDL_Event* ForImGui(const SDL_Event* event, SDL_Event& copy);

/// Any thread: a pixel of the window, x and y, in the canvas's coordinates. False until the canvas
/// shows.
bool ToCanvas(float& x, float& y);

/// ImGui's frame, as it hides the idle cursor: when the mouse is over the window, puts it back
/// where it is there to show the change, and returns true.
bool WarpBack();

/// Render thread, after Textures::Start.
bool Start(const Device& device, Memory& memory);

/// Render thread, after the device is lost and before Start runs again on a new one: drops the
/// pipeline, images and buffers of the lost device unmade, with the texture handles Start hands
/// out again. Update then uploads the textures from their pixels and gives them their handles.
void DeviceGone();

/// Render thread: the pipeline for the window's format. hdr_white is 0 for an SDR window, else the
/// HDR window's paper white in units of 10000 nits.
bool Resize(vk::Format window_format, float hdr_white);

/// Render thread, before the frame's last rendering: uploads the textures the latest ImGui frame
/// samples, and its vertices. Frames up to completed are done on the GPU.
void Update(vk::CommandBuffer cmd, u64 frame, u64 completed);

/// Render thread, inside the frame's last rendering, over the picture.
void Record(vk::CommandBuffer cmd, vk::Extent2D extent);

#ifdef GR2_HORIZON_NATIVE
struct HorizonHudInfo {
    u64 frame = 0;
    u32 swapchain_w = 0;
    u32 swapchain_h = 0;
    u32 scene_draws = 0;
    u32 ui_draws = 0;
    u32 ui_targets = 0;
    bool ui_only = true;
    bool frame_gen_active = false;
    bool ab_swapped = false;
    int hud_mode = 1;
    int upscaler = 0;
    int upscale_quality = 0;
    bool antialiasing = false;
    bool dialog_open = false;
    bool settings_menu_open = false;
    bool confirm_cross = true;
    u32 display_hz = 60;
    bool display_vrr = false;
    u32 fps_cap = 30;
    u32 render_w = 0;
    u32 render_h = 0;
    double fps = 0.0;
    double frame_ms = 0.0;
    double gpu_ms = 0.0;
    double render_ms = 0.0;
    double wait_ms = 0.0;
    double capture_ms = 0.0;
    double gpu_shadows_ms = 0.0;
    double gpu_world_ms = 0.0;
    double gpu_light_ms = 0.0;
    double gpu_post_ms = 0.0;
    u32 cpu_mhz = 0;
    u32 cpu_cap_mhz = 0;
    u32 gpu_mhz = 0;
    u32 gpu_cap_mhz = 0;
    u32 emc_mhz = 0;
    float soc_temp_c = 0.0f;
    u32 battery_pct = 100;
    int power_state = 0;
    bool docked = false;
    bool thermal_throttled = false;
    u32 tex_quality = 0;
    u32 tex_count = 0;
    u32 mesh_count = 0;
    u64 vram_tex_mb = 0;
    u64 vram_mesh_mb = 0;
    u64 vram_idx_mb = 0;
    u64 vram_own_mb = 0;
    u64 vram_proc_mb = 0;
    u64 vram_budget_mb = 0;
    u64 ram_used_mb = 0;
    u64 ram_total_mb = 0;
    double sd_mbps = 0.0;
    double sd_hit_pct = 0.0;
    double sd_req_mb = 0.0;
    u64 pad_raw = 0;
    u32 pad_ps4 = 0;
    u32 pad_reads = 0;
};
/// Render thread: records one frame's FPS and frame-time sample into the Horizon HUD history.
void RecordHorizonFps(float fps);
void RecordHorizonFrameMs(float ms);
/// Render thread: builds the top-left performance HUD and modal overlays, capturing them for Update/Record.
void RenderHorizonHud(const HorizonHudInfo& info);
/// Render thread: clears any captured HUD geometry so the overlay disappears immediately.
void ClearHorizonHud();
#endif

} // namespace Gr2Port::ImGuiRelay

#ifdef GR2_HORIZON_NATIVE
extern "C" {
typedef struct Gr2SaveDialogItemSnap {
    uint64_t size_bytes;
    int64_t mtime;
    char dir_name[32];
    char title[128];
    char subtitle[128];
    char detail[256];
    uint8_t is_new;
    uint8_t _pad[7];
} Gr2SaveDialogItemSnap;

typedef struct Gr2SaveDialogSnap {
    int32_t mode;
    int32_t disp_type;
    int32_t button_mode;
    int32_t selected;
    int32_t item_count;
    uint32_t progress;
    uint8_t open;
    uint8_t allow_back;
    uint8_t ab_swapped;
    uint8_t _pad[5];
    char heading[96];
    char message[512];
    Gr2SaveDialogItemSnap items[16];
} Gr2SaveDialogSnap;

void gr2_horizon_hud_toggle(void);
bool gr2_horizon_hud_visible(void);
int gr2_horizon_hud_mode(void);
void gr2_horizon_hud_set_mode(int mode);
int gr2_horizon_hud_position(void);
void gr2_horizon_hud_set_position(int pos);
bool gr2_logging_enabled(void) __attribute__((weak));
void gr2_set_logging_enabled(bool enabled) __attribute__((weak));
bool gr2_pad_ab_swapped(void) __attribute__((weak));
uint64_t gr2_pad_last_raw(void) __attribute__((weak));
uint32_t gr2_pad_last_ps4(void) __attribute__((weak));
uint32_t gr2_pad_read_count(void) __attribute__((weak));
bool gr2_savedialog_is_open(void) __attribute__((weak));
bool gr2_savedialog_get_snapshot(Gr2SaveDialogSnap* out) __attribute__((weak));
bool gr2_savedialog_read_icon(const char* dir_name, uint8_t* out_buf, size_t cap,
                              size_t* out_len) __attribute__((weak));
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
bool gr2_settings_menu_is_open(void) __attribute__((weak));
bool gr2_settings_menu_get_snapshot(Gr2SettingsMenuSnap* out) __attribute__((weak));
unsigned gr2_get_fps_cap(void) __attribute__((weak));
bool gr2_confirm_is_cross(void) __attribute__((weak));
bool gr2_horizon_query_display(uint32_t* out_hz, bool* out_vrr);
bool gr2_horizon_get_shared_font(int font_type, const void** out_data, size_t* out_size);
}
#endif
