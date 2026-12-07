// SPDX-License-Identifier: GPL-2.0-or-later
#include "cpu/guest_cpu.h"
#include "diag-wait.h"

#ifdef GR2_HAVE_FFMPEG
#include "gr2_movie.h"
#endif

#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

enum {
    MAX_AV_PLAYERS = 8,
    AVPLAYER_STATE_READY = 2,
    AVPLAYER_INIT_DATA_SIZE = 0x78,
    AVPLAYER_MEM_OBJ_OFFSET = 0x00,
    AVPLAYER_MEM_ALLOC_OFFSET = 0x08,
    AVPLAYER_MEM_FREE_OFFSET = 0x10,
    AVPLAYER_FILE_OBJ_OFFSET = 0x28,
    AVPLAYER_FILE_OPEN_OFFSET = 0x30,
    AVPLAYER_FILE_CLOSE_OFFSET = 0x38,
    AVPLAYER_FILE_READ_OFFSET = 0x40,
    AVPLAYER_FILE_SIZE_OFFSET = 0x48,
    AVPLAYER_EVENT_OBJ_OFFSET = 0x50,
    AVPLAYER_EVENT_CB_OFFSET = 0x58,
    AVPLAYER_STREAM_INFO_SIZE = 0x28,
    AVPLAYER_FRAME_INFO_EX_SIZE = 0x68,
    AVPLAYER_DUMMY_WIDTH = 64,
    AVPLAYER_DUMMY_HEIGHT = 64,
    AVPLAYER_DUMMY_DURATION_MS = 100,
    AVPLAYER_FRAMES_PER_MOVIE = 2,
    AVPLAYER_IO_BOUNCE_LARGE = 262144,
    AVPLAYER_IO_BOUNCE_BYTES = 65536,
    AVPLAYER_DECODE_STACK_BYTES = 0x40000,
    AVPLAYER_PRELOAD_MAX_FILE = 32u * 1024u * 1024u,
    AVPLAYER_PRELOAD_MAX_TOTAL = 64u * 1024u * 1024u,
};

typedef struct {
    bool used;
    bool active;
    bool looping;
    bool paused;
    bool eos;
    bool eos_logged;
    bool has_last_frame;
    uint32_t video_frames_delivered;
    uint32_t start_log_count;
    uint32_t set_loop_log_count;
    uint64_t mem_object;
    uint64_t mem_alloc;
    uint64_t mem_free;
    uint64_t file_object;
    uint64_t file_open;
    uint64_t file_close;
    uint64_t file_read_offset;
    uint64_t file_size;
    uint64_t event_object;
    uint64_t event_callback;
    uint64_t start_ns;
    uint64_t pause_ns;
    char source_path[256];
    uint8_t last_frame_info[AVPLAYER_FRAME_INFO_EX_SIZE];
#ifdef GR2_HAVE_FFMPEG
    struct gr2_movie *movie;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t fps_x100;
    uint64_t duration_ms;
    uint8_t *nv12_buf[3];
    size_t nv12_cap;
    uint32_t published_idx;
    uint32_t ready_idx;
    bool ready_fresh;
    int64_t ready_pts_ms;
    uint32_t decoded_frames;
    bool async_ok;
    bool thread_running;
    bool thread_stop;
    bool cond_init;
    pthread_t decode_thread;
    pthread_cond_t decode_cond;
    bool has_pending;
    struct gr2_movie_frame pending;
    uint8_t *mem_mp4;
    uint64_t mem_mp4_size;
    uint64_t guest_path_buf;
    uint64_t guest_io_buf;
    uint32_t guest_io_cap;
    uint32_t io_logged;
#endif
} AvSlot;

static pthread_mutex_t av_lock = PTHREAD_MUTEX_INITIALIZER;
static AvSlot av_slots[MAX_AV_PLAYERS];
#ifdef GR2_HAVE_FFMPEG
static size_t av_preloaded_bytes_total = 0;
#endif
static uint8_t av_dummy_nv12[AVPLAYER_DUMMY_WIDTH * AVPLAYER_DUMMY_HEIGHT * 3 / 2]
    __attribute__((aligned(256)));
static bool av_dummy_nv12_ready = false;
static int (*av_check_guest)(uintptr_t, size_t);
static void (*av_log_fn)(const char *);

static uint64_t av_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static void av_sleep_ms(uint32_t ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000u;
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    nanosleep(&ts, NULL);
}

static void av_ensure_dummy_nv12(void) {
    if (av_dummy_nv12_ready)
        return;
    const size_t y_bytes = (size_t)AVPLAYER_DUMMY_WIDTH * AVPLAYER_DUMMY_HEIGHT;
    const size_t uv_bytes = y_bytes / 2;
    memset(av_dummy_nv12, 0x10, y_bytes);
    memset(av_dummy_nv12 + y_bytes, 0x80, uv_bytes);
    av_dummy_nv12_ready = true;
}

void gr2_avplayer_configure(int (*check)(uintptr_t, size_t), void (*log_fn)(const char *)) {
    av_check_guest = check;
    av_log_fn = log_fn;
}

static bool av_valid(uintptr_t addr, size_t len) {
    return av_check_guest && addr && av_check_guest(addr, len);
}

static void av_log(const char *fmt, ...) {
    static atomic_uint av_log_lines = 0;
    const unsigned n = atomic_fetch_add_explicit(&av_log_lines, 1u, memory_order_relaxed);
    if (n > 96u)
        return;
    char buf[512];
    if (n == 96u) {
        snprintf(buf, sizeof(buf), "[AvPlayer] further verbose logs suppressed\n");
    } else {
        va_list args;
        va_start(args, fmt);
        vsnprintf(buf, sizeof(buf), fmt, args);
        va_end(args);
    }
    if (av_log_fn)
        av_log_fn(buf);
    else
        fputs(buf, stderr);
}

static void av_fill_frame_info(uint8_t *out, void *data_ptr, uint64_t ts_ms,
                               uint32_t width, uint32_t height, uint32_t pitch,
                               uint32_t fps_x100) {
    memset(out, 0, AVPLAYER_FRAME_INFO_EX_SIZE);
    const float aspect = height ? ((float)width / (float)height) : (16.0f / 9.0f);
    const uint32_t crop_left = 0u;
    const uint32_t crop_right = pitch >= width ? (pitch - width) : 0u;
    const uint32_t crop_top = 0u;
    const uint32_t crop_bottom = 0u;
    const uint8_t bits = 8u;
    memcpy(out + 0x00, &data_ptr, sizeof(data_ptr));
    memcpy(out + 0x10, &ts_ms, sizeof(ts_ms));
    memcpy(out + 0x18, &width, sizeof(width));
    memcpy(out + 0x1c, &height, sizeof(height));
    memcpy(out + 0x20, &aspect, sizeof(aspect));
    memcpy(out + 0x28, &fps_x100, sizeof(fps_x100));
    memcpy(out + 0x2c, &crop_left, sizeof(crop_left));
    memcpy(out + 0x30, &crop_right, sizeof(crop_right));
    memcpy(out + 0x34, &crop_top, sizeof(crop_top));
    memcpy(out + 0x38, &crop_bottom, sizeof(crop_bottom));
    memcpy(out + 0x3c, &pitch, sizeof(pitch));
    memcpy(out + 0x40, &bits, sizeof(bits));
    memcpy(out + 0x41, &bits, sizeof(bits));
}

