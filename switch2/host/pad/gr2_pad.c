// SPDX-License-Identifier: GPL-2.0-or-later
#include "prelude.inc"
#include "ps4_pad_motion.h"

#include <string.h>
#ifdef __SWITCH__
#include <stdatomic.h>
#include <stdio.h>
#include <switch.h>

extern void gr2_horizon_hud_toggle(void) __attribute__((weak));
extern void gr2_settings_menu_toggle(void) __attribute__((weak));
extern bool gr2_settings_menu_is_open(void) __attribute__((weak));
extern void gr2_settings_menu_feed_pad(uint64_t raw_held, int32_t lx, int32_t ly, bool ab_swapped) __attribute__((weak));
extern bool gr2_savedialog_is_open(void) __attribute__((weak));
extern void gr2_savedialog_feed_pad(uint64_t raw_held, int32_t lx, int32_t ly, bool ab_swapped) __attribute__((weak));
extern void gr2_photo_ui_on_pad_read(void) __attribute__((weak));
extern void gr2_photo_ui_toggle_hidden(void) __attribute__((weak));
extern bool gr2_photo_ui_is_camera_out(void) __attribute__((weak));

#define GR2_AB_SWAP_PATH "sdmc:/switch/gr2port/ab-swap.txt"
static atomic_bool g_ab_swapped = false;
static bool g_ab_swap_loaded = false;

static void load_ab_swap(void) {
    if (g_ab_swap_loaded) return;
    g_ab_swap_loaded = true;
    FILE *f = fopen(GR2_AB_SWAP_PATH, "r");
    if (!f) return;
    char buf[16] = {0};
    if (fgets(buf, sizeof(buf), f)) {
        const bool swapped = (buf[0] == '1' || buf[0] == 'y' || buf[0] == 'Y' || buf[0] == 't' || buf[0] == 'T');
        atomic_store_explicit(&g_ab_swapped, swapped, memory_order_relaxed);
    }
    fclose(f);
}

static void save_ab_swap(bool swapped) {
    FILE *f = fopen(GR2_AB_SWAP_PATH, "w");
    if (!f) return;
    fputs(swapped ? "1\n" : "0\n", f);
    fclose(f);
}

static atomic_uint_fast64_t g_pad_last_raw = 0;
static atomic_uint g_pad_last_ps4 = 0;
static atomic_uint g_pad_read_count = 0;

bool gr2_pad_ab_swapped(void) {
    return atomic_load_explicit(&g_ab_swapped, memory_order_relaxed);
}

void gr2_pad_set_ab_swapped(bool swapped) {
    load_ab_swap();
    atomic_store_explicit(&g_ab_swapped, swapped, memory_order_relaxed);
    save_ab_swap(swapped);
}

uint64_t gr2_pad_last_raw(void) {
    return atomic_load_explicit(&g_pad_last_raw, memory_order_relaxed);
}

uint32_t gr2_pad_last_ps4(void) {
    return atomic_load_explicit(&g_pad_last_ps4, memory_order_relaxed);
}

uint32_t gr2_pad_read_count(void) {
    return atomic_load_explicit(&g_pad_read_count, memory_order_relaxed);
}
#endif

enum {
    PAD_L3 = 0x0002, PAD_R3 = 0x0004, PAD_OPTIONS = 0x0008,
    PAD_UP = 0x0010, PAD_RIGHT = 0x0020, PAD_DOWN = 0x0040, PAD_LEFT = 0x0080,
    PAD_L2 = 0x0100, PAD_R2 = 0x0200, PAD_L1 = 0x0400, PAD_R1 = 0x0800,
    PAD_TRIANGLE = 0x1000, PAD_CIRCLE = 0x2000, PAD_CROSS = 0x4000, PAD_SQUARE = 0x8000,
    PAD_TOUCH = 0x100000,
};

enum {
    PAD_HANDLE = 1, PAD_INVALID_ARGUMENT = 1, PAD_INVALID_HANDLE = 3,
    PAD_ALREADY_OPENED = 4, PAD_NOT_INITIALIZED = 5, PAD_NO_HANDLE = 8,
    PAD_SPECIAL_PORT = 2,
};

