// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "gr2_app0.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum {
    SD_ERR_PARAMETER = (int32_t)UINT32_C(0x809f0000),
    SD_ERR_NOT_INITIALIZED = (int32_t)UINT32_C(0x809f0001),
    SD_ERR_BUSY = (int32_t)UINT32_C(0x809f0002),
    SD_ERR_EXISTS = (int32_t)UINT32_C(0x809f0007),
    SD_ERR_NOT_FOUND = (int32_t)UINT32_C(0x809f0008),
    SD_ERR_MOUNT_FULL = (int32_t)UINT32_C(0x809f000c),
    DLG_ERR_INVALID = (int32_t)UINT32_C(0x80b80001),
    DLG_STATUS_NONE = 0,
    DLG_STATUS_INITIALIZED = 1,
    DLG_STATUS_RUNNING = 2,
    DLG_STATUS_FINISHED = 3,
    MAX_MOUNTS = 8,
};

typedef struct {
    char data[32];
} SdDirName;

typedef struct {
    char data[16];
} SdMountPoint;

typedef struct {
    char title[128];
    char subTitle[128];
    char detail[1024];
    uint32_t userParam;
    int32_t _pad0;
    int64_t mtime;
    uint8_t _reserved[32];
} SdParam;
_Static_assert(sizeof(SdParam) == 1328, "PS4 OrbisSaveDataParam size");

typedef struct {
    int32_t userId;
    int32_t _pad0;
    uint64_t dirName;
    uint64_t blocks;
    uint32_t mountMode;
    uint8_t _reserved[32];
    int32_t _pad1;
} SdMount2;
_Static_assert(sizeof(SdMount2) == 64, "PS4 OrbisSaveDataMount2 size");

typedef struct {
    SdMountPoint mountPoint;
    uint64_t requiredBlocks;
    uint32_t _unused;
    uint32_t mountStatus;
    uint8_t _reserved[28];
    int32_t _pad0;
} SdMountResult;
_Static_assert(sizeof(SdMountResult) == 64, "PS4 OrbisSaveDataMountResult size");

typedef struct {
    int32_t userId;
    int32_t _pad0;
    uint64_t titleId;
    uint64_t dirName;
    uint32_t key;
    uint32_t order;
    uint8_t _reserved[32];
} SdDirNameSearchCond;
_Static_assert(sizeof(SdDirNameSearchCond) == 64, "PS4 OrbisSaveDataDirNameSearchCond size");

typedef struct {
    uint64_t blocks;
    uint64_t freeBlocks;
    uint8_t _reserved[32];
} SdSearchInfo;
_Static_assert(sizeof(SdSearchInfo) == 48, "PS4 OrbisSaveDataSearchInfo size");

typedef struct {
    uint32_t hitNum;
    int32_t _pad0;
    uint64_t dirNames;
    uint32_t dirNamesNum;
    uint32_t setNum;
    uint64_t params;
    uint64_t infos;
    uint8_t _reserved[12];
    int32_t _pad1;
} SdDirNameSearchResult;
_Static_assert(sizeof(SdDirNameSearchResult) == 56, "PS4 OrbisSaveDataDirNameSearchResult size");

typedef struct {
    uint64_t size;
    uint8_t reserved[36];
    uint32_t magic;
} DlgBaseParam;
_Static_assert(sizeof(DlgBaseParam) == 48, "PS4 OrbisCommonDialogBaseParam size");

typedef struct {
    DlgBaseParam baseParam;
    int32_t size;
    int32_t mode;
    int32_t dispType;
    int32_t pad;
    uint64_t animParam;
    uint64_t items;
    uint64_t userMsgParam;
    uint64_t sysMsgParam;
    uint64_t errorCodeParam;
    uint64_t progressBarParam;
    uint64_t userData;
    uint64_t optionParam;
    uint8_t reserved[24];
} DlgParam;

typedef struct {
    uint64_t title;
    uint64_t iconBuf;
    uint64_t iconSize;
    uint8_t reserved[32];
} DlgNewItem;
_Static_assert(sizeof(DlgNewItem) == 56, "PS4 OrbisSaveDataDialogNewItem size");

typedef struct {
    int32_t userId;
    int32_t _pad0;
    uint64_t titleId;
    uint64_t dirName;
    uint32_t dirNameNum;
    uint32_t _pad1;
    uint64_t newItem;
    uint32_t focusPos;
    uint32_t _pad2;
    uint64_t focusPosDirName;
    uint32_t itemStyle;
    uint8_t reserved[32];
    uint32_t _pad3;
} DlgItems;
_Static_assert(sizeof(DlgItems) == 96, "PS4 OrbisSaveDataDialogItems size");

typedef struct {
    uint32_t buttonType;
    uint32_t msgType;
    uint64_t msg;
    uint8_t reserved[32];
} DlgUserMsgParam;
_Static_assert(sizeof(DlgUserMsgParam) == 48, "PS4 OrbisSaveDataDialogUserMessageParam size");

typedef struct {
    uint32_t msgType;
    uint32_t _pad0;
    uint64_t value;
    uint8_t reserved[32];
} DlgSysMsgParam;
_Static_assert(sizeof(DlgSysMsgParam) == 48, "PS4 OrbisSaveDataDialogSystemMessageParam size");

typedef struct {
    uint32_t errorCode;
    uint8_t reserved[32];
} DlgErrCodeParam;
_Static_assert(sizeof(DlgErrCodeParam) == 36, "PS4 OrbisSaveDataDialogErrorCodeParam size");

typedef struct {
    uint32_t barType;
    uint32_t _pad0;
    uint64_t msg;
    uint32_t sysMsgType;
    uint8_t reserved[28];
} DlgProgBarParam;
_Static_assert(sizeof(DlgProgBarParam) == 48, "PS4 OrbisSaveDataDialogProgressBarParam size");

typedef struct {
    uint32_t back;
    uint8_t reserved[32];
} DlgOptionParam;
_Static_assert(sizeof(DlgOptionParam) == 36, "PS4 OrbisSaveDataDialogOptionParam size");

typedef struct {
    int32_t mode;
    int32_t result;
    int32_t buttonId;
    int32_t pad;
    uint64_t dirName;
    uint64_t param;
    uint64_t userData;
    uint8_t reserved[32];
} DlgResult;
_Static_assert(sizeof(DlgResult) == 72, "PS4 OrbisSaveDataDialogResult size");

typedef struct {
    bool used;
    char mount[16];
    char host_dir[512];
} SdMountSlot;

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

enum {
    DLG_MODE_LIST = 1,
    DLG_MODE_USER_MSG = 2,
    DLG_MODE_SYSTEM_MSG = 3,
    DLG_MODE_ERROR_CODE = 4,
    DLG_MODE_PROGRESS_BAR = 5,
    DLG_DISP_SAVE = 1,
    DLG_DISP_LOAD = 2,
    DLG_DISP_DELETE = 3,
    DLG_BTN_NONE = 0,
    DLG_BTN_OK = 1,
    DLG_BTN_YESNO = 2,
    DLG_BTN_OKCANCEL = 3,
    DLG_MAX_ITEMS = 16,
};