#ifdef GR2_HAVE_FFMPEG
static void av_bind_off_core0(void) {
#ifdef __SWITCH__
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
#endif
}

static bool av_is_attract_movie(const char *path) {
    return path && strstr(path, "ad01_") != NULL;
}

static void av_stop_decode_thread(AvSlot *slot) {
    bool join_needed = false;
    pthread_t th;
    pthread_mutex_lock(&av_lock);
    if (slot->thread_running) {
        slot->thread_stop = true;
        if (slot->cond_init)
            pthread_cond_broadcast(&slot->decode_cond);
        th = slot->decode_thread;
        slot->thread_running = false;
        join_needed = true;
    }
    pthread_mutex_unlock(&av_lock);
    if (join_needed) {
        gr2_wait_begin("av_join", (uint64_t)(uintptr_t)slot);
        pthread_join(th, NULL);
        gr2_wait_end();
    }
}

static void av_free_guest_io_bufs(AvSlot *slot) {
    if (slot->guest_io_buf && slot->mem_free && guest_cpu_is_guest((uintptr_t)slot->mem_free)) {
        const uint64_t args[2] = {slot->mem_object, slot->guest_io_buf};
        guest_cpu_call((uintptr_t)slot->mem_free, 2, args);
        slot->guest_io_buf = 0;
        slot->guest_io_cap = 0;
    }
    if (slot->guest_path_buf && slot->mem_free && guest_cpu_is_guest((uintptr_t)slot->mem_free)) {
        const uint64_t args[2] = {slot->mem_object, slot->guest_path_buf};
        guest_cpu_call((uintptr_t)slot->mem_free, 2, args);
        slot->guest_path_buf = 0;
    }
}

/* Caller must NOT hold av_lock. */
static void av_release_movie(AvSlot *slot) {
    av_stop_decode_thread(slot);

    struct gr2_movie *movie = NULL;
    uint8_t *bufs[3] = {NULL, NULL, NULL};
    uint8_t *mem_mp4 = NULL;
    uint64_t mem_mp4_size = 0;
    bool destroy_cond = false;
    pthread_cond_t cond_copy;

    pthread_mutex_lock(&av_lock);
    movie = slot->movie;
    slot->movie = NULL;
    for (int i = 0; i < 3; ++i) {
        bufs[i] = slot->nv12_buf[i];
        slot->nv12_buf[i] = NULL;
    }
    mem_mp4 = slot->mem_mp4;
    mem_mp4_size = slot->mem_mp4_size;
    slot->mem_mp4 = NULL;
    slot->mem_mp4_size = 0;
    if (mem_mp4 && av_preloaded_bytes_total >= mem_mp4_size)
        av_preloaded_bytes_total -= (size_t)mem_mp4_size;
    slot->nv12_cap = 0;
    slot->published_idx = 0;
    slot->ready_idx = 0;
    slot->ready_fresh = false;
    slot->ready_pts_ms = 0;
    slot->decoded_frames = 0;
    slot->async_ok = false;
    slot->has_pending = false;
    slot->has_last_frame = false;
    slot->width = 0;
    slot->height = 0;
    slot->pitch = 0;
    slot->fps_x100 = 0;
    slot->duration_ms = 0;
    if (slot->cond_init) {
        cond_copy = slot->decode_cond;
        slot->cond_init = false;
        destroy_cond = true;
    }
    pthread_mutex_unlock(&av_lock);

    if (movie)
        gr2_movie_close(movie);
    for (int i = 0; i < 3; ++i)
        free(bufs[i]);
    free(mem_mp4);
    if (destroy_cond)
        pthread_cond_destroy(&cond_copy);
    av_free_guest_io_bufs(slot);
}

static int32_t av_io_open(void *opaque, const char *path) {
    AvSlot *slot = (AvSlot *)opaque;
    uint64_t path_arg = (uint64_t)(uintptr_t)path;
    if (!av_valid((uintptr_t)path, 1) && slot->guest_path_buf) {
        const size_t n = strlen(path) + 1;
        if (n <= 256) {
            memcpy((void *)(uintptr_t)slot->guest_path_buf, path, n);
            path_arg = slot->guest_path_buf;
        }
    }
    const uint64_t args[2] = {slot->file_object, path_arg};
    const int32_t rc = (int32_t)guest_cpu_call((uintptr_t)slot->file_open, 2, args);
    if (slot->io_logged++ < 4)
        av_log("[AvPlayer] io_open path=%s -> %d\n", path, rc);
    return rc;
}

static int32_t av_io_close(void *opaque) {
    AvSlot *slot = (AvSlot *)opaque;
    const uint64_t args[1] = {slot->file_object};
    return (int32_t)guest_cpu_call((uintptr_t)slot->file_close, 1, args);
}

static uint64_t av_io_size(void *opaque) {
    AvSlot *slot = (AvSlot *)opaque;
    const uint64_t args[1] = {slot->file_object};
    return guest_cpu_call((uintptr_t)slot->file_size, 1, args);
}

static int32_t av_io_read_offset(void *opaque, uint8_t *buf, uint64_t pos, uint32_t bytes) {
    AvSlot *slot = (AvSlot *)opaque;
    if (!slot->guest_io_buf || !slot->guest_io_cap)
        return -1;
    uint32_t done = 0;
    while (done < bytes) {
        const uint32_t chunk =
            (bytes - done) > slot->guest_io_cap ? slot->guest_io_cap : (bytes - done);
        const uint64_t args[4] = {slot->file_object, slot->guest_io_buf, pos + done, chunk};
        const int32_t got = (int32_t)guest_cpu_call((uintptr_t)slot->file_read_offset, 4, args);
        if (got < 0)
            return done > 0 ? (int32_t)done : got;
        if (got == 0)
            break;
        const uint32_t copy_n = (uint32_t)got > chunk ? chunk : (uint32_t)got;
        memcpy(buf + done, (const void *)(uintptr_t)slot->guest_io_buf, copy_n);
        done += copy_n;
        if ((uint32_t)got < chunk)
            break;
    }
    return (int32_t)done;
}

