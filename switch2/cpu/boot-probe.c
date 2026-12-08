// SPDX-License-Identifier: GPL-2.0-or-later
// Start the real eboot with its six local relocated images and stop at the first unsupported import.
#include "boot-entry.h"
#include "image-loader.h"
#include "import-stdio.h"
#include "sync-event.h"
#include "sync-mutex.h"
#include "sync-rwlock.h"
#include "sync-sema.h"
#include "sync-thread.h"
#include "wifi-debug.h"
#include "cpu/guest_cpu.h"

extern void gr2_app_content_configure(int (*check)(uintptr_t, size_t), int32_t (*start_module)(uint32_t));
extern uintptr_t gr2_app_content_import(const char *module, const char *nid);
extern void gr2_system_configure(int (*check)(uintptr_t, size_t), void (*hide_splash)(void));
extern uintptr_t gr2_system_import(const char *module, const char *nid);
extern void gr2_offline_user_configure(int (*check)(uintptr_t, size_t));
extern uintptr_t gr2_offline_user_import(const char *library, const char *nid);
extern void gr2_fiber_configure(int (*check)(uintptr_t, size_t));
extern uintptr_t gr2_fiber_import(const char *module, const char *nid);
extern void gr2_rtc_configure(int (*check)(uintptr_t, size_t));
extern uintptr_t gr2_rtc_import(const char *module, const char *nid);
extern uintptr_t gr2_json2_import(const char *library, const char *nid);
extern void gr2_savedata_configure(int (*check)(uintptr_t, size_t));
extern uintptr_t gr2_savedata_import(const char *library, const char *nid);
extern void gr2_font_configure(int (*check)(uintptr_t, size_t)) __attribute__((weak));
extern uintptr_t gr2_font_import(const char *library, const char *nid) __attribute__((weak));
extern void gr2_avplayer_configure(int (*check)(uintptr_t, size_t), void (*log_fn)(const char *));
extern uintptr_t gr2_avplayer_import(const char *library, const char *nid);
extern void gr2_image_codec_configure(int (*check)(uintptr_t, size_t));
extern uintptr_t gr2_image_codec_import(const char *library, const char *nid);

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef GR2_FULL_AOT
#include "frame-hook.h"
#endif
#ifdef GR2_HAVE_RENDERER
#include "horizon-renderer.h"
#include "horizon-log.h"
#endif
#ifdef GR2_HAVE_GNM_STATE
#include "gnm-state.h"
#endif
#ifdef GR2_HAVE_PAD
#include "pad/gr2_pad.h"
extern uintptr_t gr2_hid_pad_import(const char *module, const char *nid);
#endif
#ifdef GR2_HAVE_DIRECT
#include "gr2_direct.h"
#include "guest-va.h"
#endif
#ifdef GR2_HAVE_FLEX
extern bool gr2FlexInit(uint64_t aperture);
extern uint64_t gr2FlexAvailable(void);
extern int32_t gr2FlexMap(void **address, uint64_t length, uint32_t protection, uint32_t flags);
extern bool gr2FlexContains(const void *address, size_t length, unsigned protection);
extern int32_t gr2FlexUnmap(void *address, uint64_t length);
#endif
#ifdef GR2_HAVE_APP0
#include "gr2_app0.h"
extern void gr2_file_set_pointer_check(int (*check)(uintptr_t, size_t));
extern uintptr_t gr2_file_import(const char *library, const char *nid);
#endif
#ifdef __SWITCH__
#include <switch.h>
extern bool gr2UsbOpen(const char *report_path) __attribute__((weak));
extern void gr2UsbPublish(const char *data, size_t size) __attribute__((weak));
extern bool gr2UsbPollReload(void) __attribute__((weak));
extern uint32_t gr2UsbScheduleReload(void) __attribute__((weak));
extern uint32_t gr2UsbReturnToBridge(void) __attribute__((weak));
extern void gr2UsbClose(void) __attribute__((weak));
#endif
#ifdef GR2_HAVE_NATIVE_CRASH
#include "native-crash.h"
#endif
#include "diag-wait.h"

extern uint64_t gr2_offline_np_stub_calls(void) __attribute__((weak));
extern size_t gr2_avplayer_format_status(char *dst, size_t cap) __attribute__((weak));
extern size_t gr2_app0_format_io_stats(char *buf, size_t cap) __attribute__((weak));
extern size_t gr2_horizon_format_perf(char *dst, size_t cap) __attribute__((weak));
extern size_t gr2_horizon_apply_patch_by_name(uintptr_t image_base, size_t image_span, const char *patch_name) __attribute__((weak));
extern void gr2_photo_ui_set_base(uintptr_t module_base) __attribute__((weak));
extern void gr2_photo_ui_on_camera_frame(uint64_t camera_ptr) __attribute__((weak));
extern bool gr2_smoke_should_suppress(uint32_t hash) __attribute__((weak));

enum { MAX_DIAGNOSTIC_IMPORTS = 1024, STACK_SIZE = 2 * 1024 * 1024 };
static _Alignas(16) unsigned char import_code[MAX_DIAGNOSTIC_IMPORTS * 16];
static Gr2Import pending[MAX_DIAGNOSTIC_IMPORTS];
static size_t pending_count;
static _Thread_local jmp_buf checkpoint;
static _Thread_local bool guest_checkpoint_set;
static _Atomic int safe_exit_requested;
static _Atomic int gr2_return_to_launcher;
static _Atomic unsigned g_fps_cap = 60;
static _Atomic uint64_t safe_exit_request_us;
static _Atomic uint64_t total_video_flips;
static unsigned char *arena;
static unsigned char *guest_stack;
static Gr2ImageLayout layout;
static _Thread_local void *dtv[GR2_IMAGE_COUNT + 2];
static _Thread_local unsigned char *static_tls;
static uintptr_t guard_value = UINT64_C(0xDEADBEEF54321ABC);
static const char *progname = "eboot.bin";
static FILE *report;
static _Thread_local int guest_errno;
static uint64_t boot_monotonic;
static uint64_t boot_counter;
static _Thread_local uint64_t guest_affinity = 0xff;
static _Thread_local bool is_worker;
static _Thread_local void *worker_return;
#ifdef __SWITCH__
static char boot_head[16384];
static size_t boot_head_length;
static char live_log[96256];
static size_t live_length;
static char live_combined[114688];
static size_t live_combined_length;
static pthread_mutex_t live_lock = PTHREAD_MUTEX_INITIALIZER;

static void publish_live(const char *line, size_t length) {
    if (!length)
        return;
    gr2_wifi_debug_emit_log(line, length);
    if (!gr2UsbPublish)
        return;
    pthread_mutex_lock(&live_lock);
    if (boot_head_length < sizeof(boot_head)) {
        const size_t space = sizeof(boot_head) - boot_head_length;
        const size_t take = length < space ? length : space;
        memcpy(boot_head + boot_head_length, line, take);
        boot_head_length += take;
        line += take;
        length -= take;
    }
    if (length) {
        if (length > sizeof(live_log)) {
            line += length - sizeof(live_log);
            length = sizeof(live_log);
        }
        if (length > sizeof(live_log) - live_length) {
            size_t discard = length - (sizeof(live_log) - live_length);
            while (discard < live_length && live_log[discard - 1] != '\n')
                ++discard;
            live_length -= discard;
            memmove(live_log, live_log + discard, live_length);
        }
        memcpy(live_log + live_length, line, length);
        live_length += length;
    }
    size_t combined = boot_head_length;
    memcpy(live_combined, boot_head, boot_head_length);
    if (live_length) {
        static const char sep[] = "\n--- live tail ---\n";
        const size_t sep_len = sizeof(sep) - 1;
        if (combined + sep_len + live_length <= sizeof(live_combined)) {
            memcpy(live_combined + combined, sep, sep_len);
            combined += sep_len;
        }
        const size_t tail = live_length <= sizeof(live_combined) - combined
                                ? live_length
                                : sizeof(live_combined) - combined;
        memcpy(live_combined + combined, live_log + (live_length - tail), tail);
        combined += tail;
    }
    live_combined_length = combined;
    gr2UsbPublish(live_combined, combined);
    pthread_mutex_unlock(&live_lock);
}
#endif

extern void gr2_horizon_log_write(FILE *fallback, const char *data, size_t bytes) __attribute__((weak));
static pthread_mutex_t report_lock = PTHREAD_MUTEX_INITIALIZER;

static bool logging_enabled_flag(void) {
    extern bool gr2_logging_enabled(void) __attribute__((weak));
    return !gr2_logging_enabled || gr2_logging_enabled();
}

static void write_report_bytes(const char *data, size_t len) {
    if (!data || !len || !logging_enabled_flag() || !report)
        return;
    if (gr2_horizon_log_write) {
        gr2_horizon_log_write(report, data, len);
        return;
    }
    pthread_mutex_lock(&report_lock);
    fwrite(data, 1, len, report);
    fflush(report);
    pthread_mutex_unlock(&report_lock);
}

static void log_line(const char *format, ...) {
    va_list args;
    va_start(args, format);
    char line[512];
    int written = vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (written <= 0)
        return;
    const size_t len = (size_t)written < sizeof(line) ? (size_t)written : sizeof(line) - 1;
    write_report_bytes(line, len);
#ifdef __SWITCH__
    publish_live(line, len);
#endif
}

static void guest_stdio_line(const char *line) {
    if (!line)
        return;
    const size_t len = strlen(line);
    write_report_bytes(line, len);
#ifdef __SWITCH__
    publish_live(line, len);
#endif
}

static void avplayer_log_sink(const char *message) {
    if (message)
        log_line("%s", message);
}

void gr2_boot_log_msg(const char *msg) {
    if (msg)
        log_line("%s", msg);
}

static uint64_t monotonic_us(void);

static _Noreturn void request_safe_exit(const char *reason, int code) {
    if (reason && *reason)
        log_line("%s", reason);
    fflush(report);
    fflush(stderr);
#ifdef __SWITCH__
    fsync(2);
    fsdevCommitDevice("sdmc");
#endif
    if (!is_worker && guest_checkpoint_set)
        longjmp(checkpoint, code);
    uint64_t expected_us = 0;
    const uint64_t now_us = monotonic_us();
    atomic_compare_exchange_strong_explicit(&safe_exit_request_us, &expected_us,
                                            now_us ? now_us : 1u,
                                            memory_order_acq_rel, memory_order_acquire);
    atomic_store_explicit(&safe_exit_requested, 1, memory_order_release);
#ifdef __SWITCH__
    for (;;)
        svcSleepThread(100000000);
#else
    _Exit(code ? code : 1);
#endif
}

#ifdef __SWITCH__
static bool allow_usb_poll_during_guest_wait(void) {
    return is_worker || guest_checkpoint_set;
}

static bool poll_usb_or_safe_exit(void) {
    if (is_worker)
        return gr2_workers_shutting_down();
    if (atomic_load_explicit(&safe_exit_requested, memory_order_acquire) != 0 ||
        gr2_workers_shutting_down())
        return true;
    return gr2UsbPollReload && gr2UsbPollReload();
}

static void stop_guest_for_usb_reload(void) {
    if (is_worker)
        gr2_worker_exit_if_active();
    if (atomic_load_explicit(&safe_exit_requested, memory_order_acquire) != 0) {
        log_line("Safe exit requested; unwinding main thread cleanly\n");
        longjmp(checkpoint, 6);
    }
    log_line("USB requested reload while the original main thread was waiting\n");
    longjmp(checkpoint, 5);
}

_Noreturn void gr2_guest_cpu_stop(int status) {
    char msg[128];
    snprintf(msg, sizeof(msg),
             "Guest CPU stopped with status %d. See gr2port-switch2-guest-stderr.log.\n", status);
    request_safe_exit(msg, 5);
}
#endif

static int guest_stdio_flush(const void *stream) {
    /* The redirected console stream belongs to the host. A guest FILE is a
     * different ABI, so only the all-stream operation can use host stdio. */
    if (stream)
        return EOF;
    return fflush(report);
}
uint64_t guest_image_base;

void *runtime_low_map(size_t size, int prot) {
    (void)prot;
    return aligned_alloc(0x40, (size + 0x3f) & ~(size_t)0x3f);
}

static int within(uintptr_t pointer, size_t length, uintptr_t start, size_t span) {
    return pointer >= start && pointer - start <= span && length <= span - (pointer - start);
}

static int valid_guest(uintptr_t address, size_t size) {
    if (within(address, size, (uintptr_t)arena, layout.mapped_size) ||
        within(address, size, (uintptr_t)guest_stack, STACK_SIZE))
        return 1;
#ifdef GR2_HAVE_DIRECT
    if (gr2DirectContains((const void *)address, size, 3))
        return 1;
#endif
#ifdef GR2_HAVE_FLEX
    if (gr2FlexContains((const void *)address, size, 3))
        return 1;
#endif
    return address && gr2_worker_stack_contains(address, size);
}

static bool readable_guest(uintptr_t address, size_t size) {
    if (valid_guest(address, size))
        return true;
#ifdef GR2_HAVE_DIRECT
    if (gr2DirectContains((const void *)address, size, 1))
        return true;
#endif
#ifdef GR2_HAVE_FLEX
    if (gr2FlexContains((const void *)address, size, 1))
        return true;
#endif
    return false;
}

static void *guest_memset(void *dest, int value, size_t bytes) {
    if (!bytes)
        return dest;
#ifndef __SWITCH__
    if (!valid_guest((uintptr_t)dest, bytes)) {
        char msg[160];
        snprintf(msg, sizeof(msg), "PS4 memset target %p spans unregistered memory (%zu bytes)\n", dest, bytes);
        request_safe_exit(msg, 3);
    }
#endif
    return memset(dest, value, bytes);
}

static void *guest_memmove(void *dest, const void *source, size_t bytes) {
    if (!bytes)
        return dest;
#ifndef __SWITCH__
    if (!valid_guest((uintptr_t)dest, bytes) || !readable_guest((uintptr_t)source, bytes)) {
        char msg[160];
        snprintf(msg, sizeof(msg), "PS4 copy %p -> %p spans unregistered memory (%zu bytes)\n", source, dest, bytes);
        request_safe_exit(msg, 3);
    }
#endif
    return memmove(dest, source, bytes);
}

static int32_t guest_memcmp(const void *left, const void *right, size_t bytes) {
    if (!bytes)
        return 0;
#ifndef __SWITCH__
    if (!readable_guest((uintptr_t)left, bytes) || !readable_guest((uintptr_t)right, bytes)) {
        char msg[128];
        snprintf(msg, sizeof(msg), "PS4 memcmp spans unregistered memory (%zu bytes)\n", bytes);
        request_safe_exit(msg, 3);
    }
#endif
    return memcmp(left, right, bytes);
}

#ifdef GR2_HAVE_PAD
static bool pad_guest_range(const void *address, size_t size, unsigned protection) {
    (void)protection;
#ifdef __SWITCH__
    if (allow_usb_poll_during_guest_wait()) {
        static uint64_t last_pad_poll_us;
        const uint64_t now_us = monotonic_us();
        if (now_us >= last_pad_poll_us + 200000u) {
            last_pad_poll_us = now_us;
            if (poll_usb_or_safe_exit())
                stop_guest_for_usb_reload();
        }
    }
#endif
    return valid_guest((uintptr_t)address, size) != 0;
}

static void pad_event(enum Gr2PadSource source, const char *operation, uint32_t detail) {
    static unsigned lines;
    if (lines++ < 64)
        log_line("Original game pad %s source=%d detail=%#x\n", operation, source, detail);
}
#else
static int32_t headless_pad_init(void) { return 0; }
static int32_t headless_pad_open(int32_t user, int32_t type, int32_t index, const void *param) {
    (void)user; (void)type; (void)index; (void)param;
    return 1;
}
static int32_t headless_pad_close(int32_t handle) { (void)handle; return 0; }
static int32_t headless_pad_read_state(int32_t handle, unsigned char *data) {
    (void)handle;
    if (!valid_guest((uintptr_t)data, 0x60))
        return (int32_t)UINT32_C(0x80920001);
    unsigned char state[0x60] = {0};
    state[4] = 0x80;
    state[5] = 0x80;
    state[6] = 0x80;
    state[7] = 0x80;
    state[0x58] = 1;
    memcpy(data, state, sizeof(state));
    return 0;
}
static int32_t headless_pad_info(int32_t handle, unsigned char *info) {
    (void)handle;
    if (!valid_guest((uintptr_t)info, 0x20))
        return (int32_t)UINT32_C(0x80920001);
    unsigned char out[0x20] = {0};
    const uint16_t width = 1920, height = 943;
    memcpy(out + 8, &width, sizeof(width));
    memcpy(out + 10, &height, sizeof(height));
    out[0x18] = 1;
    out[0x19] = 1;
    memcpy(info, out, sizeof(out));
    return 0;
}
static int32_t headless_pad_noop(void) { return 0; }

static uintptr_t headless_pad_import(const char *module, const char *nid) {
    if (strcmp(module, "libScePad") != 0)
        return 0;
    static const struct { const char *nid; uintptr_t address; } bindings[] = {
        {"hv1luiJrqQM", (uintptr_t)headless_pad_init},
        {"xk0AcarP3V4", (uintptr_t)headless_pad_open},
        {"6ncge5+l5Qs", (uintptr_t)headless_pad_close},
        {"YndgXqQVV7c", (uintptr_t)headless_pad_read_state},
        {"gjP9-KQzoUk", (uintptr_t)headless_pad_info},
        {"yFVnOdGxvZY", (uintptr_t)headless_pad_noop},
        {"vDLMoJLde8I", (uintptr_t)headless_pad_noop},
        {"rIZnR6eSpvk", (uintptr_t)headless_pad_noop},
        {"RR4novUEENY", (uintptr_t)headless_pad_noop},
    };
    for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
        if (strcmp(nid, bindings[i].nid) == 0)
            return bindings[i].address;
    return 0;
}
#endif

static int *get_guest_errno(void) {
    return &guest_errno;
}

static int32_t guest_sched_yield(void) {
#ifdef __SWITCH__
    static _Thread_local unsigned yield_cnt = 0;
    if ((++yield_cnt & 1023u) == 0u &&
        allow_usb_poll_during_guest_wait() && poll_usb_or_safe_exit()) {
        stop_guest_for_usb_reload();
    }
    svcSleepThread(0);
    return 0;
#else
    const int result = sched_yield();
    if (result < 0) guest_errno = errno;
    return result;
#endif
}

static int32_t posix_clock_time(uint32_t id, int64_t out[2]) {
    if (!valid_guest((uintptr_t)out, 2 * sizeof(*out))) {
        guest_errno = EFAULT;
        return -1;
    }
    clockid_t host_clock;
    switch (id) {
    case 0: case 9: case 10: case 13: case 16: case 17: case 18: case 19:
        host_clock = CLOCK_REALTIME;
        break;
    case 4: case 5: case 7: case 8: case 11: case 12:
        host_clock = CLOCK_MONOTONIC;
        break;
    default:
        guest_errno = EINVAL;
        return -1;
    }
    struct timespec now;
    if (clock_gettime(host_clock, &now) != 0) {
        guest_errno = errno;
        return -1;
    }
    const int64_t result[] = {now.tv_sec, id == 13 ? 0 : now.tv_nsec};
    memcpy(out, result, sizeof(result));
    return 0;
}

static int32_t sce_clock_time(uint32_t id, int64_t out[2]) {
    return posix_clock_time(id, out) == 0 ? 0 :
        (int32_t)(UINT32_C(0x80020000) | (uint32_t)guest_errno);
}