static int (*check_guest)(uintptr_t, size_t);
static pthread_mutex_t sd_lock = PTHREAD_MUTEX_INITIALIZER;
static SdMountSlot sd_mounts[MAX_MOUNTS];
static int32_t dlg_status = DLG_STATUS_NONE;
static int32_t dlg_mode = 0;
static int32_t dlg_result_code = 0;
static int32_t dlg_button_id = 0;
static uint64_t dlg_user_data = 0;
static char dlg_dir_name[32];
static SdParam dlg_result_param;
static bool dlg_has_result_param = false;
static atomic_bool g_dlg_open_fast = false;
static Gr2SaveDialogSnap dlg_snap;
static SdParam dlg_item_params[DLG_MAX_ITEMS];
static bool dlg_wait_release = false;
static uint64_t dlg_prev_held = 0;
static uint64_t dlg_nav_last_ms = 0;
static bool dlg_backdrop_active = false;
static uint64_t dlg_backdrop_since_ms = 0;
static char dlg_last_heading[96];

void gr2_savedata_configure(int (*check)(uintptr_t, size_t)) {
    check_guest = check;
}

static bool valid(uintptr_t address, size_t bytes) {
    return check_guest && address && check_guest(address, bytes);
}

static const char *save_root(void) {
#ifdef __SWITCH__
    return "sdmc:/switch/gr2port/savedata";
#else
    return "/tmp/gr2port-savedata";
#endif
}

static int ensure_dir_recursive(const char *path) {
    char buf[512];
    const size_t len = strlen(path);
    if (len == 0 || len >= sizeof(buf)) return -1;
    memcpy(buf, path, len + 1);
    for (char *p = buf + 1; *p; ++p) {
        if (*p == '/' && p[-1] != ':') {
            *p = '\0';
            if (mkdir(buf, 0777) < 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(buf, 0777) < 0 && errno != EEXIST) return -1;
    return 0;
}

static bool clean_dirname(uint64_t guest_ptr, char out[32]) {
    if (!valid((uintptr_t)guest_ptr, sizeof(SdDirName))) return false;
    SdDirName raw;
    memcpy(&raw, (const void *)(uintptr_t)guest_ptr, sizeof(raw));
    size_t len = strnlen(raw.data, sizeof(raw.data));
    if (len == 0 || len >= 32) return false;
    for (size_t i = 0; i < len; ++i) {
        const char c = raw.data[i];
        if (c == '/' || c == '\\' || (unsigned char)c < 32) return false;
    }
    if (strcmp(raw.data, ".") == 0 || strcmp(raw.data, "..") == 0) return false;
    memcpy(out, raw.data, len);
    out[len] = '\0';
    return true;
}

static bool sql_match(const char *pattern, const char *str) {
    if (!pattern || !*pattern) return true;
    while (*pattern) {
        if (*pattern == '%') {
            while (*pattern == '%') ++pattern;
            if (!*pattern) return true;
            while (*str) {
                if (sql_match(pattern, str)) return true;
                ++str;
            }
            return false;
        }
        if (!*str) return false;
        if (*pattern != '_' && *pattern != *str) return false;
        ++pattern;
        ++str;
    }
    return *str == '\0';
}

static void remove_dir_contents(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    const struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char child[768];
        if (snprintf(child, sizeof(child), "%s/%s", dir, ent->d_name) < (int)sizeof(child)) {
            struct stat st;
            if (stat(child, &st) == 0 && S_ISDIR(st.st_mode))
                remove_dir_contents(child), rmdir(child);
            else
                unlink(child);
        }
    }
    closedir(d);
}

static int32_t sd_mount2(const SdMount2 *mount_ptr, SdMountResult *result_ptr) {
    if (!valid((uintptr_t)mount_ptr, sizeof(*mount_ptr)) ||
        !valid((uintptr_t)result_ptr, sizeof(*result_ptr)))
        return SD_ERR_PARAMETER;
    SdMount2 m;
    memcpy(&m, mount_ptr, sizeof(m));
    char dir_name[32];
    if (!clean_dirname(m.dirName, dir_name)) return SD_ERR_PARAMETER;
    static _Atomic bool logged_mount;
    if (!atomic_exchange_explicit(&logged_mount, true, memory_order_relaxed))
        fprintf(stderr, "[SaveData] sd_mount2 dir=%s mode=%#x\n", dir_name, m.mountMode);

    if (ensure_dir_recursive(save_root()) != 0) return SD_ERR_NOT_FOUND;
    char host_dir[512];
    if (snprintf(host_dir, sizeof(host_dir), "%s/%s", save_root(), dir_name) >= (int)sizeof(host_dir))
        return SD_ERR_PARAMETER;

    pthread_mutex_lock(&sd_lock);
    struct stat st;
    const bool exists = (stat(host_dir, &st) == 0 && S_ISDIR(st.st_mode));
    const uint32_t create = (m.mountMode & 4u) != 0;
    const uint32_t create2 = (m.mountMode & 8u) != 0;
    uint32_t mount_status = 0;
    if (create && exists) {
        pthread_mutex_unlock(&sd_lock);
        return SD_ERR_EXISTS;
    }
    if (!exists) {
        if (!create && !create2) {
            pthread_mutex_unlock(&sd_lock);
            return SD_ERR_NOT_FOUND;
        }
        if (mkdir(host_dir, 0777) < 0 && errno != EEXIST) {
            pthread_mutex_unlock(&sd_lock);
            return SD_ERR_NOT_FOUND;
        }
        mount_status = 1;
    }

    int slot_idx = -1;
    for (int i = 0; i < MAX_MOUNTS; ++i) {
        if (sd_mounts[i].used && strcmp(sd_mounts[i].host_dir, host_dir) == 0) {
            slot_idx = i;
            break;
        }
        if (!sd_mounts[i].used && slot_idx < 0) slot_idx = i;
    }
    if (slot_idx < 0) {
        pthread_mutex_unlock(&sd_lock);
        return SD_ERR_MOUNT_FULL;
    }
    sd_mounts[slot_idx].used = true;
    snprintf(sd_mounts[slot_idx].mount, sizeof(sd_mounts[slot_idx].mount), "/savedata%d", slot_idx);
    snprintf(sd_mounts[slot_idx].host_dir, sizeof(sd_mounts[slot_idx].host_dir), "%s", host_dir);
    gr2_app0_set_savedata_mount(sd_mounts[slot_idx].mount, sd_mounts[slot_idx].host_dir);

    SdMountResult res;
    memset(&res, 0, sizeof(res));
    memcpy(res.mountPoint.data, sd_mounts[slot_idx].mount, strlen(sd_mounts[slot_idx].mount));
    res.requiredBlocks = 0;
    res.mountStatus = mount_status;
    memcpy(result_ptr, &res, sizeof(res));
    pthread_mutex_unlock(&sd_lock);
    return 0;
}

static int32_t sd_transferring_mount(const void *tm, SdMountResult *res) {
    (void)tm;
    (void)res;
    return SD_ERR_NOT_FOUND;
}

static int32_t sd_umount(const SdMountPoint *mp) {
    if (!valid((uintptr_t)mp, sizeof(*mp))) return SD_ERR_PARAMETER;
    SdMountPoint copy;
    memcpy(&copy, mp, sizeof(copy));
    copy.data[sizeof(copy.data) - 1] = '\0';
    pthread_mutex_lock(&sd_lock);
    for (int i = 0; i < MAX_MOUNTS; ++i) {
        if (sd_mounts[i].used && strcmp(sd_mounts[i].mount, copy.data) == 0) {
            sd_mounts[i].used = false;
            gr2_app0_clear_savedata_mount(sd_mounts[i].mount);
            pthread_mutex_unlock(&sd_lock);
            return 0;
        }
    }
    pthread_mutex_unlock(&sd_lock);
    return SD_ERR_NOT_FOUND;
}

static int32_t sd_set_param(const SdMountPoint *mp, uint32_t param_type, const void *buf, size_t size) {
    if (!valid((uintptr_t)mp, sizeof(*mp)) || (size && !valid((uintptr_t)buf, size)))
        return SD_ERR_PARAMETER;
    SdMountPoint copy;
    memcpy(&copy, mp, sizeof(copy));
    copy.data[sizeof(copy.data) - 1] = '\0';
    pthread_mutex_lock(&sd_lock);
    const char *host_dir = NULL;
    for (int i = 0; i < MAX_MOUNTS; ++i) {
        if (sd_mounts[i].used && strcmp(sd_mounts[i].mount, copy.data) == 0) {
            host_dir = sd_mounts[i].host_dir;
            break;
        }
    }
    if (!host_dir) {
        pthread_mutex_unlock(&sd_lock);
        return SD_ERR_NOT_FOUND;
    }
    if (param_type == 0 && size >= sizeof(SdParam)) {
        char path[544];
        if (snprintf(path, sizeof(path), "%s/.gr2_param.bin", host_dir) < (int)sizeof(path)) {
            FILE *f = fopen(path, "wb");
            if (f) {
                fwrite(buf, 1, sizeof(SdParam), f);
                fclose(f);
            }
        }
    }
    pthread_mutex_unlock(&sd_lock);
    return 0;
}

typedef struct {
    uint64_t buf;
    uint64_t bufSize;
    uint64_t dataSize;
    uint8_t _reserved[32];
} SdIcon;
_Static_assert(sizeof(SdIcon) == 56, "PS4 OrbisSaveDataIcon size");

static void write_icon_file(const char *path, const void *data, size_t len) {
    if (!path || !data || len == 0 || len > 2u * 1024u * 1024u)
        return;
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(data, 1, len, f);
        fclose(f);
    }
}