struct PadPoint { uint16_t x, y; uint8_t finger, padding[3]; };
struct PadTouch {
    uint8_t fingers, padding[3];
    uint32_t duration_us;
    struct PadPoint points[2];
};
struct PadData {
    uint32_t buttons;
    uint8_t left_x, left_y, right_x, right_y, l2, r2;
    uint16_t padding;
    float orientation[4], acceleration[3], angular_velocity[3];
    struct PadTouch touch;
    uint8_t connected;
    uint64_t timestamp;
    uint8_t extension[16], connected_count, device_data[15];
};
struct ControllerInfo {
    float density;
    uint16_t touch_width, touch_height;
    uint8_t dead_zone_left, dead_zone_right, type, connected_count, connected, padding[3];
    int32_t device_class;
    uint8_t reserved[8];
};
struct PadVibration { uint8_t large_motor, small_motor; };

_Static_assert(sizeof(struct PadData) == 120 && offsetof(struct PadData, timestamp) == 80, "PS4 pad data ABI");
_Static_assert(sizeof(struct ControllerInfo) == 28, "PS4 controller information ABI");
_Static_assert(sizeof(struct PadVibration) == 2, "PS4 pad vibration ABI");

static struct {
    bool initialized, opened, connected, reported_input;
    uint8_t connected_count;
    PadMotionState motion;
#ifdef __SWITCH__
    PadState native;
    uint64_t touch_start_us;
    uint8_t next_finger;
    bool minus_held;
    bool minus_chord_used;
    uint64_t minus_down_us;
    uint64_t touch_click_start_us;
    uint64_t touch_click_until_us;
    uint16_t touch_click_x;
    uint8_t touch_click_finger;
    bool ts_active;
    u32 ts_hw_finger_id;
    int32_t ts_origin_x;
    int32_t ts_origin_y;
    int32_t ts_max_dist_sq;
    uint64_t ts_down_us;
    uint8_t ts_ps4_finger;
    HidSixAxisSensorHandle sensor;
    HidNpadIdType sensor_id;
    HidNpadStyleTag sensor_style;
    unsigned sensor_index;
    bool sensor_started, sensor_sampled, reported_sensor;
    uint64_t sensor_sample_number;
    PadMotionOut sensor_output;
    bool special_port;
    HidVibrationDeviceHandle vibration_handles[2];
    HidNpadIdType vibration_id;
    HidNpadStyleTag vibration_style;
    int vibration_count;
#endif
} pad;

#ifdef __SWITCH__
static void stop_motion(void) {
    if (pad.sensor_started) hidStopSixAxisSensor(pad.sensor);
    pad.sensor_started = false;
    pad.sensor_sampled = false;
    pad.sensor_style = 0;
}

static Result send_vibration(struct PadVibration motors) {
    const HidVibrationValue value = {
        .amp_low = motors.large_motor / 255.0f, .freq_low = 160.0f,
        .amp_high = motors.small_motor / 255.0f, .freq_high = 320.0f,
    };
    const HidVibrationValue values[] = {value, value};
    return hidSendVibrationValues(pad.vibration_handles, values, pad.vibration_count);
}

static void stop_vibration(void) {
    if (pad.vibration_count) send_vibration((struct PadVibration){0});
    pad.vibration_count = 0;
}

static HidNpadIdType active_npad_id(void) {
    if (padIsHandheld(&pad.native)) return HidNpadIdType_Handheld;
    for (int id = HidNpadIdType_No1; id <= HidNpadIdType_No8; ++id) {
        if (padIsNpadActive(&pad.native, (HidNpadIdType)id)) return (HidNpadIdType)id;
    }
    return HidNpadIdType_No1;
}