static uint64_t monotonic_ns(void) {
    struct timespec now;
    return clock_gettime(CLOCK_MONOTONIC, &now) == 0
        ? (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec : 0;
}

static uint64_t monotonic_us(void) {
    return monotonic_ns() / 1000u;
}

static uint64_t sce_process_time(void) {
    uint64_t now = monotonic_us();
    return now >= boot_monotonic ? now - boot_monotonic : 0;
}

static uint64_t tsc_frequency(void) {
    return UINT64_C(1600000000);
}

static uint64_t read_tsc(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
        return 0;
    return (uint64_t)now.tv_sec * tsc_frequency() + (uint64_t)now.tv_nsec * 8 / 5;
}

static uint64_t process_counter(void) {
    const uint64_t now = read_tsc();
    return now >= boot_counter ? now - boot_counter : 0;
}

static int32_t kernel_usleep(uint32_t us) {
    uint64_t remaining = us;
    gr2_diag_wait_begin("sleep", remaining);
    while (remaining > 0) {
#ifdef __SWITCH__
        if (allow_usb_poll_during_guest_wait() && poll_usb_or_safe_exit())
            stop_guest_for_usb_reload();
        const uint64_t slice_us = remaining > 50000u ? 50000u : remaining;
#else
        const uint64_t slice_us = remaining;
#endif
        struct timespec delay = {(time_t)(slice_us / 1000000u), (long)((slice_us % 1000000u) * 1000u)};
        while (nanosleep(&delay, &delay) != 0) {
            if (errno != EINTR) {
                gr2_diag_wait_end();
                return (int32_t)(UINT32_C(0x80020000) | (uint32_t)errno);
            }
        }
        remaining -= slice_us;
    }
    gr2_diag_wait_end();
    return 0;
}

static int32_t kernel_sleep(uint32_t seconds) {
    uint64_t remaining = (uint64_t)seconds * UINT64_C(1000000);
    gr2_diag_wait_begin("sleep", remaining);
    while (remaining > 0) {
#ifdef __SWITCH__
        if (allow_usb_poll_during_guest_wait() && poll_usb_or_safe_exit())
            stop_guest_for_usb_reload();
        const uint64_t slice_us = remaining > 50000u ? 50000u : remaining;
#else
        const uint64_t slice_us = remaining;
#endif
        struct timespec delay = {(time_t)(slice_us / 1000000u), (long)((slice_us % 1000000u) * 1000u)};
        while (nanosleep(&delay, &delay) != 0) {
            if (errno != EINTR) {
                gr2_diag_wait_end();
                return (int32_t)(UINT32_C(0x80020000) | (uint32_t)errno);
            }
        }
        remaining -= slice_us;
    }
    gr2_diag_wait_end();
    return 0;
}

static int32_t kernel_gettimeofday(int64_t out[2], void *tz) {
    if (out) {
        if (!valid_guest((uintptr_t)out, 2 * sizeof(*out)))
            return (int32_t)UINT32_C(0x8002000e);
        struct timespec now;
        if (clock_gettime(CLOCK_REALTIME, &now) != 0)
            return (int32_t)(UINT32_C(0x80020000) | (uint32_t)errno);
        const int64_t tv[2] = {now.tv_sec, now.tv_nsec / 1000};
        memcpy(out, tv, sizeof(tv));
    }
    if (tz) {
        if (!valid_guest((uintptr_t)tz, 8))
            return (int32_t)UINT32_C(0x8002000e);
        memset(tz, 0, 8);
    }
    return 0;
}

static int32_t kernel_uuid_create(unsigned char out[16]) {
    if (!valid_guest((uintptr_t)out, 16))
        return (int32_t)UINT32_C(0x8002000e);
    static atomic_uint_fast64_t uuid_seq;
    const uint64_t words[2] = {
        monotonic_us() ^ UINT64_C(0x475232706f727431),
        (atomic_fetch_add(&uuid_seq, 1) + 1) ^ UINT64_C(0x5377697463683221),
    };
    unsigned char bytes[16];
    memcpy(bytes, words, sizeof(bytes));
    bytes[6] = (bytes[6] & 0x0f) | 0x40;
    bytes[8] = (bytes[8] & 0x3f) | 0x80;
    memcpy(out, bytes, sizeof(bytes));
    return 0;
}

static int32_t kernel_retail_gpo(void) {
    /* Upstream GR2port's GPI/GPO services are inert on the retail PS4 profile. */
    return 0;
}

static int32_t kernel_base_ps4(void) {
    return 0; /* Memory and CPU rules here use the verified retail base PS4 profile. */
}

static uintptr_t current_thread(void) {
    return gr2_worker_self();
}

static int32_t libc_internal_cxa_atexit(uintptr_t destructor, uintptr_t object, uintptr_t dso) {
    /* The verified 1.11 executable imports the same entry from its original libc. */
    const uintptr_t slot = guest_image_base + 0x1704c28;
    uintptr_t entry;
    if (!readable_guest(slot, sizeof(entry))) return -1;
    memcpy(&entry, (const void *)slot, sizeof(entry));
    const Gr2Image *libc = &layout.images[1];
    if (!within(entry, 1, guest_image_base + libc->offset, libc->code_size) ||
        !guest_cpu_is_guest(entry)) return -1;
    const uint64_t args[] = {destructor, object, dso};
    return (int32_t)guest_cpu_call(entry, 3, args);
}

static int32_t threads_equal(uintptr_t first, uintptr_t second) {
    return first == second;
}

static int32_t get_affinity(uintptr_t thread, uint64_t *mask) {
    if (thread != current_thread() || !valid_guest((uintptr_t)mask, sizeof(*mask)))
        return (int32_t)UINT32_C(0x80020016);
    memcpy(mask, &guest_affinity, sizeof(*mask));
    return 0;
}

static int32_t posix_sigprocmask(int32_t how, const void *set, void *oset) {
    (void)how;
    (void)set;
    if (oset) {
        if (!valid_guest((uintptr_t)oset, 16))
            return (int32_t)UINT32_C(0x8002000e);
        memset(oset, 0, 16);
    }
    return 0;
}

static int32_t posix_sigfillset(void *set) {
    if (!valid_guest((uintptr_t)set, 16))
        return -1;
    memset(set, 0xff, 16);
    return 0;
}

static uintptr_t posix_signal(int32_t sig, uintptr_t handler) {
    (void)sig;
    (void)handler;
    return 0;
}

enum { MAX_GUEST_TLS_KEYS = 64 };
static pthread_mutex_t guest_tls_key_lock = PTHREAD_MUTEX_INITIALIZER;
static bool guest_tls_key_used[MAX_GUEST_TLS_KEYS];
static _Thread_local void *guest_tls_values[MAX_GUEST_TLS_KEYS];

static int32_t sce_pthread_key_create(uint32_t *key_out, void *destructor) {
    (void)destructor;
    if (!valid_guest((uintptr_t)key_out, sizeof(*key_out)))
        return (int32_t)UINT32_C(0x80020016);
    pthread_mutex_lock(&guest_tls_key_lock);
    for (uint32_t i = 0; i < MAX_GUEST_TLS_KEYS; ++i) {
        if (!guest_tls_key_used[i]) {
            guest_tls_key_used[i] = true;
            memcpy(key_out, &i, sizeof(i));
            pthread_mutex_unlock(&guest_tls_key_lock);
            return 0;
        }
    }
    pthread_mutex_unlock(&guest_tls_key_lock);
    return (int32_t)UINT32_C(0x8002000b);
}

static int32_t sce_pthread_key_delete(uint32_t key) {
    if (key >= MAX_GUEST_TLS_KEYS)
        return (int32_t)UINT32_C(0x80020016);
    pthread_mutex_lock(&guest_tls_key_lock);
    guest_tls_key_used[key] = false;
    pthread_mutex_unlock(&guest_tls_key_lock);
    return 0;
}

static void *sce_pthread_getspecific(uint32_t key) {
    if (key >= MAX_GUEST_TLS_KEYS)
        return NULL;
    return guest_tls_values[key];
}

static int32_t sce_pthread_setspecific(uint32_t key, void *value) {
    if (key >= MAX_GUEST_TLS_KEYS)
        return (int32_t)UINT32_C(0x80020016);
    guest_tls_values[key] = value;
    return 0;
}

static int32_t sce_pthread_once(uint32_t *once_control, uintptr_t init_routine) {
    if (!valid_guest((uintptr_t)once_control, sizeof(*once_control)) || !init_routine)
        return (int32_t)UINT32_C(0x80020016);
    static pthread_mutex_t once_lock = PTHREAD_MUTEX_INITIALIZER;
    static pthread_cond_t once_cond = PTHREAD_COND_INITIALIZER;
    pthread_mutex_lock(&once_lock);
    for (;;) {
        uint32_t state = 0;
        memcpy(&state, once_control, sizeof(state));
        if (state == 1u) {
            pthread_mutex_unlock(&once_lock);
            return 0;
        }
        if (state == 0u) {
            const uint32_t in_prog = 2u;
            memcpy(once_control, &in_prog, sizeof(in_prog));
            break;
        }
        if (state == 2u || state == 3u) {
            pthread_cond_wait(&once_cond, &once_lock);
        } else {
            pthread_mutex_unlock(&once_lock);
            return (int32_t)UINT32_C(0x80020016);
        }
    }
    pthread_mutex_unlock(&once_lock);
    guest_cpu_call(init_routine, 0, NULL);
    pthread_mutex_lock(&once_lock);
    const uint32_t done = 1u;
    memcpy(once_control, &done, sizeof(done));
    pthread_cond_broadcast(&once_cond);
    pthread_mutex_unlock(&once_lock);
    return 0;
}

static int32_t kernel_getprio(uintptr_t thread, int32_t *prio) {
    (void)thread;
    if (!valid_guest((uintptr_t)prio, sizeof(*prio)))
        return (int32_t)UINT32_C(0x8002000e);
    const int32_t v = 700;
    memcpy(prio, &v, sizeof(v));
    return 0;
}

static int32_t kernel_setprio(uintptr_t thread, int32_t prio) {
    (void)thread;
    (void)prio;
    return 0;
}

static int32_t kernel_current_cpu(void) {
    return 0;
}

static int32_t posix_getpagesize(void) {
    return 16384;
}

static int32_t posix_nanosleep(const int64_t *req, int64_t *rem) {
    if (!readable_guest((uintptr_t)req, 16) || (rem && !valid_guest((uintptr_t)rem, 16)))
        return -1;
    if (req[0] < 0 || req[1] < 0 || req[1] >= 1000000000LL)
        return -1;
#ifdef __SWITCH__
    uint64_t remaining_ns = (uint64_t)req[0] * UINT64_C(1000000000) + (uint64_t)req[1];
    gr2_diag_wait_begin("sleep", remaining_ns / 1000u);
    while (remaining_ns > 0) {
        if (allow_usb_poll_during_guest_wait() && poll_usb_or_safe_exit())
            stop_guest_for_usb_reload();
        const uint64_t slice_ns = remaining_ns > UINT64_C(50000000) ? UINT64_C(50000000) : remaining_ns;
        struct timespec host_req = {(time_t)(slice_ns / UINT64_C(1000000000)),
                                    (long)(slice_ns % UINT64_C(1000000000))};
        struct timespec host_rem = {0};
        if (nanosleep(&host_req, &host_rem) != 0) {
            if (errno == EINTR) {
                const uint64_t slept = slice_ns - ((uint64_t)host_rem.tv_sec * UINT64_C(1000000000) +
                                                   (uint64_t)host_rem.tv_nsec);
                remaining_ns = remaining_ns > slept ? remaining_ns - slept : 0;
                continue;
            }
            if (rem) {
                const int64_t r[2] = {(int64_t)(remaining_ns / UINT64_C(1000000000)),
                                      (int64_t)(remaining_ns % UINT64_C(1000000000))};
                memcpy(rem, r, sizeof(r));
            }
            gr2_diag_wait_end();
            return -1;
        }
        remaining_ns -= slice_ns;
    }
    gr2_diag_wait_end();
    return 0;
#else
    struct timespec host_req = {(time_t)req[0], (long)req[1]}, host_rem = {0};
    const int rc = nanosleep(&host_req, rem ? &host_rem : NULL);
    if (rc != 0 && rem) {
        const int64_t r[2] = {(int64_t)host_rem.tv_sec, (int64_t)host_rem.tv_nsec};
        memcpy(rem, r, sizeof(r));
    }
    return rc;
#endif
}

static int32_t kernel_is_stack(uintptr_t addr) {
    uintptr_t base = (uintptr_t)guest_stack;
    return (guest_stack && addr >= base && addr < base + STACK_SIZE) ? 1 : 0;
}

static int32_t posix_getrusage(int32_t who, void *usage) {
    (void)who;
    if (!valid_guest((uintptr_t)usage, 144))
        return -1;
    memset(usage, 0, 144);
    return 0;
}

static int32_t utc_offset_seconds(time_t t, int32_t *dst_sec_out) {
    struct tm utc_tm, loc_tm;
    int32_t dst_sec = 0;
    if (!gmtime_r(&t, &utc_tm) || !localtime_r(&t, &loc_tm)) {
        if (dst_sec_out) *dst_sec_out = 0;
        return 0;
    }
    if (loc_tm.tm_isdst > 0) dst_sec = 3600;
    int day_diff = loc_tm.tm_yday - utc_tm.tm_yday;
    if (day_diff < -1) day_diff = 1;
    else if (day_diff > 1) day_diff = -1;
    const int32_t offset = day_diff * 86400 +
                           (loc_tm.tm_hour - utc_tm.tm_hour) * 3600 +
                           (loc_tm.tm_min - utc_tm.tm_min) * 60 +
                           (loc_tm.tm_sec - utc_tm.tm_sec);
    if (dst_sec_out) *dst_sec_out = dst_sec;
    return offset;
}

static int32_t kernel_utc_to_local(int64_t utc, int64_t *local_out, void *st_out, uint64_t *dst_out) {
    int32_t dst_sec = 0;
    const int32_t total_off = utc_offset_seconds((time_t)utc, &dst_sec);
    const int32_t west_sec = total_off - dst_sec;
    if (local_out) {
        if (!valid_guest((uintptr_t)local_out, sizeof(*local_out)))
            return (int32_t)UINT32_C(0x8002000e);
        const int64_t loc = utc + total_off;
        memcpy(local_out, &loc, sizeof(loc));
    }
    if (st_out) {
        struct { int64_t t; uint32_t west_sec; uint32_t dst_sec; } ts = {
            utc, (uint32_t)west_sec, (uint32_t)dst_sec
        };
        if (!valid_guest((uintptr_t)st_out, sizeof(ts)))
            return (int32_t)UINT32_C(0x8002000e);
        memcpy(st_out, &ts, sizeof(ts));
    }
    if (dst_out) {
        if (!valid_guest((uintptr_t)dst_out, sizeof(*dst_out)))
            return (int32_t)UINT32_C(0x8002000e);
        const uint64_t d = (uint64_t)(uint32_t)dst_sec;
        memcpy(dst_out, &d, sizeof(d));
    }
    return 0;
}

static int32_t kernel_local_to_utc(int64_t local_t, int64_t p2, int64_t *utc_out,
                                   int32_t *tz_out, int32_t *dst_out) {
    (void)p2;
    if (!tz_out || !valid_guest((uintptr_t)tz_out, 8))
        return (int32_t)UINT32_C(0x80020016);
    int32_t dst_sec = 0;
    const int32_t total_off = utc_offset_seconds((time_t)local_t, &dst_sec);
    const int32_t tz[2] = {-total_off / 60, dst_sec ? 60 : 0};
    memcpy(tz_out, tz, sizeof(tz));
    if (utc_out) {
        if (!valid_guest((uintptr_t)utc_out, sizeof(*utc_out)))
            return (int32_t)UINT32_C(0x8002000e);
        const int64_t u = local_t - total_off;
        memcpy(utc_out, &u, sizeof(u));
    }
    if (dst_out) {
        if (!valid_guest((uintptr_t)dst_out, sizeof(*dst_out)))
            return (int32_t)UINT32_C(0x8002000e);
        memcpy(dst_out, &dst_sec, sizeof(dst_sec));
    }
    return 0;
}

static int32_t kernel_noop_zero(void) {
    return 0;
}

static int32_t posix_sock_enosys(void) {
    guest_errno = 47;
    return -1;
}

static _Atomic unsigned g_allowed_core_count;
static _Atomic uint64_t g_allowed_core_mask;

static int32_t set_affinity(uintptr_t thread, uint64_t mask) {
    if (thread != current_thread() || !mask || (mask & ~UINT64_C(0xff)))
        return (int32_t)UINT32_C(0x80020016);
    unsigned allowed[64];
    unsigned count = 0;
#ifdef __SWITCH__
    uint64_t host_cores;
    if (R_FAILED(svcGetInfo(&host_cores, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)))
        return (int32_t)UINT32_C(0x80020016);
    for (unsigned i = 0; i < 32; ++i)
        if (host_cores & (UINT64_C(1) << i))
            allowed[count++] = i;
#else
    static cpu_set_t host_cores;
    static int ready;
    static pthread_mutex_t affinity_lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&affinity_lock);
    if (!ready) {
        if (pthread_getaffinity_np(pthread_self(), sizeof(host_cores), &host_cores)) {
            pthread_mutex_unlock(&affinity_lock);
            return (int32_t)UINT32_C(0x80020016);
        }
        ready = 1;
    }
    for (unsigned i = 0; i < CPU_SETSIZE && count < 64; ++i)
        if (CPU_ISSET(i, &host_cores))
            allowed[count++] = i;
    pthread_mutex_unlock(&affinity_lock);
#endif
    if (!count)
        return (int32_t)UINT32_C(0x80020016);
#ifdef __SWITCH__
    uint32_t selected = 0;
    unsigned selected_cores[64];
    unsigned selected_count = 0;
    for (unsigned i = 0; i < 8; ++i) {
        if (mask & (UINT64_C(1) << i)) {
            const unsigned host_core = allowed[i % count];
            if (!(selected & (UINT32_C(1) << host_core))) {
                selected |= UINT32_C(1) << host_core;
                selected_cores[selected_count++] = host_core;
            }
        }
    }
    if (!selected_count)
        return (int32_t)UINT32_C(0x80020016);
    static atomic_bool logged_cores = false;
    static atomic_uint bind_log_count = 0;
    static atomic_uint core_cursor = 0;
    if (!atomic_exchange_explicit(&logged_cores, true, memory_order_relaxed)) {
        atomic_store_explicit(&g_allowed_core_count, count, memory_order_release);
        atomic_store_explicit(&g_allowed_core_mask, host_cores, memory_order_release);
        log_line("Horizon allowed CPU cores: mask=0x%llx count=%u\n",
                 (unsigned long long)host_cores, count);
    }
    s32 preferred = (s32)selected_cores[0];
    if (selected_count > 1) {
        const unsigned slot = atomic_fetch_add_explicit(&core_cursor, 1, memory_order_relaxed);
        preferred = (s32)selected_cores[slot % selected_count];
    }
    if (R_FAILED(svcSetThreadCoreMask(threadGetSelf()->handle, preferred, selected)))
        return (int32_t)UINT32_C(0x80020016);
    const unsigned logged = atomic_fetch_add_explicit(&bind_log_count, 1, memory_order_relaxed);
    if (logged < 32) {
        log_line("Horizon thread core bind: mask=0x%llx -> preferred=%d host_mask=0x%x\n",
                 (unsigned long long)mask, (int)preferred, (unsigned)selected);
    }
#else
    cpu_set_t selected;
    CPU_ZERO(&selected);
    for (unsigned i = 0; i < 8; ++i)
        if (mask & (UINT64_C(1) << i))
            CPU_SET(allowed[i % count], &selected);
    if (pthread_setaffinity_np(pthread_self(), sizeof(selected), &selected))
        return (int32_t)UINT32_C(0x80020016);
#endif
    guest_affinity = mask;
    return 0;
}

static void stack_check_failure(void) {
    log_line("Original PS4 __stack_chk_fail reached\n");
    longjmp(checkpoint, 3);
}

static void debug_exception(uint32_t code, const void *data) {
    log_line("Original sceKernelDebugRaiseException code=%#x, payload=%p\n", code, data);
    longjmp(checkpoint, 3);
}

static uint64_t sce_direct_size(void) {
    /* Retail SDK 3.50 profile in this eboot: 5248 MiB total, 512 MiB
     * flexible, no extended memory 2 (128 MiB). This is an aperture,
     * not a request to commit that amount of Horizon RAM. */
    return UINT64_C(4608) << 20;
}

#ifdef GR2_HAVE_DIRECT
#define ORBIS_EFAULT ((int32_t)UINT32_C(0x8002000e))
static int32_t sce_direct_allocate(int64_t low, int64_t high, uint64_t length,
                                   uint64_t alignment, int32_t kind, uint64_t *physical) {
    if (!valid_guest((uintptr_t)physical, sizeof(*physical)))
        return ORBIS_EFAULT;
    int32_t result = gr2DirectAllocate(low, high, length, alignment, kind, physical);
    log_line("Direct allocation size=%#llx, alignment=%#llx, result=%#x\n",
             (unsigned long long)length, (unsigned long long)alignment, (uint32_t)result);
    return result;
}

static int32_t sce_direct_allocate_main(uint64_t length, uint64_t alignment, int32_t kind,
                                        uint64_t *physical) {
    return sce_direct_allocate(0, (int64_t)sce_direct_size(), length, alignment, kind, physical);
}

static int32_t sce_direct_map(void **address, uint64_t length, uint32_t prot,
                              uint32_t flags, uint64_t physical, uint64_t alignment) {
    if (!valid_guest((uintptr_t)address, sizeof(*address)))
        return ORBIS_EFAULT;
    void *mapping;
    memcpy(&mapping, address, sizeof(mapping));
    if (mapping == (void *)gr2_gpu_tessellation_ring() && length == UINT64_C(0x20000))
        flags |= 0x10;
    const void *requested = (flags & 0x10) ? mapping : NULL;
    uintptr_t translated;
    if (requested && gr2_translate_gpu_fixed((uintptr_t)requested, length, &translated))
        mapping = (void *)translated;
    const void *host_request = (flags & 0x10) ? mapping : NULL;
    int32_t result = gr2DirectMap(&mapping, length, prot, flags, physical, alignment);
    if (!result)
        memcpy(address, &mapping, sizeof(mapping));
    log_line("Direct mapping size=%#llx, flags=%#x, logical=%p, target=%p, actual=%p, backing=%u, result=%#x\n",
             (unsigned long long)length, flags, requested, host_request, result ? NULL : mapping,
             result ? 0 : gr2DirectBacking(mapping), (uint32_t)result);
    if (result)
        longjmp(checkpoint, 3);
    return result;
}

static int32_t sce_direct_map_named(void **address, uint64_t length, uint32_t prot,
                                    uint32_t flags, uint64_t physical, uint64_t alignment,
                                    const char *name) {
    (void)name;
    return sce_direct_map(address, length, prot, flags, physical, alignment);
}
#endif

#ifdef GR2_HAVE_FLEX
static int32_t sce_flexible_map(void **address, uint64_t length, uint32_t prot, uint32_t flags) {
    if (!valid_guest((uintptr_t)address, sizeof(*address)))
        return (int32_t)UINT32_C(0x8002000e);
    int32_t result = gr2FlexMap(address, length, prot, flags);
    log_line("Flexible mapping size=%#llx, protection=%#x, flags=%#x, VA=%p, result=%#x\n",
             (unsigned long long)length, prot, flags, result ? NULL : *address, (uint32_t)result);
    /* The original heap initialization handles ENOMEM with direct-memory fallback. */
    return result;
}

static int32_t sce_flexible_map_named(void **address, uint64_t length, uint32_t prot,
                                      uint32_t flags, const char *name) {
    (void)name;
    return sce_flexible_map(address, length, prot, flags);
}
#endif

#ifdef GR2_HAVE_DIRECT
static int32_t sce_unmap(void *address, uint64_t length) {
#ifdef GR2_HAVE_FLEX
    if (gr2FlexContains(address, length, 0))
        return gr2FlexUnmap(address, length);
#endif
    return gr2DirectUnmap(address, length);
}
#endif

static int32_t sce_flexible_available(uint64_t *bytes) {
    if (!valid_guest((uintptr_t)bytes, sizeof(*bytes)))
        return (int32_t)UINT32_C(0x8002000e);
    /* The verified process header requests the default 512 MiB, including
     * the 64 MiB platform reservation. No flexible mapping has been made yet. */
#ifdef GR2_HAVE_FLEX
    const uint64_t available = gr2FlexAvailable();
#else
    const uint64_t available = UINT64_C(448) << 20;
#endif
    memcpy(bytes, &available, sizeof(available));
    return 0;
}

static void *get_process_param(void) {
    /* PT_SCE_PROCPARAM vaddr of GameCheck-verified CUSA04943 1.11. */
    return arena + 0x1708000;
}

static const void *heap_callbacks;
static void set_heap_callbacks(const void *callbacks) {
    if (valid_guest((uintptr_t)callbacks, 9 * sizeof(uintptr_t))) {
        heap_callbacks = callbacks;
        log_line("libc registered its original heap callback table\n");
    }
}

typedef struct {
    uint64_t size;
    uint32_t flags, segment_info;
    uint64_t *mask, *states;
} HeapTraceInfo;

static uint64_t mspace_mask;
static uint64_t mspace_states[64];

static void heap_trace_info(HeapTraceInfo *info) {
    if (valid_guest((uintptr_t)info, sizeof(*info))) {
        info->mask = &mspace_mask;
        info->states = mspace_states;
        info->segment_info = 0;
    }
}

static void *get_tls(const uint64_t *index) {
    if (!static_tls || !valid_guest((uintptr_t)index, 2 * sizeof(*index)))
        return NULL;
    uint64_t id = index[0];
    uint64_t offset = index[1];
    if (id == 0 || id > GR2_IMAGE_COUNT || offset >= layout.images[id - 1].tls_size)
        return NULL;
    return (unsigned char *)dtv[id + 1] + offset;
}

static void close_tls(void) {
    guest_cpu_set_thread_pointer(0);
    for (size_t i = 1; i < GR2_IMAGE_COUNT; ++i)
        free(dtv[i + 2]);
    memset(dtv, 0, sizeof(dtv));
    free(static_tls);
    static_tls = NULL;
}

static int init_tls(void) {
    const Gr2Image *main = &layout.images[0];
    size_t tcb_offset = (main->tls_size + 31) & ~(size_t)31;
    static_tls = aligned_alloc(32, tcb_offset + 64);
    if (!static_tls)
        return -1;
    memset(static_tls, 0, tcb_offset + 64);
    uintptr_t *tcb = (uintptr_t *)(static_tls + tcb_offset);
    tcb[0] = (uintptr_t)tcb;
    tcb[1] = (uintptr_t)dtv;
    tcb[5] = guard_value;
    dtv[0] = (void *)1;
    dtv[1] = (void *)GR2_IMAGE_COUNT;
    dtv[2] = (unsigned char *)tcb - main->tls_size;
    for (size_t i = 0; i < GR2_IMAGE_COUNT; ++i) {
        const Gr2Image *image = &layout.images[i];
        if (!image->tls_size)
            continue;
        if (i != 0) {
            size_t align = image->tls_align > 32 ? image->tls_align : 32;
            size_t bytes = (image->tls_size + align - 1) & ~(align - 1);
            dtv[i + 2] = aligned_alloc(align, bytes);
            if (!dtv[i + 2]) {
                close_tls();
                return -1;
            }
            memset(dtv[i + 2], 0, bytes);
        }
        memcpy(dtv[i + 2], arena + image->offset + image->tls_offset, image->tls_initial);
    }
    guest_cpu_set_thread_pointer((uintptr_t)tcb);
    return 0;
}

static int is_worker_entry(uintptr_t address) {
    for (size_t i = 0; i < GR2_IMAGE_COUNT; ++i) {
        const Gr2Image *image = &layout.images[i];
        if (within(address, 1, (uintptr_t)arena + image->offset + image->code_offset,
                   image->code_size))
            return 1;
    }
    return 0;
}

static int flight_bind_thread(const char *label);

static void flight_mark_finished(void);

static void *run_worker(uintptr_t entry, uintptr_t arg, void *stack, size_t size,
                        uint64_t affinity, const char *name) {
    is_worker = true;
    worker_return = NULL;
    if (init_tls() != 0) {
        log_line("Could not initialize original worker TLS for %s\n", name);
        return NULL;
    }
    guest_cpu_set_thread_label(name);
    flight_bind_thread(name);
    const uintptr_t id = current_thread();
    const int32_t affinity_result = set_affinity(id, affinity);
    if (affinity_result)
        log_line("Original worker %s affinity %#llx rejected (%#x)\n", name,
                 (unsigned long long)affinity, (uint32_t)affinity_result);
    gr2_thread_attr_set_current(id, stack, size);
#ifdef __SWITCH__
    guest_checkpoint_set = true;
#endif
    const int stop = setjmp(checkpoint);
    if (stop == 0) {
        const uint64_t args[] = {arg};
        log_line("Original worker %s id=%#llx entering guest RVA %#llx\n", name,
                 (unsigned long long)id, (unsigned long long)(entry - guest_image_base));
        worker_return = (void *)(uintptr_t)guest_cpu_call_on_stack(entry, 1, args, stack, size);
    }
#ifdef __SWITCH__
    guest_checkpoint_set = false;
#endif
    log_line("Original worker %s id=%#llx stopped (%d), result=%p\n", name,
             (unsigned long long)id, stop, worker_return);
    flight_mark_finished();
#ifdef __SWITCH__
    fsdevCommitDevice("sdmc");
#endif
    close_tls();
    return worker_return;
}

static void worker_exit(void *value) {
    worker_return = value;
    longjmp(checkpoint, 2);
}

#ifdef GR2_HAVE_APP0
static void app0_open_event(const char *path, int result) {
    log_line("Original PS4 file open %s result=%#x\n", path, (uint32_t)result);
}
#endif