static int32_t mem_io_open(void *opaque, const char *path) {
    (void)opaque;
    (void)path;
    return 0;
}

static int32_t mem_io_close(void *opaque) {
    (void)opaque;
    return 0;
}

static uint64_t mem_io_size(void *opaque) {
    const AvSlot *slot = (const AvSlot *)opaque;
    return slot->mem_mp4_size;
}

static int32_t mem_io_read_offset(void *opaque, uint8_t *buf, uint64_t pos, uint32_t bytes) {
    const AvSlot *slot = (const AvSlot *)opaque;
    if (!slot->mem_mp4 || pos >= slot->mem_mp4_size)
        return 0;
    const uint64_t avail = slot->mem_mp4_size - pos;
    const uint32_t n = (uint64_t)bytes < avail ? bytes : (uint32_t)avail;
    memcpy(buf, slot->mem_mp4 + pos, n);
    return (int32_t)n;
}

static bool av_decode_next_video_stream(AvSlot *slot, struct gr2_movie_frame *out, uint64_t *new_start_ns) {
    for (;;) {
        const int kind = gr2_movie_next(slot->movie, out);
        if (kind == GR2_MOVIE_VIDEO)
            return true;
        if (kind == GR2_MOVIE_AUDIO)
            continue;
        if (kind == GR2_MOVIE_END) {
            if (slot->looping || av_is_attract_movie(slot->source_path)) {
                if (gr2_movie_rewind(slot->movie) == 0) {
                    if (new_start_ns)
                        *new_start_ns = av_now_ns();
                    for (;;) {
                        const int k2 = gr2_movie_next(slot->movie, out);
                        if (k2 == GR2_MOVIE_VIDEO)
                            return true;
                        if (k2 == GR2_MOVIE_AUDIO)
                            continue;
                        break;
                    }
                }
            }
            return false;
        }
        av_log("[AvPlayer] decode error %d on %s\n", kind, slot->source_path);
        return false;
    }
}

static void *av_decode_thread_main(void *arg) {
    AvSlot *slot = (AvSlot *)arg;
    av_bind_off_core0();

    for (;;) {
        uint64_t start_ns = 0;
        uint32_t fps_x100 = 3000u;
        uint32_t decoded_frames = 0;
        uint32_t write_idx = 0;
        uint32_t width = 0, height = 0, pitch = 0;
        uint8_t *dst_y = NULL;
        struct gr2_movie *movie = NULL;

        pthread_mutex_lock(&av_lock);
        while (!slot->thread_stop &&
               (!slot->active || slot->paused || slot->eos || slot->ready_fresh || !slot->movie)) {
            pthread_cond_wait(&slot->decode_cond, &av_lock);
        }
        if (slot->thread_stop) {
            pthread_mutex_unlock(&av_lock);
            break;
        }
        movie = slot->movie;
        start_ns = slot->start_ns;
        fps_x100 = slot->fps_x100 ? slot->fps_x100 : 3000u;
        decoded_frames = slot->decoded_frames;
        /* Since ready_fresh is false, only published_idx is in use by the main thread. */
        write_idx = (slot->published_idx + 1u) % 3u;
        width = slot->width;
        height = slot->height;
        pitch = slot->pitch;
        dst_y = slot->nv12_buf[write_idx];
        pthread_mutex_unlock(&av_lock);

        if (!movie || !dst_y)
            continue;

        struct gr2_movie_frame f;
        uint64_t loop_start_ns = 0;
        if (!av_decode_next_video_stream(slot, &f, &loop_start_ns)) {
            pthread_mutex_lock(&av_lock);
            slot->eos = true;
            pthread_mutex_unlock(&av_lock);
            continue;
        }
        if (loop_start_ns != 0) {
            pthread_mutex_lock(&av_lock);
            slot->start_ns = loop_start_ns;
            start_ns = loop_start_ns;
            slot->decoded_frames = 0;
            decoded_frames = 0;
            pthread_mutex_unlock(&av_lock);
        }

        int64_t pts_ms = f.timestamp_ms;
        if (pts_ms == INT64_MIN || pts_ms < 0) {
            pts_ms = (int64_t)decoded_frames * 100000LL / (int64_t)fps_x100;
        }

        /* Drop stale frames only if behind by > 120ms, without blocking the game thread. */
        int64_t elapsed_ms = (int64_t)((av_now_ns() - start_ns) / UINT64_C(1000000));
        if (decoded_frames > 0 && elapsed_ms > pts_ms + 120) {
            pthread_mutex_lock(&av_lock);
            slot->decoded_frames++;
            pthread_mutex_unlock(&av_lock);
            continue;
        }

        uint8_t *dst_uv = dst_y + (size_t)pitch * (size_t)height;
        const int conv = gr2_movie_nv12(movie, dst_y, (int)pitch, dst_uv, (int)pitch);
        if (conv <= 0) {
            av_log("[AvPlayer] async nv12 convert failed rc=%d on %s\n", conv, slot->source_path);
            pthread_mutex_lock(&av_lock);
            slot->eos = true;
            pthread_mutex_unlock(&av_lock);
            continue;
        }

        /* Frame is already decoded + NEON-converted in dst_y; pace before publishing ready_fresh. */
        while (decoded_frames > 0) {
            pthread_mutex_lock(&av_lock);
            const bool abort_wait = slot->thread_stop || !slot->active || slot->paused;
            const uint64_t cur_start_ns = slot->start_ns;
            pthread_mutex_unlock(&av_lock);
            if (abort_wait)
                break;
            elapsed_ms = (int64_t)((av_now_ns() - cur_start_ns) / UINT64_C(1000000));
            if (elapsed_ms + 4 >= pts_ms)
                break;
            const int64_t remain = pts_ms - elapsed_ms - 2;
            av_sleep_ms((uint32_t)(remain > 8 ? 8 : (remain > 1 ? remain : 1)));
        }

        pthread_mutex_lock(&av_lock);
        if (!slot->thread_stop && slot->active && !slot->paused) {
            slot->ready_idx = write_idx;
            slot->ready_pts_ms = pts_ms;
            slot->ready_fresh = true;
            slot->decoded_frames++;
        }
        pthread_mutex_unlock(&av_lock);
    }
    return NULL;
}

