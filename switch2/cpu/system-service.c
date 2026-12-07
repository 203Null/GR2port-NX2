// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "gr2_app0.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

#define PARAM_ERROR ((int32_t)UINT32_C(0x80a10003))
#define NO_EVENT ((int32_t)UINT32_C(0x80a10004))

static int (*check_guest)(uintptr_t, size_t);
static void (*on_splash_hidden)(void);
static int32_t language = 1; /* English for deterministic host checks. */

static int parse_lang_token(const char *raw) {
    char tok[32];
    size_t n = 0;
    for (size_t i = 0; raw[i] && n + 1 < sizeof(tok); ++i) {
        const unsigned char ch = (unsigned char)raw[i];
        if (ch == '#' || ch == '\r' || ch == '\n') break;
        if (isspace(ch)) {
            if (n > 0) break;
            continue;
        }
        tok[n++] = (char)(ch == '_' ? '-' : tolower(ch));
    }
    tok[n] = '\0';
    if (n == 0 || !strcmp(tok, "auto")) return -1;
    if (!strcmp(tok, "ja") || !strcmp(tok, "jp")) return 0;
    if (!strcmp(tok, "en") || !strcmp(tok, "en-us") || !strcmp(tok, "us")) return 1;
    if (!strcmp(tok, "fr") || !strcmp(tok, "fr-fr")) return 2;
    if (!strcmp(tok, "es") || !strcmp(tok, "es-es")) return 3;
    if (!strcmp(tok, "de")) return 4;
    if (!strcmp(tok, "it")) return 5;
    if (!strcmp(tok, "nl")) return 6;
    if (!strcmp(tok, "pt") || !strcmp(tok, "pt-pt")) return 7;
    if (!strcmp(tok, "ru")) return 8;
    if (!strcmp(tok, "ko") || !strcmp(tok, "kr")) return 9;
    if (!strcmp(tok, "zh-tw") || !strcmp(tok, "zhtw") || !strcmp(tok, "cht") ||
        !strcmp(tok, "zh-hk") || !strcmp(tok, "zhhk") || !strcmp(tok, "hk") ||
        !strcmp(tok, "ct") || !strcmp(tok, "tc")) return 10;
    if (!strcmp(tok, "zh-cn") || !strcmp(tok, "zhcn") || !strcmp(tok, "zh") ||
        !strcmp(tok, "chs") || !strcmp(tok, "cs") || !strcmp(tok, "sc")) return 11;
    if (!strcmp(tok, "pl")) return 16;
    if (!strcmp(tok, "pt-br") || !strcmp(tok, "bp")) return 17;
    if (!strcmp(tok, "en-gb") || !strcmp(tok, "uk")) return 18;
    if (!strcmp(tok, "es-419") || !strcmp(tok, "mx")) return 20;
    if (isdigit((unsigned char)tok[0])) {
        int val = 0;
        for (size_t i = 0; tok[i]; ++i) {
            if (!isdigit((unsigned char)tok[i])) return -1;
            val = val * 10 + (tok[i] - '0');
        }
        if (val >= 0 && val <= 20) return val;
    }
    return -1;
}

void gr2_system_configure(int (*check)(uintptr_t, size_t), void (*hide_splash)(void)) {
    check_guest = check;
    on_splash_hidden = hide_splash;
    const char *lang_source = "default";
#ifdef __SWITCH__
    if (R_SUCCEEDED(setInitialize())) {
        uint64_t code;
        SetLanguage native;
        if (R_SUCCEEDED(setGetSystemLanguage(&code)) &&
            R_SUCCEEDED(setMakeLanguage(code, &native))) {
            lang_source = "switch_os";
            switch (native) {
            case SetLanguage_JA: language = 0; break;
            case SetLanguage_FR: case SetLanguage_FRCA: language = 2; break;
            case SetLanguage_ES: language = 3; break;
            case SetLanguage_DE: language = 4; break;
            case SetLanguage_IT: language = 5; break;
            case SetLanguage_NL: language = 6; break;
            case SetLanguage_PT: language = 7; break;
            case SetLanguage_RU: language = 8; break;
            case SetLanguage_KO: language = 9; break;
            case SetLanguage_ZHTW: case SetLanguage_ZHHANT: language = 10; break;
            case SetLanguage_ZHCN: case SetLanguage_ZHHANS: language = 11; break;
            case SetLanguage_ENGB: language = 18; break;
            case SetLanguage_ES419: language = 20; break;
            default: break;
            }
        }
        setExit();
    }
    FILE *lf = fopen("sdmc:/switch/gr2port/lang.txt", "r");
    if (lf) {
        char buf[64] = {0};
        if (fgets(buf, sizeof(buf), lf)) {
            const int override_id = parse_lang_token(buf);
            if (override_id >= 0) {
                language = override_id;
                lang_source = "lang.txt";
            }
        }
        fclose(lf);
    }
#endif
    printf("[SystemService] language=%d (source=%s)\n", (int)language, lang_source);
    fflush(stdout);
}