static int32_t sd_save_icon(const SdMountPoint *mp, const void *icon_ptr) {
    if (!valid((uintptr_t)mp, sizeof(*mp)) || !valid((uintptr_t)icon_ptr, sizeof(SdIcon)))
        return SD_ERR_PARAMETER;
    SdMountPoint copy;
    memcpy(&copy, mp, sizeof(copy));
    copy.data[sizeof(copy.data) - 1] = '\0';
    SdIcon ic;
    memcpy(&ic, icon_ptr, sizeof(ic));
    size_t len = (ic.dataSize > 0 && ic.dataSize < ic.bufSize) ? (size_t)ic.dataSize : (size_t)ic.bufSize;
    if (len == 0 || len > 2u * 1024u * 1024u || !valid((uintptr_t)ic.buf, len))
        return SD_ERR_PARAMETER;
    void *icon_copy = malloc(len);
    if (!icon_copy)
        return SD_ERR_NOT_FOUND;
    memcpy(icon_copy, (const void *)(uintptr_t)ic.buf, len);

    pthread_mutex_lock(&sd_lock);
    const char *host_dir = NULL;
    for (int i = 0; i < MAX_MOUNTS; ++i) {
        if (sd_mounts[i].used && strcmp(sd_mounts[i].mount, copy.data) == 0) {
            host_dir = sd_mounts[i].host_dir;
            break;
        }
    }
    if (!host_dir) {
        pthread_mutex_unlock(&sd_lock);
        free(icon_copy);
        return SD_ERR_NOT_FOUND;
    }
    char path[544];
    if (snprintf(path, sizeof(path), "%s/.gr2_icon.png", host_dir) < (int)sizeof(path))
        write_icon_file(path, icon_copy, len);
    char def_path[544];
    if (snprintf(def_path, sizeof(def_path), "%s/.default_icon.png", save_root()) < (int)sizeof(def_path))
        write_icon_file(def_path, icon_copy, len);
    pthread_mutex_unlock(&sd_lock);
    free(icon_copy);
    return 0;
}