static bool av_ensure_decode_thread(AvSlot *slot) {
    bool start_needed = false;
    pthread_mutex_lock(&av_lock);
    if (slot->used && slot->movie && slot->async_ok && !slot->thread_running) {
        if (!slot->cond_init) {
            pthread_cond_init(&slot->decode_cond, NULL);
            slot->cond_init = true;
        }
        slot->thread_stop = false;
        start_needed = true;
    }
    pthread_mutex_unlock(&av_lock);
    if (!start_needed)
        return true;

    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0)
        return false;
    pthread_attr_setstacksize(&attr, AVPLAYER_DECODE_STACK_BYTES);
    pthread_t th;
    const int rc = pthread_create(&th, &attr, av_decode_thread_main, slot);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        av_log("[AvPlayer] failed to start decode thread rc=%d on %s\n", rc, slot->source_path);
        return false;
    }
    pthread_mutex_lock(&av_lock);
    slot->decode_thread = th;
    slot->thread_running = true;
    pthread_cond_broadcast(&slot->decode_cond);
    pthread_mutex_unlock(&av_lock);
    return true;
}
#endif

static void *av_init(const void *init_params) {
    uint64_t mem_obj = 0, mem_alloc = 0, mem_free = 0;
    uint64_t file_obj = 0, file_open = 0, file_close = 0, file_read = 0, file_size = 0;
    uint64_t obj = 0, cb = 0;
    if (av_valid((uintptr_t)init_params, AVPLAYER_INIT_DATA_SIZE)) {
        const uint8_t *p = (const uint8_t *)init_params;
        memcpy(&mem_obj, p + AVPLAYER_MEM_OBJ_OFFSET, sizeof(mem_obj));
        memcpy(&mem_alloc, p + AVPLAYER_MEM_ALLOC_OFFSET, sizeof(mem_alloc));
        memcpy(&mem_free, p + AVPLAYER_MEM_FREE_OFFSET, sizeof(mem_free));
        memcpy(&file_obj, p + AVPLAYER_FILE_OBJ_OFFSET, sizeof(file_obj));
        memcpy(&file_open, p + AVPLAYER_FILE_OPEN_OFFSET, sizeof(file_open));
        memcpy(&file_close, p + AVPLAYER_FILE_CLOSE_OFFSET, sizeof(file_close));
        memcpy(&file_read, p + AVPLAYER_FILE_READ_OFFSET, sizeof(file_read));
        memcpy(&file_size, p + AVPLAYER_FILE_SIZE_OFFSET, sizeof(file_size));
        memcpy(&obj, p + AVPLAYER_EVENT_OBJ_OFFSET, sizeof(obj));
        memcpy(&cb, p + AVPLAYER_EVENT_CB_OFFSET, sizeof(cb));
    }
    pthread_mutex_lock(&av_lock);
    void *handle = NULL;
    for (int i = 0; i < MAX_AV_PLAYERS; ++i) {
        if (!av_slots[i].used) {
            memset(&av_slots[i], 0, sizeof(av_slots[i]));
            av_slots[i].used = true;
            av_slots[i].mem_object = mem_obj;
            av_slots[i].mem_alloc = mem_alloc;
            av_slots[i].mem_free = mem_free;
            av_slots[i].file_object = file_obj;
            av_slots[i].file_open = file_open;
            av_slots[i].file_close = file_close;
            av_slots[i].file_read_offset = file_read;
            av_slots[i].file_size = file_size;
            av_slots[i].event_object = obj;
            av_slots[i].event_callback = cb;
            handle = (void *)(uintptr_t)(i + 1);
            break;
        }
    }
    pthread_mutex_unlock(&av_lock);
    av_log("[AvPlayer] init handle=%p obj=%#llx cb=%#llx file_open=%#llx\n",
           handle, (unsigned long long)obj, (unsigned long long)cb, (unsigned long long)file_open);
    return handle;
}

static int32_t av_post_init(void *h, const void *post) {
    (void)h; (void)post;
    return 0;
}