static void vibrate_switch(struct PadVibration motors) {
    if (pad.special_port) return;
    if (!motors.large_motor && !motors.small_motor) {
        stop_vibration();
        return;
    }

    padUpdate(&pad.native);
    const HidNpadIdType id = active_npad_id();
    const u32 styles = padIsNpadActive(&pad.native, id) ?
                       hidGetNpadStyleSet(id) & HidNpadStyleSet_NpadStandard : 0;
    const HidNpadStyleTag style = (HidNpadStyleTag)(styles & (0U - styles));
    if (!style) {
        stop_vibration();
        return;
    }

    if (!pad.vibration_count || id != pad.vibration_id || style != pad.vibration_style) {
        stop_vibration();
        int count = (style & HidNpadStyleSet_NpadFullCtrl) ? 2 : 1;
        Result result = hidInitializeVibrationDevices(pad.vibration_handles, count, id, style);
        if (R_FAILED(result) && count == 2) {
            count = 1;
            result = hidInitializeVibrationDevices(pad.vibration_handles, count, id, style);
        }
        if (R_FAILED(result)) return;
        pad.vibration_count = count;
        pad.vibration_id = id;
        pad.vibration_style = style;
    }
    if (R_FAILED(send_vibration(motors))) stop_vibration();
}
#endif

void gr_pad_reset(void) {
#ifdef __SWITCH__
    stop_motion();
    stop_vibration();
#endif
    memset(&pad, 0, sizeof(pad));
}

static int32_t pad_error(unsigned error) {
    return (int32_t)(UINT32_C(0x80920000) | error);
}

static int32_t initialize_pad(void) {
    if (pad.initialized) return 0;
#ifdef __SWITCH__
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    padInitializeAny(&pad.native);
    hidInitializeTouchScreen();
#endif
    pad.initialized = true;
    return 0;
}

static bool valid_port(const GuestContext *ctx) {
    const int32_t user = (int32_t)ctx->rdi, type = (int32_t)ctx->rsi;
    return (user == GR_PS4_INITIAL_USER || user == 1 || user == 0xff) &&
           (type == 0 || type == PAD_SPECIAL_PORT) && (int32_t)ctx->rdx == 0;
}

static int32_t open_pad(const GuestContext *ctx, bool lookup) {
    if (!pad.initialized) return pad_error(PAD_NOT_INITIALIZED);
    if (!valid_port(ctx)) return pad_error(PAD_INVALID_ARGUMENT);
    if (lookup) return pad.opened ? PAD_HANDLE : pad_error(PAD_NO_HANDLE);
    if (pad.opened) return pad_error(PAD_ALREADY_OPENED);
    pad.opened = true;
    pad.motion = (PadMotionState){.on = true, .tilt = true, .deadband = true};
#ifdef __SWITCH__
    pad.special_port = (int32_t)ctx->rsi == PAD_SPECIAL_PORT;
#endif
    return PAD_HANDLE;
}

static bool valid_handle(uint64_t value) {
    return pad.opened && (int32_t)value == PAD_HANDLE;
}

static int32_t close_pad(const GuestContext *ctx) {
    if (!valid_handle(ctx->rdi)) return pad_error(PAD_INVALID_HANDLE);
    pad.opened = false;
#ifdef __SWITCH__
    stop_motion();
    stop_vibration();
#endif
    return 0;
}

static int32_t set_vibration(const GuestContext *ctx) {
    if (!valid_handle(ctx->rdi)) return pad_error(PAD_INVALID_HANDLE);
    if (!ctx->rsi || !gr_guest_range(ctx->rsi, sizeof(struct PadVibration), 1)) {
        return pad_error(PAD_INVALID_ARGUMENT);
    }
#ifdef __SWITCH__
    struct PadVibration motors;
    memcpy(&motors, (void *)(uintptr_t)ctx->rsi, sizeof(motors));
    vibrate_switch(motors);
#endif
    return 0;
}

static int32_t set_motion_option(const GuestContext *ctx, int *option) {
    if (!valid_handle(ctx->rdi)) return pad_error(PAD_INVALID_HANDLE);
    *option = (int32_t)ctx->rsi != 0;
#ifdef __SWITCH__
    if (!pad.motion.on) stop_motion();
#endif
    return 0;
}

static int32_t reset_orientation(const GuestContext *ctx) {
    if (!valid_handle(ctx->rdi)) return pad_error(PAD_INVALID_HANDLE);
    pad.motion.orient = kPadQuatIdentity;
#ifdef __SWITCH__
    pad.sensor_sampled = false;
#endif
    return 0;
}