static int32_t sd_dirname_search(const SdDirNameSearchCond *cond_ptr, SdDirNameSearchResult *res_ptr) {
    static _Atomic bool logged_search;
    if (!atomic_exchange_explicit(&logged_search, true, memory_order_relaxed))
        fprintf(stderr, "[SaveData] sd_dirname_search\n");
    if (!valid((uintptr_t)cond_ptr, sizeof(*cond_ptr)) ||
        !valid((uintptr_t)res_ptr, sizeof(*res_ptr)))
        return SD_ERR_PARAMETER;
    SdDirNameSearchCond cond;
    SdDirNameSearchResult res;
    memcpy(&cond, cond_ptr, sizeof(cond));
    memcpy(&res, res_ptr, sizeof(res));

    char pattern[32] = "";
    if (cond.dirName && valid((uintptr_t)cond.dirName, sizeof(SdDirName))) {
        memcpy(pattern, (const void *)(uintptr_t)cond.dirName, 31);
        pattern[31] = '\0';
    }
    if (ensure_dir_recursive(save_root()) != 0) {
        res.hitNum = 0;
        res.setNum = 0;
        memcpy(res_ptr, &res, sizeof(res));
        return 0;
    }

    pthread_mutex_lock(&sd_lock);
    DIR *d = opendir(save_root());
    uint32_t hits = 0, written = 0;
    if (d) {
        const struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (ent->d_name[0] == '.') continue;
            if (strlen(ent->d_name) >= 32) continue;
            char full[512];
            struct stat st;
            if (snprintf(full, sizeof(full), "%s/%s", save_root(), ent->d_name) >= (int)sizeof(full) ||
                stat(full, &st) != 0 || !S_ISDIR(st.st_mode))
                continue;
            if (!sql_match(pattern, ent->d_name)) continue;
            if (written < res.dirNamesNum) {
                if (res.dirNames &&
                    valid((uintptr_t)(res.dirNames + written * sizeof(SdDirName)), sizeof(SdDirName))) {
                    SdDirName dn;
                    memset(&dn, 0, sizeof(dn));
                    memcpy(dn.data, ent->d_name, strlen(ent->d_name));
                    memcpy((void *)(uintptr_t)(res.dirNames + written * sizeof(SdDirName)), &dn, sizeof(dn));
                }
                if (res.params &&
                    valid((uintptr_t)(res.params + written * sizeof(SdParam)), sizeof(SdParam))) {
                    SdParam p;
                    memset(&p, 0, sizeof(p));
                    p.mtime = (int64_t)st.st_mtime;
                    char ppath[544];
                    if (snprintf(ppath, sizeof(ppath), "%s/.gr2_param.bin", full) < (int)sizeof(ppath)) {
                        FILE *pf = fopen(ppath, "rb");
                        if (pf) {
                            size_t got = fread(&p, 1, sizeof(p), pf);
                            (void)got;
                            fclose(pf);
                        }
                    }
                    memcpy((void *)(uintptr_t)(res.params + written * sizeof(SdParam)), &p, sizeof(p));
                }
                if (res.infos &&
                    valid((uintptr_t)(res.infos + written * sizeof(SdSearchInfo)), sizeof(SdSearchInfo))) {
                    SdSearchInfo info;
                    memset(&info, 0, sizeof(info));
                    info.blocks = 1024;
                    info.freeBlocks = 512;
                    memcpy((void *)(uintptr_t)(res.infos + written * sizeof(SdSearchInfo)), &info, sizeof(info));
                }
                ++written;
            }
            ++hits;
        }
        closedir(d);
    }
    res.hitNum = hits;
    res.setNum = written;
    memcpy(res_ptr, &res, sizeof(res));
    pthread_mutex_unlock(&sd_lock);
    return 0;
}

static int32_t sd_delete(const uint8_t *del_ptr) {
    if (!valid((uintptr_t)del_ptr, 32)) return SD_ERR_PARAMETER;
    uint64_t dir_ptr = 0;
    memcpy(&dir_ptr, del_ptr + 16, sizeof(dir_ptr));
    char dir_name[32];
    if (!clean_dirname(dir_ptr, dir_name)) return SD_ERR_PARAMETER;
    char host_dir[512];
    if (snprintf(host_dir, sizeof(host_dir), "%s/%s", save_root(), dir_name) >= (int)sizeof(host_dir))
        return SD_ERR_PARAMETER;
    pthread_mutex_lock(&sd_lock);
    struct stat st;
    if (stat(host_dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        pthread_mutex_unlock(&sd_lock);
        return SD_ERR_NOT_FOUND;
    }
    remove_dir_contents(host_dir);
    rmdir(host_dir);
    pthread_mutex_unlock(&sd_lock);
    return 0;
}

static int32_t sd_terminate(void) {
    pthread_mutex_lock(&sd_lock);
    for (int i = 0; i < MAX_MOUNTS; ++i) {
        if (sd_mounts[i].used) {
            sd_mounts[i].used = false;
            gr2_app0_clear_savedata_mount(sd_mounts[i].mount);
        }
    }
    pthread_mutex_unlock(&sd_lock);
    return 0;
}

static void copy_cstr_trunc(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    const size_t max_copy = cap - 1;
    size_t n = strnlen(src, max_copy);
    if (n) memcpy(dst, src, n);
    dst[n] = '\0';
}

static bool guest_read_cstr(uint64_t guest_ptr, char *out, size_t cap) {
    if (!out || cap == 0) return false;
    out[0] = '\0';
    if (!guest_ptr) return false;
    for (size_t i = 0; i + 1 < cap; ++i) {
        if (!valid((uintptr_t)(guest_ptr + i), 1)) {
            out[i] = '\0';
            return i > 0;
        }
        const char ch = *(const char *)(uintptr_t)(guest_ptr + i);
        out[i] = ch;
        if (ch == '\0') return true;
    }
    out[cap - 1] = '\0';
    return true;
}

static uint64_t compute_dir_size(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    uint64_t total = 0;
    const struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char child[768];
        if (snprintf(child, sizeof(child), "%s/%s", dir, ent->d_name) < (int)sizeof(child)) {
            struct stat st;
            if (stat(child, &st) == 0 && S_ISREG(st.st_mode))
                total += (uint64_t)st.st_size;
        }
    }
    closedir(d);
    return total;
}

static uint64_t dlg_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static int32_t dlg_init(void) {
    pthread_mutex_lock(&sd_lock);
    memset(&dlg_snap, 0, sizeof(dlg_snap));
    atomic_store_explicit(&g_dlg_open_fast, false, memory_order_release);
    dlg_status = DLG_STATUS_INITIALIZED;
    pthread_mutex_unlock(&sd_lock);
    return 0;
}