static int32_t av_add_source(void *h, const char *path) {
    const uintptr_t idx = (uintptr_t)h;
    if (idx < 1 || idx > MAX_AV_PLAYERS)
        return (int32_t)UINT32_C(0x806a0001);

    char path_copy[sizeof(av_slots[0].source_path)] = {0};
    if (path) {
        for (size_t k = 0; k < sizeof(path_copy) - 1; ++k) {
            if (!av_valid((uintptr_t)path + k, 1))
                break;
            char ch = 0;
            memcpy(&ch, path + k, 1);
            path_copy[k] = ch;
            if (ch == '\0')
                break;
        }
    }

    AvSlot *slot = &av_slots[idx - 1];
#ifdef GR2_HAVE_FFMPEG
    av_release_movie(slot);
#endif

    uint64_t obj = 0;
    uint64_t cb = 0;
    bool valid_slot = false;
    pthread_mutex_lock(&av_lock);
    if (slot->used) {
        valid_slot = true;
        slot->active = false;
        slot->paused = false;
        slot->eos = false;
        slot->eos_logged = false;
        slot->video_frames_delivered = 0;
        slot->start_log_count = 0;
        slot->set_loop_log_count = 0;
        slot->has_last_frame = false;
        memset(slot->last_frame_info, 0, sizeof(slot->last_frame_info));
        memcpy(slot->source_path, path_copy, sizeof(slot->source_path));
        obj = slot->event_object;
        cb = slot->event_callback;
    }
    pthread_mutex_unlock(&av_lock);

    if (!valid_slot)
        return (int32_t)UINT32_C(0x806a0001);

#ifdef GR2_HAVE_FFMPEG
    if (path_copy[0] != '\0') {
        int err = 0;
        bool async_ok = false;
        struct gr2_movie *movie = gr2_movie_open(path_copy, &err);
        if (!movie && path_copy[0] != '/') {
            char prefixed[300];
            snprintf(prefixed, sizeof(prefixed), "/app0/%s", path_copy);
            movie = gr2_movie_open(prefixed, &err);
        }
        if (movie) {
            async_ok = true;
        } else if (slot->file_open && guest_cpu_is_guest((uintptr_t)slot->file_open) &&
                   slot->file_close && guest_cpu_is_guest((uintptr_t)slot->file_close) &&
                   slot->file_read_offset && guest_cpu_is_guest((uintptr_t)slot->file_read_offset) &&
                   slot->file_size && guest_cpu_is_guest((uintptr_t)slot->file_size) &&
                   slot->mem_alloc && guest_cpu_is_guest((uintptr_t)slot->mem_alloc)) {
            const uint64_t p_args[3] = {slot->mem_object, 16u, 256u};
            slot->guest_path_buf = guest_cpu_call((uintptr_t)slot->mem_alloc, 3, p_args);
            uint32_t io_cap = AVPLAYER_IO_BOUNCE_LARGE;
            uint64_t io_args[3] = {slot->mem_object, 64u, io_cap};
            slot->guest_io_buf = guest_cpu_call((uintptr_t)slot->mem_alloc, 3, io_args);
            if (!slot->guest_io_buf) {
                io_cap = AVPLAYER_IO_BOUNCE_BYTES;
                io_args[2] = io_cap;
                slot->guest_io_buf = guest_cpu_call((uintptr_t)slot->mem_alloc, 3, io_args);
            }
            slot->guest_io_cap = slot->guest_io_buf ? io_cap : 0u;

            if (slot->guest_path_buf && slot->guest_io_buf) {
                bool preloaded = false;
                if (av_io_open(slot, path_copy) >= 0) {
                    const uint64_t fsz = av_io_size(slot);
                    pthread_mutex_lock(&av_lock);
                    const bool within_budget =
                        fsz > 0 && fsz <= AVPLAYER_PRELOAD_MAX_FILE &&
                        av_preloaded_bytes_total + (size_t)fsz <= AVPLAYER_PRELOAD_MAX_TOTAL;
                    pthread_mutex_unlock(&av_lock);
                    if (within_budget) {
                        uint8_t *ram = (uint8_t *)malloc((size_t)fsz);
                        if (ram) {
                            uint64_t off = 0;
                            bool read_ok = true;
                            gr2_wait_begin("av_load", (uint64_t)(uintptr_t)slot);
                            while (off < fsz) {
                                const uint32_t want = (fsz - off) > slot->guest_io_cap
                                                          ? slot->guest_io_cap
                                                          : (uint32_t)(fsz - off);
                                const int32_t got = av_io_read_offset(slot, ram + off, off, want);
                                if (got <= 0) {
                                    read_ok = false;
                                    break;
                                }
                                off += (uint64_t)got;
                            }
                            gr2_wait_end();
                            av_io_close(slot);
                            if (read_ok && off == fsz) {
                                slot->mem_mp4 = ram;
                                slot->mem_mp4_size = fsz;
                                pthread_mutex_lock(&av_lock);
                                av_preloaded_bytes_total += (size_t)fsz;
                                pthread_mutex_unlock(&av_lock);
                                av_free_guest_io_bufs(slot);
                                struct gr2_movie_io mem_io = {
                                    .object = slot,
                                    .open = mem_io_open,
                                    .close = mem_io_close,
                                    .read_offset = mem_io_read_offset,
                                    .size = mem_io_size,
                                };
                                movie = gr2_movie_open_io(path_copy, &mem_io, &err);
                                if (movie) {
                                    async_ok = true;
                                    preloaded = true;
                                    av_log("[AvPlayer] async preloaded %s (%llu KB in RAM)\n",
                                           path_copy, (unsigned long long)(fsz >> 10));
                                }
                            } else {
                                free(ram);
                            }
                        }
                    } else {
                        av_io_close(slot);
                    }
                }
                if (!preloaded && !movie) {
                    if (slot->mem_mp4) {
                        pthread_mutex_lock(&av_lock);
                        if (av_preloaded_bytes_total >= slot->mem_mp4_size)
                            av_preloaded_bytes_total -= (size_t)slot->mem_mp4_size;
                        pthread_mutex_unlock(&av_lock);
                        free(slot->mem_mp4);
                        slot->mem_mp4 = NULL;
                        slot->mem_mp4_size = 0;
                    }
                    struct gr2_movie_io io = {
                        .object = slot,
                        .open = av_io_open,
                        .close = av_io_close,
                        .read_offset = av_io_read_offset,
                        .size = av_io_size,
                    };
                    movie = gr2_movie_open_io(path_copy, &io, &err);
                    async_ok = false;
                }
            }
        }

        if (movie) {
            struct gr2_movie_track vtrack = {0};
            if (gr2_movie_track(movie, GR2_MOVIE_VIDEO, &vtrack) == 0 &&
                vtrack.width > 0 && vtrack.height > 0 &&
                vtrack.width <= 1920 && vtrack.height <= 1088) {
                uint64_t dur_ms = 0;
                uint32_t fps_x100 = 3000u;
                gr2_movie_info(movie, &dur_ms, &fps_x100);
                const uint32_t pitch = ((uint32_t)vtrack.width + 63u) & ~63u;
                const size_t buf_bytes = (size_t)pitch * (size_t)vtrack.height * 3u / 2u;
                const size_t alloc_bytes = (buf_bytes + 255u) & ~255u;
                uint8_t *b0 = (uint8_t *)aligned_alloc(256, alloc_bytes);
                uint8_t *b1 = (uint8_t *)aligned_alloc(256, alloc_bytes);
                uint8_t *b2 = (uint8_t *)aligned_alloc(256, alloc_bytes);
                if (b0 && b1 && b2) {
                    pthread_mutex_lock(&av_lock);
                    slot->movie = movie;
                    slot->width = (uint32_t)vtrack.width;
                    slot->height = (uint32_t)vtrack.height;
                    slot->pitch = pitch;
                    slot->fps_x100 = fps_x100;
                    slot->duration_ms = dur_ms;
                    slot->nv12_buf[0] = b0;
                    slot->nv12_buf[1] = b1;
                    slot->nv12_buf[2] = b2;
                    slot->nv12_cap = buf_bytes;
                    slot->published_idx = 0;
                    slot->ready_idx = 0;
                    slot->ready_fresh = false;
                    slot->decoded_frames = 0;
                    slot->async_ok = async_ok;
                    slot->has_pending = false;
                    pthread_mutex_unlock(&av_lock);
                    av_log("[AvPlayer] opened FFmpeg video %s (%ux%u pitch=%u dur=%llums fps=%.2f dec=%s mode=%s)\n",
                           path_copy, slot->width, slot->height, slot->pitch,
                           (unsigned long long)dur_ms, (double)fps_x100 / 100.0,
                           vtrack.decoder ? vtrack.decoder : "?",
                           async_ok ? "async" : "sync");
                } else {
                    free(b0);
                    free(b1);
                    free(b2);
                    gr2_movie_close(movie);
                    av_release_movie(slot);
                    av_log("[AvPlayer] oom allocating NV12 buffers for %s\n", path_copy);
                }
            } else {
                gr2_movie_close(movie);
                av_release_movie(slot);
                av_log("[AvPlayer] no usable video track in %s (%dx%d)\n",
                       path_copy, vtrack.width, vtrack.height);
            }
        } else {
            av_release_movie(slot);
            av_log("[AvPlayer] fallback dummy for %s (open err=%d)\n", path_copy, err);
        }
    }
#else
    av_log("[AvPlayer] add_source (no FFmpeg) handle=%p path=%s\n", h, path_copy);
#endif

    if (cb != 0 && guest_cpu_is_guest((uintptr_t)cb)) {
        const uint64_t args[4] = {obj, AVPLAYER_STATE_READY, 0u, 0u};
        guest_cpu_call((uintptr_t)cb, 4, args);
        av_log("[AvPlayer] delivered STATE_READY handle=%p obj=%#llx cb=%#llx\n",
               h, (unsigned long long)obj, (unsigned long long)cb);
    }
    return 0;
}