#ifdef GR2_HAVE_RENDERER
static void log_physical_memory(const char *stage);
#endif

static _Atomic bool g_splash_hidden_seen;
volatile int gr2_flight_active = 0;

typedef struct {
    char name[24];
    _Atomic uint64_t calls;
    _Atomic uint64_t last_guest;
    _Atomic uint64_t last_caller;
    _Atomic uint64_t last_host;
    _Atomic uint64_t last_host_caller;
    _Atomic uintptr_t wait_kind;
    _Atomic uint64_t wait_obj;
    _Atomic uint64_t wait_since_us;
    _Atomic bool finished;
} FlightSlot;
static FlightSlot flight_slots[64];
static _Atomic unsigned flight_slot_count;
static _Thread_local int flight_slot_idx = -1;

static void flight_mark_finished(void) {
    const int idx = flight_slot_idx;
    if (idx >= 0 && idx < 64) {
        atomic_store_explicit(&flight_slots[idx].wait_kind, 0u, memory_order_release);
        atomic_store_explicit(&flight_slots[idx].finished, true, memory_order_release);
    }
}
typedef struct {
    uintptr_t kind;
    uint64_t obj;
    uint64_t since_us;
} DiagWaitFrame;
static _Thread_local DiagWaitFrame diag_wait_stack[8];
static _Thread_local int diag_wait_depth = 0;

void gr2_diag_wait_begin(const char *kind, uint64_t obj) {
    const int idx = flight_slot_idx;
    if (idx < 0 || idx >= 64 || !kind)
        return;
    const uint64_t now_us = monotonic_us();
    if (diag_wait_depth >= 0 && diag_wait_depth < 8) {
        diag_wait_stack[diag_wait_depth++] = (DiagWaitFrame){
            .kind = (uintptr_t)kind,
            .obj = obj,
            .since_us = now_us,
        };
    } else if (diag_wait_depth < 0) {
        diag_wait_depth = 0;
    }
    FlightSlot *s = &flight_slots[idx];
    atomic_store_explicit(&s->wait_obj, obj, memory_order_relaxed);
    atomic_store_explicit(&s->wait_since_us, now_us, memory_order_relaxed);
    atomic_store_explicit(&s->wait_kind, (uintptr_t)kind, memory_order_release);
}

void gr2_diag_wait_end(void) {
    if (diag_wait_depth > 0)
        --diag_wait_depth;
    const int idx = flight_slot_idx;
    if (idx < 0 || idx >= 64)
        return;
    FlightSlot *s = &flight_slots[idx];
    if (diag_wait_depth > 0 && diag_wait_depth <= 8) {
        const DiagWaitFrame *prev = &diag_wait_stack[diag_wait_depth - 1];
        atomic_store_explicit(&s->wait_obj, prev->obj, memory_order_relaxed);
        atomic_store_explicit(&s->wait_since_us, prev->since_us, memory_order_relaxed);
        atomic_store_explicit(&s->wait_kind, prev->kind, memory_order_release);
    } else {
        atomic_store_explicit(&s->wait_kind, 0u, memory_order_release);
    }
}
static _Atomic uint64_t seen_post_hosts[256];
static uint64_t splash_hidden_us;
static pthread_mutex_t flight_stderr_lock = PTHREAD_MUTEX_INITIALIZER;

extern int gr2_fiber_is_active(void);

void gr2_flight_write_stderr(const char *buf, size_t len) {
    if (!buf || !len)
        return;
    pthread_mutex_lock(&flight_stderr_lock);
    const ssize_t wrote = write(2, buf, len);
    (void)wrote;
    pthread_mutex_unlock(&flight_stderr_lock);
}

void gr2_flight_write_stderr_sync(const char *buf, size_t len) {
    if (!buf || !len)
        return;
    pthread_mutex_lock(&flight_stderr_lock);
    const ssize_t wrote = write(2, buf, len);
    (void)wrote;
    fsync(2);
    pthread_mutex_unlock(&flight_stderr_lock);
}

void gr2_fiber_log_live(const char *line) {
    if (line && *line)
        log_line("%s", line);
}

static pthread_mutex_t probe_file_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic unsigned probe_line_count;

void gr2_probe_append(const char *text) {
#ifdef __SWITCH__
    if (!text || !*text)
        return;
    const unsigned seq = atomic_fetch_add_explicit(&probe_line_count, 1u, memory_order_relaxed);
    if (seq >= 64u)
        return;
    pthread_mutex_lock(&probe_file_lock);
    const int fd = open("sdmc:/switch/gr2port/gr2port-switch2-probe.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) {
        const size_t len = strlen(text);
        const ssize_t w = write(fd, text, len);
        (void)w;
        close(fd);
    }
    pthread_mutex_unlock(&probe_file_lock);
#else
    (void)text;
#endif
}

static void flight_write_stderr(const char *fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    const int n = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (n <= 0)
        return;
    const size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1u;
    gr2_flight_write_stderr(buf, len);
}

static void flight_write_stderr_sync(const char *fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    const int n = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (n <= 0)
        return;
    const size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1u;
    gr2_flight_write_stderr_sync(buf, len);
}

static uintptr_t native_load_base(void) {
#ifdef GR2_HAVE_NATIVE_CRASH
    return gr2_native_load_base();
#else
    return 0;
#endif
}

static int flight_bind_thread(const char *label) {
    int idx = flight_slot_idx;
    if (idx < 0) {
        const unsigned claimed = atomic_fetch_add_explicit(&flight_slot_count, 1u, memory_order_relaxed);
        if (claimed < 64u) {
            idx = (int)claimed;
            flight_slot_idx = idx;
        }
    }
    if (idx >= 0 && label) {
        snprintf(flight_slots[idx].name, sizeof(flight_slots[idx].name), "%s", label);
    }
    return idx;
}

void gr2_flight_note_guest(uint64_t target, uint64_t next) {
    int idx = flight_slot_idx;
    if (idx < 0) idx = flight_bind_thread("anon");
    if (idx < 0) return;
    FlightSlot *s = &flight_slots[idx];
    atomic_store_explicit(&s->last_guest, target, memory_order_relaxed);
    atomic_store_explicit(&s->last_caller, next, memory_order_relaxed);
    atomic_fetch_add_explicit(&s->calls, 1u, memory_order_relaxed);
}

void gr2_flight_note_host(uint64_t host, uint64_t back, uint64_t rdi, uint64_t rsi) {
    int idx = flight_slot_idx;
    if (idx < 0) idx = flight_bind_thread("anon");
    if (idx >= 0) {
        FlightSlot *s = &flight_slots[idx];
        atomic_store_explicit(&s->last_host, host, memory_order_relaxed);
        atomic_store_explicit(&s->last_host_caller, back, memory_order_relaxed);
    }
    if (!host) return;
    const uint32_t start = (uint32_t)((host * UINT64_C(0x9e3779b97f4a7c15)) >> 56);
    for (uint32_t probe = 0; probe < 256u; ++probe) {
        const uint32_t pos = (start + probe) & 255u;
        const uint64_t existing = atomic_load_explicit(&seen_post_hosts[pos], memory_order_acquire);
        if (existing == host) break;
        if (existing == 0u) {
            uint64_t expected = 0u;
            if (atomic_compare_exchange_strong_explicit(&seen_post_hosts[pos], &expected, host,
                                                        memory_order_acq_rel, memory_order_acquire)) {
                const uintptr_t lbase = native_load_base();
                const uint64_t host_off = host >= lbase ? host - lbase : host;
                const uint64_t caller_rva = back >= guest_image_base ? back - guest_image_base : back;
                flight_write_stderr_sync("[PostSplashHost] thr=%s host_off=%#llx caller_rva=%#llx rdi=%#llx rsi=%#llx\n",
                                         idx >= 0 ? flight_slots[idx].name : "?",
                                         (unsigned long long)host_off, (unsigned long long)caller_rva,
                                         (unsigned long long)rdi, (unsigned long long)rsi);
                break;
            }
            if (expected == host) break;
        }
    }
}

#ifdef GR2_HAVE_NATIVE_CRASH
static size_t wifi_format_threads(char *dst, size_t cap);

static void flight_periodic_dump(void) {
    if (__atomic_load_n(&gr2_flight_active, __ATOMIC_ACQUIRE)) {
        static uint64_t prev_calls[64];
        static unsigned dump_seq;
        const unsigned seq = ++dump_seq;
        const unsigned count = atomic_load_explicit(&flight_slot_count, memory_order_acquire);
        const unsigned limit = count < 64u ? count : 64u;
        const uintptr_t lbase = native_load_base();
        const uint64_t elapsed_ms = splash_hidden_us ? (monotonic_us() - splash_hidden_us) / 1000u : 0u;
        bool printed_hdr = false;
        for (unsigned i = 0; i < limit; ++i) {
            const uint64_t calls = atomic_load_explicit(&flight_slots[i].calls, memory_order_relaxed);
            if (calls == prev_calls[i]) continue;
            prev_calls[i] = calls;
            if (!printed_hdr) {
                printed_hdr = true;
                flight_write_stderr("[Flight #%u t=%llums base=%#llx guest=%#llx]\n",
                                    seq, (unsigned long long)elapsed_ms,
                                    (unsigned long long)lbase, (unsigned long long)guest_image_base);
            }
            const uint64_t g = atomic_load_explicit(&flight_slots[i].last_guest, memory_order_relaxed);
            const uint64_t c = atomic_load_explicit(&flight_slots[i].last_caller, memory_order_relaxed);
            const uint64_t h = atomic_load_explicit(&flight_slots[i].last_host, memory_order_relaxed);
            const uint64_t hc = atomic_load_explicit(&flight_slots[i].last_host_caller, memory_order_relaxed);
            flight_write_stderr("  thr=%s calls=%llu guest_rva=%#llx caller_rva=%#llx host_off=%#llx host_caller=%#llx\n",
                                flight_slots[i].name, (unsigned long long)calls,
                                (unsigned long long)(g >= guest_image_base ? g - guest_image_base : g),
                                (unsigned long long)(c >= guest_image_base ? c - guest_image_base : c),
                                (unsigned long long)(h >= lbase ? h - lbase : h),
                                (unsigned long long)(hc >= guest_image_base ? hc - guest_image_base : hc));
        }
        if (printed_hdr) {
            pthread_mutex_lock(&flight_stderr_lock);
            fsync(2);
            pthread_mutex_unlock(&flight_stderr_lock);
        }
        if ((seq & 3u) == 0u)
            fsdevCommitDevice("sdmc");
    }
#ifdef __SWITCH__
    const uint64_t now_us = monotonic_us();
    static uint64_t last_seen_flips = 0;
    static uint64_t last_flip_change_us = 0;
    static uint64_t last_hang_dump_flips = UINT64_MAX;
    const uint64_t cur_flips = atomic_load_explicit(&total_video_flips, memory_order_relaxed);
    if (cur_flips != last_seen_flips) {
        last_seen_flips = cur_flips;
        last_flip_change_us = now_us;
    } else if (cur_flips > 0 && last_flip_change_us != 0 &&
               now_us >= last_flip_change_us &&
               now_us - last_flip_change_us >= UINT64_C(5000000) &&
               last_hang_dump_flips != cur_flips &&
               atomic_load_explicit(&safe_exit_requested, memory_order_acquire) == 0) {
        last_hang_dump_flips = cur_flips;
        const int prev_flight = __atomic_exchange_n(&gr2_flight_active, 1, __ATOMIC_ACQ_REL);
        svcSleepThread(150000000ULL);
        if (!prev_flight) {
            __atomic_store_n(&gr2_flight_active, 0, __ATOMIC_RELEASE);
        }
        static char hang_dump[6144];
        size_t pos = 0;
        pos += wifi_format_threads(hang_dump, sizeof(hang_dump));
        if (gr2_avplayer_format_status && pos + 1u < sizeof(hang_dump)) {
            pos += gr2_avplayer_format_status(hang_dump + pos, sizeof(hang_dump) - pos);
        }
        hang_dump[pos < sizeof(hang_dump) ? pos : sizeof(hang_dump) - 1u] = '\0';
        log_line("[HangDiag] flip stall >5s at video_flips=%llu\n",
                 (unsigned long long)cur_flips);
        guest_stdio_line(hang_dump);
        flight_write_stderr_sync("[HangDiag] flip stall >5s at video_flips=%llu\n",
                                 (unsigned long long)cur_flips);
        gr2_flight_write_stderr_sync(hang_dump, pos < sizeof(hang_dump) ? pos : sizeof(hang_dump) - 1u);
        fflush(report);
        fsync(2);
        fsdevCommitDevice("sdmc");
    }
    if (atomic_load_explicit(&safe_exit_requested, memory_order_acquire) != 0) {
        const uint64_t req_us = atomic_load_explicit(&safe_exit_request_us, memory_order_acquire);
        if (req_us != 0 && now_us >= req_us && now_us - req_us >= UINT64_C(15000000)) {
            log_line("Watchdog: main thread did not unwind within 15s of safe-exit; returning to USB bridge\n");
            fflush(report);
            fflush(stderr);
            fsync(2);
            fsdevCommitDevice("sdmc");
            if (gr2UsbClose)
                gr2UsbClose();
            if (gr2UsbReturnToBridge)
                gr2UsbReturnToBridge();
            exit(0);
        }
    } else if (splash_hidden_us != 0 &&
               atomic_load_explicit(&total_video_flips, memory_order_relaxed) == 0 &&
               now_us >= splash_hidden_us &&
               now_us - splash_hidden_us >= UINT64_C(60000000)) {
        log_line("Watchdog: 60s after splash_hidden with 0 VideoOut flips; requesting safe exit\n");
        fflush(report);
        fflush(stderr);
        fsync(2);
        fsdevCommitDevice("sdmc");
        uint64_t expected_us = 0;
        atomic_compare_exchange_strong_explicit(&safe_exit_request_us, &expected_us,
                                                now_us ? now_us : 1u,
                                                memory_order_acq_rel, memory_order_acquire);
        atomic_store_explicit(&safe_exit_requested, 1, memory_order_release);
    }
#endif
}
#endif

static void splash_hidden(void) {
    splash_hidden_us = monotonic_us();
    atomic_store_explicit(&g_splash_hidden_seen, true, memory_order_release);
    const char *flight_env = getenv("GR2_FLIGHT_TRACE");
    if (flight_env && flight_env[0] == '1') {
        __atomic_store_n(&gr2_flight_active, 1, __ATOMIC_RELEASE);
        flight_write_stderr_sync("[SplashHidden] load_base=%#llx guest_base=%#llx\n",
                                 (unsigned long long)native_load_base(), (unsigned long long)guest_image_base);
    }
    log_line("Original game requested hiding the PS4 splash\n");
#ifdef GR2_HAVE_RENDERER
    log_physical_memory("splash hidden");
#endif
#ifdef __SWITCH__
    fsdevCommitDevice("sdmc");
#endif
}

#ifdef GR2_HAVE_GRR_AUDIO
#include "grr-audio/import-audio.h"

bool gr_guest_range(uint64_t address, size_t size, unsigned protection) {
    return address && (protection & 2 ? valid_guest(address, size) : readable_guest(address, size));
}

void gr_report_audio(const char *action, const char *detail) {
    if (detail) log_line("Horizon audio %s: %s\n", action, detail);
    else log_line("Horizon audio %s\n", action);
}
#else
static pthread_mutex_t audio3d_lock = PTHREAD_MUTEX_INITIALIZER;
static bool audio3d_initialized;

typedef struct {
    uint64_t size;
    uint32_t granularity, rate, max_objects, queue_depth, buffer_mode, reserved, beds;
} Audio3dParameters;
_Static_assert(sizeof(Audio3dParameters) == 0x28, "Audio3d parameter layout");

static const Audio3dParameters audio3d_defaults = {0x20, 0x100, 0, 512, 2, 2, 0, 2};
static Audio3dParameters audio3d_ports[4];

static int32_t audio3d_initialize(int64_t reserved) {
    if (reserved) return (int32_t)UINT32_C(0x80ea0004);
    pthread_mutex_lock(&audio3d_lock);
    int32_t result = 0;
    if (audio3d_initialized) {
        result = (int32_t)UINT32_C(0x80ea0007);
    } else {
#ifdef __SWITCH__
        const Result host = audoutInitialize();
        if (R_FAILED(host)) result = (int32_t)UINT32_C(0x80ea0007);
#endif
        audio3d_initialized = result == 0;
    }
    pthread_mutex_unlock(&audio3d_lock);
    log_line("Original Audio3d initialized with result %#x\n", (uint32_t)result);
    return result;
}

static int32_t audio3d_default_parameters(void *out) {
    const size_t bytes = (size_t)audio3d_defaults.size;
    if (!out || !valid_guest((uintptr_t)out, bytes)) return (int32_t)UINT32_C(0x80ea0004);
    memcpy(out, &audio3d_defaults, bytes);
    return 0;
}

static int32_t audio3d_port_open(int32_t user, const void *params, void *out) {
    const int32_t invalid = (int32_t)UINT32_C(0x80ea0004);
    uint32_t port = UINT32_MAX;
    if (!out || !valid_guest((uintptr_t)out, sizeof(port))) return invalid;
    memcpy(out, &port, sizeof(port));
    uint64_t bytes;
    if (user != 0xff || !params || !readable_guest((uintptr_t)params, sizeof(bytes))) return invalid;
    memcpy(&bytes, params, sizeof(bytes));
    bytes &= ~UINT64_C(7);
    if (bytes < 0x10 || bytes > sizeof(Audio3dParameters) ||
        !readable_guest((uintptr_t)params, (size_t)bytes)) return invalid;

    Audio3dParameters effective = audio3d_defaults;
    effective.buffer_mode = bytes == 0x18 ? 1 : 0;
    memcpy(&effective, params, (size_t)bytes);
    effective.size = sizeof(effective);
    const uint32_t granularity = effective.granularity;
    const uint32_t queue_limit[] = {0x40, 0x1f, 0x14, 0xf};
    if (effective.rate || granularity < 0x100 || granularity % 0x100 ||
        !effective.max_objects || !effective.queue_depth || effective.buffer_mode > 2 ||
        (effective.beds & ~UINT32_C(1)) != 2) return invalid;
    if (effective.queue_depth > queue_limit[granularity >= 0x400 ? 3 : granularity / 0x100 - 1])
        return invalid;
    if (effective.max_objects > 0x200) effective.max_objects = 0x200;

    pthread_mutex_lock(&audio3d_lock);
    int32_t result = (int32_t)UINT32_C(0x80ea0007);
    if (audio3d_initialized) {
        result = (int32_t)UINT32_C(0x80ea0006);
        for (uint32_t i = 0; i < sizeof(audio3d_ports) / sizeof(*audio3d_ports); i++) {
            if (audio3d_ports[i].size) continue;
            audio3d_ports[i] = effective;
            port = i;
            memcpy(out, &port, sizeof(port));
            result = 0;
            break;
        }
    }
    pthread_mutex_unlock(&audio3d_lock);
    log_line("Original Audio3d port open result=%#x port=%#x granularity=%u depth=%u objects=%u\n",
             (uint32_t)result, port, granularity, effective.queue_depth, effective.max_objects);
    return result;
}

static int32_t audio3d_port_close(uint32_t port) {
    int32_t result = (int32_t)UINT32_C(0x80ea0002);
    pthread_mutex_lock(&audio3d_lock);
    if (port < sizeof(audio3d_ports) / sizeof(*audio3d_ports) && audio3d_ports[port].size) {
        audio3d_ports[port] = (Audio3dParameters){0};
        result = 0;
    }
    pthread_mutex_unlock(&audio3d_lock);
    return result;
}

static void audio3d_release(void) {
    pthread_mutex_lock(&audio3d_lock);
#ifdef __SWITCH__
    if (audio3d_initialized) audoutExit();
#endif
    audio3d_initialized = false;
    memset(audio3d_ports, 0, sizeof(audio3d_ports));
    pthread_mutex_unlock(&audio3d_lock);
}
#endif

static int32_t disc_map_no_bitmap(void) {
    /* The USB-staged /app0 mount has no optical-disc installation bitmap. */
    return (int32_t)UINT32_C(0x81100004);
}

static int32_t disc_map_installed(const char *path, int64_t offset, int64_t bytes,
                                  int32_t *flags, int32_t *first, int32_t *second) {
    (void)path;
    (void)offset;
    (void)bytes;
    int32_t *outputs[] = {flags, first, second};
    const int32_t zero = 0;
    for (size_t i = 0; i < sizeof(outputs) / sizeof(*outputs); ++i)
        if (outputs[i] && !valid_guest((uintptr_t)outputs[i], sizeof(zero)))
            return (int32_t)UINT32_C(0x81100001);
    for (size_t i = 0; i < sizeof(outputs) / sizeof(*outputs); ++i)
        if (outputs[i])
            memcpy(outputs[i], &zero, sizeof(zero));
    return 0;
}

static bool started_modules[GR2_IMAGE_COUNT];
static pthread_mutex_t module_load_lock = PTHREAD_MUTEX_INITIALIZER;

static int32_t start_loaded_image(size_t index, uint64_t arg0, uint64_t arg1, uint64_t arg2,
                                  const char *via) {
    const Gr2Image *image = &layout.images[index];
    pthread_mutex_lock(&module_load_lock);
    const bool already = started_modules[index];
    if (!already)
        started_modules[index] = true;
    pthread_mutex_unlock(&module_load_lock);
    if (already)
        return 0;
    const uint64_t args[3] = {arg0, arg1, arg2};
    const uintptr_t entry = guest_image_base + image->offset + image->entry;
    log_line("Starting original %s%s at RVA %#llx\n", image->name, via ? via : "",
             (unsigned long long)image->entry);
    const int32_t result = (int32_t)guest_cpu_call(entry, 3, args);
    log_line("Original %s DT_INIT returned %#x\n", image->name, (uint32_t)result);
    return result;
}

static int32_t kernel_load_start_module(const char *path, size_t args, const void *argp,
                                        uint32_t flags, const void *opt, int32_t *res) {
    (void)flags;
    (void)opt;
    if (!path)
        return (int32_t)UINT32_C(0x8002000e);
    char copy[513];
    size_t len = 0;
    for (;;) {
        if (len >= sizeof(copy) - 1 || !readable_guest((uintptr_t)(path + len), 1))
            return (int32_t)UINT32_C(0x8002000e);
        copy[len] = path[len];
        if (!copy[len])
            break;
        ++len;
    }
    if (res != NULL && !valid_guest((uintptr_t)res, sizeof(*res)))
        return (int32_t)UINT32_C(0x8002000e);
    const char *slash = strrchr(copy, '/');
    const char *basename = slash ? slash + 1 : copy;
    for (size_t i = 1; i < GR2_IMAGE_COUNT; ++i) {
        if (strcmp(layout.images[i].name, basename) != 0)
            continue;
        const int32_t start_rc = start_loaded_image(i, args, (uintptr_t)argp, 0,
                                                    " via sceKernelLoadStartModule");
        if (res != NULL)
            memcpy(res, &start_rc, sizeof(start_rc));
        return 0x100 + (int32_t)i;
    }
    log_line("Original game requested unknown module %s via sceKernelLoadStartModule\n", copy);
    return (int32_t)UINT32_C(0x80020002);
}

static int32_t kernel_stop_unload_module(int32_t handle, size_t args, const void *argp,
                                         uint32_t flags, const void *opt, int32_t *res) {
    (void)args;
    (void)argp;
    (void)flags;
    (void)opt;
    if (handle < 0x100 || handle >= 0x100 + GR2_IMAGE_COUNT)
        return (int32_t)UINT32_C(0x80020003);
    if (res != NULL) {
        if (!valid_guest((uintptr_t)res, sizeof(*res)))
            return (int32_t)UINT32_C(0x8002000e);
        const int32_t zero = 0;
        memcpy(res, &zero, sizeof(zero));
    }
    return 0;
}