static int32_t dlg_open(const DlgParam *param_ptr) {
    if (!valid((uintptr_t)param_ptr, sizeof(*param_ptr))) return DLG_ERR_INVALID;
    DlgParam p;
    memcpy(&p, param_ptr, sizeof(p));

    ensure_dir_recursive(save_root());

    pthread_mutex_lock(&sd_lock);
    memset(&dlg_snap, 0, sizeof(dlg_snap));
    memset(dlg_item_params, 0, sizeof(dlg_item_params));
    memset(dlg_dir_name, 0, sizeof(dlg_dir_name));
    memset(&dlg_result_param, 0, sizeof(dlg_result_param));
    dlg_has_result_param = false;
    dlg_result_code = 0;
    dlg_button_id = 0;

    dlg_mode = p.mode;
    dlg_user_data = p.userData;
    dlg_snap.mode = p.mode;
    dlg_snap.disp_type = p.dispType;
    dlg_snap.allow_back = 1;
    if (p.optionParam && valid((uintptr_t)p.optionParam, sizeof(DlgOptionParam))) {
        DlgOptionParam opt;
        memcpy(&opt, (const void *)(uintptr_t)p.optionParam, sizeof(opt));
        dlg_snap.allow_back = (opt.back == 0) ? 1 : 0;
    }

    int32_t count = 0;
    DlgItems items;
    bool have_items = false;
    if (p.items && valid((uintptr_t)p.items, sizeof(DlgItems))) {
        memcpy(&items, (const void *)(uintptr_t)p.items, sizeof(items));
        have_items = true;
        if (p.dispType == DLG_DISP_SAVE && items.newItem &&
            valid((uintptr_t)items.newItem, sizeof(DlgNewItem)) && count < DLG_MAX_ITEMS) {
            DlgNewItem ni;
            memcpy(&ni, (const void *)(uintptr_t)items.newItem, sizeof(ni));
            if (ni.iconBuf && ni.iconSize > 0 && ni.iconSize <= 2u * 1024u * 1024u &&
                valid((uintptr_t)ni.iconBuf, (size_t)ni.iconSize)) {
                char def_path[544];
                if (snprintf(def_path, sizeof(def_path), "%s/.default_icon.png", save_root()) < (int)sizeof(def_path)) {
                    struct stat ist;
                    if (stat(def_path, &ist) != 0)
                        write_icon_file(def_path, (const void *)(uintptr_t)ni.iconBuf, (size_t)ni.iconSize);
                }
            }
            dlg_snap.items[count].is_new = 1;
            if (!ni.title || !guest_read_cstr(ni.title, dlg_snap.items[count].title,
                                              sizeof(dlg_snap.items[count].title)) ||
                dlg_snap.items[count].title[0] == '\0') {
                copy_cstr_trunc(dlg_snap.items[count].title, sizeof(dlg_snap.items[count].title),
                                "Create new file");
            }
            copy_cstr_trunc(dlg_snap.items[count].subtitle, sizeof(dlg_snap.items[count].subtitle),
                            "Create a new save slot");
            copy_cstr_trunc(dlg_item_params[count].title, sizeof(dlg_item_params[count].title),
                            dlg_snap.items[count].title);
            ++count;
        }
        if (items.dirName && items.dirNameNum > 0) {
            const uint32_t limit = items.dirNameNum > 128u ? 128u : items.dirNameNum;
            for (uint32_t i = 0; i < limit && count < DLG_MAX_ITEMS; ++i) {
                char dn[32];
                if (!clean_dirname(items.dirName + (uint64_t)i * sizeof(SdDirName), dn)) continue;
                char full[512];
                struct stat st;
                if (snprintf(full, sizeof(full), "%s/%s", save_root(), dn) >= (int)sizeof(full) ||
                    stat(full, &st) != 0 || !S_ISDIR(st.st_mode)) {
                    continue;
                }
                SdParam sp;
                memset(&sp, 0, sizeof(sp));
                sp.mtime = (int64_t)st.st_mtime;
                char ppath[544];
                if (snprintf(ppath, sizeof(ppath), "%s/.gr2_param.bin", full) < (int)sizeof(ppath)) {
                    FILE *pf = fopen(ppath, "rb");
                    if (pf) {
                        size_t got = fread(&sp, 1, sizeof(sp), pf);
                        (void)got;
                        fclose(pf);
                    }
                }
                sp.title[sizeof(sp.title) - 1] = '\0';
                sp.subTitle[sizeof(sp.subTitle) - 1] = '\0';
                sp.detail[sizeof(sp.detail) - 1] = '\0';
                dlg_item_params[count] = sp;
                Gr2SaveDialogItemSnap *slot = &dlg_snap.items[count];
                copy_cstr_trunc(slot->dir_name, sizeof(slot->dir_name), dn);
                copy_cstr_trunc(slot->title, sizeof(slot->title),
                                sp.title[0] ? sp.title : dn);
                copy_cstr_trunc(slot->subtitle, sizeof(slot->subtitle), sp.subTitle);
                copy_cstr_trunc(slot->detail, sizeof(slot->detail), sp.detail);
                slot->size_bytes = compute_dir_size(full);
                slot->mtime = sp.mtime;
                slot->is_new = 0;
                ++count;
            }
        }
    }
    dlg_snap.item_count = count;

    if (p.dispType == DLG_DISP_SAVE) {
        copy_cstr_trunc(dlg_snap.heading, sizeof(dlg_snap.heading), "Save");
    } else if (p.dispType == DLG_DISP_LOAD) {
        copy_cstr_trunc(dlg_snap.heading, sizeof(dlg_snap.heading), "Load");
    } else if (p.dispType == DLG_DISP_DELETE) {
        copy_cstr_trunc(dlg_snap.heading, sizeof(dlg_snap.heading), "Delete");
    } else {
        copy_cstr_trunc(dlg_snap.heading, sizeof(dlg_snap.heading), "Save Data");
    }

    if (p.mode == DLG_MODE_LIST) {
        dlg_snap.button_mode = DLG_BTN_NONE;
        if (count == 0) {
            copy_cstr_trunc(dlg_snap.message, sizeof(dlg_snap.message), "No saved data available.");
        } else if (have_items) {
            int32_t sel = 0;
            if (items.focusPos == 1 || items.focusPos == 3) {
                sel = count - 1;
            } else if (items.focusPos == 2) {
                for (int32_t i = 0; i < count; ++i) {
                    if (!dlg_snap.items[i].is_new) {
                        sel = i;
                        break;
                    }
                }
            } else if (items.focusPos == 4 || items.focusPos == 5) {
                const bool want_latest = (items.focusPos == 4);
                bool found = false;
                int64_t best_t = 0;
                for (int32_t i = 0; i < count; ++i) {
                    if (dlg_snap.items[i].is_new) continue;
                    if (!found || (want_latest ? dlg_snap.items[i].mtime > best_t
                                               : dlg_snap.items[i].mtime < best_t)) {
                        found = true;
                        best_t = dlg_snap.items[i].mtime;
                        sel = i;
                    }
                }
            } else if (items.focusPos == 6 && items.focusPosDirName) {
                char target_dn[32];
                if (clean_dirname(items.focusPosDirName, target_dn)) {
                    for (int32_t i = 0; i < count; ++i) {
                        if (strcmp(dlg_snap.items[i].dir_name, target_dn) == 0) {
                            sel = i;
                            break;
                        }
                    }
                }
            }
            dlg_snap.selected = sel;
        }
    } else if (p.mode == DLG_MODE_USER_MSG) {
        dlg_snap.button_mode = DLG_BTN_OK;
        if (p.userMsgParam && valid((uintptr_t)p.userMsgParam, sizeof(DlgUserMsgParam))) {
            DlgUserMsgParam um;
            memcpy(&um, (const void *)(uintptr_t)p.userMsgParam, sizeof(um));
            if (um.buttonType == 1) dlg_snap.button_mode = DLG_BTN_YESNO;
            else if (um.buttonType == 2) dlg_snap.button_mode = DLG_BTN_NONE;
            else if (um.buttonType == 3) dlg_snap.button_mode = DLG_BTN_OKCANCEL;
            else dlg_snap.button_mode = DLG_BTN_OK;
            guest_read_cstr(um.msg, dlg_snap.message, sizeof(dlg_snap.message));
        }
        if (dlg_snap.message[0] == '\0') {
            copy_cstr_trunc(dlg_snap.message, sizeof(dlg_snap.message), "Continue?");
        }
    } else if (p.mode == DLG_MODE_SYSTEM_MSG) {
        uint32_t msg_type = 2;
        if (p.sysMsgParam && valid((uintptr_t)p.sysMsgParam, sizeof(DlgSysMsgParam))) {
            DlgSysMsgParam sm;
            memcpy(&sm, (const void *)(uintptr_t)p.sysMsgParam, sizeof(sm));
            msg_type = sm.msgType;
        }
        switch (msg_type) {
        case 1:
            dlg_snap.button_mode = DLG_BTN_OK;
            copy_cstr_trunc(dlg_snap.message, sizeof(dlg_snap.message), "There is no saved data.");
            break;
        case 2:
            dlg_snap.button_mode = DLG_BTN_YESNO;
            copy_cstr_trunc(dlg_snap.message, sizeof(dlg_snap.message),
                            p.dispType == DLG_DISP_SAVE
                                ? "Do you want to save?"
                                : (p.dispType == DLG_DISP_DELETE
                                       ? "Do you want to delete this saved data?"
                                       : "Do you want to load this saved data?"));
            break;
        case 3:
            dlg_snap.button_mode = DLG_BTN_YESNO;
            copy_cstr_trunc(dlg_snap.message, sizeof(dlg_snap.message),
                            "Do you want to overwrite the existing saved data?");
            break;
        case 4:
        case 8:
            dlg_snap.button_mode = DLG_BTN_OK;
            copy_cstr_trunc(dlg_snap.message, sizeof(dlg_snap.message),
                            "Not enough free space to save data.");
            break;
        case 5:
            dlg_snap.button_mode = DLG_BTN_NONE;
            copy_cstr_trunc(dlg_snap.message, sizeof(dlg_snap.message),
                            p.dispType == DLG_DISP_SAVE
                                ? "Saving..."
                                : (p.dispType == DLG_DISP_DELETE ? "Deleting..." : "Loading..."));
            break;
        case 6:
        case 10:
        case 11:
        case 13:
            dlg_snap.button_mode = DLG_BTN_OK;
            copy_cstr_trunc(dlg_snap.message, sizeof(dlg_snap.message),
                            "The saved data is corrupted.");
            break;
        case 7:
            dlg_snap.button_mode = DLG_BTN_OK;
            copy_cstr_trunc(dlg_snap.message, sizeof(dlg_snap.message),
                            p.dispType == DLG_DISP_SAVE
                                ? "Saving complete."
                                : (p.dispType == DLG_DISP_DELETE ? "Deletion complete."
                                                                 : "Loading complete."));
            break;
        default:
            dlg_snap.button_mode = DLG_BTN_OK;
            copy_cstr_trunc(dlg_snap.message, sizeof(dlg_snap.message), "Save data notice.");
            break;
        }
    } else if (p.mode == DLG_MODE_ERROR_CODE) {
        uint32_t ec = 0;
        if (p.errorCodeParam && valid((uintptr_t)p.errorCodeParam, sizeof(DlgErrCodeParam))) {
            DlgErrCodeParam ep;
            memcpy(&ep, (const void *)(uintptr_t)p.errorCodeParam, sizeof(ep));
            ec = ep.errorCode;
        }
        dlg_snap.button_mode = DLG_BTN_OK;
        snprintf(dlg_snap.message, sizeof(dlg_snap.message), "Save data error (0x%08X).", ec);
    } else if (p.mode == DLG_MODE_PROGRESS_BAR) {
        dlg_snap.button_mode = DLG_BTN_NONE;
        dlg_snap.progress = 0;
        if (p.progressBarParam && valid((uintptr_t)p.progressBarParam, sizeof(DlgProgBarParam))) {
            DlgProgBarParam pb;
            memcpy(&pb, (const void *)(uintptr_t)p.progressBarParam, sizeof(pb));
            guest_read_cstr(pb.msg, dlg_snap.message, sizeof(dlg_snap.message));
        }
        if (dlg_snap.message[0] == '\0') {
            copy_cstr_trunc(dlg_snap.message, sizeof(dlg_snap.message), "Please wait...");
        }
    }

    dlg_snap.open = 1;
    dlg_backdrop_active = true;
    dlg_backdrop_since_ms = 0;
    copy_cstr_trunc(dlg_last_heading, sizeof(dlg_last_heading), dlg_snap.heading);
    dlg_wait_release = true;
    dlg_prev_held = 0;
    dlg_nav_last_ms = 0;
    dlg_status = DLG_STATUS_RUNNING;
    atomic_store_explicit(&g_dlg_open_fast, true, memory_order_release);
    fprintf(stderr, "[SaveDialog] open mode=%d disp=%d items=%d sel=%d\n",
            p.mode, p.dispType, dlg_snap.item_count, dlg_snap.selected);
    pthread_mutex_unlock(&sd_lock);
    return 0;
}