int32_t gr2_system_language(void) {
    return language;
}

int gr2_lang_get_override(char *out_tok, size_t cap) {
    if (!out_tok || cap == 0) return -1;
    snprintf(out_tok, cap, "auto");
#ifdef __SWITCH__
    FILE *f = fopen("sdmc:/switch/gr2port/lang.txt", "r");
    if (f) {
        char buf[64] = {0};
        if (fgets(buf, sizeof(buf), f)) {
            char tok[32];
            size_t n = 0;
            for (size_t i = 0; buf[i] && n + 1 < sizeof(tok); ++i) {
                const unsigned char ch = (unsigned char)buf[i];
                if (ch == '#' || ch == '\r' || ch == '\n') break;
                if (isspace(ch)) {
                    if (n > 0) break;
                    continue;
                }
                tok[n++] = (char)(ch == '_' ? '-' : tolower(ch));
            }
            tok[n] = '\0';
            if (n > 0) {
                snprintf(out_tok, cap, "%s", tok);
            }
        }
        fclose(f);
    }
#endif
    return parse_lang_token(out_tok);
}

bool gr2_lang_set_override(const char *tok) {
    if (!tok || !tok[0]) tok = "auto";
#ifdef __SWITCH__
    FILE *f = fopen("sdmc:/switch/gr2port/lang.txt", "w");
    if (!f) return false;
    fprintf(f, "%s\n", tok);
    fclose(f);
    return true;
#else
    (void)tok;
    return false;
#endif
}

static int valid(const void *pointer, size_t bytes) {
    return check_guest && check_guest((uintptr_t)pointer, bytes);
}

static int32_t system_param(uint32_t id, int32_t *out) {
    if (!valid(out, sizeof(*out)))
        return PARAM_ERROR;
    int32_t value = 0;
    switch (id) {
    case 1: value = language; break;
    case 2: value = 1; break; /* DD/MM/YYYY */
    case 3: value = 1; break; /* 24-hour display */
    case 4:
    case 5: {
        time_t now = time(NULL);
        struct tm date;
        if (localtime_r(&now, &date)) {
            if (id == 5) {
                value = date.tm_isdst > 0;
            } else {
                char offset[16] = {0};
                if (strftime(offset, sizeof(offset), "%z", &date) == 5 &&
                    (offset[0] == '+' || offset[0] == '-')) {
                    int hh = (offset[1] - '0') * 10 + offset[2] - '0';
                    int mm = (offset[3] - '0') * 10 + offset[4] - '0';
                    value = (offset[0] == '-' ? -1 : 1) * (hh * 60 + mm);
                    if (date.tm_isdst > 0)
                        value -= 60;
                }
            }
        }
        break;
    }
    case 1000: value = 1; break; /* Cross confirms on the base EU profile. */
    default: return PARAM_ERROR;
    }
    memcpy(out, &value, sizeof(value));
    return 0;
}

static int32_t system_status(unsigned char *status) {
    if (!valid(status, 9))
        return PARAM_ERROR;
    const unsigned char running_in_foreground[9] = {0, 0, 0, 0, 0, 0, 1, 0, 0};
    memcpy(status, running_in_foreground, sizeof(running_in_foreground));
    return 0;
}

static int32_t system_event(void *event) {
    return valid(event, 4) ? NO_EVENT : PARAM_ERROR;
}

static int32_t system_hide_splash(void) {
    if (on_splash_hidden)
        on_splash_hidden();
    return 0;
}

static int32_t common_dialog_init(void) {
    static bool initialized;
    if (initialized)
        return (int32_t)UINT32_C(0x80b80002);
    initialized = true;
    return 0;
}

static bool common_dialog_used(void) {
    return false; /* No PS4 modal dialog is active in this native boot process. */
}

static bool save_data_initialized;
static bool playgo_initialized;

#define PLAYGO_ERROR_BAD_HANDLE ((int32_t)UINT32_C(0x80b20003))
#define PLAYGO_ERROR_ALREADY_INITIALIZED ((int32_t)UINT32_C(0x80b20004))
#define PLAYGO_ERROR_NOT_INITIALIZED ((int32_t)UINT32_C(0x80b20005))
#define PLAYGO_ERROR_BAD_POINTER ((int32_t)UINT32_C(0x80b20006))
#define PLAYGO_ERROR_BAD_SIZE ((int32_t)UINT32_C(0x80b20007))