static int32_t av_pause(void *h) {
    const uintptr_t idx = (uintptr_t)h;
    if (idx >= 1 && idx <= MAX_AV_PLAYERS) {
        pthread_mutex_lock(&av_lock);
        AvSlot *slot = &av_slots[idx - 1];
        if (slot->used && !slot->paused) {
            slot->paused = true;
            slot->pause_ns = av_now_ns();
        }
        pthread_mutex_unlock(&av_lock);
    }
    return 0;
}

static int32_t av_resume(void *h) {
    const uintptr_t idx = (uintptr_t)h;
    if (idx >= 1 && idx <= MAX_AV_PLAYERS) {
        pthread_mutex_lock(&av_lock);
        AvSlot *slot = &av_slots[idx - 1];
        if (slot->used && slot->paused) {
            const uint64_t now = av_now_ns();
            if (now >= slot->pause_ns)
                slot->start_ns += (now - slot->pause_ns);
            slot->paused = false;
#ifdef GR2_HAVE_FFMPEG
            if (slot->cond_init)
                pthread_cond_broadcast(&slot->decode_cond);
#endif
        }
        pthread_mutex_unlock(&av_lock);
    }
    return 0;
}

static int32_t av_start(void *h) {
    const uintptr_t idx = (uintptr_t)h;
    bool looping = false;
    bool should_log = false;
    char path_copy[sizeof(av_slots[0].source_path)] = {0};
    AvSlot *slot = NULL;
    if (idx >= 1 && idx <= MAX_AV_PLAYERS) {
        slot = &av_slots[idx - 1];
        pthread_mutex_lock(&av_lock);
        if (slot->used) {
            slot->active = true;
            slot->paused = false;
            slot->eos = false;
            slot->eos_logged = false;
            slot->video_frames_delivered = 0;
            slot->start_ns = av_now_ns();
#ifdef GR2_HAVE_FFMPEG
            slot->ready_fresh = false;
            slot->decoded_frames = 0;
            if (slot->movie && slot->has_last_frame && !slot->thread_running) {
                gr2_movie_rewind(slot->movie);
            }
            if (slot->cond_init)
                pthread_cond_broadcast(&slot->decode_cond);
#endif
            looping = slot->looping;
            memcpy(path_copy, slot->source_path, sizeof(path_copy));
            if (slot->start_log_count < 4) {
                slot->start_log_count++;
                should_log = true;
            }
        }
        pthread_mutex_unlock(&av_lock);
#ifdef GR2_HAVE_FFMPEG
        if (slot->used && slot->movie && slot->async_ok) {
            if (!av_ensure_decode_thread(slot)) {
                pthread_mutex_lock(&av_lock);
                slot->async_ok = false;
                pthread_mutex_unlock(&av_lock);
            }
        }
#endif
    }
    if (should_log)
        av_log("[AvPlayer] start handle=%p looping=%u path=%s\n", h, looping ? 1u : 0u, path_copy);
    return 0;
}

static int32_t av_stop(void *h) {
    const uintptr_t idx = (uintptr_t)h;
    if (idx >= 1 && idx <= MAX_AV_PLAYERS) {
        AvSlot *slot = &av_slots[idx - 1];
        pthread_mutex_lock(&av_lock);
        if (slot->used) {
            slot->active = false;
            slot->paused = false;
#ifdef GR2_HAVE_FFMPEG
            if (slot->cond_init)
                pthread_cond_broadcast(&slot->decode_cond);
#endif
        }
        pthread_mutex_unlock(&av_lock);
#ifdef GR2_HAVE_FFMPEG
        av_stop_decode_thread(slot);
#endif
    }
    av_log("[AvPlayer] stop handle=%p\n", h);
    return 0;
}

static int32_t av_set_looping(void *h, uint8_t loop) {
    const uintptr_t idx = (uintptr_t)h;
    bool should_log = false;
    if (idx >= 1 && idx <= MAX_AV_PLAYERS) {
        pthread_mutex_lock(&av_lock);
        AvSlot *slot = &av_slots[idx - 1];
        if (slot->used) {
            slot->looping = (loop != 0);
            if (slot->set_loop_log_count < 4) {
                slot->set_loop_log_count++;
                should_log = true;
            }
        }
        pthread_mutex_unlock(&av_lock);
    }
    if (should_log)
        av_log("[AvPlayer] set_looping handle=%p loop=%u\n", h, loop ? 1u : 0u);
    return 0;
}

static int32_t av_enable_stream(void *h, uint32_t id) {
    (void)h; (void)id;
    return 0;
}

static int32_t av_close(void *h) {
    const uintptr_t idx = (uintptr_t)h;
    if (idx >= 1 && idx <= MAX_AV_PLAYERS) {
        AvSlot *slot = &av_slots[idx - 1];
#ifdef GR2_HAVE_FFMPEG
        av_release_movie(slot);
#endif
        pthread_mutex_lock(&av_lock);
        memset(slot, 0, sizeof(*slot));
        pthread_mutex_unlock(&av_lock);
    }
    av_log("[AvPlayer] close handle=%p\n", h);
    return 0;
}

static uint32_t av_stream_count(void *h) {
    const uintptr_t idx = (uintptr_t)h;
    uint32_t count = 0;
    if (idx >= 1 && idx <= MAX_AV_PLAYERS) {
        pthread_mutex_lock(&av_lock);
        if (av_slots[idx - 1].used)
            count = 1u;
        pthread_mutex_unlock(&av_lock);
    }
    return count;
}