static int32_t dlg_is_ready_to_display(void) { return 1; }
static int32_t dlg_update_status(void) { return dlg_status; }
static int32_t dlg_get_status(void) { return dlg_status; }

static int32_t dlg_get_result(DlgResult *out_ptr) {
    if (!valid((uintptr_t)out_ptr, sizeof(*out_ptr))) return DLG_ERR_INVALID;
    pthread_mutex_lock(&sd_lock);
    DlgResult r;
    memcpy(&r, out_ptr, sizeof(r));
    r.mode = dlg_mode;
    r.result = dlg_result_code;
    r.buttonId = dlg_button_id;
    r.userData = dlg_user_data;
    if (r.dirName && valid((uintptr_t)r.dirName, sizeof(SdDirName))) {
        SdDirName dn;
        memset(&dn, 0, sizeof(dn));
        memcpy(dn.data, dlg_dir_name, strnlen(dlg_dir_name, sizeof(dn.data) - 1));
        memcpy((void *)(uintptr_t)r.dirName, &dn, sizeof(dn));
    }
    if (r.param && dlg_has_result_param && valid((uintptr_t)r.param, sizeof(SdParam))) {
        memcpy((void *)(uintptr_t)r.param, &dlg_result_param, sizeof(SdParam));
    }
    memcpy(out_ptr, &r, sizeof(r));
    pthread_mutex_unlock(&sd_lock);
    return 0;
}

static int32_t dlg_close(const void *param) {
    (void)param;
    pthread_mutex_lock(&sd_lock);
    dlg_snap.open = 0;
    if (dlg_backdrop_active && dlg_backdrop_since_ms == 0) {
        dlg_backdrop_since_ms = dlg_now_ms();
    }
    if (dlg_status == DLG_STATUS_RUNNING) {
        dlg_result_code = 1;
        dlg_button_id = 0;
    }
    dlg_status = DLG_STATUS_FINISHED;
    pthread_mutex_unlock(&sd_lock);
    return 0;
}

static int32_t dlg_progress_set(uint32_t target, uint32_t rate) {
    (void)target;
    pthread_mutex_lock(&sd_lock);
    dlg_snap.progress = rate > 100u ? 100u : rate;
    pthread_mutex_unlock(&sd_lock);
    return 0;
}