#ifdef __SWITCH__
static uint8_t stick_axis(int32_t value) {
    if (value >= 32767) return 255;
    if (value <= -32768) return 0;
    return (uint8_t)((value + 32768) >> 8);
}

static void sample_motion(struct PadData *sample) {
    if (!pad.motion.on) return;
    const HidNpadIdType id = active_npad_id();
    const u32 native_style = hidGetNpadStyleSet(id) & HidNpadStyleSet_NpadStandard;
    if (!native_style) {
        stop_motion();
        return;
    }
    const HidNpadStyleTag style = (HidNpadStyleTag)(native_style & (0U - native_style));
    const unsigned index = style == HidNpadStyleTag_NpadJoyDual && (padGetAttributes(&pad.native) & HidNpadAttribute_IsRightConnected) ? 1 : 0;
    if (style != pad.sensor_style || id != pad.sensor_id || index != pad.sensor_index) {
        stop_motion();
        pad.sensor_style = style;
        pad.sensor_id = id;
        pad.sensor_index = index;
        HidSixAxisSensorHandle handles[2];
        const int count = style == HidNpadStyleTag_NpadJoyDual ? 2 : 1;
        if (R_SUCCEEDED(hidGetSixAxisSensorHandles(handles, count, id, style)) &&
            R_SUCCEEDED(hidStartSixAxisSensor(handles[index]))) {
            pad.sensor = handles[index];
            pad.sensor_started = true;
        }
    }
    if (!pad.sensor_started) return;
    HidSixAxisSensorState state;
    if (!hidGetSixAxisSensorStates(pad.sensor, &state, 1) || !(state.attributes & HidSixAxisSensorAttribute_IsConnected)) return;
    if (!pad.sensor_sampled || state.sampling_number != pad.sensor_sample_number) {
        /* Horizon reports turns/s and g. The PS4 pad uses rad/s and its controller axes. */
        const double radians_per_turn = 6.283185307179586;
        const HidVector gyro = state.angular_velocity, accel = state.acceleration;
        const PadMotionSample motion = {
            .device = 1, .pose = kPadQuatIdentity,
            .rate = {gyro.x * radians_per_turn, gyro.z * radians_per_turn, -gyro.y * radians_per_turn},
            .accel = {-accel.x, -accel.z, accel.y},
        };
        if (!pad.sensor_sampled) pad_motion_reset(&pad.motion, &motion, sample->timestamp);
        pad_motion_update(&pad.motion, &motion, sample->timestamp, &pad.sensor_output);
        pad.sensor_sampled = true;
        pad.sensor_sample_number = state.sampling_number;
    }
    memcpy(sample->orientation, pad.sensor_output.quat, sizeof(sample->orientation));
    memcpy(sample->acceleration, pad.sensor_output.accel, sizeof(sample->acceleration));
    memcpy(sample->angular_velocity, pad.sensor_output.vel, sizeof(sample->angular_velocity));
    if (!pad.reported_sensor) {
        pad.reported_sensor = true;
        gr_report_pad("first six-axis state delivered to guest", 0);
    }
}