#define COMMON_DIALOG_NOT_INITIALIZED ((int32_t)UINT32_C(0x80b80003))
#define COMMON_DIALOG_ALREADY_INITIALIZED ((int32_t)UINT32_C(0x80b80004))
#define COMMON_DIALOG_NOT_FINISHED ((int32_t)UINT32_C(0x80b80005))
#define COMMON_DIALOG_INVALID_STATE ((int32_t)UINT32_C(0x80b80006))
#define COMMON_DIALOG_NOT_RUNNING ((int32_t)UINT32_C(0x80b80007))
#define COMMON_DIALOG_ARG_NULL ((int32_t)UINT32_C(0x80b8000d))

enum { DialogNone = 0, DialogInitialized = 1, DialogRunning = 2, DialogFinished = 3 };

typedef struct {
    int32_t status;
} DialogState;

static DialogState playgo_dialog;
static DialogState msg_dialog;
static DialogState error_dialog;

static int32_t playgo_init(const void *params) {
    if (!valid(params, 16))
        return PLAYGO_ERROR_BAD_POINTER;
    if (playgo_initialized)
        return PLAYGO_ERROR_ALREADY_INITIALIZED;
    playgo_initialized = true;
    return 0;
}

static int32_t playgo_term(void) {
    playgo_initialized = false;
    return 0;
}

static int32_t playgo_open(int32_t *handle, const void *params) {
    (void)params;
    if (!valid(handle, sizeof(*handle)))
        return PLAYGO_ERROR_BAD_POINTER;
    if (!playgo_initialized)
        return PLAYGO_ERROR_NOT_INITIALIZED;
    const int32_t id = 1;
    memcpy(handle, &id, sizeof(id));
    return 0;
}

static int32_t playgo_close(int32_t handle) {
    return handle == 1 ? 0 : PLAYGO_ERROR_BAD_HANDLE;
}

static int32_t playgo_get_locus(int32_t handle, const uint16_t *chunk_ids, uint32_t count,
                                int8_t *out_locus) {
    if (handle != 1)
        return PLAYGO_ERROR_BAD_HANDLE;
    if (!count)
        return PLAYGO_ERROR_BAD_SIZE;
    if (!valid(chunk_ids, (size_t)count * sizeof(*chunk_ids)) || !valid(out_locus, count))
        return PLAYGO_ERROR_BAD_POINTER;
    memset(out_locus, 3, count);
    return 0;
}

static int32_t playgo_get_progress(int32_t handle, const uint16_t *chunk_ids, uint32_t count,
                                   uint64_t out_progress[2]) {
    if (handle != 1)
        return PLAYGO_ERROR_BAD_HANDLE;
    if (!count)
        return PLAYGO_ERROR_BAD_SIZE;
    if (!valid(chunk_ids, (size_t)count * sizeof(*chunk_ids)) ||
        !valid(out_progress, 2 * sizeof(*out_progress)))
        return PLAYGO_ERROR_BAD_POINTER;
    const uint64_t complete[2] = {UINT64_C(1024) * 1024, UINT64_C(1024) * 1024};
    memcpy(out_progress, complete, sizeof(complete));
    return 0;
}

static int32_t dialog_init(DialogState *d) {
    if (d->status != DialogNone)
        return COMMON_DIALOG_ALREADY_INITIALIZED;
    d->status = DialogInitialized;
    return 0;
}

static int32_t dialog_open(DialogState *d, const void *param) {
    if (!valid(param, 8))
        return COMMON_DIALOG_ARG_NULL;
    if (d->status == DialogNone)
        return COMMON_DIALOG_NOT_INITIALIZED;
    if (d->status != DialogInitialized && d->status != DialogFinished)
        return COMMON_DIALOG_INVALID_STATE;
    d->status = DialogRunning;
    return 0;
}

static int32_t dialog_update(DialogState *d) {
    if (d->status == DialogRunning)
        d->status = DialogFinished;
    return d->status;
}

static int32_t dialog_close(DialogState *d) {
    if (d->status == DialogNone)
        return COMMON_DIALOG_NOT_INITIALIZED;
    if (d->status != DialogRunning)
        return COMMON_DIALOG_NOT_RUNNING;
    d->status = DialogFinished;
    return 0;
}

static int32_t dialog_term(DialogState *d) {
    if (d->status == DialogNone)
        return COMMON_DIALOG_NOT_INITIALIZED;
    d->status = DialogNone;
    return 0;
}

static int32_t playgo_dialog_init(void) { return dialog_init(&playgo_dialog); }
static int32_t playgo_dialog_open(const void *p) { return dialog_open(&playgo_dialog, p); }
static int32_t playgo_dialog_update(void) { return dialog_update(&playgo_dialog); }
static int32_t playgo_dialog_close(void) { return dialog_close(&playgo_dialog); }
static int32_t playgo_dialog_term(void) { return dialog_term(&playgo_dialog); }