static uint8_t av_is_active(void *h) {
    const uintptr_t idx = (uintptr_t)h;
    bool active = false;
    bool log_eos = false;
    char path_copy[sizeof(av_slots[0].source_path)] = {0};
    if (idx >= 1 && idx <= MAX_AV_PLAYERS) {
        pthread_mutex_lock(&av_lock);
        AvSlot *slot = &av_slots[idx - 1];
        if (slot->used && slot->active) {
#ifdef GR2_HAVE_FFMPEG
            if (slot->movie) {
                if (!slot->eos || slot->ready_fresh) {
                    active = true;
                } else if (!slot->eos_logged) {
                    slot->eos_logged = true;
                    log_eos = true;
                    memcpy(path_copy, slot->source_path, sizeof(path_copy));
                }
            } else
#endif
            if (slot->looping ||
                (slot->source_path[0] != '\0' && strstr(slot->source_path, "ad01_") != NULL) ||
                slot->video_frames_delivered < AVPLAYER_FRAMES_PER_MOVIE) {
                active = true;
            } else if (!slot->eos_logged) {
                slot->eos_logged = true;
                log_eos = true;
                memcpy(path_copy, slot->source_path, sizeof(path_copy));
            }
        }
        pthread_mutex_unlock(&av_lock);
    }
    if (log_eos)
        av_log("[AvPlayer] eos handle=%p path=%s\n", h, path_copy);
    return active ? 1u : 0u;
}

#ifdef GR2_HAVE_FFMPEG
static bool av_sync_decode_next_video(AvSlot *slot) {
    if (slot->has_pending)
        return true;
    uint64_t new_start = 0;
    if (av_decode_next_video_stream(slot, &slot->pending, &new_start)) {
        if (new_start != 0)
            slot->start_ns = new_start;
        slot->has_pending = true;
        return true;
    }
    slot->eos = true;
    return false;
}
#endif

static uint8_t av_get_video_ex(void *h, void *info) {
    const uintptr_t idx = (uintptr_t)h;
    if (idx < 1 || idx > MAX_AV_PLAYERS || !info)
        return 0;

    AvSlot *slot = &av_slots[idx - 1];
#ifdef GR2_HAVE_FFMPEG
    if (slot->used && slot->movie && slot->async_ok) {
        uint8_t local_info[AVPLAYER_FRAME_INFO_EX_SIZE];
        bool delivered = false;
        uint32_t frame_num = 0;
        int64_t pts_ms = 0;
        uint32_t w = 0, ht = 0, pitch = 0;

        pthread_mutex_lock(&av_lock);
        if (slot->used && slot->active && !slot->paused && slot->ready_fresh) {
            slot->published_idx = slot->ready_idx;
            slot->ready_fresh = false;
            pts_ms = slot->ready_pts_ms;
            w = slot->width;
            ht = slot->height;
            pitch = slot->pitch;
            void *ptr = slot->nv12_buf[slot->published_idx];
            av_fill_frame_info(local_info, ptr, (uint64_t)pts_ms,
                               w, ht, pitch, slot->fps_x100);
            memcpy(slot->last_frame_info, local_info, AVPLAYER_FRAME_INFO_EX_SIZE);
            slot->has_last_frame = true;
            frame_num = slot->video_frames_delivered++;
            delivered = true;
            if (slot->cond_init)
                pthread_cond_signal(&slot->decode_cond);
        }
        pthread_mutex_unlock(&av_lock);

        if (!delivered)
            return 0;

        memcpy(info, local_info, AVPLAYER_FRAME_INFO_EX_SIZE);
        if (frame_num < 3) {
            av_log("[AvPlayer] async video_frame handle=%p frame=%u ts=%lld %ux%u pitch=%u path=%s\n",
                   h, frame_num, (long long)pts_ms, w, ht, pitch, slot->source_path);
        }
        return 1u;
    }

    if (slot->used && slot->movie) {
        if (!slot->active || slot->paused || slot->eos)
            return 0;
        if (!av_sync_decode_next_video(slot))
            return 0;

        const uint64_t now_ns = av_now_ns();
        const int64_t elapsed_ms = (int64_t)((now_ns - slot->start_ns) / UINT64_C(1000000));
        int64_t pts_ms = slot->pending.timestamp_ms;
        if (pts_ms == INT64_MIN || pts_ms < 0) {
            const uint32_t fps = slot->fps_x100 ? slot->fps_x100 : 3000u;
            pts_ms = (int64_t)slot->video_frames_delivered * 100000LL / (int64_t)fps;
        }
        if (slot->video_frames_delivered > 0 && pts_ms > elapsed_ms + 8)
            return 0;

        const uint32_t next_idx = (slot->published_idx + 1u) % 3u;
        uint8_t *dst_y = slot->nv12_buf[next_idx];
        uint8_t *dst_uv = dst_y + (size_t)slot->pitch * (size_t)slot->height;
        const int conv = gr2_movie_nv12(slot->movie, dst_y, (int)slot->pitch, dst_uv, (int)slot->pitch);
        slot->has_pending = false;
        if (conv <= 0)
            return 0;

        uint8_t local_info[AVPLAYER_FRAME_INFO_EX_SIZE];
        av_fill_frame_info(local_info, dst_y, (uint64_t)pts_ms,
                           slot->width, slot->height, slot->pitch, slot->fps_x100);

        pthread_mutex_lock(&av_lock);
        slot->published_idx = next_idx;
        const uint32_t frame_num = slot->video_frames_delivered++;
        memcpy(slot->last_frame_info, local_info, AVPLAYER_FRAME_INFO_EX_SIZE);
        slot->has_last_frame = true;
        pthread_mutex_unlock(&av_lock);

        memcpy(info, local_info, AVPLAYER_FRAME_INFO_EX_SIZE);
        if (frame_num < 3) {
            av_log("[AvPlayer] sync video_frame handle=%p frame=%u ts=%lld %ux%u path=%s\n",
                   h, frame_num, (long long)pts_ms, slot->width, slot->height, slot->source_path);
        }
        return 1u;
    }
#endif

    bool deliver = false;
    uint32_t frame_idx = 0;
    char path_copy[sizeof(av_slots[0].source_path)] = {0};
    pthread_mutex_lock(&av_lock);
    const uint32_t max_frames =
        (slot->source_path[0] != '\0' && strstr(slot->source_path, "ad01_") != NULL)
            ? 1u
            : (uint32_t)AVPLAYER_FRAMES_PER_MOVIE;
    if (slot->used && slot->active && slot->video_frames_delivered < max_frames) {
        av_ensure_dummy_nv12();
        frame_idx = slot->video_frames_delivered++;
        memcpy(path_copy, slot->source_path, sizeof(path_copy));
        deliver = true;
    }
    uint8_t local_info[AVPLAYER_FRAME_INFO_EX_SIZE];
    if (deliver) {
        const uint64_t ts_ms = (frame_idx == 0) ? 33ull : (uint64_t)AVPLAYER_DUMMY_DURATION_MS;
        av_fill_frame_info(local_info, av_dummy_nv12, ts_ms,
                           AVPLAYER_DUMMY_WIDTH, AVPLAYER_DUMMY_HEIGHT, AVPLAYER_DUMMY_WIDTH, 3000u);
        memcpy(slot->last_frame_info, local_info, AVPLAYER_FRAME_INFO_EX_SIZE);
        slot->has_last_frame = true;
    }
    pthread_mutex_unlock(&av_lock);

    if (!deliver)
        return 0;

    memcpy(info, local_info, AVPLAYER_FRAME_INFO_EX_SIZE);
    av_log("[AvPlayer] dummy video_frame handle=%p frame=%u path=%s\n", h, frame_idx, path_copy);
    return 1u;
}