static void sample_switch(struct PadData *sample) {
    static const struct { uint64_t from; uint32_t to; } buttons[] = {
        {HidNpadButton_StickL, PAD_L3}, {HidNpadButton_StickR, PAD_R3}, {HidNpadButton_Plus, PAD_OPTIONS},
        {HidNpadButton_Up, PAD_UP}, {HidNpadButton_Right, PAD_RIGHT},
        {HidNpadButton_Down, PAD_DOWN}, {HidNpadButton_Left, PAD_LEFT},
        {HidNpadButton_ZL, PAD_L2}, {HidNpadButton_ZR, PAD_R2},
        {HidNpadButton_L, PAD_L1}, {HidNpadButton_R, PAD_R1},
        {HidNpadButton_X, PAD_TRIANGLE}, {HidNpadButton_A, PAD_CIRCLE},
        {HidNpadButton_B, PAD_CROSS}, {HidNpadButton_Y, PAD_SQUARE}, {HidNpadButton_Minus, PAD_TOUCH},
    };
    padUpdate(&pad.native);
    const bool connected = padIsConnected(&pad.native);
    if (connected != pad.connected) {
        if (connected) ++pad.connected_count;
        pad.connected = connected;
        gr_report_pad(connected ? "controller connected" : "controller disconnected", 0);
    }
    sample->connected = connected;
    sample->connected_count = pad.connected_count;
    if (!connected) {
        pad.touch_start_us = 0;
        pad.minus_held = false;
        pad.minus_chord_used = false;
        pad.ts_active = false;
        pad.touch_click_until_us = 0;
        stop_motion();
        stop_vibration();
        return;
    }
    sample_motion(sample);
    load_ab_swap();
    const uint64_t now = sample->timestamp;
    const uint64_t held = padGetButtons(&pad.native);
    const bool minus_down = (held & HidNpadButton_Minus) != 0;
    if (minus_down && !pad.minus_held) {
        pad.minus_held = true;
        pad.minus_chord_used = false;
        pad.minus_down_us = now;
    }
    static bool hud_chord_held = false;
    static bool settings_chord_held = false;
    static bool photo_hide_chord_held = false;
    static int dialog_grace = 0;
    const bool hud_chord =
        (held & (HidNpadButton_Minus | HidNpadButton_Plus)) ==
        (HidNpadButton_Minus | HidNpadButton_Plus);
    const bool settings_chord =
        !hud_chord &&
        (held & (HidNpadButton_Minus | HidNpadButton_A)) ==
            (HidNpadButton_Minus | HidNpadButton_A);
    const bool photo_hide_chord =
        !hud_chord && !settings_chord &&
        (held & (HidNpadButton_StickL | HidNpadButton_ZR)) ==
            (HidNpadButton_StickL | HidNpadButton_ZR);
    if (hud_chord || settings_chord) {
        pad.minus_chord_used = true;
    }
    if (!minus_down && pad.minus_held) {
        if (!pad.minus_chord_used && (now - pad.minus_down_us) < 400000ULL) {
            pad.next_finger = (pad.next_finger % 127) + 1;
            pad.touch_click_finger = pad.next_finger;
            pad.touch_click_x = 960;
            pad.touch_click_start_us = now;
            pad.touch_click_until_us = now + 120000ULL;
        }
        pad.minus_held = false;
        pad.minus_chord_used = false;
    }
    atomic_store_explicit(&g_pad_last_raw, held, memory_order_relaxed);
    if (hud_chord && !hud_chord_held) {
        if (gr2_horizon_hud_toggle) gr2_horizon_hud_toggle();
    }
    hud_chord_held = hud_chord;
    if (settings_chord && !settings_chord_held) {
        if (gr2_settings_menu_toggle) gr2_settings_menu_toggle();
        gr_report_pad("toggled unified settings menu", 0);
    }
    settings_chord_held = settings_chord;
    if (gr2_photo_ui_on_pad_read) {
        gr2_photo_ui_on_pad_read();
    }
    const bool menu_busy = (gr2_settings_menu_is_open && gr2_settings_menu_is_open()) ||
                           (gr2_savedialog_is_open && gr2_savedialog_is_open());
    if (photo_hide_chord && !photo_hide_chord_held && !menu_busy) {
        if (gr2_photo_ui_is_camera_out && gr2_photo_ui_is_camera_out() &&
            gr2_photo_ui_toggle_hidden) {
            gr2_photo_ui_toggle_hidden();
        }
    }
    photo_hide_chord_held = photo_hide_chord;
    const bool ab_swapped = atomic_load_explicit(&g_ab_swapped, memory_order_relaxed);
    if (gr2_savedialog_is_open && gr2_savedialog_is_open()) {
        const HidAnalogStickState left = padGetStickPos(&pad.native, 0);
        if (!hud_chord && !settings_chord && gr2_savedialog_feed_pad) {
            gr2_savedialog_feed_pad(held, left.x, left.y, ab_swapped);
        }
        dialog_grace = 10;
        sample->buttons = 0;
        sample->l2 = 0;
        sample->r2 = 0;
        pad.touch_start_us = 0;
        pad.ts_active = false;
        pad.touch_click_until_us = 0;
        return;
    }
    if (gr2_settings_menu_is_open && gr2_settings_menu_is_open()) {
        const HidAnalogStickState left = padGetStickPos(&pad.native, 0);
        if (!hud_chord && !settings_chord && gr2_settings_menu_feed_pad) {
            gr2_settings_menu_feed_pad(held, left.x, left.y, ab_swapped);
        }
        dialog_grace = 10;
        sample->buttons = 0;
        sample->l2 = 0;
        sample->r2 = 0;
        pad.touch_start_us = 0;
        pad.ts_active = false;
        pad.touch_click_until_us = 0;
        return;
    }
    if (dialog_grace > 0) {
        --dialog_grace;
        sample->buttons = 0;
        sample->l2 = 0;
        sample->r2 = 0;
        pad.touch_start_us = 0;
        pad.ts_active = false;
        pad.touch_click_until_us = 0;
        return;
    }
    uint64_t game_held = held & ~(uint64_t)HidNpadButton_Minus;
    if (hud_chord) game_held &= ~(uint64_t)(HidNpadButton_Minus | HidNpadButton_Plus);
    if (settings_chord) game_held &= ~(uint64_t)(HidNpadButton_Minus | HidNpadButton_A);
    for (unsigned i = 0; i < sizeof(buttons) / sizeof(*buttons); ++i) {
        if (game_held & buttons[i].from) {
            uint32_t mapped = buttons[i].to;
            if (ab_swapped) {
                if (buttons[i].from == HidNpadButton_A) mapped = PAD_CROSS;
                else if (buttons[i].from == HidNpadButton_B) mapped = PAD_CIRCLE;
            }
            sample->buttons |= mapped;
        }
    }
    const HidAnalogStickState left = padGetStickPos(&pad.native, 0), right = padGetStickPos(&pad.native, 1);
    sample->left_x = stick_axis(left.x);
    sample->left_y = stick_axis(-(int32_t)left.y);
    sample->right_x = stick_axis(right.x);
    sample->right_y = stick_axis(-(int32_t)right.y);
    sample->l2 = (sample->buttons & PAD_L2) ? 255 : 0;
    sample->r2 = (sample->buttons & PAD_R2) ? 255 : 0;
    HidTouchScreenState ts = {0};
    const size_t ts_n = hidGetTouchScreenStates(&ts, 1);
    if (ts_n > 0 && ts.count > 0) {
        const HidTouchState *t = &ts.touches[0];
        if (!pad.ts_active || t->finger_id != pad.ts_hw_finger_id) {
            pad.ts_active = true;
            pad.ts_hw_finger_id = t->finger_id;
            pad.ts_origin_x = (int32_t)t->x;
            pad.ts_origin_y = (int32_t)t->y;
            pad.ts_max_dist_sq = 0;
            pad.ts_down_us = now;
            pad.next_finger = (pad.next_finger % 127) + 1;
            pad.ts_ps4_finger = pad.next_finger;
            pad.touch_click_until_us = 0;
        }
        /* Left half of screen (<640) maps to DS4 touchpad left center (480, 471); right half (>=640) maps to right center (1440, 471). */
        const int32_t anchor_x = (pad.ts_origin_x < 640) ? 480 : 1440;
        const int32_t dx = (int32_t)t->x - pad.ts_origin_x;
        const int32_t dy = (int32_t)t->y - pad.ts_origin_y;
        const int32_t dist_sq = dx * dx + dy * dy;
        if (dist_sq > pad.ts_max_dist_sq) pad.ts_max_dist_sq = dist_sq;
        int32_t px = anchor_x + (dx * 5) / 2;
        int32_t py = 471 + (dy * 5) / 2;
        if (px < 0) px = 0; else if (px > 1919) px = 1919;
        if (py < 0) py = 0; else if (py > 942) py = 942;
        sample->touch.fingers = 1;
        sample->touch.duration_us = (uint32_t)(now - pad.ts_down_us);
        sample->touch.points[0] = (struct PadPoint){
            .x = (uint16_t)px, .y = (uint16_t)py, .finger = pad.ts_ps4_finger
        };
        /* Press-and-hold still >= 450ms asserts PAD_TOUCH (Panther Mode / hold touchpad). */
        if (pad.ts_max_dist_sq <= 30 * 30 && (now - pad.ts_down_us) >= 450000ULL) {
            sample->buttons |= PAD_TOUCH;
        }
        pad.touch_start_us = pad.ts_down_us;
    } else {
        if (pad.ts_active) {
            /* Short stationary tap on screen -> clean 110ms DS4 touchpad left/right click. */
            if (pad.ts_max_dist_sq <= 30 * 30 && (now - pad.ts_down_us) < 300000ULL) {
                pad.touch_click_finger = pad.ts_ps4_finger;
                pad.touch_click_x = (pad.ts_origin_x < 640) ? 480u : 1440u;
                pad.touch_click_start_us = now;
                pad.touch_click_until_us = now + 110000ULL;
            }
            pad.ts_active = false;
        }
        if (pad.touch_click_until_us != 0 && now < pad.touch_click_until_us) {
            sample->buttons |= PAD_TOUCH;
            sample->touch.fingers = 1;
            sample->touch.duration_us = (uint32_t)(now - pad.touch_click_start_us);
            sample->touch.points[0] = (struct PadPoint){
                .x = pad.touch_click_x ? pad.touch_click_x : 960u,
                .y = 471,
                .finger = pad.touch_click_finger
            };
            pad.touch_start_us = pad.touch_click_start_us;
        } else {
            pad.touch_click_until_us = 0;
            pad.touch_start_us = 0;
        }
    }
}
#endif