static int32_t msg_dialog_init(void) { return dialog_init(&msg_dialog); }
static int32_t msg_dialog_open(const void *p) { return dialog_open(&msg_dialog, p); }
static int32_t msg_dialog_update(void) { return dialog_update(&msg_dialog); }
static int32_t msg_dialog_status(void) { return msg_dialog.status; }
static int32_t msg_dialog_close(void) { return dialog_close(&msg_dialog); }
static int32_t msg_dialog_term(void) { return dialog_term(&msg_dialog); }

static int32_t msg_dialog_result(void *result) {
    if (!valid(result, 48))
        return COMMON_DIALOG_ARG_NULL;
    if (msg_dialog.status == DialogNone)
        return COMMON_DIALOG_NOT_INITIALIZED;
    if (msg_dialog.status != DialogFinished)
        return COMMON_DIALOG_NOT_FINISHED;
    unsigned char out[48] = {0};
    const int32_t fields[3] = {1, 0, 1};
    memcpy(out, fields, sizeof(fields));
    memcpy(result, out, sizeof(out));
    return 0;
}

static int32_t error_dialog_init(void) { return dialog_init(&error_dialog); }
static int32_t error_dialog_open(const void *p) { return dialog_open(&error_dialog, p); }
static int32_t error_dialog_update(void) { return dialog_update(&error_dialog); }
static int32_t error_dialog_status(void) { return error_dialog.status; }
static int32_t error_dialog_term(void) { return dialog_term(&error_dialog); }

static int32_t service_ok(void) { return 0; }

extern void gr2_boot_log_msg(const char *msg) __attribute__((weak));

static void photo_logf(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (gr2_boot_log_msg) {
        gr2_boot_log_msg(buf);
    } else {
        fputs(buf, stderr);
    }
}

/* ---- Switch 2 Photo Gallery (mirrors photo_gallery.cpp & photo_content.cpp) ---- */

enum {
    PHOTO_MAX_ITEMS = 512,
    PHOTO_ROW_SIZE = 0x960,
    PHOTO_ROW_HANDLE = 0x000,
    PHOTO_ROW_TYPE = 0x00C,
    PHOTO_ROW_PATH = 0x018,
    PHOTO_ROW_TITLE = 0x424,
    PHOTO_ROW_THUMBNAIL = 0x52B,
    PHOTO_ERR_NOTACCEPT = (int32_t)UINT32_C(0x80550702),
};

typedef struct {
    char id[64];
    char comment[257];
    uint64_t handle;
} GrPhotoEntry;

static pthread_mutex_t g_photo_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_photo_inited = false;
static GrPhotoEntry g_photos[PHOTO_MAX_ITEMS];
static uint32_t g_photo_count = 0;
static uint64_t g_photo_next_handle = UINT64_C(0x4752324400000001);
static char g_photo_pending_id[64] = "";
static char g_photo_last_comment[257] = "";
static uint64_t g_photo_open_meta_id = 0;

static const char *photo_host_dir(void) {
#ifdef __SWITCH__
    return "sdmc:/switch/gr2port/photos";
#else
    return "/tmp/gr2port-photos";
#endif
}