bool gr2_avplayer_last_video_data(void *h, void *out_info_ex) {
    const uintptr_t idx = (uintptr_t)h;
    if (idx < 1 || idx > MAX_AV_PLAYERS || !out_info_ex)
        return false;
    bool ok = false;
    pthread_mutex_lock(&av_lock);
    AvSlot *slot = &av_slots[idx - 1];
    if (slot->used && slot->has_last_frame) {
        memcpy(out_info_ex, slot->last_frame_info, AVPLAYER_FRAME_INFO_EX_SIZE);
        ok = true;
    }
    pthread_mutex_unlock(&av_lock);
    return ok;
}

size_t gr2_avplayer_format_status(char *dst, size_t cap) {
    if (!dst || !cap)
        return 0;
    if (pthread_mutex_trylock(&av_lock) != 0) {
        const int n = snprintf(dst, cap, "av_active=LOCK_BUSY\n");
        return n > 0 ? ((size_t)n < cap ? (size_t)n : cap - 1u) : 0u;
    }
    size_t pos = 0;
    unsigned used_count = 0;
    unsigned active_count = 0;
    for (int i = 0; i < MAX_AV_PLAYERS; ++i) {
        if (av_slots[i].used) {
            ++used_count;
            if (av_slots[i].active)
                ++active_count;
        }
    }
    const int hdr = snprintf(dst, cap, "av_active=%u av_used=%u\n", active_count, used_count);
    if (hdr > 0)
        pos = (size_t)hdr < cap ? (size_t)hdr : cap - 1u;
    for (int i = 0; i < MAX_AV_PLAYERS && pos + 1u < cap; ++i) {
        const AvSlot *s = &av_slots[i];
        if (!s->used)
            continue;
#ifdef GR2_HAVE_FFMPEG
        const int line = snprintf(
            dst + pos, cap - pos,
            "av[%d]: act=%u pause=%u loop=%u eos=%u thr=%u async=%u fresh=%u frames=%u (%ux%u) path=%s\n",
            i + 1, s->active ? 1u : 0u, s->paused ? 1u : 0u, s->looping ? 1u : 0u,
            s->eos ? 1u : 0u, s->thread_running ? 1u : 0u, s->async_ok ? 1u : 0u,
            s->ready_fresh ? 1u : 0u, s->video_frames_delivered, s->width, s->height,
            s->source_path);
#else
        const int line = snprintf(
            dst + pos, cap - pos,
            "av[%d]: act=%u pause=%u loop=%u eos=%u frames=%u path=%s\n",
            i + 1, s->active ? 1u : 0u, s->paused ? 1u : 0u, s->looping ? 1u : 0u,
            s->eos ? 1u : 0u, s->video_frames_delivered, s->source_path);
#endif
        if (line <= 0)
            break;
        pos += ((size_t)line < cap - pos) ? (size_t)line : (cap - pos - 1u);
    }
    pthread_mutex_unlock(&av_lock);
    return pos;
}

static int32_t av_get_stream_info(void *h, uint32_t id, void *info) {
    const uintptr_t idx = (uintptr_t)h;
    if (idx < 1 || idx > MAX_AV_PLAYERS || !info || id != 0)
        return (int32_t)UINT32_C(0x806a0001);

    bool valid = false;
    uint32_t width = AVPLAYER_DUMMY_WIDTH;
    uint32_t height = AVPLAYER_DUMMY_HEIGHT;
    uint64_t duration = AVPLAYER_DUMMY_DURATION_MS;
    pthread_mutex_lock(&av_lock);
    AvSlot *slot = &av_slots[idx - 1];
    valid = slot->used;
#ifdef GR2_HAVE_FFMPEG
    if (valid && slot->movie && slot->width > 0 && slot->height > 0) {
        width = slot->width;
        height = slot->height;
        duration = slot->duration_ms ? slot->duration_ms : 1000ull;
    }
#endif
    pthread_mutex_unlock(&av_lock);
    if (!valid)
        return (int32_t)UINT32_C(0x806a0001);

    uint8_t *out = (uint8_t *)info;
    memset(out, 0, AVPLAYER_STREAM_INFO_SIZE);
    const uint32_t stream_type = 0u;
    const float aspect = height ? ((float)width / (float)height) : (16.0f / 9.0f);
    const uint64_t start_time = 0u;
    memcpy(out + 0x00, &stream_type, sizeof(stream_type));
    memcpy(out + 0x08, &width, sizeof(width));
    memcpy(out + 0x0c, &height, sizeof(height));
    memcpy(out + 0x10, &aspect, sizeof(aspect));
    memcpy(out + 0x18, &duration, sizeof(duration));
    memcpy(out + 0x20, &start_time, sizeof(start_time));
    return 0;
}

uintptr_t gr2_avplayer_import(const char *library, const char *nid) {
    if (strcmp(library, "libSceAvPlayer") != 0)
        return 0;
    static const struct { const char *nid; uintptr_t address; } bindings[] = {
        {"aS66RI0gGgo", (uintptr_t)av_init},
        {"HD1YKVU26-M", (uintptr_t)av_post_init},
        {"KMcEa+rHsIo", (uintptr_t)av_add_source},
        {"ET4Gr-Uu07s", (uintptr_t)av_start},
        {"ZC17w3vB5Lo", (uintptr_t)av_stop},
        {"9y5v+fGN4Wk", (uintptr_t)av_pause},
        {"w5moABNwnRY", (uintptr_t)av_resume},
        {"OVths0xGfho", (uintptr_t)av_set_looping},
        {"ODJK2sn9w4A", (uintptr_t)av_enable_stream},
        {"NkJwDzKmIlw", (uintptr_t)av_close},
        {"hdTyRzCXQeQ", (uintptr_t)av_stream_count},
        {"UbQoYawOsfY", (uintptr_t)av_is_active},
        {"JdksQu8pNdQ", (uintptr_t)av_get_video_ex},
        {"d8FcbzfAdQw", (uintptr_t)av_get_stream_info},
    };
    for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
        if (strcmp(nid, bindings[i].nid) == 0)
            return bindings[i].address;
    return 0;
}