#include "replay.inc"

static struct PadData sample_pad(void) {
    struct PadData sample = {
        .left_x = 128, .left_y = 128, .right_x = 128, .right_y = 128,
        .orientation = {0, 0, 0, 1}, .timestamp = gr_process_time_us(),
    };
    if (replay_sample(&sample)) {
        source = GR2_PAD_REPLAY;
    } else {
#ifdef __SWITCH__
        source = GR2_PAD_HID;
        sample_switch(&sample);
#endif
        if (!sample.connected) source = GR2_PAD_NO_DEVICE;
    }
    return sample;
}

static int32_t read_pad(const GuestContext *ctx, bool buffered) {
    static enum Gr2PadSource last_source;
    static uint32_t last_buttons;
    static unsigned logged_changes;
    if (!valid_handle(ctx->rdi)) return pad_error(PAD_INVALID_HANDLE);
    const int32_t count = (int32_t)ctx->rdx;
    if ((buffered && (count < 1 || count > 64)) ||
        !ctx->rsi || !gr_guest_range(ctx->rsi, sizeof(struct PadData), 2)) return pad_error(PAD_INVALID_ARGUMENT);
    const struct PadData sample = sample_pad();
#ifdef __SWITCH__
    atomic_store_explicit(&g_pad_last_ps4, sample.buttons, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_pad_read_count, 1u, memory_order_relaxed);
#endif
    memcpy((void *)(uintptr_t)ctx->rsi, &sample, sizeof(sample));
    if (last_source != source) {
        last_source = source;
        gr_report_pad("input source delivered to guest", sample.buttons);
    }
    if (sample.buttons != last_buttons) {
        last_buttons = sample.buttons;
        if (sample.buttons && !pad.reported_input) {
            pad.reported_input = true;
            gr_report_pad("first button state delivered to guest", sample.buttons);
        } else if (sample.buttons && pad.reported_input && logged_changes < 128) {
            ++logged_changes;
            gr_report_pad("button state delivered to guest", sample.buttons);
        }
    }
    return buffered ? 1 : 0;
}

static int32_t pad_information(const GuestContext *ctx) {
    if (!valid_handle(ctx->rdi)) return pad_error(PAD_INVALID_HANDLE);
    if (!ctx->rsi || !gr_guest_range(ctx->rsi, sizeof(struct ControllerInfo), 2)) return pad_error(PAD_INVALID_ARGUMENT);
    const struct PadData sample = sample_pad();
    const struct ControllerInfo info = {
        .density = 44.86f, .touch_width = 1920, .touch_height = 943, .dead_zone_left = 2, .dead_zone_right = 2,
        .connected = sample.connected, .connected_count = sample.connected_count,
    };
    memcpy((void *)(uintptr_t)ctx->rsi, &info, sizeof(info));
    return 0;
}

#include "wrappers.inc"