static int32_t dlg_progress_inc(uint32_t target, uint32_t delta) {
    (void)target;
    pthread_mutex_lock(&sd_lock);
    const uint32_t next = dlg_snap.progress + delta;
    dlg_snap.progress = next > 100u ? 100u : next;
    pthread_mutex_unlock(&sd_lock);
    return 0;
}

static int32_t dlg_terminate(void) {
    pthread_mutex_lock(&sd_lock);
    dlg_snap.open = 0;
    dlg_backdrop_active = false;
    dlg_backdrop_since_ms = 0;
    atomic_store_explicit(&g_dlg_open_fast, false, memory_order_release);
    dlg_status = DLG_STATUS_NONE;
    pthread_mutex_unlock(&sd_lock);
    return 0;
}

bool gr2_savedialog_is_open(void) {
    if (!atomic_load_explicit(&g_dlg_open_fast, memory_order_acquire)) {
        return false;
    }
    pthread_mutex_lock(&sd_lock);
    bool open_now = (dlg_snap.open != 0);
    if (!open_now && dlg_backdrop_active) {
        const uint64_t now = dlg_now_ms();
        if (dlg_backdrop_since_ms == 0 || (now - dlg_backdrop_since_ms) < 450ULL) {
            open_now = true;
        } else {
            dlg_backdrop_active = false;
            dlg_backdrop_since_ms = 0;
            atomic_store_explicit(&g_dlg_open_fast, false, memory_order_release);
        }
    }
    pthread_mutex_unlock(&sd_lock);
    return open_now;
}

bool gr2_savedialog_get_snapshot(Gr2SaveDialogSnap *out) {
    if (!out) return false;
    pthread_mutex_lock(&sd_lock);
    if (dlg_snap.open) {
        memcpy(out, &dlg_snap, sizeof(*out));
        pthread_mutex_unlock(&sd_lock);
        return true;
    }
    if (dlg_backdrop_active) {
        const uint64_t now = dlg_now_ms();
        if (dlg_backdrop_since_ms == 0 || (now - dlg_backdrop_since_ms) < 450ULL) {
            memset(out, 0, sizeof(*out));
            out->open = 1;
            out->mode = 0;
            copy_cstr_trunc(out->heading, sizeof(out->heading), dlg_last_heading);
            pthread_mutex_unlock(&sd_lock);
            return true;
        }
        dlg_backdrop_active = false;
        dlg_backdrop_since_ms = 0;
        atomic_store_explicit(&g_dlg_open_fast, false, memory_order_release);
    }
    pthread_mutex_unlock(&sd_lock);
    return false;
}

static bool read_file_bytes_limited(const char *path, uint8_t *out_buf, size_t cap, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    const size_t n = fread(out_buf, 1, cap, f);
    fclose(f);
    if (n == 0) return false;
    *out_len = n;
    return true;
}

bool gr2_savedialog_read_icon(const char *dir_name, uint8_t *out_buf, size_t cap, size_t *out_len) {
    if (!out_buf || !cap || !out_len) return false;
    *out_len = 0;
    char path[576];
    if (dir_name && dir_name[0]) {
        bool safe = true;
        for (size_t i = 0; dir_name[i]; ++i) {
            if (dir_name[i] == '/' || dir_name[i] == '\\' || dir_name[i] == ':') {
                safe = false;
                break;
            }
        }
        if (safe && strcmp(dir_name, ".") != 0 && strcmp(dir_name, "..") != 0) {
            if (snprintf(path, sizeof(path), "%s/%s/.gr2_icon.png", save_root(), dir_name) < (int)sizeof(path) &&
                read_file_bytes_limited(path, out_buf, cap, out_len)) {
                return true;
            }
            if (snprintf(path, sizeof(path), "%s/%s/sce_sys/icon0.png", save_root(), dir_name) < (int)sizeof(path) &&
                read_file_bytes_limited(path, out_buf, cap, out_len)) {
                return true;
            }
        }
    }
    if (snprintf(path, sizeof(path), "%s/.default_icon.png", save_root()) < (int)sizeof(path) &&
        read_file_bytes_limited(path, out_buf, cap, out_len)) {
        return true;
    }
#ifdef __SWITCH__
    static const char *const sd_candidates[] = {
        "sdmc:/switch/gr2port/save-icon.png",
        "sdmc:/switch/gr2port/sysdata/icon0.png",
        "sdmc:/switch/gr2port/app0/sysdata/icon0.png",
        "sdmc:/switch/gr2port/game/sysdata/icon0.png",
        "sdmc:/switch/gr2port/app0/sce_sys/icon0.png",
        "sdmc:/switch/gr2port/game/sce_sys/icon0.png",
    };
    for (size_t i = 0; i < sizeof(sd_candidates) / sizeof(*sd_candidates); ++i) {
        if (read_file_bytes_limited(sd_candidates[i], out_buf, cap, out_len)) {
            return true;
        }
    }
#endif
    static const char *const app0_candidates[] = {
        "/app0/sysdata/icon0.png",
        "/app0/sce_sys/save_data_icon.png",
        "/app0/sce_sys/icon0.png",
    };
    for (size_t i = 0; i < sizeof(app0_candidates) / sizeof(*app0_candidates); ++i) {
        const int32_t fd = gr2_kernel_open(app0_candidates[i], 0, 0);
        if (fd >= 0) {
            size_t total = 0;
            while (total < cap) {
                const int64_t r = gr2_kernel_read(fd, out_buf + total, cap - total);
                if (r <= 0) break;
                total += (size_t)r;
            }
            gr2_kernel_close(fd);
            if (total > 0) {
                *out_len = total;
                return true;
            }
        }
    }
    return false;
}