static int ensure_photo_dir_recursive(const char *path) {
    char buf[512];
    const size_t len = strlen(path);
    if (len == 0 || len >= sizeof(buf)) return -1;
    memcpy(buf, path, len + 1);
    for (char *p = buf + 1; *p; ++p) {
        if (*p == '/' && p[-1] != ':') {
            *p = '\0';
            struct stat st;
            if (stat(buf, &st) != 0 && mkdir(buf, 0777) < 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    struct stat st;
    if (stat(buf, &st) != 0 && mkdir(buf, 0777) < 0 && errno != EEXIST) return -1;
    return 0;
}

static int cmp_photo_entry(const void *a, const void *b) {
    const GrPhotoEntry *pa = (const GrPhotoEntry *)a;
    const GrPhotoEntry *pb = (const GrPhotoEntry *)b;
    return strcmp(pa->id, pb->id);
}

static void photo_gallery_init_locked(void) {
    if (g_photo_inited) return;
    if (ensure_photo_dir_recursive(photo_host_dir()) != 0) {
        photo_logf("[Photo] mkdir '%s' failed errno=%d (%s)\n", photo_host_dir(), errno,
                   strerror(errno));
        return;
    }
    gr2_app0_set_savedata_mount("/gr2_photos", photo_host_dir());
    g_photo_inited = true;
    DIR *d = opendir(photo_host_dir());
    if (!d) return;
    const struct dirent *ent;
    while ((ent = readdir(d)) != NULL && g_photo_count < PHOTO_MAX_ITEMS) {
        const size_t nlen = strlen(ent->d_name);
        if (nlen <= 4 || nlen - 4 >= sizeof(g_photos[0].id)) continue;
        if (strcmp(ent->d_name + nlen - 4, ".jpg") != 0) continue;
        GrPhotoEntry *e = &g_photos[g_photo_count++];
        memset(e, 0, sizeof(*e));
        memcpy(e->id, ent->d_name, nlen - 4);
        e->id[nlen - 4] = '\0';
        e->handle = g_photo_next_handle++;
    }
    closedir(d);
    if (g_photo_count > 1) {
        qsort(g_photos, g_photo_count, sizeof(g_photos[0]), cmp_photo_entry);
    }
}

bool gr2_photo_gallery_save(const uint8_t *jpeg, size_t size) {
    if (!jpeg || !size) return false;
    pthread_mutex_lock(&g_photo_lock);
    photo_gallery_init_locked();
    g_photo_pending_id[0] = '\0';
    time_t now = time(NULL);
    struct tm local;
    memset(&local, 0, sizeof(local));
    localtime_r(&now, &local);
    char stamp[24];
    strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &local);
    char chosen[64] = "";
    char full[512] = "";
    for (unsigned n = 1; n < 1000u; ++n) {
        snprintf(chosen, sizeof(chosen), "%s_%03u", stamp, n);
        snprintf(full, sizeof(full), "%s/%s.jpg", photo_host_dir(), chosen);
        struct stat st;
        if (stat(full, &st) != 0) break;
    }
    FILE *f = fopen(full, "wb");
    bool ok = false;
    if (f) {
        ok = (fwrite(jpeg, 1, size, f) == size);
        fclose(f);
        if (!ok) unlink(full);
    }
    if (ok) {
        snprintf(g_photo_pending_id, sizeof(g_photo_pending_id), "%s", chosen);
        photo_logf("[Photo] saved %s (%zu bytes)\n", full, size);
    } else {
        photo_logf("[Photo] save FAILED %s (%zu bytes) errno=%d\n", full, size, errno);
    }
    pthread_mutex_unlock(&g_photo_lock);
    return ok;
}

void gr2_photo_gallery_drop_pending(void) {
    pthread_mutex_lock(&g_photo_lock);
    g_photo_pending_id[0] = '\0';
    pthread_mutex_unlock(&g_photo_lock);
}

static int32_t export_pending(const void *param, char *out, uint64_t out_size) {
    pthread_mutex_lock(&g_photo_lock);
    photo_gallery_init_locked();
    if (g_photo_pending_id[0] == '\0') {
        pthread_mutex_unlock(&g_photo_lock);
        photo_logf("[Photo] export_pending id= err=%d (no pending photo)\n", PHOTO_ERR_NOTACCEPT);
        return PHOTO_ERR_NOTACCEPT;
    }
    char id[64];
    snprintf(id, sizeof(id), "%s", g_photo_pending_id);
    g_photo_pending_id[0] = '\0';

    char comment[257] = "";
    if (param && valid(param, 579)) {
        const char *csrc = (const char *)param + 257; /* OrbisContentExportParam::comment */
        const size_t clen = strnlen(csrc, sizeof(comment) - 1);
        if (clen) memcpy(comment, csrc, clen);
        comment[clen] = '\0';
    }
    if (comment[0] == '\0' && g_photo_last_comment[0] != '\0') {
        snprintf(comment, sizeof(comment), "%s", g_photo_last_comment);
    } else if (comment[0] != '\0') {
        snprintf(g_photo_last_comment, sizeof(g_photo_last_comment), "%s", comment);
    }

    int existing = -1;
    for (uint32_t i = 0; i < g_photo_count; ++i) {
        if (strcmp(g_photos[i].id, id) == 0) {
            existing = (int)i;
            break;
        }
    }
    if (existing >= 0) {
        snprintf(g_photos[existing].comment, sizeof(g_photos[existing].comment), "%s", comment);
    } else if (g_photo_count < PHOTO_MAX_ITEMS) {
        GrPhotoEntry *e = &g_photos[g_photo_count++];
        memset(e, 0, sizeof(*e));
        snprintf(e->id, sizeof(e->id), "%s", id);
        snprintf(e->comment, sizeof(e->comment), "%s", comment);
        e->handle = g_photo_next_handle++;
        if (g_photo_count > 1) {
            qsort(g_photos, g_photo_count, sizeof(g_photos[0]), cmp_photo_entry);
        }
    }
    pthread_mutex_unlock(&g_photo_lock);

    if (out && out_size > 0 && valid(out, (size_t)out_size)) {
        snprintf(out, (size_t)out_size, "%s", id);
    }
    photo_logf("[Photo] export_pending id=%s count=%u err=0\n", id, g_photo_count);
    return 0;
}

static int32_t content_export_start(void) { return 0; }

static int32_t content_export_from_data(int32_t handle, const void *param, uint64_t content_len,
                                        const void *func, void *userdata, char *out,
                                        uint64_t out_size) {
    (void)handle; (void)content_len; (void)func; (void)userdata;
    return export_pending(param, out, out_size);
}

static int32_t content_export_from_data_thumb(int32_t handle, const void *param, const void *content,
                                              const char *thumb_type, const void *thumb, char *out,
                                              uint64_t out_size) {
    (void)handle; (void)content; (void)thumb_type; (void)thumb;
    return export_pending(param, out, out_size);
}

static int32_t content_search_my_app_index(int32_t *index) {
    if (index) {
        if (!valid(index, sizeof(*index)))
            return -1;
        const int32_t zero = 0;
        memcpy(index, &zero, sizeof(zero));
    }
    return 0;
}

static int32_t content_search_num(const void *cond, uint32_t ncond, uint32_t *num,
                                  uint64_t *counter) {
    (void)cond;
    (void)ncond;
    pthread_mutex_lock(&g_photo_lock);
    photo_gallery_init_locked();
    const uint32_t count = g_photo_count;
    pthread_mutex_unlock(&g_photo_lock);
    if (num && valid(num, sizeof(*num))) {
        memcpy(num, &count, sizeof(count));
    }
    if (counter && valid(counter, sizeof(*counter))) {
        const uint64_t zero = 0;
        memcpy(counter, &zero, sizeof(zero));
    }
    return 0;
}

typedef struct { uint32_t size; uint32_t _pad; uint64_t value; } PhotoCondValue;
typedef struct { uint32_t col; uint32_t cmp; uint64_t value_ptr; uint32_t join; uint32_t _pad; } PhotoCondTerm;
typedef struct { uint64_t terms_ptr; int32_t num_terms; uint32_t join; } PhotoCond;

static uint64_t photo_handle_asked_for(const void *conditions, uint32_t num_conditions) {
    if (!conditions || num_conditions != 1 || !valid(conditions, sizeof(PhotoCond)))
        return 0;
    PhotoCond c;
    memcpy(&c, conditions, sizeof(c));
    if (!c.terms_ptr || c.num_terms != 1 || !valid((const void *)(uintptr_t)c.terms_ptr, sizeof(PhotoCondTerm)))
        return 0;
    PhotoCondTerm t;
    memcpy(&t, (const void *)(uintptr_t)c.terms_ptr, sizeof(t));
    if (t.col != 1u || t.cmp != 0u || !t.value_ptr ||
        !valid((const void *)(uintptr_t)t.value_ptr, sizeof(PhotoCondValue)))
        return 0;
    PhotoCondValue v;
    memcpy(&v, (const void *)(uintptr_t)t.value_ptr, sizeof(v));
    if (v.size != sizeof(uint64_t))
        return 0;
    return v.value;
}

static int32_t content_search_search(const void *conditions, uint32_t num_conditions,
                                     const void *sort, uint32_t num_sort, uint32_t offset,
                                     uint32_t limit, uint64_t *hits, uint8_t *rows,
                                     uint64_t *update_counter) {
    (void)sort; (void)num_sort;
    if (!hits || !rows || !valid(hits, sizeof(*hits)))
        return -1;
    const uint64_t asked = photo_handle_asked_for(conditions, num_conditions);

    pthread_mutex_lock(&g_photo_lock);
    photo_gallery_init_locked();
    GrPhotoEntry matched[64];
    uint32_t n = 0;
    const uint32_t max_take = limit < 64u ? limit : 64u;
    if (asked != 0) {
        if (offset == 0 && limit != 0) {
            for (uint32_t i = 0; i < g_photo_count; ++i) {
                if (g_photos[i].handle == asked) {
                    matched[n++] = g_photos[i];
                    break;
                }
            }
        }
    } else if (offset < g_photo_count && max_take > 0) {
        for (uint32_t i = offset; i < g_photo_count && n < max_take; ++i) {
            matched[n++] = g_photos[i];
        }
    }
    pthread_mutex_unlock(&g_photo_lock);

    if (n == 0) return -1;
    if (!valid(rows, (size_t)n * PHOTO_ROW_SIZE)) return -1;

    memset(rows, 0, (size_t)n * PHOTO_ROW_SIZE);
    for (uint32_t i = 0; i < n; ++i) {
        uint8_t *row = rows + (size_t)i * PHOTO_ROW_SIZE;
        char path[0x401];
        snprintf(path, sizeof(path), "/gr2_photos/%s.jpg", matched[i].id);
        const uint32_t type = 1u;
        memcpy(row + PHOTO_ROW_HANDLE, &matched[i].handle, sizeof(uint64_t));
        memcpy(row + PHOTO_ROW_TYPE, &type, sizeof(uint32_t));
        snprintf((char *)(row + PHOTO_ROW_PATH), 0x401, "%s", path);
        snprintf((char *)(row + PHOTO_ROW_TITLE), 0x101, "%s", matched[i].id);
        snprintf((char *)(row + PHOTO_ROW_THUMBNAIL), 0x401, "%s", path);
    }
    const uint64_t h_out = n;
    memcpy(hits, &h_out, sizeof(h_out));
    if (update_counter && valid(update_counter, sizeof(*update_counter))) {
        const uint64_t zero = 0;
        memcpy(update_counter, &zero, sizeof(zero));
    }
    photo_logf("[Photo] content_search asked=%#llx hits=%u total=%u\n",
               (unsigned long long)asked, n, g_photo_count);
    return 0;
}

static int32_t content_search_open_meta(uint64_t id, uint32_t *handle) {
    pthread_mutex_lock(&g_photo_lock);
    g_photo_open_meta_id = id;
    pthread_mutex_unlock(&g_photo_lock);
    if (handle && valid(handle, sizeof(*handle))) {
        const uint32_t one = 1;
        memcpy(handle, &one, sizeof(one));
    }
    return 0;
}

typedef struct { uint32_t size; uint32_t type; uint64_t buffer; } PhotoMetaValue;

static int32_t content_search_get_meta(uint32_t handle, const char *key, PhotoMetaValue *value) {
    (void)handle;
    if (!value || !valid(value, sizeof(*value)))
        return -1;
    PhotoMetaValue mv;
    memcpy(&mv, value, sizeof(mv));
    if (!mv.buffer || mv.size == 0)
        return -1;
    const uint32_t sz = mv.size < 0x101u ? mv.size : 0x101u;
    if (!valid((void *)(uintptr_t)mv.buffer, sz))
        return -1;
    memset((void *)(uintptr_t)mv.buffer, 0, sz);
    if (key && valid(key, 8) && strcmp(key, "comment") == 0) {
        pthread_mutex_lock(&g_photo_lock);
        const char *src = g_photo_last_comment;
        for (uint32_t i = 0; i < g_photo_count; ++i) {
            if (g_photos[i].handle == g_photo_open_meta_id) {
                src = g_photos[i].comment;
                break;
            }
        }
        const size_t slen = strnlen(src, sz - 1u);
        if (slen) memcpy((void *)(uintptr_t)mv.buffer, src, slen);
        pthread_mutex_unlock(&g_photo_lock);
    }
    return 0;
}

static int32_t content_delete_by_id(uint64_t content_id) {
    pthread_mutex_lock(&g_photo_lock);
    photo_gallery_init_locked();
    for (uint32_t i = 0; i < g_photo_count; ++i) {
        if (g_photos[i].handle == content_id) {
            char full[512];
            snprintf(full, sizeof(full), "%s/%s.jpg", photo_host_dir(), g_photos[i].id);
            unlink(full);
            for (uint32_t j = i + 1; j < g_photo_count; ++j) {
                g_photos[j - 1] = g_photos[j];
            }
            --g_photo_count;
            break;
        }
    }
    pthread_mutex_unlock(&g_photo_lock);
    return 0;
}

bool gr2_save_data_initialized(void) {
    return save_data_initialized;
}

static int32_t save_data_init(void *reserved) {
    (void)reserved;
    save_data_initialized = true;
    return 0;
}

uintptr_t gr2_system_import(const char *module, const char *nid) {
    if (strcmp(module, "libSceSaveData") == 0 && strcmp(nid, "TywrFKCoLGY") == 0)
        return (uintptr_t)save_data_init;
    if (strcmp(module, "libSceCommonDialog") == 0) {
        if (strcmp(nid, "uoUpLGNkygk") == 0)
            return (uintptr_t)common_dialog_init;
        if (strcmp(nid, "BQ3tey0JmQM") == 0)
            return (uintptr_t)common_dialog_used;
    }
    if (strcmp(module, "libScePlayGo") == 0) {
        if (strcmp(nid, "ts6GlZOKRrE") == 0)
            return (uintptr_t)playgo_init;
        if (strcmp(nid, "MPe0EeBGM-E") == 0)
            return (uintptr_t)playgo_term;
        if (strcmp(nid, "M1Gma1ocrGE") == 0)
            return (uintptr_t)playgo_open;
        if (strcmp(nid, "Uco1I0dlDi8") == 0)
            return (uintptr_t)playgo_close;
        if (strcmp(nid, "uWIYLFkkwqk") == 0)
            return (uintptr_t)playgo_get_locus;
        if (strcmp(nid, "-RJWNMK3fC8") == 0)
            return (uintptr_t)playgo_get_progress;
    }
    if (strcmp(module, "libScePlayGoDialog") == 0) {
        if (strcmp(nid, "fECamTJKpsM") == 0)
            return (uintptr_t)playgo_dialog_init;
        if (strcmp(nid, "kHd72ukqbxw") == 0)
            return (uintptr_t)playgo_dialog_open;
        if (strcmp(nid, "Yb60K7BST48") == 0)
            return (uintptr_t)playgo_dialog_update;
        if (strcmp(nid, "fbigNQiZpm0") == 0)
            return (uintptr_t)playgo_dialog_close;
        if (strcmp(nid, "okgIGdr5Iz0") == 0)
            return (uintptr_t)playgo_dialog_term;
    }
    if (strcmp(module, "libSceMsgDialog") == 0) {
        if (strcmp(nid, "lDqxaY1UbEo") == 0)
            return (uintptr_t)msg_dialog_init;
        if (strcmp(nid, "b06Hh0DPEaE") == 0)
            return (uintptr_t)msg_dialog_open;
        if (strcmp(nid, "6fIC3XKt2k0") == 0)
            return (uintptr_t)msg_dialog_update;
        if (strcmp(nid, "CWVW78Qc3fI") == 0)
            return (uintptr_t)msg_dialog_status;
        if (strcmp(nid, "Lr8ovHH9l6A") == 0)
            return (uintptr_t)msg_dialog_result;
        if (strcmp(nid, "ePw-kqZmelo") == 0)
            return (uintptr_t)msg_dialog_term;
    }
    if (strcmp(module, "libSceErrorDialog") == 0) {
        if (strcmp(nid, "I88KChlynSs") == 0)
            return (uintptr_t)error_dialog_init;
        if (strcmp(nid, "M2ZF-ClLhgY") == 0)
            return (uintptr_t)error_dialog_open;
        if (strcmp(nid, "WWiGuh9XfgQ") == 0)
            return (uintptr_t)error_dialog_update;
        if (strcmp(nid, "t2FvHRXzgqk") == 0)
            return (uintptr_t)error_dialog_status;
        if (strcmp(nid, "9XAxK2PMwk8") == 0)
            return (uintptr_t)error_dialog_term;
    }
    if (strcmp(module, "libSceShareUtility") == 0) {
        if (strcmp(nid, "Jlv-lYxEnvM") == 0 || strcmp(nid, "DUWhxkyVPj4") == 0 ||
            strcmp(nid, "Lqp4EDIRXSo") == 0 || strcmp(nid, "8hZ2EEl2Tto") == 0)
            return (uintptr_t)service_ok;
    }
    if (strcmp(module, "libSceContentExport") == 0) {
        if (strcmp(nid, "FzEWeYnAFlI") == 0 || strcmp(nid, "tb3cZTCl8Ps") == 0 ||
            strcmp(nid, "+KDWny9Y-6k") == 0)
            return (uintptr_t)service_ok;
        if (strcmp(nid, "FCygF4Ec4so") == 0)
            return (uintptr_t)content_export_start;
        if (strcmp(nid, "AOWqIYsgVHs") == 0)
            return (uintptr_t)content_export_from_data;
        if (strcmp(nid, "uZTQHI50WpY") == 0)
            return (uintptr_t)content_export_from_data_thumb;
    }
    if (strcmp(module, "libSceContentSearch") == 0) {
        if (strcmp(nid, "dPj4ZtRcIWk") == 0 || strcmp(nid, "1xSZodB2geA") == 0 ||
            strcmp(nid, "-YbpaF0XS-I") == 0)
            return (uintptr_t)service_ok;
        if (strcmp(nid, "FRT4EYtZU1Y") == 0)
            return (uintptr_t)content_search_my_app_index;
        if (strcmp(nid, "o-RBPV0qr8c") == 0)
            return (uintptr_t)content_search_num;
        if (strcmp(nid, "TEW3IKxYfXc") == 0)
            return (uintptr_t)content_search_search;
        if (strcmp(nid, "bjAlYWwRTJA") == 0)
            return (uintptr_t)content_search_open_meta;
        if (strcmp(nid, "ruNe-FgCzO8") == 0)
            return (uintptr_t)content_search_get_meta;
    }
    if (strcmp(module, "libSceContentDelete") == 0) {
        if (strcmp(nid, "zoxb0wEChEM") == 0 || strcmp(nid, "5XLSih32qHA") == 0)
            return (uintptr_t)service_ok;
        if (strcmp(nid, "pXJh3aVk8Ks") == 0)
            return (uintptr_t)content_delete_by_id;
    }
    if (strcmp(module, "libSceSystemService") != 0)
        return 0;
    static const struct { const char *nid; uintptr_t address; } bindings[] = {
        {"fZo48un7LK4", (uintptr_t)system_param},
        {"rPo6tV8D9bM", (uintptr_t)system_status},
        {"656LMQSrg6U", (uintptr_t)system_event},
        {"Vo5V8KAwCmk", (uintptr_t)system_hide_splash},
    };
    for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
        if (strcmp(nid, bindings[i].nid) == 0)
            return bindings[i].address;
    return 0;
}