static int32_t platform_module_load(uint32_t module) {
    if (module == 0xe4)
        return 0; /* The offline profile handles the sign-in dialog. */
    if (module == 0xd7) {
        log_line("Original game loaded DiscMap for a local /app0 installation\n");
        return 0;
    }
    const char *prx = module == 0xfe ? "libSceJobManager.prx" :
                      module == 0xf7 ? "libSceNpToolkit.prx" : NULL;
    if (prx) {
        for (size_t i = 1; i < GR2_IMAGE_COUNT; ++i) {
            if (strcmp(layout.images[i].name, prx) != 0)
                continue;
            return start_loaded_image(i, 0, 0, 0, " DT_INIT");
        }
    }
#ifdef GR2_TRACE_SERVICES
    {
#else
    if (getenv("GR2_BOOT_TRACE_SERVICES")) {
#endif
        if (module > 0 && module <= 0x200) {
            /* Observed at the import boundary; first unsupported API will stop. */
            log_line("Observing imports after original module request %#x; first unsupported API will stop\n",
                     module);
            return 0;
        }
    }
    log_line("Original game requests unsupported system module %#x\n", module);
    longjmp(checkpoint, 4);
}

typedef struct {
    uint64_t ident;
    int16_t filter;
    uint16_t flags;
    uint32_t fflags;
    int64_t data;
    void *udata;
} Gr2KernelEvent;
_Static_assert(sizeof(Gr2KernelEvent) == 32, "PS4 OrbisKernelEvent ABI");

enum { MaxUserEvents = 16, MaxPendingEvents = 64 };

typedef struct Gr2EventQueue {
    struct Gr2EventQueue *next;
    char name[33];
    pthread_mutex_t lock;
    pthread_cond_t cond;
    bool flip_registered, vblank_registered, gnm_eop_registered;
    void *flip_data, *vblank_data, *gnm_eop_data;
    int32_t gnm_eop_id;
    uint64_t vblank_counter;
    struct {
        bool used;
        int32_t id;
        void *udata;
    } user_events[MaxUserEvents];
    Gr2KernelEvent pending[MaxPendingEvents];
    size_t pending_count;
} Gr2EventQueue;
static Gr2EventQueue *event_queues;
static pthread_mutex_t event_queue_lock = PTHREAD_MUTEX_INITIALIZER;

static bool event_queue_exists_locked(const Gr2EventQueue *queue) {
    for (const Gr2EventQueue *cur = event_queues; cur; cur = cur->next)
        if (cur == queue)
            return true;
    return false;
}

static void wake_event_queues_for_shutdown(void) {
    pthread_mutex_lock(&event_queue_lock);
    for (Gr2EventQueue *q = event_queues; q; q = q->next) {
        pthread_mutex_lock(&q->lock);
        pthread_cond_broadcast(&q->cond);
        pthread_mutex_unlock(&q->lock);
    }
    pthread_mutex_unlock(&event_queue_lock);
}

static void request_graceful_return(void) {
    const uint64_t now_us = monotonic_us();
    uint64_t expected_us = 0;
    atomic_compare_exchange_strong_explicit(&safe_exit_request_us, &expected_us,
                                            now_us ? now_us : 1u,
                                            memory_order_acq_rel, memory_order_acquire);
    atomic_store_explicit(&gr2_return_to_launcher, 1, memory_order_release);
    atomic_store_explicit(&safe_exit_requested, 1, memory_order_release);
    gr2_workers_begin_shutdown();
    gr2_mutex_wake_all_for_shutdown();
    gr2_sema_wake_all_for_shutdown();
    gr2_event_wake_all_for_shutdown();
    gr2_rwlock_wake_all_for_shutdown();
    wake_event_queues_for_shutdown();
}

static bool event_queue_valid(const Gr2EventQueue *queue) {
    if (!queue)
        return false;
    pthread_mutex_lock(&event_queue_lock);
    const bool found = event_queue_exists_locked(queue);
    pthread_mutex_unlock(&event_queue_lock);
    return found;
}

static void event_queue_push_locked(Gr2EventQueue *q, const Gr2KernelEvent *ev) {
    for (size_t i = 0; i < q->pending_count; ++i) {
        if (q->pending[i].ident == ev->ident && q->pending[i].filter == ev->filter) {
            q->pending[i] = *ev;
            pthread_cond_broadcast(&q->cond);
            return;
        }
    }
    if (q->pending_count == MaxPendingEvents) {
        memmove(&q->pending[0], &q->pending[1], (MaxPendingEvents - 1) * sizeof(q->pending[0]));
        --q->pending_count;
    }
    q->pending[q->pending_count++] = *ev;
    pthread_cond_broadcast(&q->cond);
}

static void timespec_add_us(struct timespec *ts, uint64_t us) {
    const uint64_t nsec = (uint64_t)ts->tv_nsec + (us % 1000000u) * 1000u;
    ts->tv_sec += (time_t)(us / 1000000u + nsec / UINT64_C(1000000000));
    ts->tv_nsec = (long)(nsec % UINT64_C(1000000000));
}

static int64_t timespec_diff_us(const struct timespec *a, const struct timespec *b) {
    return ((int64_t)a->tv_sec - (int64_t)b->tv_sec) * 1000000 +
           ((int64_t)a->tv_nsec - (int64_t)b->tv_nsec) / 1000;
}

static int32_t event_queue_create(Gr2EventQueue **out, const char *name) {
    if (!valid_guest((uintptr_t)out, sizeof(*out)))
        return (int32_t)UINT32_C(0x80020016);
    size_t length;
    for (length = 0; length <= 32; ++length) {
        uintptr_t byte = (uintptr_t)name + length;
        if (byte < (uintptr_t)name || !valid_guest(byte, 1))
            return (int32_t)UINT32_C(0x80020016);
        if (!name[length])
            break;
    }
    if (length > 32)
        return (int32_t)UINT32_C(0x8002003f);
    Gr2EventQueue *queue = calloc(1, sizeof(*queue));
    if (!queue)
        return (int32_t)UINT32_C(0x8002000c);
    memcpy(queue->name, name, length + 1);
    pthread_mutex_init(&queue->lock, NULL);
    pthread_cond_init(&queue->cond, NULL);
    pthread_mutex_lock(&event_queue_lock);
    queue->next = event_queues;
    event_queues = queue;
    pthread_mutex_unlock(&event_queue_lock);
    *out = queue;
    log_line("Original game created event queue %s\n", queue->name);
    return 0;
}

static int32_t event_queue_delete(Gr2EventQueue *queue) {
    pthread_mutex_lock(&event_queue_lock);
    Gr2EventQueue **position = &event_queues;
    while (*position && *position != queue)
        position = &(*position)->next;
    if (*position)
        *position = queue->next;
    else
        queue = NULL;
    pthread_mutex_unlock(&event_queue_lock);
    if (!queue)
        return (int32_t)UINT32_C(0x80020009);
    pthread_cond_destroy(&queue->cond);
    pthread_mutex_destroy(&queue->lock);
    free(queue);
    return 0;
}

static int32_t event_queue_wait(Gr2EventQueue *queue, Gr2KernelEvent *ev, int32_t num,
                                int32_t *out, uint32_t *timo) {
    if (atomic_load_explicit(&g_splash_hidden_seen, memory_order_relaxed)) {
        static _Atomic unsigned post_waits;
        const unsigned n = atomic_fetch_add_explicit(&post_waits, 1, memory_order_relaxed) + 1;
        if (n <= 4)
            fprintf(stderr, "[EqueueWait #%u] queue=%p name=%s num=%d timo=%p\n",
                    n, (void *)queue, event_queue_valid(queue) ? queue->name : "?", num, (void *)timo);
    }
    if (!event_queue_valid(queue))
        return (int32_t)UINT32_C(0x80020009);
    if (num <= 0 || !ev || !valid_guest((uintptr_t)ev, (size_t)num * sizeof(*ev)) ||
        (out && !valid_guest((uintptr_t)out, sizeof(*out))) ||
        (timo && !valid_guest((uintptr_t)timo, sizeof(*timo))))
        return (int32_t)UINT32_C(0x80020016);

    bool waited = false;
    bool has_deadline = false;
    struct timespec deadline = {0};
    if (timo) {
        uint32_t timeout_us = 0;
        memcpy(&timeout_us, timo, sizeof(timeout_us));
        if (timeout_us == 0) {
            pthread_mutex_lock(&queue->lock);
            if (queue->pending_count == 0) {
                pthread_mutex_unlock(&queue->lock);
                if (out) {
                    const int32_t zero = 0;
                    memcpy(out, &zero, sizeof(zero));
                }
                return (int32_t)UINT32_C(0x8002003c);
            }
            goto deliver;
        }
        clock_gettime(CLOCK_REALTIME, &deadline);
        timespec_add_us(&deadline, timeout_us);
        has_deadline = true;
    }

    pthread_mutex_lock(&queue->lock);
    if (queue->pending_count == 0) {
        gr2_diag_wait_begin("equeue", (uint64_t)(uintptr_t)queue);
        waited = true;
    }
    while (queue->pending_count == 0) {
#ifdef __SWITCH__
        if (allow_usb_poll_during_guest_wait() && poll_usb_or_safe_exit()) {
            pthread_mutex_unlock(&queue->lock);
            if (waited)
                gr2_diag_wait_end();
            stop_guest_for_usb_reload();
        }
#endif
        struct timespec now;
        clock_gettime(CLOCK_REALTIME, &now);
        if (has_deadline && timespec_diff_us(&deadline, &now) <= 0) {
            pthread_mutex_unlock(&queue->lock);
            if (waited)
                gr2_diag_wait_end();
            const uint32_t zero_u = 0;
            memcpy(timo, &zero_u, sizeof(zero_u));
            if (out) {
                const int32_t zero = 0;
                memcpy(out, &zero, sizeof(zero));
            }
            return (int32_t)UINT32_C(0x8002003c);
        }

        const uint64_t max_slice_us = queue->vblank_registered ? 16667u : 50000u;
        uint64_t wait_us = max_slice_us;
        bool will_timeout = false;
        if (has_deadline) {
            const int64_t rem = timespec_diff_us(&deadline, &now);
            if (rem <= 0)
                continue;
            if ((uint64_t)rem < wait_us) {
                wait_us = (uint64_t)rem;
                will_timeout = true;
            }
        }
        struct timespec slice_end = now;
        timespec_add_us(&slice_end, wait_us);
        const int rc = pthread_cond_timedwait(&queue->cond, &queue->lock, &slice_end);
        if (rc == ETIMEDOUT && queue->pending_count == 0 && queue->vblank_registered && !will_timeout) {
            const Gr2KernelEvent vblank = {
                .ident = 7u,
                .filter = -13,
                .data = (int64_t)(++queue->vblank_counter),
                .udata = queue->vblank_data,
            };
            event_queue_push_locked(queue, &vblank);
            break;
        }
    }

deliver:
    {
        if (waited)
            gr2_diag_wait_end();
        const size_t count = queue->pending_count < (size_t)num ? queue->pending_count : (size_t)num;
        memcpy(ev, queue->pending, count * sizeof(*ev));
        queue->pending_count -= count;
        if (queue->pending_count > 0)
            memmove(queue->pending, queue->pending + count,
                    queue->pending_count * sizeof(*queue->pending));
        pthread_mutex_unlock(&queue->lock);
        if (out) {
            const int32_t n = (int32_t)count;
            memcpy(out, &n, sizeof(n));
        }
        return 0;
    }
}

static uint64_t event_get_id(const Gr2KernelEvent *ev) {
    return (ev && readable_guest((uintptr_t)ev, sizeof(*ev))) ? ev->ident : 0;
}

static int32_t event_get_filter(const Gr2KernelEvent *ev) {
    return (ev && readable_guest((uintptr_t)ev, sizeof(*ev))) ? ev->filter : 0;
}

static void *event_get_udata(const Gr2KernelEvent *ev) {
    return (ev && readable_guest((uintptr_t)ev, sizeof(*ev))) ? ev->udata : NULL;
}

static uint64_t event_get_data(const Gr2KernelEvent *ev) {
    return (ev && readable_guest((uintptr_t)ev, sizeof(*ev))) ? (uint64_t)ev->data : 0;
}

static uint32_t event_get_fflags(const Gr2KernelEvent *ev) {
    return (ev && readable_guest((uintptr_t)ev, sizeof(*ev))) ? ev->fflags : 0;
}

static int32_t event_get_error(const Gr2KernelEvent *ev) {
    if (!ev || !readable_guest((uintptr_t)ev, sizeof(*ev)))
        return (int32_t)UINT32_C(0x8002000e);
    return ev->fflags ? (int32_t)(UINT32_C(0x80020000) | ev->fflags) : 0;
}

static int32_t event_add_user(Gr2EventQueue *queue, int32_t id, void *udata) {
    if (!event_queue_valid(queue))
        return (int32_t)UINT32_C(0x80020009);
    pthread_mutex_lock(&queue->lock);
    int free_idx = -1;
    for (int i = 0; i < MaxUserEvents; ++i) {
        if (queue->user_events[i].used && queue->user_events[i].id == id) {
            queue->user_events[i].udata = udata;
            pthread_mutex_unlock(&queue->lock);
            return 0;
        }
        if (!queue->user_events[i].used && free_idx < 0)
            free_idx = i;
    }
    if (free_idx < 0) {
        pthread_mutex_unlock(&queue->lock);
        return (int32_t)UINT32_C(0x8002000c);
    }
    queue->user_events[free_idx].used = true;
    queue->user_events[free_idx].id = id;
    queue->user_events[free_idx].udata = udata;
    pthread_mutex_unlock(&queue->lock);
    return 0;
}

static int32_t event_trigger_user(Gr2EventQueue *queue, int32_t id, void *udata) {
    if (!event_queue_valid(queue))
        return (int32_t)UINT32_C(0x80020009);
    pthread_mutex_lock(&queue->lock);
    void *resolved_udata = udata;
    if (!resolved_udata) {
        for (int i = 0; i < MaxUserEvents; ++i) {
            if (queue->user_events[i].used && queue->user_events[i].id == id) {
                resolved_udata = queue->user_events[i].udata;
                break;
            }
        }
    }
    const Gr2KernelEvent ev = {
        .ident = (uint64_t)(uint32_t)id,
        .filter = -11,
        .udata = resolved_udata,
    };
    event_queue_push_locked(queue, &ev);
    pthread_mutex_unlock(&queue->lock);
    return 0;
}

static int32_t event_delete_user(Gr2EventQueue *queue, int32_t id) {
    if (!event_queue_valid(queue))
        return (int32_t)UINT32_C(0x80020009);
    pthread_mutex_lock(&queue->lock);
    for (int i = 0; i < MaxUserEvents; ++i) {
        if (queue->user_events[i].used && queue->user_events[i].id == id) {
            queue->user_events[i].used = false;
            pthread_mutex_unlock(&queue->lock);
            return 0;
        }
    }
    pthread_mutex_unlock(&queue->lock);
    return (int32_t)UINT32_C(0x80020002);
}

static bool video_opened;
static bool frame_readable(uintptr_t, size_t, void *);

#ifdef GR2_HAVE_RENDERER
static void log_physical_memory(const char *stage) {
    u64 total = 0, used = 0;
    const Result total_result = svcGetInfo(&total, InfoType_TotalNonSystemMemorySize,
                                           CUR_PROCESS_HANDLE, 0);
    const Result used_result = svcGetInfo(&used, InfoType_UsedNonSystemMemorySize,
                                          CUR_PROCESS_HANDLE, 0);
    if (R_SUCCEEDED(total_result) && R_SUCCEEDED(used_result))
        log_line("Horizon physical memory at %s: %llu MiB used of %llu MiB; newlib heap free %llu MiB\n",
                 stage, (unsigned long long)(used >> 20), (unsigned long long)(total >> 20),
                 (unsigned long long)((uint64_t)heapGetFreeSize() >> 20));
}
#endif

#if defined(GR2_HAVE_RENDERER) || !defined(__SWITCH__)
static int32_t video_open(int32_t user, int32_t bus, int32_t index, const void *options) {
    (void)user;
    if (bus || index || options)
        return (int32_t)UINT32_C(0x80290001);
    if (video_opened)
        return (int32_t)UINT32_C(0x80290009);
#ifdef GR2_HAVE_RENDERER
    gr2_horizon_set_log_observer(publish_live);
#ifdef GR2_ISOLATE_FIRST_SCENE
    gr2_renderer_set_scene_drawing_enabled(false);
    log_line("Scene drawing disabled until original subsystem initialization returns\n");
#endif
    if (!gr2_renderer_open(report)) {
        gr2_renderer_close();
        gr2_horizon_set_log_observer(NULL);
        log_line("Native VI Vulkan renderer failed to open\n");
        return (int32_t)UINT32_C(0x80290018);
    }
    const int attach = gr2_renderer_attach(guest_image_base, frame_readable, NULL);
    if (attach != 0) {
        log_line("Original game capture hook installation failed (%d)\n", attach);
        gr2_renderer_close();
        gr2_horizon_set_log_observer(NULL);
        return (int32_t)UINT32_C(0x80290018);
    }
    log_line("Original VideoOut opened native VI Vulkan renderer and capture hooks\n");
    log_physical_memory("VideoOut open");
#else
    if (!getenv("GR2_BOOT_TRACE_SERVICES"))
        return (int32_t)UINT32_C(0x80290018);
    log_line("Original VideoOut main port observed in headless import trace\n");
#endif
    video_opened = true;
    return 1;
}

static int32_t video_add_event(Gr2EventQueue *queue, int32_t handle, void *data, bool vblank) {
    if (!video_opened || handle != 1)
        return (int32_t)UINT32_C(0x8029000b);
    pthread_mutex_lock(&event_queue_lock);
    Gr2EventQueue *found = event_queues;
    while (found && found != queue)
        found = found->next;
    if (found) {
        if (vblank) {
            found->vblank_registered = true;
            found->vblank_data = data;
        } else {
            found->flip_registered = true;
            found->flip_data = data;
        }
    }
    pthread_mutex_unlock(&event_queue_lock);
    return found ? 0 : (int32_t)UINT32_C(0x8029000c);
}

static int32_t video_add_flip(Gr2EventQueue *queue, int32_t handle, void *data) {
    static _Atomic bool logged_add_flip;
    if (!atomic_exchange_explicit(&logged_add_flip, true, memory_order_relaxed))
        fprintf(stderr, "[VideoOut] add_flip\n");
    return video_add_event(queue, handle, data, false);
}

static int32_t video_add_vblank(Gr2EventQueue *queue, int32_t handle, void *data) {
    static _Atomic bool logged_add_vblank;
    if (!atomic_exchange_explicit(&logged_add_vblank, true, memory_order_relaxed))
        fprintf(stderr, "[VideoOut] add_vblank\n");
    return video_add_event(queue, handle, data, true);
}

typedef struct {
    uint32_t width, height, pane_width, pane_height;
    uint64_t refresh;
    float diagonal;
    uint16_t flags, reserved0;
    uint32_t reserved1[3];
} Gr2VideoResolution;
_Static_assert(sizeof(Gr2VideoResolution) == 48, "PS4 VideoOut status ABI");

typedef struct {
    uint32_t pixel, tiling, aspect, width, height, pitch, option, reserved0;
    uint64_t reserved1;
} Gr2VideoBufferAttribute;
_Static_assert(sizeof(Gr2VideoBufferAttribute) == 40, "PS4 VideoOut buffer attribute ABI");

typedef struct {
    bool registered;
    Gr2VideoBufferAttribute attribute;
    int first, count;
} Gr2VideoBufferGroup;

static Gr2VideoBufferGroup video_groups[4];
static uintptr_t video_surfaces[16];

static int video_flip_rate;

static void video_set_attribute(Gr2VideoBufferAttribute *out, uint32_t pixel, uint32_t tiling,
                                uint32_t aspect, uint32_t width, uint32_t height, uint32_t pitch) {
    if (!valid_guest((uintptr_t)out, sizeof(*out)))
        return;
    const Gr2VideoBufferAttribute attribute = {pixel, tiling, aspect, width, height, pitch, 0, 0, 0};
    memcpy(out, &attribute, sizeof(attribute));
}

static int32_t video_register_buffers(int32_t handle, int32_t first, void *const *surfaces,
                                     int32_t count, const Gr2VideoBufferAttribute *attribute) {
    if (!video_opened || handle != 1)
        return (int32_t)UINT32_C(0x8029000b);
    if (first < 0 || count <= 0 || first >= 16 || count > 16 - first)
        return (int32_t)UINT32_C(0x80290001);
    if (!valid_guest((uintptr_t)surfaces, count * sizeof(*surfaces)) ||
        !valid_guest((uintptr_t)attribute, sizeof(*attribute)))
        return (int32_t)UINT32_C(0x80290002);
    const Gr2VideoBufferAttribute attr = *attribute;
    if (attr.reserved0 || attr.reserved1 || !attr.width || !attr.height)
        return (int32_t)UINT32_C(0x80290001);
    if (attr.aspect)
        return (int32_t)UINT32_C(0x80290008);
    if (attr.tiling > 1)
        return (int32_t)UINT32_C(0x80290007);
    if (attr.width > attr.pitch)
        return (int32_t)UINT32_C(0x80290004);
    unsigned group = 0;
    while (group < 4 && video_groups[group].registered)
        ++group;
    if (group == 4)
        return (int32_t)UINT32_C(0x8029000f);
    for (int i = 0; i < count; ++i) {
        if (video_surfaces[first + i])
            return (int32_t)UINT32_C(0x80290010);
        if (!valid_guest((uintptr_t)surfaces[i], 1))
            return (int32_t)UINT32_C(0x80290002);
    }
    video_groups[group] = (Gr2VideoBufferGroup){true, attr, first, count};
    for (int i = 0; i < count; ++i)
        video_surfaces[first + i] = (uintptr_t)surfaces[i];
    log_line("Original VideoOut registered %d %ux%u guest surfaces, format=%#x\n",
             count, attr.width, attr.height, attr.pixel);
    return (int32_t)group;
}

static int32_t video_set_flip_rate(int32_t handle, int32_t rate) {
    if (!video_opened || handle != 1)
        return (int32_t)UINT32_C(0x8029000b);
    video_flip_rate = rate;
    return 0;
}

static int32_t video_resolution(int32_t handle, Gr2VideoResolution *out) {
    if (!video_opened || handle != 1)
        return (int32_t)UINT32_C(0x8029000b);
    if (!valid_guest((uintptr_t)out, sizeof(*out)))
        return (int32_t)UINT32_C(0x80290002);
    uint32_t width = 1280, height = 720;
#ifdef GR2_HAVE_RENDERER
    gr2_renderer_size(&width, &height);
#endif
    const Gr2VideoResolution resolution = {width, height, width, height, 3, 0, 0, 0, {0}};
    memcpy(out, &resolution, sizeof(resolution));
    log_line("Original VideoOut resolution %ux%u\n", width, height);
    return 0;
}
#endif

#if defined(GR2_HAVE_RENDERER) || defined(GR2_HAVE_GNM_STATE)
static bool checked_gpu_write(uintptr_t address, const void *source, size_t size, void *context);
#endif

#ifdef GR2_HAVE_GNM_STATE
static void signal_gnm_eop_queues(void) {
    const uint64_t tsc = read_tsc();
    pthread_mutex_lock(&event_queue_lock);
    for (Gr2EventQueue *q = event_queues; q; q = q->next) {
        if (!q->gnm_eop_registered)
            continue;
        pthread_mutex_lock(&q->lock);
        const Gr2KernelEvent ev = {
            .ident = (uint64_t)(uint32_t)q->gnm_eop_id,
            .filter = -14,
            .data = (int64_t)tsc,
            .udata = q->gnm_eop_data,
        };
        event_queue_push_locked(q, &ev);
        pthread_mutex_unlock(&q->lock);
    }
    pthread_mutex_unlock(&event_queue_lock);
}

static int32_t video_submit_eop_flip(int32_t handle, uint32_t buf_idx, uint32_t flip_mode,
                                     int64_t flip_arg, void *context) {
    (void)context;
    if (!video_opened || handle != 1)
        return (int32_t)UINT32_C(0x8029000b);

    static pthread_mutex_t flip_log_lock = PTHREAD_MUTEX_INITIALIZER;
    static uint64_t flip_count = 0;
    static uint64_t last_flip_us = 0;
    static uint64_t next_flip_ns = 0;

    const unsigned cap = atomic_load_explicit(&g_fps_cap, memory_order_acquire);
    const unsigned eff_cap = (cap > 0) ? cap : 120u;
    const uint64_t period_ns = UINT64_C(1000000000) / (uint64_t)eff_cap;
    if (period_ns > 0) {
        pthread_mutex_lock(&flip_log_lock);
        const uint64_t pre_ns = monotonic_ns();
        if (next_flip_ns == 0)
            next_flip_ns = pre_ns + period_ns;
        const uint64_t target_ns = next_flip_ns;
        const uint64_t cur_flip_id = flip_count;
        pthread_mutex_unlock(&flip_log_lock);

        gr2_diag_wait_begin("flip", cur_flip_id);
        for (;;) {
#ifdef __SWITCH__
            if (allow_usb_poll_during_guest_wait() && poll_usb_or_safe_exit()) {
                gr2_diag_wait_end();
                stop_guest_for_usb_reload();
            }
#endif
            const uint64_t cur_ns = monotonic_ns();
            if (cur_ns >= target_ns)
                break;
            const uint64_t rem_ns = target_ns - cur_ns;
#ifdef __SWITCH__
            if (rem_ns > UINT64_C(1500000)) {
                uint64_t sleep_ns = rem_ns - UINT64_C(800000);
                if (sleep_ns > UINT64_C(10000000))
                    sleep_ns = UINT64_C(10000000);
                svcSleepThread((s64)sleep_ns);
            } else if (rem_ns > UINT64_C(150000)) {
                svcSleepThread(100000);
            } else {
                svcSleepThread(0);
            }
#else
            struct timespec ts = {(time_t)(rem_ns / UINT64_C(1000000000)),
                                  (long)(rem_ns % UINT64_C(1000000000))};
            nanosleep(&ts, NULL);
#endif
        }
        gr2_diag_wait_end();

        pthread_mutex_lock(&flip_log_lock);
        const uint64_t done_ns = monotonic_ns();
        if (done_ns > target_ns + UINT64_C(2000000))
            next_flip_ns = done_ns + period_ns;
        else
            next_flip_ns = target_ns + period_ns;
        pthread_mutex_unlock(&flip_log_lock);
    }

#ifdef __SWITCH__
    if (allow_usb_poll_during_guest_wait() && poll_usb_or_safe_exit())
        stop_guest_for_usb_reload();
#endif

    const uint64_t now_us = monotonic_us();
    atomic_fetch_add_explicit(&total_video_flips, 1u, memory_order_relaxed);
    pthread_mutex_lock(&flip_log_lock);
    const uint64_t n = ++flip_count;
    const uint64_t dt_us = last_flip_us && now_us >= last_flip_us ? now_us - last_flip_us : 0;
    last_flip_us = now_us;
    pthread_mutex_unlock(&flip_log_lock);
    if (n <= 10 || (n % 60) == 0) {
        log_line("Original VideoOut flip #%llu buf=%u mode=%u arg=%lld dt=%.2fms\n",
                 (unsigned long long)n, buf_idx, flip_mode, (long long)flip_arg,
                 (double)dt_us / 1000.0);
    }

    const uint64_t tsc = read_tsc();
    pthread_mutex_lock(&event_queue_lock);
    for (Gr2EventQueue *q = event_queues; q; q = q->next) {
        if (!q->flip_registered && !q->gnm_eop_registered)
            continue;
        pthread_mutex_lock(&q->lock);
        if (q->flip_registered) {
            const Gr2KernelEvent ev = {
                .ident = 6u,
                .filter = -13,
                .data = (int64_t)((uint64_t)flip_arg << 16),
                .udata = q->flip_data,
            };
            event_queue_push_locked(q, &ev);
        }
        if (q->gnm_eop_registered) {
            const Gr2KernelEvent ev = {
                .ident = (uint64_t)(uint32_t)q->gnm_eop_id,
                .filter = -14,
                .data = (int64_t)tsc,
                .udata = q->gnm_eop_data,
            };
            event_queue_push_locked(q, &ev);
        }
        pthread_mutex_unlock(&q->lock);
    }
    pthread_mutex_unlock(&event_queue_lock);
    return 0;
}

#ifdef GR2_HAVE_DIRECT
static uintptr_t gnm_tessellation_ring(void) {
    const uintptr_t address = gr2_gpu_tessellation_ring();
    log_line("Original GNM tessellation factor ring requested at %#llx\n",
             (unsigned long long)address);
    return address;
}
#endif

static int32_t gnm_map_compute_queue(uint32_t pipe, uint32_t queue, uintptr_t buffer,
                                     uint32_t dwords, uintptr_t read_ptr) {
    static _Atomic bool logged_map_cq;
    if (!atomic_exchange_explicit(&logged_map_cq, true, memory_order_relaxed))
        fprintf(stderr, "[GNM] map_compute_queue pipe=%u queue=%u\n", pipe, queue);
    return gr2_gnm_map_compute_queue(pipe, queue, buffer, dwords, read_ptr,
                                    frame_readable, checked_gpu_write, NULL);
}

static int32_t gnm_map_compute_queue_priority(uint32_t pipe, uint32_t queue, uintptr_t buffer,
                                              uint32_t dwords, uintptr_t read_ptr, uint32_t prio) {
    (void)prio;
    return gnm_map_compute_queue(pipe, queue, buffer, dwords, read_ptr);
}

static int32_t gnm_submit_and_flip_workload(uint32_t workload, uint32_t count, void *dcb_addrs,
                                            void *dcb_sizes, void *ccb_addrs, void *ccb_sizes,
                                            uint32_t vo_handle, uint32_t buf_idx,
                                            uint32_t flip_mode, int64_t flip_arg) {
    (void)workload; (void)count; (void)dcb_addrs; (void)dcb_sizes; (void)ccb_addrs; (void)ccb_sizes;
    static _Atomic bool logged_submit_flip;
    if (!atomic_exchange_explicit(&logged_submit_flip, true, memory_order_relaxed))
        fprintf(stderr, "[GNM] submit_and_flip buf=%u mode=%u arg=%lld\n",
                buf_idx, flip_mode, (long long)flip_arg);
    return gr2_gnm_submit_eop_flip(vo_handle, buf_idx, flip_mode, flip_arg,
                                   video_submit_eop_flip, NULL);
}

static int32_t gnm_submit_and_flip(uint32_t count, void *dcb_addrs, void *dcb_sizes,
                                   void *ccb_addrs, void *ccb_sizes, uint32_t vo_handle,
                                   uint32_t buf_idx, uint32_t flip_mode, int64_t flip_arg) {
    return gnm_submit_and_flip_workload(count, count, dcb_addrs, dcb_sizes, ccb_addrs, ccb_sizes,
                                        vo_handle, buf_idx, flip_mode, flip_arg);
}

static int32_t gnm_submit_command_buffers(uint32_t count, void *dcb_addrs, void *dcb_sizes,
                                          void *ccb_addrs, void *ccb_sizes) {
    (void)count; (void)dcb_addrs; (void)dcb_sizes; (void)ccb_addrs; (void)ccb_sizes;
    static _Atomic bool logged_submit_cb;
    if (!atomic_exchange_explicit(&logged_submit_cb, true, memory_order_relaxed))
        fprintf(stderr, "[GNM] submit_command_buffers count=%u\n", count);
    atomic_thread_fence(memory_order_release);
    signal_gnm_eop_queues();
    return 0;
}

static int32_t gnm_add_eq_event(Gr2EventQueue *queue, int32_t id, void *udata) {
    static _Atomic bool logged_add_eq;
    if (!atomic_exchange_explicit(&logged_add_eq, true, memory_order_relaxed))
        fprintf(stderr, "[GNM] add_eq_event id=%d\n", id);
    if (!event_queue_valid(queue))
        return (int32_t)UINT32_C(0x80020009);
    pthread_mutex_lock(&queue->lock);
    queue->gnm_eop_registered = true;
    queue->gnm_eop_id = id;
    queue->gnm_eop_data = udata;
    pthread_mutex_unlock(&queue->lock);
    return 0;
}

static int32_t gnm_delete_eq_event(Gr2EventQueue *queue, int32_t id) {
    (void)id;
    if (!event_queue_valid(queue))
        return (int32_t)UINT32_C(0x80020009);
    pthread_mutex_lock(&queue->lock);
    queue->gnm_eop_registered = false;
    pthread_mutex_unlock(&queue->lock);
    return 0;
}

static int32_t gnm_get_eq_event_type(const Gr2KernelEvent *ev) {
    return (ev && readable_guest((uintptr_t)ev, sizeof(*ev))) ? (int32_t)(ev->ident & 0xffu) : 0;
}

static uint64_t gnm_get_eq_timestamp(const Gr2KernelEvent *ev) {
    return (ev && readable_guest((uintptr_t)ev, sizeof(*ev))) ? (uint64_t)ev->data : 0;
}

static int32_t gnm_are_submits_allowed(void) {
    return 0;
}

static int32_t gnm_flush_garlic(void) {
    atomic_thread_fence(memory_order_seq_cst);
    return 0;
}

static uint32_t gnm_get_num_tca_units(void) {
    return 2;
}

static uint32_t gnm_identity_u32(uint32_t x) {
    return x;
}

static int32_t gnm_noop_zero(void) {
    return 0;
}

static int32_t gnm_submit_done(void) {
    /* Writes are synchronous and the host renderer consumes captured scenes. */
    atomic_thread_fence(memory_order_release);
    return 0;
}

static uint32_t gnm_draw_initialize(uintptr_t commands, uint32_t capacity) {
    return gr2_gnm_draw_init_default_hardware_state_350(commands, capacity, false, checked_gpu_write, NULL);
}

static uint32_t gnm_dispatch_initialize(uintptr_t commands, uint32_t capacity) {
    return gr2_gnm_dispatch_init_default_hardware_state(commands, capacity, false, checked_gpu_write, NULL);
}
#endif

_Noreturn static void trap_guest_fatal(const char *name) {
    log_line("Guest invoked fatal libc/%s (worker=%d)\n", name, is_worker ? 1 : 0);
#ifdef __SWITCH__
    fsdevCommitDevice("sdmc");
#endif
    longjmp(checkpoint, 5);
}

_Noreturn static void trap_guest_abort(void) { trap_guest_fatal("abort"); }
_Noreturn static void trap_guest_pure_virtual(void) { trap_guest_fatal("__cxa_pure_virtual"); }
_Noreturn static void trap_guest_bad_alloc(void) { trap_guest_fatal("_ZSt11_Xbad_allocv"); }
_Noreturn static void trap_guest_out_of_range(const char *msg) {
    (void)msg;
    trap_guest_fatal("_ZSt14_Xout_of_rangePKc");
}
_Noreturn static void trap_guest_length_error(const char *msg) {
    (void)msg;
    trap_guest_fatal("_ZSt14_Xlength_errorPKc");
}
_Noreturn static void trap_guest_bad_function_call(void) {
    trap_guest_fatal("_ZSt19_Xbad_function_callv");
}

static uintptr_t imports(const Gr2Import *ref, void *data) {
    (void)data;
#ifdef GR2_CHECKPOINT_APP_CONTENT
    if (strcmp(ref->module, "libSceSysmodule") == 0 && strcmp(ref->nid, "g8cM39EUZ6o") == 0)
        goto unresolved_import;
#endif
    uintptr_t file_profile = gr2_app_content_import(ref->module, ref->nid);
    if (file_profile)
        return file_profile;
    if (strcmp(ref->library, "libSceDiscMap") == 0 || strcmp(ref->module, "libSceDiscMap") == 0) {
        if (strcmp(ref->nid, "fJgP+wqifno") == 0)
            return (uintptr_t)disc_map_installed;
        if (strcmp(ref->nid, "fl1eoDnwQ4s") == 0 || strcmp(ref->nid, "lbQKqsERhtE") == 0 ||
            strcmp(ref->nid, "ioKMruft1ek") == 0 || strcmp(ref->nid, "5+vOlukvkfg") == 0)
            return (uintptr_t)disc_map_no_bitmap;
    }
#if defined(GR2_HAVE_RENDERER) || !defined(__SWITCH__)
    if (strcmp(ref->module, "libSceVideoOut") == 0) {
        if (strcmp(ref->nid, "Up36PTk687E") == 0)
            return (uintptr_t)video_open;
        if (strcmp(ref->nid, "HXzjK9yI30k") == 0)
            return (uintptr_t)video_add_flip;
        if (strcmp(ref->nid, "Xru92wHJRmg") == 0)
            return (uintptr_t)video_add_vblank;
        if (strcmp(ref->nid, "i6-sR91Wt-4") == 0)
            return (uintptr_t)video_set_attribute;
        if (strcmp(ref->nid, "w3BY+tAEiQY") == 0)
            return (uintptr_t)video_register_buffers;
        if (strcmp(ref->nid, "CBiu4mCE1DA") == 0)
            return (uintptr_t)video_set_flip_rate;
        if (strcmp(ref->nid, "6kPnj51T62Y") == 0)
            return (uintptr_t)video_resolution;
    }
#endif
#ifdef GR2_HAVE_GNM_STATE
    if (strcmp(ref->module, "libSceGnmDriver") == 0) {
#ifdef GR2_HAVE_DIRECT
        if (strcmp(ref->nid, "ln33zjBrfjk") == 0)
            return (uintptr_t)gnm_tessellation_ring;
#endif
        if (strcmp(ref->nid, "nF6bFRUBRAU") == 0)
            return (uintptr_t)gnm_dispatch_initialize;
        if (strcmp(ref->nid, "yb2cRhagD1I") == 0)
            return (uintptr_t)gnm_draw_initialize;
        if (strcmp(ref->nid, "yvZ73uQUqrk") == 0)
            return (uintptr_t)gnm_submit_done;
        if (strcmp(ref->nid, "29oKvKXzEZo") == 0)
            return (uintptr_t)gnm_map_compute_queue;
        if (strcmp(ref->nid, "A+uGq+3KFtQ") == 0)
            return (uintptr_t)gnm_map_compute_queue_priority;
        if (strcmp(ref->nid, "Ga6r7H6Y0RI") == 0)
            return (uintptr_t)gnm_submit_and_flip_workload;
        if (strcmp(ref->nid, "xbxNatawohc") == 0)
            return (uintptr_t)gnm_submit_and_flip;
        if (strcmp(ref->nid, "zwY0YV91TTI") == 0)
            return (uintptr_t)gnm_submit_command_buffers;
        if (strcmp(ref->nid, "b0xyllnVY-I") == 0)
            return (uintptr_t)gnm_add_eq_event;
        if (strcmp(ref->nid, "PVT+fuoS9gU") == 0)
            return (uintptr_t)gnm_delete_eq_event;
        if (strcmp(ref->nid, "UoYY0DWMC0U") == 0)
            return (uintptr_t)gnm_get_eq_event_type;
        if (strcmp(ref->nid, "H7-fgvEutM0") == 0)
            return (uintptr_t)gnm_get_eq_timestamp;
        if (strcmp(ref->nid, "b08AgtPlHPg") == 0)
            return (uintptr_t)gnm_are_submits_allowed;
        if (strcmp(ref->nid, "iBt3Oe00Kvc") == 0)
            return (uintptr_t)gnm_flush_garlic;
        if (strcmp(ref->nid, "KnldROUkWJY") == 0)
            return (uintptr_t)gnm_get_num_tca_units;
        if (strcmp(ref->nid, "26PM5Mzl8zc") == 0 || strcmp(ref->nid, "RU74kek-N0c") == 0)
            return (uintptr_t)gnm_identity_u32;
        if (ref->type == 2)
            return (uintptr_t)gnm_noop_zero;
    }
#endif
    uintptr_t system = gr2_system_import(ref->module, ref->nid);
    if (system)
        return system;
#ifdef GR2_HAVE_GRR_AUDIO
    uintptr_t audio = gr2_audio_import(ref->module, ref->nid);
    if (audio) return audio;
    uintptr_t ngs2 = gr2_ngs2_import(ref->module, ref->nid);
    if (ngs2) return ngs2;
#else
    if (strcmp(ref->module, "libSceAudio3d") == 0) {
        if (strcmp(ref->nid, "UmCvjSmuZIw") == 0) return (uintptr_t)audio3d_initialize;
        if (strcmp(ref->nid, "Im+jOoa5WAI") == 0) return (uintptr_t)audio3d_default_parameters;
        if (strcmp(ref->nid, "XeDDK0xJWQA") == 0) return (uintptr_t)audio3d_port_open;
        if (strcmp(ref->nid, "OyVqOeVNtSk") == 0) return (uintptr_t)audio3d_port_close;
    }
#endif
    uintptr_t offline = gr2_offline_user_import(ref->library, ref->nid);
    if (offline)
        return offline;
    uintptr_t fiber = gr2_fiber_import(ref->module, ref->nid);
    if (fiber)
        return fiber;
    uintptr_t rtc = gr2_rtc_import(ref->module, ref->nid);
    if (rtc)
        return rtc;
    uintptr_t json2 = gr2_json2_import(ref->library, ref->nid);
    if (json2)
        return json2;
    uintptr_t savedata = gr2_savedata_import(ref->library, ref->nid);
    if (savedata)
        return savedata;
    if (gr2_font_import) {
        uintptr_t font = gr2_font_import(ref->library, ref->nid);
        if (font)
            return font;
    }
    uintptr_t avplayer = gr2_avplayer_import(ref->library, ref->nid);
    if (avplayer)
        return avplayer;
    uintptr_t img = gr2_image_codec_import(ref->library, ref->nid);
    if (img)
        return img;
#ifdef GR2_HAVE_PAD
    uintptr_t pad = gr2_hid_pad_import(ref->module, ref->nid);
    if (pad)
        return pad;
#else
    uintptr_t pad = headless_pad_import(ref->module, ref->nid);
    if (pad)
        return pad;
#endif
    if (strcmp(ref->module, "libkernel") == 0) {
        if (strcmp(ref->nid, "D0OdFMjp46I") == 0)
            return (uintptr_t)event_queue_create;
        if (strcmp(ref->nid, "jpFjmgAC5AE") == 0)
            return (uintptr_t)event_queue_delete;
        if (strcmp(ref->nid, "fzyMKs9kim0") == 0)
            return (uintptr_t)event_queue_wait;
        if (strcmp(ref->nid, "mJ7aghmgvfc") == 0)
            return (uintptr_t)event_get_id;
        if (strcmp(ref->nid, "23CPPI1tyBY") == 0)
            return (uintptr_t)event_get_filter;
        if (strcmp(ref->nid, "vz+pg2zdopI") == 0)
            return (uintptr_t)event_get_udata;
        if (strcmp(ref->nid, "kwGyyjohI50") == 0)
            return (uintptr_t)event_get_data;
        if (strcmp(ref->nid, "Q0qr9AyqJSk") == 0)
            return (uintptr_t)event_get_fflags;
        if (strcmp(ref->nid, "Uu-iDFC9aUc") == 0)
            return (uintptr_t)event_get_error;
        if (strcmp(ref->nid, "4R6-OvI2cEA") == 0)
            return (uintptr_t)event_add_user;
        if (strcmp(ref->nid, "F6e0kwo4cnk") == 0)
            return (uintptr_t)event_trigger_user;
        if (strcmp(ref->nid, "LJDwdSNTnDg") == 0)
            return (uintptr_t)event_delete_user;
        uintptr_t mutex = gr2_mutex_import(ref->nid);
        if (mutex)
            return mutex;
        uintptr_t sema = gr2_sema_import(ref->nid);
        if (sema)
            return sema;
        uintptr_t event = gr2_event_import(ref->nid);
        if (event)
            return event;
        uintptr_t rwlock = gr2_rwlock_import(ref->nid);
        if (rwlock)
            return rwlock;
    }
#ifdef GR2_HAVE_APP0
    uintptr_t file = gr2_file_import(ref->library, ref->nid);
    if (file)
        return file;
#endif
    if (strcmp(ref->module, "libSceLibcInternal") == 0) {
        if (strcmp(ref->nid, "tsvEmnenz48") == 0)
            return (uintptr_t)libc_internal_cxa_atexit;
        if (strcmp(ref->nid, "NWtTN10cJzE") == 0)
            return (uintptr_t)heap_trace_info;
        if (strcmp(ref->nid, "GMpvxPFW924") == 0)
            return (uintptr_t)gr2_guest_vprintf;
        if (strcmp(ref->nid, "MUjC4lbHrK4") == 0)
            return (uintptr_t)guest_stdio_flush;
        if (strcmp(ref->nid, "8zTFvBIAIN8") == 0)
            return (uintptr_t)guest_memset;
        if (strcmp(ref->nid, "Q3VBxCXhUHs") == 0 || strcmp(ref->nid, "+P6FRGH4LfA") == 0)
            return (uintptr_t)guest_memmove;
        if (strcmp(ref->nid, "DfivPArhucg") == 0)
            return (uintptr_t)guest_memcmp;
        if (strcmp(ref->nid, "L1SBTkC+Cvw") == 0)
            return (uintptr_t)trap_guest_abort;
        if (strcmp(ref->nid, "zr094EQ39Ww") == 0)
            return (uintptr_t)trap_guest_pure_virtual;
        if (strcmp(ref->nid, "eT2UsmTewbU") == 0)
            return (uintptr_t)trap_guest_bad_alloc;
        if (strcmp(ref->nid, "ozMAr28BwSY") == 0)
            return (uintptr_t)trap_guest_out_of_range;
        if (strcmp(ref->nid, "tQIo+GIPklo") == 0)
            return (uintptr_t)trap_guest_length_error;
        if (strcmp(ref->nid, "MELi-cKqWq0") == 0)
            return (uintptr_t)trap_guest_bad_function_call;
        static const struct { const char *nid; uint32_t rva; uint32_t type; } libc_forwards[] = {
            {"-hn1tcVHq5Q", 0x28e90u, 2u}, /* sceLibcMspaceCreate */
            {"1mecP7RgI2A", 0x8700u,  2u}, /* gmtime */
            {"2sWzhYqFH4E", 0xccc68u, 1u}, /* _Stdout */
            {"3BytPOQgVKc", 0x2af0u,  2u}, /* snprintf_s */
            {"3GPpjQdAMTw", 0x4aa90u, 2u}, /* __cxa_guard_acquire */
            {"5bBacGLyLOs", 0x1580u,  2u},
            {"6sJWiWSRuqk", 0x169e0u, 2u}, /* strncpy */
            {"7pNKcscKrf8", 0x111f0u, 2u}, /* _Stoll */
            {"8u8lPzUEq+U", 0x9120u,  2u}, /* memchr */
            {"9rAeANT2tyE", 0x4ab00u, 2u}, /* __cxa_guard_release */
            {"DQbtGaBKlaw", 0x3610u,  2u},
            {"H2e8t5ScQGc", 0x319b0u, 2u},
            {"NFLs+dRJGNg", 0x167c0u, 2u}, /* memcpy_s */
            {"OJjm-QOIHlI", 0x28eb0u, 2u}, /* sceLibcMspaceMalloc */
            {"Ovb2dSJOAuE", 0x32910u, 2u}, /* strcmp */
            {"Q2V+iqvjgC0", 0xc8b0u,  2u}, /* vsnprintf */
            {"W6SiVSiCDtI", 0x28ea0u, 2u}, /* sceLibcMspaceDestroy */
            {"YNzNkJzYqEg", 0x34e0u,  2u}, /* strncpy_s */
            {"YQ0navp+YIc", 0x9540u,  2u}, /* puts */
            {"aesyjrHVWy4", 0x16910u, 2u}, /* strncmp */
            {"eLdDw6l0-bU", 0xa910u,  2u}, /* snprintf */
            {"efhK-YSUYYQ", 0x89e0u,  2u}, /* localtime */
            {"fJnpuVVBbKk", 0x886d0u, 2u}, /* _Znwm */
            {"gQX+4GDQjpM", 0x1f800u, 2u}, /* malloc */
            {"hcuQgD53UxM", 0x93e0u,  2u}, /* printf */
            {"j4ViWNHEgww", 0x32070u, 2u}, /* strlen */
            {"kHg45qPC6f0", 0xae50u,  2u}, /* strncat */
            {"n7AepwR0s34", 0x9150u,  2u}, /* mktime */
            {"tIhsqj0qsFE", 0x1f810u, 2u}, /* free */
            {"wLlFkwG9UcQ", 0x31710u, 2u}, /* time */
            {"z+P+xCnWLBk", 0x88730u, 2u}, /* _ZdlPv */
            {"zlfEH8FmyUA", 0x116c0u, 2u}, /* _Stoul */
        };
        if (arena && strcmp(layout.images[1].name, "libc.prx") == 0) {
            for (size_t i = 0; i < sizeof(libc_forwards) / sizeof(*libc_forwards); ++i) {
                if (libc_forwards[i].type == ref->type &&
                    strcmp(ref->nid, libc_forwards[i].nid) == 0 &&
                    libc_forwards[i].rva < layout.images[1].span)
                    return (uintptr_t)arena + layout.images[1].offset + libc_forwards[i].rva;
            }
        }
    }
    if (strcmp(ref->module, "libkernel") == 0) {
        static const struct { const char *nid; uintptr_t address; } stable_calls[] = {
            {"BNowx2l588E", (uintptr_t)tsc_frequency},
            {"1j3S3n-tTW4", (uintptr_t)tsc_frequency},
            {"-2IRUCO--PM", (uintptr_t)read_tsc},
            {"fgxnMeTNUtY", (uintptr_t)process_counter},
            {"1jfXLRVzisc", (uintptr_t)kernel_usleep},
            {"-ZR+hG7aDHw", (uintptr_t)kernel_sleep},
            {"ejekcaNQNq0", (uintptr_t)kernel_gettimeofday},
            {"Xjoosiw+XPI", (uintptr_t)kernel_uuid_create},
            {"wzvqT4UqKX8", (uintptr_t)kernel_load_start_module},
            {"QKd0qM58Qes", (uintptr_t)kernel_stop_unload_module},
            {"6XG4B33N09g", (uintptr_t)guest_sched_yield},
            {"T72hz6ffq08", (uintptr_t)guest_sched_yield},
            {"WslcK1FQcGI", (uintptr_t)kernel_base_ps4},
            {"ca7v6Cxulzs", (uintptr_t)kernel_retail_gpo},
            {"4oXYe9Xmk0Q", (uintptr_t)kernel_retail_gpo},
            {"aI+OeCz8xrQ", (uintptr_t)current_thread},
            {"EI-5-jlq2dE", (uintptr_t)gr2_worker_thread_id},
            {"3eqs37G74-s", (uintptr_t)gr2_worker_thread_id},
            {"3PtV6p3QNX4", (uintptr_t)threads_equal},
            {"bt3CTBKmGyI", (uintptr_t)set_affinity},
            {"rcrVFJsQWRY", (uintptr_t)get_affinity},
            {"Ou3iL1abvng", (uintptr_t)stack_check_failure},
            {"OMDRKKAZ8I4", (uintptr_t)debug_exception},
            {"6xVpy0Fdq+I", (uintptr_t)posix_sigprocmask},
            {"aPcyptbOiZs", (uintptr_t)posix_sigprocmask},
            {"VkTAsrZDcJ0", (uintptr_t)posix_sigfillset},
            {"VADc3MNQ3cM", (uintptr_t)posix_signal},
            {"geDaqgH9lTg", (uintptr_t)sce_pthread_key_create},
            {"PrdHuuDekhY", (uintptr_t)sce_pthread_key_delete},
            {"eoht7mQOCmo", (uintptr_t)sce_pthread_getspecific},
            {"+BzXYkqYeLE", (uintptr_t)sce_pthread_setspecific},
            {"14bOACANTBo", (uintptr_t)sce_pthread_once},
            {"1tKyG7RlMJo", (uintptr_t)kernel_getprio},
            {"W0Hpm2X0uPE", (uintptr_t)kernel_setprio},
            {"EotR8a3ASf4", (uintptr_t)current_thread},
            {"g0VTBxfJyu0", (uintptr_t)kernel_current_cpu},
            {"k+AXqu2-eBc", (uintptr_t)posix_getpagesize},
            {"n88vx3C5nW8", (uintptr_t)kernel_gettimeofday},
            {"yS8U2TGCe1A", (uintptr_t)posix_nanosleep},
            {"yDBwVAolDgg", (uintptr_t)kernel_is_stack},
            {"hHlZQUnlxSM", (uintptr_t)posix_getrusage},
            {"-o5uEDpN+oY", (uintptr_t)kernel_utc_to_local},
            {"0NTHN1NKONI", (uintptr_t)kernel_local_to_utc},
            {"kbw4UHHSYy0", (uintptr_t)kernel_noop_zero},
            {"3k6kx-zOOSQ", (uintptr_t)kernel_noop_zero},
            {"tZY4+SZNFhA", (uintptr_t)kernel_noop_zero},
            {"VHCS3rCd0PM", (uintptr_t)kernel_noop_zero},
            {"R-tyYMpYaxY", (uintptr_t)kernel_noop_zero},
            {"57ZK+ODEXWY", (uintptr_t)kernel_noop_zero},
            {"JxJ4tfgKlXA", (uintptr_t)kernel_noop_zero},
            {"cBGTk8S92XM", (uintptr_t)kernel_noop_zero},
            {"YWQFUyXIVdU", (uintptr_t)kernel_noop_zero},
            {"TU-d9PfIHPM", (uintptr_t)posix_sock_enosys},
            {"KuOmgKoqCdY", (uintptr_t)posix_sock_enosys},
            {"pxnCmagrtao", (uintptr_t)posix_sock_enosys},
            {"3e+4Iv7IJ8U", (uintptr_t)posix_sock_enosys},
            {"fZOeZIOEmLw", (uintptr_t)posix_sock_enosys},
            {"Ez8xjo9UF4E", (uintptr_t)posix_sock_enosys},
            {"TUuiYS2kE8s", (uintptr_t)posix_sock_enosys},
            {"T8fER+tIGgk", (uintptr_t)posix_sock_enosys},
        };
        for (size_t i = 0; i < sizeof(stable_calls) / sizeof(*stable_calls); ++i)
            if (strcmp(stable_calls[i].nid, ref->nid) == 0)
                return stable_calls[i].address;
        if (strcmp(ref->nid, "lLMT9vJAck0") == 0)
            return (uintptr_t)posix_clock_time;
        if (strcmp(ref->nid, "QBi7HCK03hw") == 0)
            return (uintptr_t)sce_clock_time;
        if (strcmp(ref->nid, "4J2sUJmuHZQ") == 0)
            return (uintptr_t)sce_process_time;
#ifdef GR2_HAVE_FLEX
        if (strcmp(ref->nid, "teiItL2boFw") == 0)
            return (uintptr_t)gr2FlexUnmap;
        if (strcmp(ref->nid, "IWIBBdTHit4") == 0)
            return (uintptr_t)sce_flexible_map;
        if (strcmp(ref->nid, "mL8NDH86iQI") == 0)
            return (uintptr_t)sce_flexible_map_named;
#endif
        if (strcmp(ref->nid, "aNz11fnnzi4") == 0)
            return (uintptr_t)sce_flexible_available;
        if (strcmp(ref->nid, "pO96TwzOm5E") == 0)
            return (uintptr_t)sce_direct_size;
        if (strcmp(ref->nid, "959qrazPIrg") == 0)
            return (uintptr_t)get_process_param;
        if (strcmp(ref->nid, "p5EcQeEeJAE") == 0)
            return (uintptr_t)set_heap_callbacks;
        if (strcmp(ref->nid, "9BcDykPmo1I") == 0)
            return (uintptr_t)get_guest_errno;
    }
    if (strcmp(ref->module, "libkernel") == 0 &&
        (strcmp(ref->library, "libkernel") == 0 || strcmp(ref->library, "libScePosix") == 0)) {
        uintptr_t thread = gr2_worker_import(ref->nid);
        if (thread)
            return thread;
        uintptr_t thread_attr = gr2_thread_attr_import(ref->nid);
        if (thread_attr)
            return thread_attr;
        if (strcmp(ref->nid, "3kg7rT0NQIs") == 0 || strcmp(ref->nid, "FJrT5LuUBAU") == 0)
            return (uintptr_t)worker_exit;
    }
    if (strcmp(ref->library, "libkernel") == 0) {
#ifdef GR2_HAVE_DIRECT
        if (strcmp(ref->nid, "rTXw65xmLIA") == 0)
            return (uintptr_t)sce_direct_allocate;
        if (strcmp(ref->nid, "B+vc2AO2Zrc") == 0)
            return (uintptr_t)sce_direct_allocate_main;
        if (strcmp(ref->nid, "L-Q3LEjIbgA") == 0)
            return (uintptr_t)sce_direct_map;
        if (strcmp(ref->nid, "NcaWUxfMNIQ") == 0)
            return (uintptr_t)sce_direct_map_named;
        if (strcmp(ref->nid, "MBuItvba6z8") == 0)
            return (uintptr_t)gr2DirectRelease;
        if (strcmp(ref->nid, "cQke9UuBQOk") == 0)
            return (uintptr_t)sce_unmap;
#endif
        uintptr_t thread_attr = gr2_thread_attr_import(ref->nid);
        if (thread_attr)
            return thread_attr;
        if (strcmp(ref->nid, "vNe1w4diLCs") == 0)
            return (uintptr_t)get_tls;
        if (strcmp(ref->nid, "f7uOxY9mM1U") == 0)
            return (uintptr_t)&guard_value;
        if (strcmp(ref->nid, "djxxOmW6-aw") == 0)
            return (uintptr_t)&progname;
    }
#ifdef GR2_CHECKPOINT_APP_CONTENT
unresolved_import:
#endif
    if (ref->type != 2 || pending_count == MAX_DIAGNOSTIC_IMPORTS) {
        log_line("Unresolved non-function export %s/%s type=%u\n",
                ref->library, ref->nid, ref->type);
        return 0;
    }
    size_t number = pending_count++;
    pending[number] = *ref;
    unsigned char *stub = import_code + number * 16;
    stub[0] = 0xcc; /* x86 INT3 dispatched by guest-cpu, never called as native code */
    return (uintptr_t)stub;
}

static int stop_on_missing_import(GuestRegs *regs) {
    uintptr_t start = (uintptr_t)import_code;
    uintptr_t offset = regs->rip - 1 - start;
    if (offset >= pending_count * 16 || (offset % 16))
        return 0;
    const Gr2Import *ref = &pending[offset / 16];
    uintptr_t ret = 0;
    if (valid_guest(regs->r[4], sizeof(ret)))
        memcpy(&ret, (const void *)regs->r[4], sizeof(ret));
    log_line("Reached unmatched PS4 import %s/%s (%s); eboot return offset %#llx (%s)\n",
            ref->library, ref->nid, ref->module, (unsigned long long)(ret - guest_image_base),
            is_worker ? "worker" : "main");
    log_line("SysV import arguments: %#llx %#llx %#llx %#llx %#llx %#llx\n",
             (unsigned long long)regs->r[7], (unsigned long long)regs->r[6],
             (unsigned long long)regs->r[2], (unsigned long long)regs->r[1],
             (unsigned long long)regs->r[8], (unsigned long long)regs->r[9]);
    request_safe_exit(NULL, 1);
}

static void inspect_entry(GuestHookCpu *cpu, void *data, void (*fn)(GuestHookCpu *)) {
    log_line("AOT entered %s\n", (const char *)data);
    fflush(report);
    fn(cpu);
    log_line("AOT returned from %s\n", (const char *)data);
    fflush(report);
}

#ifdef GR2_INTERPRET_STARTUP_CALLBACK
static void trace_callback_instruction(const uint64_t regs[16], uint64_t address, uint32_t offset) {
    (void)address;
    log_line("Startup callback RVA %#x rax=%#llx rbx=%#llx rsp=%#llx rdi=%#llx r12=%#llx r14=%#llx\n",
             offset, (unsigned long long)regs[0], (unsigned long long)regs[3],
             (unsigned long long)regs[4], (unsigned long long)regs[7], (unsigned long long)regs[12],
             (unsigned long long)regs[14]);
    if (offset == 0x33585 && regs[12] != (uintptr_t)&guard_value) {
        log_line("Startup callback stack guard address differs from the loaded kernel symbol\n");
        longjmp(checkpoint, 5);
    }
    if (offset == 0x3358d && !readable_guest(regs[14], sizeof(uintptr_t))) {
        log_line("Startup callback descriptor argument is unreadable\n");
        longjmp(checkpoint, 5);
    }
    if (offset == 0x335c0 && !readable_guest(regs[3], 0x28)) {
        log_line("Startup callback encountered an unreadable descriptor\n");
        longjmp(checkpoint, 5);
    }
}
#endif

void gr2_aot_startup_step(uint32_t rva, uint64_t object, uint64_t value) {
#ifdef GR2_TRACE_SERVICES
    if (rva == 0x33a30) {
        log_line("Original startup completed descriptor reordering; TCB=%p list slot=%p\n",
                 (void *)(uintptr_t)object, (void *)(uintptr_t)value);
        return;
    }
    if (rva == 0x80033a52) {
        uintptr_t target = 0;
        const bool readable = readable_guest(value, 0x18);
        if (readable) memcpy(&target, (const void *)(uintptr_t)(value + 0x10), sizeof(target));
        log_line("Original startup allocator object=%p vtable=%p readable=%d target=%p\n",
                 (void *)(uintptr_t)object, (void *)(uintptr_t)value, readable, (void *)target);
        return;
    }
    if (rva == 0x33a52) {
        const bool writable = value && valid_guest(value, 0x20);
        log_line("Original startup allocator returned %p, writable=%d\n",
                 (void *)(uintptr_t)value, writable);
        if (!writable) longjmp(checkpoint, 5);
        return;
    }
    if (rva == 0x80033aaf || rva == 0x33aaf) {
        log_line("Original startup descriptor callback %s node=%p %s=%p\n",
                 rva == 0x80033aaf ? "entering" : "returned", (void *)(uintptr_t)object,
                 rva == 0x80033aaf ? "target" : "result", (void *)(uintptr_t)value);
        return;
    }
    if (rva == 0x4474e4) {
        int writable = object && valid_guest(object, 0x50);
#ifdef __SWITCH__
        MemoryInfo mapping = {0};
        uint32_t page_info;
        const Result result = svcQueryMemory(&mapping, &page_info, object);
        log_line("Original startup object Horizon mapping result=%#x type=%#x perm=%#x range=%#llx+%#llx\n",
                 result, mapping.type, mapping.perm, (unsigned long long)mapping.addr,
                 (unsigned long long)mapping.size);
        writable = writable && R_SUCCEEDED(result) && (mapping.perm & Perm_Rw) == Perm_Rw &&
                   within(object, 0x50, mapping.addr, mapping.size);
#endif
        log_line("Original startup object at %p, first write=%#llx, writable=%d\n",
                 (void *)(uintptr_t)object, (unsigned long long)value, writable);
        if (!writable) longjmp(checkpoint, 5);
        return;
    }

    const bool entering = rva & UINT32_C(0x80000000);
    log_line("Original startup %s call returning to %#x; object=%p value=%#llx\n",
             entering ? "entering" : "finished", rva & UINT32_C(0x7fffffff),
             (void *)(uintptr_t)object, (unsigned long long)value);
#ifdef GR2_ISOLATE_FIRST_SCENE
    if (rva == 0x44760e) {
        log_line("Original subsystem initialization returned; enabling scene drawing\n");
        gr2_renderer_set_scene_drawing_enabled(true);
    }
#endif
#else
    (void)rva;
    (void)object;
    (void)value;
#endif
}

#ifdef GR2_TRACE_SERVICES
struct StartupCall {
    const char *name;
    uintptr_t return_rva;
    bool allocation;
};

static struct StartupCall startup_descriptor = {"GNM tessellation descriptor", 0x44747e, false};
static struct StartupCall startup_allocate = {"libc mspace aligned allocation", 0x4474a8, true};
static struct StartupCall startup_usable_size = {"libc mspace usable size", 0x4474bb, false};
static struct {
    uintptr_t entry;
    struct StartupCall call;
} startup_callbacks[] = {
    {0x338e0, {"eboot subsystem initialization", 0x44760e, false}},
    {0xb21f0, {"eboot startup ID", 0x3390e, false}},
    {0x8ea40, {"eboot startup TLS binding", 0x33916, false}},
    {0xa3a60, {"eboot startup TLS object allocation", 0x3391b, false}},
    {0x67450, {"eboot subsystem descriptor lookup", 0x33920, false}},
    {0x10e4370, {"eboot registered startup callbacks", 0x33abd, false}},
};

static void trace_startup_tls(void) {
    /* The checked 1.11 code uses a static TPOFF slot at RVA 0x17025f0. */
    const Gr2Image *image = &layout.images[0];
    if (!static_tls || image->span < 0x17025f8) return;
    int64_t offset;
    memcpy(&offset, (const void *)(guest_image_base + 0x17025f0), sizeof(offset));
    const uintptr_t tcb = (uintptr_t)static_tls + ((image->tls_size + 31) & ~(size_t)31);
    const uintptr_t slot = tcb + (uint64_t)offset;
    uintptr_t context = 0;
    const int in_tls = within(slot, sizeof(context), (uintptr_t)dtv[2], image->tls_size);
    if (in_tls) memcpy(&context, (const void *)slot, sizeof(context));
    log_line("Original startup TLS tcb=%p offset=%lld slot=%p in_static_tls=%d context=%p context_readable=%d\n",
             (void *)tcb, (long long)offset, (void *)slot, in_tls, (void *)context,
             context && readable_guest(context, 0x68));
}

static void trace_startup_descriptors(uintptr_t selected) {
    /* 1.11 reorganizes this list between the descriptor lookup and the next callback. */
    const uintptr_t root = guest_image_base + 0x18866a0;
    if (!readable_guest(root, sizeof(uintptr_t))) return;
    uintptr_t node;
    memcpy(&node, (const void *)root, sizeof(node));
    log_line("Original startup descriptor list head=%p selected=%p\n", (void *)node, (void *)selected);
    for (unsigned i = 0; node && i < 6; ++i) {
        if (!readable_guest(node, 0x28)) {
            log_line("Original startup descriptor %u at %p has an unreadable next field\n", i,
                     (void *)node);
            break;
        }
        uintptr_t next;
        memcpy(&next, (const void *)(node + 0x20), sizeof(next));
        log_line("Original startup descriptor %u at %p links to %p\n", i, (void *)node, (void *)next);
        if (next == node) break;
        node = next;
    }
}

static void trace_startup_call(GuestHookCpu *cpu, void *data, void (*fn)(GuestHookCpu *)) {
    const struct StartupCall *call = data;
    uintptr_t returned = 0;
    if (readable_guest(cpu->r[4], sizeof(returned)))
        memcpy(&returned, (const void *)(uintptr_t)cpu->r[4], sizeof(returned));
    if (guest_cpu_guest_return(returned) != guest_image_base + call->return_rva) {
        fn(cpu);
        return;
    }

    const uintptr_t out = cpu->r[6];
    const size_t bytes = cpu->r[1];
    log_line("Original startup entered %s at return RVA %#llx; args %#llx %#llx %#llx %#llx\n",
             call->name, (unsigned long long)call->return_rva, (unsigned long long)cpu->r[7],
             (unsigned long long)out, (unsigned long long)cpu->r[2], (unsigned long long)bytes);
    if (call->return_rva == 0x3391b) trace_startup_tls();
#ifdef GR2_HAVE_RENDERER
    if (call->return_rva == 0x44760e) log_physical_memory("original subsystem initialization");
#endif
    fn(cpu);
    log_line("Original startup returned from %s with %#llx\n", call->name,
             (unsigned long long)cpu->r[0]);
    if (call->return_rva == 0x33920) trace_startup_descriptors(cpu->r[0]);
    if (call->allocation) {
        uintptr_t pointer = 0;
        if (readable_guest(out, sizeof(pointer))) memcpy(&pointer, (const void *)out, sizeof(pointer));
        const int usable = pointer && valid_guest(pointer, bytes);
        log_line("Original startup allocation output %p, writable=%d\n", (void *)pointer, usable);
        if (cpu->r[0] || !usable) longjmp(checkpoint, 5);
    }
}
#endif

static void guest_exit(int result) {
    log_line("Game exit callback code=%d\n", result);
    longjmp(checkpoint, 2);
}

#if defined(GR2_FULL_AOT) || defined(GR2_HAVE_RENDERER) || defined(GR2_HAVE_GNM_STATE)
static bool frame_readable(uintptr_t address, size_t size, void *context) {
    (void)context;
    if (atomic_load_explicit(&g_splash_hidden_seen, memory_order_relaxed)) {
        static _Atomic unsigned post_reads;
        const unsigned n = atomic_fetch_add_explicit(&post_reads, 1, memory_order_relaxed) + 1;
        if (n <= 8)
            fprintf(stderr, "[FrameRead #%u] addr=%#llx size=%zu\n",
                    n, (unsigned long long)address, size);
    }
    return readable_guest(address, size);
}

#if defined(GR2_FULL_AOT) && !defined(GR2_HAVE_RENDERER)
static void frame_event(Gr2FramePhase phase, const Gr2FrameSample *sample, void *context) {
    (void)context;
    log_line("Original GR2 renderer callback phase=%d sequence=%llu keys=%d pool=%u\n",
             phase, sample ? (unsigned long long)sample->sequence : 0,
             sample ? sample->key_count : 0, sample ? sample->item_pool_bytes : 0);
}
#endif

#endif

#if defined(GR2_HAVE_RENDERER) || defined(GR2_HAVE_GNM_STATE)
static bool checked_gpu_write(uintptr_t address, const void *source, size_t size, void *context) {
    (void)context;
    if (atomic_load_explicit(&g_splash_hidden_seen, memory_order_relaxed)) {
        static _Atomic unsigned post_writes;
        const unsigned n = atomic_fetch_add_explicit(&post_writes, 1, memory_order_relaxed) + 1;
        if (n <= 4)
            fprintf(stderr, "[GpuWrite #%u] addr=%#llx size=%zu\n",
                    n, (unsigned long long)address, size);
    }
    if (!source || !valid_guest(address, size))
        return false;
    memmove((void *)address, source, size);
    return true;
}

#endif

#ifdef GR2_HAVE_RENDERER
static uint64_t read_gpu_clock(Gr2GpuClock clock, void *context) {
    (void)context;
    const uint64_t us = monotonic_us() - boot_monotonic;
    return us * (clock == Gr2GpuCoreClock ? 800 : 1000);
}
#endif

static _Atomic bool g_confirm_cross = true;

static void apply_confirm_button_patch(bool cross) {
    if (!guest_image_base || !valid_guest(guest_image_base + 0x14afc60, 24) ||
        !valid_guest(guest_image_base + 0x14afc80, 24)) {
        return;
    }
    uint32_t *confirm_tbl = (uint32_t *)(guest_image_base + 0x14afc60);
    uint32_t *cancel_tbl = (uint32_t *)(guest_image_base + 0x14afc80);
    for (size_t i = 0; i < 6; ++i) {
        if ((confirm_tbl[i] != 1u && confirm_tbl[i] != 2u) ||
            (cancel_tbl[i] != 1u && cancel_tbl[i] != 2u) ||
            (confirm_tbl[i] + cancel_tbl[i] != 3u)) {
            return;
        }
    }
    const uint32_t cval = cross ? 2u : 1u;
    const uint32_t xval = cross ? 1u : 2u;
    for (size_t i = 0; i < 6; ++i) {
        confirm_tbl[i] = cval;
        cancel_tbl[i] = xval;
    }
    if (valid_guest(guest_image_base + 0x1881b70, 8)) {
        uint32_t *live = (uint32_t *)(guest_image_base + 0x1881b70);
        if ((live[0] == 1u || live[0] == 2u) && (live[1] == 1u || live[1] == 2u) &&
            live[0] + live[1] == 3u) {
            live[0] = cval;
            live[1] = xval;
        }
    }
}

static void init_confirm_button_mode(void) {
    bool cross = true;
#ifdef __SWITCH__
    FILE *f = fopen("sdmc:/switch/gr2port/confirm-button.txt", "r");
    if (f) {
        char buf[32] = {0};
        if (fgets(buf, sizeof(buf), f)) {
            if (buf[0] == 'o' || buf[0] == 'O' || buf[0] == '0' ||
                strncmp(buf, "circle", 6) == 0 || strncmp(buf, "CIRCLE", 6) == 0) {
                cross = false;
            }
        }
        fclose(f);
    }
#endif
    atomic_store_explicit(&g_confirm_cross, cross, memory_order_release);
    apply_confirm_button_patch(cross);
    log_line("[ConfirmButton] mode=%s (patched region table at +0x14afc60/+0x14afc80)\n",
             cross ? "cross (US/EU)" : "circle (Asia/JP)");
}

#ifdef __SWITCH__
static void init_video_heap_patch(void) {
    /* Shrink PS4 VideoShared heap (RVA 0x0143e088 = PS4 VA 0x0183e088 - 0x400000,
     * shipped 0xba8d0000 = 2984.8 MiB; preceded by SystemHeapSize 0x3f00000 at +0x0143e080)
     * by 512 MiB -> 0x9a8d0000 (2472.8 MiB), giving +512 MiB of physical RAM
     * to Switch 2's normal heap (heap-budget.c) for OunceVK / Vulkan textures. */
    const uint64_t rva = UINT64_C(0x0143e088);
    const uint64_t sys_expected = UINT64_C(0x3f00000);
    const uint64_t shipped = UINT64_C(0xba8d0000);
    const uint64_t target = UINT64_C(0x9a8d0000);
    if (!guest_image_base || !valid_guest(guest_image_base + rva - 8, 2 * sizeof(uint64_t))) {
        log_line("[VideoHeap] skip: RVA %#llx not mapped\n", (unsigned long long)rva);
        return;
    }
    uint64_t sys_cur = 0;
    uint64_t cur = 0;
    memcpy(&sys_cur, (const void *)(guest_image_base + rva - 8), sizeof(sys_cur));
    memcpy(&cur, (const void *)(guest_image_base + rva), sizeof(cur));
    if (sys_cur != sys_expected || cur != shipped) {
        log_line("[VideoHeap] skip: unexpected values (%#llx, %#llx) at +%#llx (expected %#llx, %#llx)\n",
                 (unsigned long long)sys_cur, (unsigned long long)cur, (unsigned long long)rva,
                 (unsigned long long)sys_expected, (unsigned long long)shipped);
        return;
    }
    memcpy((void *)(guest_image_base + rva), &target, sizeof(target));
    log_line("[VideoHeap] patched +%#llx: %#llx (%llu MiB) -> %#llx (%llu MiB, -512 MiB)\n",
             (unsigned long long)rva,
             (unsigned long long)shipped, (unsigned long long)(shipped >> 20),
             (unsigned long long)target, (unsigned long long)(target >> 20));
}
#endif

static inline uint64_t va_to_rva(uint64_t va) {
    return va >= UINT64_C(0x400000) ? (va - UINT64_C(0x400000)) : va;
}

static bool patch_va(uint64_t va, const void *src, size_t len, size_t eboot_span) {
    const uint64_t rva = va_to_rva(va);
    if (!guest_image_base || rva + len > eboot_span || !valid_guest(guest_image_base + rva, len)) {
        return false;
    }
    memcpy((void *)(guest_image_base + rva), src, len);
    return true;
}

static void init_world_and_extras_patches(size_t eboot_span) {
    gr2_world_extras_load();
    Gr2WorldExtrasConfig cfg;
    gr2_world_extras_get(&cfg);

    static const int kDetailPcts[7] = {400, 200, 150, 100, 75, 50, 25};
    static const int kFarPcts[3] = {100, 150, 200};
    static const int kObjPcts[6] = {200, 150, 100, 75, 50, 25};
    const int char_pct = kDetailPcts[cfg.char_lod >= 0 && cfg.char_lod < 7 ? cfg.char_lod : 3];
    const int env_pct = kDetailPcts[cfg.env_lod >= 0 && cfg.env_lod < 7 ? cfg.env_lod : 3];
    const int far_pct = kFarPcts[cfg.far_env_lod >= 0 && cfg.far_env_lod < 3 ? cfg.far_env_lod : 0];
    const int obj_pct = kObjPcts[cfg.obj_distance >= 0 && cfg.obj_distance < 6 ? cfg.obj_distance : 2];

    size_t lod_writes = 0;
    static const uint8_t kClothPatch[5] = {0x3d, 0xdf, 0x03, 0x00, 0x00};
    lod_writes += patch_va(UINT64_C(0x014209d6), kClothPatch, sizeof(kClothPatch), eboot_span) ? 1u : 0u;

    if (char_pct != 100) {
        static const float kCharBase[3] = {0.0f, 15.0f, 25.0f};
        float scaled[3];
        for (size_t i = 0; i < 3; ++i) {
            scaled[i] = kCharBase[i] * ((float)char_pct / 100.0f);
        }
        lod_writes += patch_va(UINT64_C(0x018af140), scaled, sizeof(scaled), eboot_span) ? 1u : 0u;
    }
    if (env_pct != 100) {
        static const float kWorldBase[8] = {0.0f, 35.0f, 55.0f, 80.0f, 110.0f, 145.0f, 185.0f, 230.0f};
        float scaled[8];
        for (size_t i = 0; i < 8; ++i) {
            scaled[i] = kWorldBase[i] * ((float)env_pct / 100.0f);
        }
        lod_writes += patch_va(UINT64_C(0x018af120), scaled, sizeof(scaled), eboot_span) ? 1u : 0u;
    }
    if (far_pct > 100) {
        static const uint8_t kThreeNops[24] = {
            0x0f, 0x1f, 0x84, 0, 0, 0, 0, 0,
            0x0f, 0x1f, 0x84, 0, 0, 0, 0, 0,
            0x0f, 0x1f, 0x84, 0, 0, 0, 0, 0,
        };
        static const uint64_t kAreaStores[3] = {
            UINT64_C(0x0098284e), UINT64_C(0x00982881), UINT64_C(0x009828a5)
        };
        for (size_t i = 0; i < 3; ++i) {
            lod_writes += patch_va(kAreaStores[i], kThreeNops, sizeof(kThreeNops), eboot_span) ? 1u : 0u;
        }
        static const float kAreaBase[9] = {1.0f, 80.0f, 50.0f, 1.0f, 100.0f, 70.0f, 1.0f, 130.0f, 110.0f};
        float scaled[9];
        const float far_scale = (float)far_pct / 100.0f;
        for (size_t i = 0; i < 9; ++i) {
            scaled[i] = (i % 3 == 0) ? kAreaBase[i] : (kAreaBase[i] * far_scale);
        }
        lod_writes += patch_va(UINT64_C(0x01c80a70), scaled, sizeof(scaled), eboot_span) ? 1u : 0u;

        const uint32_t phys_mult = far_pct > 400 ? (uint32_t)far_pct : 400u;
        const uint32_t body_count = (UINT32_C(0x1c00) * phys_mult) / 100u;
        uint8_t b9_body[5] = {0xb9, 0, 0, 0, 0};
        memcpy(b9_body + 1, &body_count, sizeof(body_count));
        lod_writes += patch_va(UINT64_C(0x014e6705), b9_body, sizeof(b9_body), eboot_span) ? 1u : 0u;
        const uint64_t phys_heap = UINT64_C(0x0a000000) + (UINT64_C(160) << 20);
        lod_writes += patch_va(UINT64_C(0x018a9878), &phys_heap, sizeof(phys_heap), eboot_span) ? 1u : 0u;
    }
    if (obj_pct != 100) {
        const float obj_scale = (float)obj_pct / 100.0f;
        const float radii = 120.0f * obj_scale;
        const float far_sq = radii * radii;
        lod_writes += patch_va(UINT64_C(0x018c567c), &far_sq, sizeof(far_sq), eboot_span) ? 1u : 0u;
        float pad = (10.0f + 30.0f) * obj_scale - 10.0f;
        const float pad_max = 30.0f + 50.0f * (((float)far_pct / 100.0f) - 1.0f);
        if (pad < 10.0f) pad = 10.0f;
        if (pad > pad_max) pad = pad_max;
        if (pad != 30.0f) {
            lod_writes += patch_va(UINT64_C(0x018c74d4), &pad, sizeof(pad), eboot_span) ? 1u : 0u;
            lod_writes += patch_va(UINT64_C(0x018c7538), &pad, sizeof(pad), eboot_span) ? 1u : 0u;
        }
        const float reach = (10.0f + pad) / (10.0f + 30.0f);
        if (reach > 1.0f) {
            static const uint8_t kOneNop[8] = {0x0f, 0x1f, 0x84, 0, 0, 0, 0, 0};
            lod_writes += patch_va(UINT64_C(0x009828ee), kOneNop, sizeof(kOneNop), eboot_span) ? 1u : 0u;
            lod_writes += patch_va(UINT64_C(0x009828f6), kOneNop, sizeof(kOneNop), eboot_span) ? 1u : 0u;
            const float ev[2] = {40.0f * reach, 50.0f * reach};
            lod_writes += patch_va(UINT64_C(0x01c80a60), ev, sizeof(ev), eboot_span) ? 1u : 0u;
        }
    }
    if (cfg.more_items || char_pct > 100 || env_pct > 100 || far_pct > 100 || obj_pct > 100) {
        const uint32_t pool0 = UINT32_C(0x400000) * 4u;
        const uint32_t pool1 = UINT32_C(0x600000) * 4u;
        uint8_t s0[10] = {0xc7, 0x83, 0x5c, 0x0b, 0x00, 0x00, 0, 0, 0, 0};
        uint8_t p0[5] = {0xb9, 0, 0, 0, 0};
        memcpy(s0 + 6, &pool0, sizeof(pool0));
        memcpy(p0 + 1, &pool0, sizeof(pool0));
        lod_writes += patch_va(UINT64_C(0x0141d889), s0, sizeof(s0), eboot_span) ? 1u : 0u;
        lod_writes += patch_va(UINT64_C(0x0141d864), p0, sizeof(p0), eboot_span) ? 1u : 0u;
        uint8_t s1[10] = {0xc7, 0x83, 0x88, 0x0b, 0x00, 0x00, 0, 0, 0, 0};
        uint8_t p1[5] = {0xb9, 0, 0, 0, 0};
        memcpy(s1 + 6, &pool1, sizeof(pool1));
        memcpy(p1 + 1, &pool1, sizeof(pool1));
        lod_writes += patch_va(UINT64_C(0x0141d7c1), s1, sizeof(s1), eboot_span) ? 1u : 0u;
        lod_writes += patch_va(UINT64_C(0x0141d7d4), p1, sizeof(p1), eboot_span) ? 1u : 0u;
    }
    if (cfg.more_items || obj_pct > 100) {
        const uint32_t arena_sz = UINT32_C(0x40000) * 4u;
        uint8_t ca[5] = {0xb9, 0, 0, 0, 0};
        memcpy(ca + 1, &arena_sz, sizeof(arena_sz));
        lod_writes += patch_va(UINT64_C(0x0085656f), ca, sizeof(ca), eboot_span) ? 1u : 0u;
        lod_writes += patch_va(UINT64_C(0x008565c3), ca, sizeof(ca), eboot_span) ? 1u : 0u;

        const uint32_t pal_sz = UINT32_C(0x100000) * 4u;
        uint8_t pp[5] = {0xb9, 0, 0, 0, 0};
        uint8_t ps[10] = {0xc7, 0x83, 0x9c, 0x0b, 0x00, 0x00, 0, 0, 0, 0};
        memcpy(pp + 1, &pal_sz, sizeof(pal_sz));
        memcpy(ps + 6, &pal_sz, sizeof(pal_sz));
        lod_writes += patch_va(UINT64_C(0x0141d80c), pp, sizeof(pp), eboot_span) ? 1u : 0u;
        lod_writes += patch_va(UINT64_C(0x0141d827), ps, sizeof(ps), eboot_span) ? 1u : 0u;
    }

    size_t xml_lines = 0;
    if (gr2_horizon_apply_patch_by_name) {
        if (cfg.skip_intro) {
            xml_lines += gr2_horizon_apply_patch_by_name(guest_image_base, eboot_span, "Skip Intro");
        }
        static const char *const kCrowdPatches[4] = {
            NULL,
            "Performance: half pedestrian density",
            "Performance: quarter pedestrian density",
            "Performance: no ambient crowds at all",
        };
        if (cfg.crowd_density >= 1 && cfg.crowd_density <= 3) {
            xml_lines += gr2_horizon_apply_patch_by_name(guest_image_base, eboot_span,
                                                         kCrowdPatches[cfg.crowd_density]);
        }
        static const char *const kShifterPatches[17] = {
            NULL,
            "Shifter 1.0 costume -> Queen Alua",
            "Shifter 1.0 costume -> Raven 2.0",
            "Shifter 1.0 costume -> Raven 1.0",
            "Shifter 1.0 costume -> Night Gale",
            "Shifter 1.0 costume -> The Other",
            "Shifter 1.0 costume -> Elektricitie",
            "Shifter 1.0 costume -> Lisa",
            "Shifter 1.0 costume -> Lisa (later outfit)",
            "Shifter 1.0 costume -> Cecie",
            "Shifter 1.0 costume -> Kali",
            "Shifter 1.0 costume -> Yunica",
            "Shifter 1.0 costume -> Yunica (unmasked)",
            "Shifter 1.0 costume -> Permet",
            "Shifter 1.0 costume -> Permet (Jellyfish Special Forces recolor)",
            "Shifter 1.0 costume -> Durga",
            "Shifter 1.0 costume -> Tenebria",
        };
        if (cfg.shifter_costume >= 1 && cfg.shifter_costume <= 16) {
            xml_lines += gr2_horizon_apply_patch_by_name(guest_image_base, eboot_span,
                                                         kShifterPatches[cfg.shifter_costume]);
        }
        if (cfg.inf_gravity) {
            xml_lines += gr2_horizon_apply_patch_by_name(guest_image_base, eboot_span,
                                                         "Infinite Gravity Energy");
        }
        if (cfg.inf_special) {
            xml_lines += gr2_horizon_apply_patch_by_name(guest_image_base, eboot_span,
                                                         "Infinite Special Attck");
        }
        if (cfg.invincible) {
            xml_lines += gr2_horizon_apply_patch_by_name(guest_image_base, eboot_span,
                                                         "Invincible Player");
        }
        if (cfg.inf_gems) {
            xml_lines += gr2_horizon_apply_patch_by_name(guest_image_base, eboot_span,
                                                         "Infinite Precious Gems");
        }
        if (cfg.stasis_15) {
            xml_lines += gr2_horizon_apply_patch_by_name(guest_image_base, eboot_span,
                                                         "Raise Stasis Field Limit to 15");
        }
        if (cfg.unlock_costumes) {
            xml_lines += gr2_horizon_apply_patch_by_name(guest_image_base, eboot_span,
                                                         "Unlock All Costumes");
        }
        if (cfg.unlock_gestures) {
            xml_lines += gr2_horizon_apply_patch_by_name(guest_image_base, eboot_span,
                                                         "Unlock All Gestures");
        }
        if (cfg.unlock_photo) {
            xml_lines += gr2_horizon_apply_patch_by_name(guest_image_base, eboot_span,
                                                         "Unlock All Photo Items");
        }
        if (cfg.unlock_dusty) {
            xml_lines += gr2_horizon_apply_patch_by_name(guest_image_base, eboot_span,
                                                         "Unlock all Dusty Token rewards");
        }
        if (cfg.unlock_dlc) {
            xml_lines += gr2_horizon_apply_patch_by_name(guest_image_base, eboot_span,
                                                         "Unlock All DLC");
        }
    }
    log_line("[WorldExtras] lod_writes=%zu xml_lines=%zu char=%d env=%d far=%d obj=%d more=%d "
             "hud=(%d,%d,%d) smoke=%d skip_intro=%d crowd=%d shifter=%d\n",
             lod_writes, xml_lines, char_pct, env_pct, far_pct, obj_pct, cfg.more_items,
             cfg.hud_gravity, cfg.hud_health, cfg.hud_crosshair, cfg.smoke_and_dust,
             cfg.skip_intro, cfg.crowd_density, cfg.shifter_costume);
}

static inline void hook_return_void(GuestHookCpu *cpu) {
    const uint64_t sp = cpu->r[4];
    uint64_t ret = 0;
    if (valid_guest((uintptr_t)sp, sizeof(ret))) {
        memcpy(&ret, (const void *)(uintptr_t)sp, sizeof(ret));
    }
    cpu->rip = ret;
    cpu->r[4] = sp + 8;
}

static void hud_gravity_hook(GuestHookCpu *cpu, void *data, void (*function)(GuestHookCpu *)) {
    (void)data;
    if (!gr2_live_hud_gravity_enabled()) {
        hook_return_void(cpu);
        return;
    }
    function(cpu);
}

static void hud_health_hook(GuestHookCpu *cpu, void *data, void (*function)(GuestHookCpu *)) {
    (void)data;
    if (!gr2_live_hud_health_enabled()) {
        hook_return_void(cpu);
        return;
    }
    function(cpu);
}

static void hud_crosshair_hook(GuestHookCpu *cpu, void *data, void (*function)(GuestHookCpu *)) {
    (void)data;
    if (!gr2_live_hud_crosshair_enabled()) {
        hook_return_void(cpu);
        return;
    }
    function(cpu);
}

static void smoke_spawn_hook(GuestHookCpu *cpu, void *data, void (*function)(GuestHookCpu *)) {
    (void)data;
    if (!gr2_live_smoke_dust_enabled() && gr2_smoke_should_suppress) {
        const uint64_t sp = cpu->r[4];
        uint64_t caller = 0;
        if (valid_guest((uintptr_t)sp, sizeof(caller))) {
            memcpy(&caller, (const void *)(uintptr_t)sp, sizeof(caller));
        }
        const uint64_t registry_load = (uint64_t)guest_image_base + va_to_rva(UINT64_C(0xd68136));
        if (caller != registry_load && gr2_smoke_should_suppress((uint32_t)cpu->r[2])) {
            cpu->r[2] = UINT32_C(0x811c9dc5);
        }
    }
    function(cpu);
}

static void photo_camera_hook(GuestHookCpu *cpu, void *data, void (*function)(GuestHookCpu *)) {
    (void)data;
    if (gr2_photo_ui_on_camera_frame) {
        gr2_photo_ui_on_camera_frame(cpu->r[7]);
    }
    function(cpu);
}

bool gr2_confirm_is_cross(void) {
    return atomic_load_explicit(&g_confirm_cross, memory_order_acquire);
}

void gr2_set_confirm_cross(bool cross) {
    atomic_store_explicit(&g_confirm_cross, cross, memory_order_release);
    apply_confirm_button_patch(cross);
#ifdef __SWITCH__
    FILE *f = fopen("sdmc:/switch/gr2port/confirm-button.txt", "w");
    if (f) {
        fputs(cross ? "cross\n" : "circle\n", f);
        fclose(f);
    }
#endif
}

unsigned gr2_get_fps_cap(void) {
    return atomic_load_explicit(&g_fps_cap, memory_order_acquire);
}

void gr2_set_fps_cap(unsigned cap) {
    if (cap > 240u) cap = 240u;
    atomic_store_explicit(&g_fps_cap, cap, memory_order_release);
}

void gr2_cycle_fps_cap(void) {
    const unsigned cur = atomic_load_explicit(&g_fps_cap, memory_order_acquire);
    const unsigned next = (cur == 30u) ? 40u
                        : (cur == 40u) ? 60u
                        : (cur == 60u) ? 90u
                        : (cur == 90u) ? 120u
                        : (cur == 120u) ? 0u
                        : 30u;
    atomic_store_explicit(&g_fps_cap, next, memory_order_release);
    log_line("[FPSCap] cycled %u -> %u\n", cur, next);
}

static void init_fps_patch_mode(size_t eboot_span) {
    const char *patch_name = "60fps v6.0 test (READ NOTES)";
    unsigned default_cap = 60;
#ifdef __SWITCH__
    FILE *f = fopen("sdmc:/switch/gr2port/fps-patch.txt", "r");
    if (f) {
        char buf[32] = {0};
        if (fgets(buf, sizeof(buf), f)) {
            if (strncmp(buf, "30", 2) == 0 || strncmp(buf, "off", 3) == 0 ||
                strncmp(buf, "OFF", 3) == 0) {
                patch_name = "30 fps Crash fix (GNF readiness check)";
                default_cap = 30;
            } else if (strncmp(buf, "40", 2) == 0) {
                patch_name = "40fps v6.0 test (READ NOTES)";
                default_cap = 40;
            }
        }
        fclose(f);
    }
#endif
    atomic_store_explicit(&g_fps_cap, default_cap, memory_order_release);
    size_t applied = 0;
    if (gr2_horizon_apply_patch_by_name) {
        applied = gr2_horizon_apply_patch_by_name((uintptr_t)guest_image_base, eboot_span, patch_name);
    }
    log_line("[FpsPatch] applied '%s' (%zu lines, default fps_cap=%u)\n",
             patch_name, applied, default_cap);
}

static int start(const char *path, const char *app0_root) {
    FILE *image = fopen(path, "rb");
    if (!image || gr2_image_layout(image, &layout) != 0) {
        if (image) {
            fclose(image);
            image = NULL;
        }
        log_line("[BootImage] %s missing or invalid; building from %s\n", path, app0_root);
        char err_buf[512] = {0};
        if (gr2_image_build_from_app0(app0_root, path, err_buf, sizeof(err_buf)) != 0) {
            log_line("[BootImage] failed to build %s: %s\n", path, err_buf);
#ifdef __SWITCH__
            fsdevCommitDevice("sdmc");
#endif
            return 1;
        }
#ifdef __SWITCH__
        fsdevCommitDevice("sdmc");
#endif
        log_line("[BootImage] generated %s (%s)\n", path, err_buf);
        image = fopen(path, "rb");
        if (!image || gr2_image_layout(image, &layout) != 0) {
            log_line("[BootImage] generated %s failed layout verification\n", path);
            if (image) fclose(image);
            return 1;
        }
    }
    gr2_mutex_set_pointer_check(valid_guest);
    gr2_sema_configure(valid_guest);
    gr2_event_configure(valid_guest);
    gr2_rwlock_configure(valid_guest);
    gr2_workers_configure(valid_guest, is_worker_entry, run_worker);
    gr2_stdio_configure(valid_guest, guest_stdio_line);
    gr2_thread_attr_set_pointer_check(valid_guest);
    gr2_app_content_configure(valid_guest, platform_module_load);
    gr2_system_configure(valid_guest, splash_hidden);
    gr2_offline_user_configure(valid_guest);
    gr2_fiber_configure(valid_guest);
    gr2_rtc_configure(valid_guest);
    gr2_savedata_configure(valid_guest);
    gr2_avplayer_configure(valid_guest, avplayer_log_sink);
    gr2_image_codec_configure(valid_guest);
    if (gr2_font_configure)
        gr2_font_configure(valid_guest);
#ifdef GR2_HAVE_PAD
    gr2PadConfigure(pad_guest_range, pad_event);
#endif
#ifdef GR2_HAVE_APP0
    gr2_file_set_pointer_check(valid_guest);
#endif
    arena = aligned_alloc(0x4000, layout.mapped_size);
    guest_stack = aligned_alloc(16, STACK_SIZE);
    if (!arena || !guest_stack ||
        gr2_image_load(image, &layout, arena, layout.mapped_size, imports, NULL) != 0) {
        log_line("Could not allocate/load %llu bytes or apply relocations\n",
                (unsigned long long)layout.mapped_size);
        fclose(image);
        return 1;
    }
    fclose(image);
    gr2_thread_attr_set_current(current_thread(), guest_stack, STACK_SIZE);
    guest_image_base = (uintptr_t)arena;
    init_fps_patch_mode((size_t)layout.images[0].span);
    init_confirm_button_mode();
#ifdef __SWITCH__
    init_video_heap_patch();
#endif
    init_world_and_extras_patches((size_t)layout.images[0].span);
    log_line("Mapped %u images (%llu bytes), applied %u relocations; %zu trap bindings, %u unresolved objects\n",
            GR2_IMAGE_COUNT, (unsigned long long)layout.mapped_size, layout.relocations,
            pending_count, layout.unresolved);
    for (size_t i = 0; i < GR2_IMAGE_COUNT; ++i) {
        const Gr2Image *m = &layout.images[i];
        size_t csize = (size_t)m->code_size;
        if (i == 0 && csize < 0x1664000u && m->span > csize) {
            csize = m->span < 0x1664000u ? (size_t)m->span : 0x1664000u;
        }
        guest_cpu_add_guest_code((uintptr_t)(arena + m->offset + m->code_offset), csize);
    }
    if (pending_count)
        guest_cpu_add_guest_code((uintptr_t)import_code, pending_count * 16);
    guest_cpu_set_trap_handler(stop_on_missing_import);
    if (init_tls() != 0 || gr2_load_main_aot(guest_image_base) != 0) {
        log_line("Could not initialize PS4 TLS or register main AOT code\n");
        return 1;
    }
    for (size_t i = 1; i < GR2_IMAGE_COUNT; ++i) {
        const Gr2Image *m = &layout.images[i];
        gr2_load_module_aot(m->name, guest_image_base + m->offset);
    }
#ifdef GR2_INTERPRET_STARTUP_CALLBACK
    const uint32_t callback_probes[] = {
        0x33560, 0x33585, 0x3358d, 0x335c0, 0x335cd, 0x335cf, 0x335f4, 0x33602,
        0x33610, 0x3364c, 0x33701,
    };
    for (size_t i = 0; i < sizeof(callback_probes) / sizeof(callback_probes[0]); ++i) {
        const uint32_t offset = callback_probes[i];
        guest_cpu_set_probe(guest_image_base + offset, trace_callback_instruction, offset);
    }
#endif

    uintptr_t init_env, atexit;
    memcpy(&init_env, arena + 0x1705e78, sizeof(init_env));
    memcpy(&atexit, arena + 0x1705e80, sizeof(atexit));
    const Gr2Image *libc = &layout.images[1];
    uintptr_t libc_base = guest_image_base + libc->offset;
    if (!within(init_env, 1, libc_base, libc->code_size) || !within(atexit, 1, libc_base, libc->code_size)) {
        log_line("CUSA04943 1.11 libc startup relocation mismatch\n");
        return 1;
    }
    int init_hook = guest_cpu_recomp_hook_entry(init_env, inspect_entry, "libc::_init_env", 0);
    int atexit_hook = guest_cpu_recomp_hook_entry(atexit, inspect_entry, "libc::atexit", 0);
    int main_hook = guest_cpu_recomp_hook_entry(guest_image_base + 0x445c50, inspect_entry,
                                               "eboot game main 0x445c50", 0);
    log_line("Registered %zu AOT functions, startup observation %d/%d/%d\n",
            guest_cpu_recomp_functions(), init_hook, atexit_hook, main_hook);
    if (gr2_photo_ui_set_base) {
        gr2_photo_ui_set_base(guest_image_base);
    }
    const int hud_grav_hook = guest_cpu_recomp_hook_entry(
        guest_image_base + va_to_rva(UINT64_C(0x16f92f0)), hud_gravity_hook, NULL, 0);
    const int hud_spec_hook = guest_cpu_recomp_hook_entry(
        guest_image_base + va_to_rva(UINT64_C(0x16fe470)), hud_gravity_hook, NULL, 0);
    const int hud_hlth_hook = guest_cpu_recomp_hook_entry(
        guest_image_base + va_to_rva(UINT64_C(0x16fb4f0)), hud_health_hook, NULL, 0);
    const int hud_xhair_hook = guest_cpu_recomp_hook_entry(
        guest_image_base + va_to_rva(UINT64_C(0x1741a80)), hud_crosshair_hook, NULL, 0);
    const int smoke_hook = guest_cpu_recomp_hook_entry(
        guest_image_base + va_to_rva(UINT64_C(0x14a6990)), smoke_spawn_hook, NULL, 0);
    const int photo_hook = guest_cpu_recomp_hook_entry(
        guest_image_base + va_to_rva(UINT64_C(0x11aa4a0)), photo_camera_hook, NULL, 0);
    log_line("[WorldHooks] grav=%d spec=%d health=%d xhair=%d smoke=%d photo=%d\n",
             hud_grav_hook, hud_spec_hook, hud_hlth_hook, hud_xhair_hook, smoke_hook, photo_hook);
#ifdef GR2_TRACE_SERVICES
    const int descriptor_hook = guest_cpu_recomp_hook_entry(guest_image_base + 0xe250,
        trace_startup_call, &startup_descriptor, 0);
    const int allocate_hook = guest_cpu_recomp_hook_entry(libc_base + 0x292e0,
        trace_startup_call, &startup_allocate, 0);
    const int usable_size_hook = guest_cpu_recomp_hook_entry(libc_base + 0x293b0,
        trace_startup_call, &startup_usable_size, 0);
    log_line("Original startup descriptor and allocation checks %d/%d/%d\n",
             descriptor_hook, allocate_hook, usable_size_hook);
    unsigned callback_hooks = 0;
    for (size_t i = 0; i < sizeof(startup_callbacks) / sizeof(*startup_callbacks); i++) {
        callback_hooks += guest_cpu_recomp_hook_entry(guest_image_base + startup_callbacks[i].entry,
            trace_startup_call, &startup_callbacks[i].call, 0) > 0;
    }
    log_line("Original subsystem callback checks=%u\n", callback_hooks);
#endif
#ifdef GR2_HAVE_RENDERER
    const int gpu_writes = gr2_install_gpu_writes(guest_image_base, frame_readable, checked_gpu_write,
                                                  read_gpu_clock, NULL);
    if (gpu_writes != 0) {
        log_line("Original GPU label writer hook registration failed (%d)\n", gpu_writes);
        return 1;
    }
#elif defined(GR2_FULL_AOT)
    int frame_hooks = gr2_install_frame_hooks(guest_image_base, frame_readable, NULL, frame_event, NULL);
    log_line("Original renderer AOT frame hook registration result=%d\n", frame_hooks);
#endif
    struct {
        int argc;
        uint32_t pad;
        const char *argv[33];
        uintptr_t entry;
    } *params = (void *)guest_stack;
    memset(params, 0, sizeof(*params));
    char *argv0 = (char *)(params + 1);
    memcpy(argv0, "/app0/eboot.bin", sizeof("/app0/eboot.bin"));
    params->argc = 1;
    params->argv[0] = argv0;
    params->entry = guest_image_base + layout.images[0].entry;
    log_line("Prepared actual CUSA04943 entry %#llx with its real libc and relocated GOT\n",
            (unsigned long long)layout.images[0].entry);
    fflush(report);
    boot_monotonic = monotonic_us();
    boot_counter = read_tsc();
    guest_checkpoint_set = true;
    if (setjmp(checkpoint) == 0) {
        started_modules[1] = true;
        log_line("Calling true libc.prx DT_INIT at RVA %#llx\n", (unsigned long long)libc->entry);
        uint64_t init_args[3] = {0, 0, 0};
        uint64_t init_result = guest_cpu_call_on_stack(libc_base + libc->entry, 3, init_args,
                                                       guest_stack, STACK_SIZE);
        log_line("libc.prx DT_INIT returned %#llx, registered heap callbacks=%d\n",
                 (unsigned long long)init_result, heap_callbacks != NULL);
        log_line("Entering original eboot after libc preload\n");
        const int result = gr2_start_guest(params->entry, params, guest_exit, guest_stack, STACK_SIZE);
        guest_checkpoint_set = false;
        return result;
    }
    guest_checkpoint_set = false;
    return 0;
}

#ifdef __SWITCH__
extern int gr2UsbMain(void) __attribute__((weak));

static size_t wifi_read_live_log(char *dst, size_t cap) {
    if (!dst || !cap)
        return 0;
    pthread_mutex_lock(&live_lock);
    const size_t n = live_combined_length < cap ? live_combined_length : cap;
    if (n)
        memcpy(dst, live_combined, n);
    pthread_mutex_unlock(&live_lock);
    return n;
}

static size_t wifi_format_info(char *dst, size_t cap) {
    if (!dst || !cap)
        return 0;
    const unsigned slots = atomic_load_explicit(&flight_slot_count, memory_order_acquire);
    const uint64_t flips = atomic_load_explicit(&total_video_flips, memory_order_relaxed);
    const unsigned cores = atomic_load_explicit(&g_allowed_core_count, memory_order_acquire);
    const uint64_t core_mask = atomic_load_explicit(&g_allowed_core_mask, memory_order_acquire);
    const unsigned fps_cap = atomic_load_explicit(&g_fps_cap, memory_order_acquire);
    const uintptr_t lbase = native_load_base();
    const uint64_t np_stubs = gr2_offline_np_stub_calls ? gr2_offline_np_stub_calls() : 0u;
    const int n = snprintf(dst, cap,
                           "status=%s\n"
                           "cores=%u core_mask=0x%llx video_flips=%llu flight_threads=%u fps_cap=%u np_stubs=%llu\n"
                           "native_base=%#llx guest_image_base=%#llx aot_funcs=%zu\n",
                           gr2_wifi_debug_status(), cores, (unsigned long long)core_mask,
                           (unsigned long long)flips, slots, fps_cap, (unsigned long long)np_stubs,
                           (unsigned long long)lbase, (unsigned long long)guest_image_base,
                           guest_cpu_recomp_functions());
    size_t pos = n > 0 ? ((size_t)n < cap ? (size_t)n : cap - 1) : 0;
    if (gr2_avplayer_format_status && pos + 1u < cap) {
        pos += gr2_avplayer_format_status(dst + pos, cap - pos);
    }
    if (gr2_app0_format_io_stats && pos + 1u < cap) {
        pos += gr2_app0_format_io_stats(dst + pos, cap - pos);
    }
    if (gr2_horizon_format_perf && pos + 1u < cap) {
        pos += gr2_horizon_format_perf(dst + pos, cap - pos);
    }
    return pos;
}

static unsigned wifi_thread_count(void) {
    const unsigned n = atomic_load_explicit(&flight_slot_count, memory_order_acquire);
    return n < 64u ? n : 64u;
}

static bool wifi_thread_info(unsigned idx, Gr2WifiThreadInfo *out) {
    if (!out || idx >= wifi_thread_count())
        return false;
    memset(out, 0, sizeof(*out));
    memcpy(out->name, flight_slots[idx].name, sizeof(out->name));
    out->name[sizeof(out->name) - 1] = '\0';
    out->calls = atomic_load_explicit(&flight_slots[idx].calls, memory_order_relaxed);
    out->last_guest = atomic_load_explicit(&flight_slots[idx].last_guest, memory_order_relaxed);
    out->last_caller = atomic_load_explicit(&flight_slots[idx].last_caller, memory_order_relaxed);
    out->last_host = atomic_load_explicit(&flight_slots[idx].last_host, memory_order_relaxed);
    return true;
}

static size_t wifi_format_threads(char *dst, size_t cap) {
    if (!dst || !cap)
        return 0;
    const unsigned limit = wifi_thread_count();
    size_t pos = 0;
    const int hdr = snprintf(dst, cap, "threads=%u guest_base=%#llx\n",
                             limit, (unsigned long long)guest_image_base);
    if (hdr > 0)
        pos = (size_t)hdr < cap ? (size_t)hdr : cap - 1;
    const uintptr_t lbase = native_load_base();
    const uint64_t now_us = monotonic_us();
    for (unsigned i = 0; i < limit && pos + 1 < cap; ++i) {
        Gr2WifiThreadInfo t;
        if (!wifi_thread_info(i, &t))
            continue;
        const uint64_t rva = (guest_image_base && t.last_guest >= guest_image_base)
                                 ? (t.last_guest - guest_image_base)
                                 : t.last_guest;
        const uint64_t caller_rva = (guest_image_base && t.last_caller >= guest_image_base)
                                        ? (t.last_caller - guest_image_base)
                                        : t.last_caller;
        const uint64_t host_off = (lbase && t.last_host >= lbase)
                                      ? (t.last_host - lbase)
                                      : t.last_host;
        const uintptr_t wk_ptr = atomic_load_explicit(&flight_slots[i].wait_kind, memory_order_acquire);
        const bool fin = atomic_load_explicit(&flight_slots[i].finished, memory_order_acquire);
        int line;
        if (wk_ptr) {
            const char *wk = (const char *)wk_ptr;
            const uint64_t wo = atomic_load_explicit(&flight_slots[i].wait_obj, memory_order_relaxed);
            const uint64_t ws = atomic_load_explicit(&flight_slots[i].wait_since_us, memory_order_relaxed);
            const uint64_t wms = (ws && now_us >= ws) ? ((now_us - ws) / 1000u) : 0u;
            if (host_off != 0 || caller_rva != 0) {
                line = snprintf(dst + pos, cap - pos,
                                "[%u] %-20s fin=%u calls=%-10llu rva=%#llx caller=%#llx host_off=%#llx wait=%s obj=%#llx ms=%llu\n",
                                i + 1u, t.name[0] ? t.name : "?", fin ? 1u : 0u,
                                (unsigned long long)t.calls,
                                (unsigned long long)rva,
                                (unsigned long long)caller_rva,
                                (unsigned long long)host_off,
                                wk, (unsigned long long)wo, (unsigned long long)wms);
            } else {
                line = snprintf(dst + pos, cap - pos,
                                "[%u] %-20s fin=%u calls=%-10llu rva=%#llx guest=%#llx wait=%s obj=%#llx ms=%llu\n",
                                i + 1u, t.name[0] ? t.name : "?", fin ? 1u : 0u,
                                (unsigned long long)t.calls,
                                (unsigned long long)rva,
                                (unsigned long long)t.last_guest,
                                wk, (unsigned long long)wo, (unsigned long long)wms);
            }
        } else {
            if (host_off != 0 || caller_rva != 0) {
                line = snprintf(dst + pos, cap - pos,
                                "[%u] %-20s fin=%u calls=%-10llu rva=%#llx caller=%#llx host_off=%#llx\n",
                                i + 1u, t.name[0] ? t.name : "?", fin ? 1u : 0u,
                                (unsigned long long)t.calls,
                                (unsigned long long)rva,
                                (unsigned long long)caller_rva,
                                (unsigned long long)host_off);
            } else {
                line = snprintf(dst + pos, cap - pos,
                                "[%u] %-20s fin=%u calls=%-10llu rva=%#llx guest=%#llx\n",
                                i + 1u, t.name[0] ? t.name : "?", fin ? 1u : 0u,
                                (unsigned long long)t.calls,
                                (unsigned long long)rva,
                                (unsigned long long)t.last_guest);
            }
        }
        if (line <= 0)
            break;
        pos += ((size_t)line < cap - pos) ? (size_t)line : (cap - pos - 1);
    }
    return pos;
}

static size_t wifi_sample_threads(char *dst, size_t cap) {
    if (!dst || !cap)
        return 0;
    const int prev = __atomic_exchange_n(&gr2_flight_active, 1, __ATOMIC_ACQ_REL);
#ifdef __SWITCH__
    svcSleepThread(150000000ULL);
#else
    usleep(150000);
#endif
    if (!prev) {
        __atomic_store_n(&gr2_flight_active, 0, __ATOMIC_RELEASE);
    }
    return wifi_format_threads(dst, cap);
}

static bool wifi_read_guest_mem(uint64_t addr, void *dst, size_t len) {
    if (!dst || !len || !readable_guest((uintptr_t)addr, len))
        return false;
    memcpy(dst, (const void *)(uintptr_t)addr, len);
    return true;
}

static bool wifi_write_guest_mem(uint64_t addr, const void *src, size_t len) {
    if (!src || !len || !valid_guest((uintptr_t)addr, len))
        return false;
    memcpy((void *)(uintptr_t)addr, src, len);
    return true;
}

static uint64_t wifi_image_base(void) {
    return guest_image_base;
}

static unsigned wifi_get_fps_cap(void) {
    return atomic_load_explicit(&g_fps_cap, memory_order_acquire);
}

static void wifi_set_fps_cap(unsigned fps) {
    atomic_store_explicit(&g_fps_cap, fps, memory_order_release);
}

static size_t wifi_get_upscaler(char *dst, size_t cap) {
#ifdef GR2_HAVE_RENDERER
    return gr2_renderer_get_upscaler(dst, cap);
#else
    return (dst && cap) ? (size_t)snprintf(dst, cap, "upscaler unavailable (headless)\n") : 0;
#endif
}

static bool wifi_set_upscaler(const char *mode, const char *quality) {
#ifdef GR2_HAVE_RENDERER
    return gr2_renderer_set_upscaler(mode, quality);
#else
    (void)mode;
    (void)quality;
    return false;
#endif
}

static bool wifi_capture_screenshot(Gr2WifiScreenshotResult *out, uint32_t timeout_ms) {
#if GR2_BUILD_DEV && defined(GR2_HAVE_RENDERER)
    _Static_assert(sizeof(Gr2WifiScreenshotResult) == sizeof(Gr2ScreenshotResult),
                   "Gr2WifiScreenshotResult and Gr2ScreenshotResult size mismatch");
    return gr2_renderer_capture_screenshot((Gr2ScreenshotResult *)out, timeout_ms);
#else
    (void)timeout_ms;
    if (out) {
        memset(out, 0, sizeof(*out));
        snprintf(out->error_code, sizeof(out->error_code), "unsupported");
        snprintf(out->error_msg, sizeof(out->error_msg), "screenshot unavailable in this build");
    }
    return false;
#endif
}

static void wifi_free_screenshot(Gr2WifiScreenshotResult *res) {
#if GR2_BUILD_DEV && defined(GR2_HAVE_RENDERER)
    gr2_renderer_free_screenshot((Gr2ScreenshotResult *)res);
#else
    (void)res;
#endif
}

static void wifi_request_return(void) {
    log_line("WiFi requested graceful shutdown and return to launcher\n");
    request_graceful_return();
}

static const Gr2WifiDebugHooks g_wifi_hooks = {
    .read_live_log = wifi_read_live_log,
    .format_info = wifi_format_info,
    .format_threads = wifi_format_threads,
    .thread_count = wifi_thread_count,
    .thread_info = wifi_thread_info,
    .read_guest_mem = wifi_read_guest_mem,
    .write_guest_mem = wifi_write_guest_mem,
    .image_base = wifi_image_base,
    .request_return = wifi_request_return,
    .get_fps_cap = wifi_get_fps_cap,
    .set_fps_cap = wifi_set_fps_cap,
    .get_upscaler = wifi_get_upscaler,
    .set_upscaler = wifi_set_upscaler,
    .sample_threads = wifi_sample_threads,
#if GR2_BUILD_DEV
    .capture_screenshot = wifi_capture_screenshot,
    .free_screenshot = wifi_free_screenshot,
#else
    .capture_screenshot = NULL,
    .free_screenshot = NULL,
#endif
};
#endif

int main(int argc, char **argv) {
    setenv("GUEST_CPU", "interp", 1);
    setenv("GUEST_JIT", "0", 1);
    const char *flight_env = getenv("GR2_FLIGHT_TRACE");
    if (flight_env && flight_env[0] == '1')
        setenv("GUEST_RECOMP_NODIRECT", "1", 1);
#ifdef __SWITCH__
    (void)argc;
    (void)argv;
    const char *path = "sdmc:/switch/gr2port/app0/gr2-boot.bin";
    {
        struct stat st;
        if (stat("sdmc:/gr2port-switch2-runtime.log", &st) == 0 && st.st_size > 0) {
            unlink("sdmc:/gr2port-switch2-runtime-prev.log");
            rename("sdmc:/gr2port-switch2-runtime.log", "sdmc:/gr2port-switch2-runtime-prev.log");
        }
        if (stat("sdmc:/switch/gr2port/gr2port-switch2-guest-stderr.log", &st) == 0 && st.st_size > 0) {
            unlink("sdmc:/switch/gr2port/gr2port-switch2-guest-stderr-prev.log");
            rename("sdmc:/switch/gr2port/gr2port-switch2-guest-stderr.log",
                   "sdmc:/switch/gr2port/gr2port-switch2-guest-stderr-prev.log");
        }
    }
    report = freopen("sdmc:/gr2port-switch2-runtime.log", "w", stdout);
    if (!report)
        return 1;
    setvbuf(report, NULL, _IOLBF, 0);
    FILE *guest_errors = freopen("sdmc:/switch/gr2port/gr2port-switch2-guest-stderr.log", "w", stderr);
    if (guest_errors) setvbuf(guest_errors, NULL, _IONBF, 0);
    if (gr2UsbOpen)
        gr2UsbOpen("sdmc:/gr2port-switch2-runtime.log");
    gr2_mutex_set_wait_poll(allow_usb_poll_during_guest_wait, poll_usb_or_safe_exit, stop_guest_for_usb_reload);
    gr2_sema_set_wait_poll(allow_usb_poll_during_guest_wait, poll_usb_or_safe_exit, stop_guest_for_usb_reload);
    gr2_event_set_wait_poll(allow_usb_poll_during_guest_wait, poll_usb_or_safe_exit, stop_guest_for_usb_reload);
    gr2_rwlock_set_wait_poll(allow_usb_poll_during_guest_wait, poll_usb_or_safe_exit, stop_guest_for_usb_reload);
    gr2_wifi_debug_start(&g_wifi_hooks);
    if (gr2_wifi_debug_status()[0] != '\0')
        log_line("WiFi debug listener started (%s)\n", gr2_wifi_debug_status());
#ifdef GR2_HAVE_NATIVE_CRASH
    const u64 crash_session = armGetSystemTick();
    const Result crash_ready = gr2_native_crash_start(crash_session);
    log_line("Native crash recorder: session %016llx, result %#x\n",
             (unsigned long long)crash_session, crash_ready);
    if (R_SUCCEEDED(crash_ready)) {
        gr2_native_crash_set_periodic(flight_periodic_dump);
        fsdevCommitDevice("sdmc");
    }
#endif
#else
    const char *path = argc > 1 ? argv[1] : "gr2-boot.bin";
    report = stdout;
#endif
    flight_bind_thread("main");
#ifdef __SWITCH__
    set_affinity(current_thread(), 0xff);
#endif
#ifdef GR2_INTERPRET_STARTUP_CALLBACK
    setenv("GUEST_RECOMP_OFF", "0x33560", 1);
    log_line("Interpreting original startup descriptor callback at RVA 0x33560\n");
#endif
#ifdef __SWITCH__
    const char *app0_root = "sdmc:/switch/gr2port/app0";
#else
    const char *app0_root = getenv("GR2_APP0_ROOT");
    if (!app0_root)
        app0_root = "app0";
#endif
#ifdef GR2_HAVE_APP0
    gr2_app0_init(app0_root, app0_open_event);
#endif
#ifdef GR2_HAVE_DIRECT
    if (gr2_configure_gpu_addresses() != 0 || !gr2DirectInit(sce_direct_size())) {
        log_line("Could not open the GR2 PS4 direct-memory aperture or compatible GPU address pair\n");
        return 1;
    }
#endif
#ifdef GR2_HAVE_FLEX
    if (!gr2FlexInit(UINT64_C(448) << 20)) {
        log_line("Could not open the GR2 PS4 flexible-memory aperture\n");
        return 1;
    }
#endif
#ifdef GR2_HAVE_HEAP_BUDGET
    extern uint64_t gr2_heap_previous_size(void), gr2_heap_kept_size(void);
    extern uint32_t gr2_heap_resize_result(void), gr2_heap_restore(void);
    log_line("Horizon normal heap previous=%llu kept=%llu resize=%#x\n",
             (unsigned long long)gr2_heap_previous_size(),
             (unsigned long long)gr2_heap_kept_size(), gr2_heap_resize_result());
#endif
    int result = start(path, app0_root);
    if (!gr2_workers_quiescent()) {
        /* The diagnostic stopped while genuine game workers were still active.
         * Keep their memory and graphics alive until workers exit or a new NRO replaces us. */
        log_line("Startup stopped with live game workers; waiting for worker quiescence\n");
#ifdef __SWITCH__
        fflush(report);
        fflush(stderr);
        fsync(2);
        fsdevCommitDevice("sdmc");
        bool idle = false;
        bool reload_scheduled = false;
        unsigned safe_wait_ticks = 0;
        const bool return_req = atomic_load_explicit(&gr2_return_to_launcher, memory_order_acquire) != 0;
        const uint64_t sleep_ns = return_req ? UINT64_C(25000000) : UINT64_C(50000000);
        while (!idle && appletMainLoop()) {
            if (gr2UsbPollReload && gr2UsbScheduleReload && gr2UsbPollReload() &&
                R_SUCCEEDED(gr2UsbScheduleReload())) {
                reload_scheduled = true;
                break;
            }
            if (gr2_workers_shutting_down() && (safe_wait_ticks % 8u) == 0u) {
                gr2_mutex_wake_all_for_shutdown();
                gr2_sema_wake_all_for_shutdown();
                gr2_event_wake_all_for_shutdown();
                gr2_rwlock_wake_all_for_shutdown();
                wake_event_queues_for_shutdown();
            }
            if (atomic_load_explicit(&safe_exit_requested, memory_order_acquire) != 0 &&
                ++safe_wait_ticks >= (return_req ? 200u : 400u)) {
                if (return_req) {
                    if (safe_wait_ticks == 200u) {
                        char live_names[256];
                        gr2_workers_format_live(live_names, sizeof(live_names));
                        log_line("Watchdog: remaining live workers after 5s: %s\n",
                                 live_names[0] ? live_names : "(unknown)");
                    }
                    break;
                } else {
                    break;
                }
            }
            svcSleepThread((s64)sleep_ns);
            idle = gr2_workers_quiescent();
        }
        if (!idle) {
            if (!reload_scheduled && gr2UsbReturnToBridge)
                gr2UsbReturnToBridge();
            gr2_wifi_debug_stop();
            if (gr2UsbClose)
                gr2UsbClose();
            return result;
        }
        log_line("All game worker threads exited cleanly; running full teardown\n");
#else
        /* Abrupt host probe completion must precede C++ teardown on live guest workers. */
        fflush(stdout);
        fflush(stderr);
        _Exit(result);
#endif
    }
    if (static_tls)
        close_tls();
    while (event_queues)
        event_queue_delete(event_queues);
#ifdef GR2_HAVE_RENDERER
    if (video_opened)
        gr2_renderer_close();
    gr2_horizon_set_log_observer(NULL);
#endif
#ifdef GR2_HAVE_DIRECT
    gr2DirectClose();
#endif
#ifdef GR2_HAVE_APP0
    gr2_app0_close();
#endif
#ifdef GR2_HAVE_GRR_AUDIO
    gr2_audio_shutdown();
#else
    audio3d_release();
#endif
#ifdef GR2_HAVE_HEAP_BUDGET
    log_line("Horizon normal heap restore=%#x\n", gr2_heap_restore());
#endif
    log_line("GR2 six-image CPU probe exit=%d\n", result);
    fflush(report);
#ifdef __SWITCH__
#ifdef GR2_HAVE_NATIVE_CRASH
    gr2_native_crash_stop();
#endif
    gr2_wifi_debug_stop();
    if (gr2UsbClose)
        gr2UsbClose();
    if (atomic_load_explicit(&gr2_return_to_launcher, memory_order_acquire) != 0 &&
        gr2UsbReturnToBridge && R_SUCCEEDED(gr2UsbReturnToBridge())) {
        fclose(report);
        fsdevCommitDevice("sdmc");
        return 0;
    }
    fclose(report);
    if (gr2UsbMain)
        return gr2UsbMain();
#endif
    return result;
}