void gr2_savedialog_feed_pad(uint64_t raw_held, int32_t lx, int32_t ly, bool ab_swapped) {
    enum {
        BIT_A = 1ULL << 0,
        BIT_B = 1ULL << 1,
        BIT_LEFT = 1ULL << 12,
        BIT_UP = 1ULL << 13,
        BIT_RIGHT = 1ULL << 14,
        BIT_DOWN = 1ULL << 15,
    };
    const uint64_t confirm_bit = ab_swapped ? BIT_A : BIT_B;
    const uint64_t cancel_bit = ab_swapped ? BIT_B : BIT_A;
    uint64_t nav_held = raw_held & (confirm_bit | cancel_bit | BIT_LEFT | BIT_UP | BIT_RIGHT | BIT_DOWN);
    if (lx < -16000) nav_held |= BIT_LEFT;
    if (lx > 16000) nav_held |= BIT_RIGHT;
    if (ly > 16000) nav_held |= BIT_UP;
    if (ly < -16000) nav_held |= BIT_DOWN;

    pthread_mutex_lock(&sd_lock);
    if (!dlg_snap.open) {
        pthread_mutex_unlock(&sd_lock);
        return;
    }
    dlg_snap.ab_swapped = ab_swapped ? 1 : 0;

    if (dlg_wait_release) {
        if ((nav_held & (confirm_bit | cancel_bit)) == 0) {
            dlg_wait_release = false;
            dlg_prev_held = nav_held;
        }
        pthread_mutex_unlock(&sd_lock);
        return;
    }

    const uint64_t pressed = nav_held & ~dlg_prev_held;
    dlg_prev_held = nav_held;
    const uint64_t now = dlg_now_ms();
    const bool repeat_dir = ((nav_held & (BIT_UP | BIT_DOWN | BIT_LEFT | BIT_RIGHT)) != 0) &&
                            (now >= dlg_nav_last_ms + 170ULL);

    if (dlg_snap.mode == DLG_MODE_LIST && dlg_snap.item_count > 0) {
        if ((pressed & BIT_UP) || (repeat_dir && (nav_held & BIT_UP))) {
            dlg_snap.selected = (dlg_snap.selected > 0) ? (dlg_snap.selected - 1)
                                                        : (dlg_snap.item_count - 1);
            dlg_nav_last_ms = now;
        } else if ((pressed & BIT_DOWN) || (repeat_dir && (nav_held & BIT_DOWN))) {
            dlg_snap.selected = (dlg_snap.selected + 1) % dlg_snap.item_count;
            dlg_nav_last_ms = now;
        }
    } else if (dlg_snap.button_mode == DLG_BTN_YESNO || dlg_snap.button_mode == DLG_BTN_OKCANCEL) {
        if ((pressed & BIT_LEFT) || (pressed & BIT_UP)) {
            dlg_snap.selected = 0;
        } else if ((pressed & BIT_RIGHT) || (pressed & BIT_DOWN)) {
            dlg_snap.selected = 1;
        }
    }

    if (pressed & confirm_bit) {
        if (dlg_snap.mode == DLG_MODE_LIST) {
            if (dlg_snap.item_count > 0 && dlg_snap.selected >= 0 &&
                dlg_snap.selected < dlg_snap.item_count) {
                const int32_t idx = dlg_snap.selected;
                copy_cstr_trunc(dlg_dir_name, sizeof(dlg_dir_name), dlg_snap.items[idx].dir_name);
                dlg_result_param = dlg_item_params[idx];
                dlg_has_result_param = !dlg_snap.items[idx].is_new;
                dlg_result_code = 0;
                dlg_button_id = 0;
            } else {
                dlg_result_code = 1;
                dlg_button_id = 0;
            }
            dlg_snap.open = 0;
            if (dlg_backdrop_active && dlg_backdrop_since_ms == 0) {
                dlg_backdrop_since_ms = dlg_now_ms();
            }
            dlg_status = DLG_STATUS_FINISHED;
            fprintf(stderr, "[SaveDialog] confirmed item=%s res=%d\n", dlg_dir_name, dlg_result_code);
        } else if (dlg_snap.button_mode != DLG_BTN_NONE) {
            if (dlg_snap.button_mode == DLG_BTN_YESNO) {
                dlg_result_code = 0;
                /* PS4 Yes/No layout: Left (selected==0) is No (buttonId=2), Right (selected==1) is Yes (buttonId=1). */
                dlg_button_id = (dlg_snap.selected == 0) ? 2 : 1;
            } else if (dlg_snap.button_mode == DLG_BTN_OK) {
                dlg_result_code = 0;
                dlg_button_id = 1;
            } else if (dlg_snap.button_mode == DLG_BTN_OKCANCEL) {
                dlg_result_code = (dlg_snap.selected == 0) ? 0 : 1;
                dlg_button_id = (dlg_snap.selected == 0) ? 1 : 0;
            }
            dlg_snap.open = 0;
            if (dlg_backdrop_active && dlg_backdrop_since_ms == 0) {
                dlg_backdrop_since_ms = dlg_now_ms();
            }
            dlg_status = DLG_STATUS_FINISHED;
        }
    } else if ((pressed & cancel_bit) && dlg_snap.allow_back &&
               (dlg_snap.mode == DLG_MODE_LIST || dlg_snap.button_mode != DLG_BTN_NONE)) {
        dlg_dir_name[0] = '\0';
        dlg_has_result_param = false;
        dlg_result_code = 1;
        dlg_button_id = 0;
        dlg_snap.open = 0;
        if (dlg_backdrop_active && dlg_backdrop_since_ms == 0) {
            dlg_backdrop_since_ms = dlg_now_ms();
        }
        dlg_status = DLG_STATUS_FINISHED;
        fprintf(stderr, "[SaveDialog] canceled\n");
    }

    pthread_mutex_unlock(&sd_lock);
}

uintptr_t gr2_savedata_import(const char *library, const char *nid) {
    if (strcmp(library, "libSceSaveData") == 0) {
        static const struct { const char *nid; uintptr_t address; } bindings[] = {
            {"0z45PIH+SNI", (uintptr_t)sd_mount2},
            {"WAzWTZm1H+I", (uintptr_t)sd_transferring_mount},
            {"BMR4F-Uek3E", (uintptr_t)sd_umount},
            {"85zul--eGXs", (uintptr_t)sd_set_param},
            {"c88Yy54Mx0w", (uintptr_t)sd_save_icon},
            {"dyIhnXq-0SM", (uintptr_t)sd_dirname_search},
            {"S1GkePI17zQ", (uintptr_t)sd_delete},
            {"yKDy8S5yLA0", (uintptr_t)sd_terminate},
        };
        for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
            if (strcmp(nid, bindings[i].nid) == 0)
                return bindings[i].address;
    } else if (strcmp(library, "libSceSaveDataDialog") == 0) {
        static const struct { const char *nid; uintptr_t address; } bindings[] = {
            {"s9e3+YpRnzw", (uintptr_t)dlg_init},
            {"en7gNVnh878", (uintptr_t)dlg_is_ready_to_display},
            {"4tPhsP6FpDI", (uintptr_t)dlg_open},
            {"KK3Bdg1RWK0", (uintptr_t)dlg_update_status},
            {"ERKzksauAJA", (uintptr_t)dlg_get_status},
            {"yEiJ-qqr6Cg", (uintptr_t)dlg_get_result},
            {"fH46Lag88XY", (uintptr_t)dlg_close},
            {"V-uEeFKARJU", (uintptr_t)dlg_progress_inc},
            {"hay1CfTmLyA", (uintptr_t)dlg_progress_set},
            {"YuH2FA7azqQ", (uintptr_t)dlg_terminate},
        };
        for (size_t i = 0; i < sizeof(bindings) / sizeof(*bindings); ++i)
            if (strcmp(nid, bindings[i].nid) == 0)
                return bindings[i].address;
    }
    return 0;
}
