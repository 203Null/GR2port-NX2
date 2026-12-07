#define _FILE_OFFSET_BITS 64
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "gr2_app0.h"
#include "gr2_archive.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

_Static_assert(sizeof(off_t) >= 8, "PS4 file offsets require 64 bits");
_Static_assert(sizeof(struct gr2_kernel_stat) == 120, "PS4 stat ABI size");
_Static_assert(offsetof(struct gr2_kernel_stat, size) == 72, "PS4 stat size field offset");

#define GR2_FD_FIRST 3
#define GR2_FD_COUNT 256

static pthread_mutex_t file_mutex = PTHREAD_MUTEX_INITIALIZER;
static bool slot_locks_inited;
struct SplitFile {
    struct gr2_archive archive;
    uint64_t position;
    char path[];
};

static struct FileSlot {
    pthread_mutex_t io_lock;
    uint32_t in_flight;
    bool closing;
    int fd;
    struct SplitFile *split;
#ifdef __SWITCH__
    FsFile direct_fs;
    bool has_direct_fs;
    uint64_t direct_size;
    int64_t direct_pos;
#endif
    char *mem_data;
    size_t mem_size;
    size_t mem_pos;
    struct stat mem_info;
    DIR *directory;
    const struct dirent *pending;
    struct stat directory_info;
    int64_t directory_position;
    char *dir_path;
    bool is_app0_root;
    unsigned virtual_index;
    uint32_t seen_aliases;
} files[GR2_FD_COUNT];

static const struct {
    const char *root_name;
    const char *staged_rel;
} psarc_aliases[] = {
    {"Gravite2_Chunk0.psarc", "/arc/chunk0/Gravite2_Chunk0.psarc"},
    {"Gravite2_Chunk1.psarc", "/arc/chunk1/Gravite2_Chunk1.psarc"},
    {"Gravite2_Patch_Chunk0.psarc", "/arc/patch0/Gravite2_Patch_Chunk0.psarc"},
    {"Gravite2_Patch_Chunk1.psarc", "/arc/patch1/Gravite2_Patch_Chunk1.psarc"},
};

#ifndef DT_UNKNOWN
#define DT_UNKNOWN 0
#endif
#ifndef DT_DIR
#define DT_DIR 4
#endif
#ifndef DT_REG
#define DT_REG 8
#endif
#ifndef DT_LNK
#define DT_LNK 10
#endif
static const char *app_root;
static void (*report_open)(const char *, int);
static struct {
    bool used;
    char mount[32];
    char host[512];
} save_mounts[16];

static int32_t kernel_error(int host) {
    unsigned ps4;
    switch (host) {
    case EPERM: ps4 = 1; break;
    case ENOENT: ps4 = 2; break;
    case EINTR: ps4 = 4; break;
    case EIO: ps4 = 5; break;
    case EBADF: ps4 = 9; break;
    case ENOMEM: ps4 = 12; break;
    case EACCES: ps4 = 13; break;
    case EFAULT: ps4 = 14; break;
    case EEXIST: ps4 = 17; break;
    case ENOTDIR: ps4 = 20; break;
    case EISDIR: ps4 = 21; break;
    case EINVAL: ps4 = 22; break;
    case EMFILE: ps4 = 24; break;
    case ESPIPE: ps4 = 29; break;
    case EROFS: ps4 = 30; break;
    case EAGAIN: ps4 = 35; break;
    case ENAMETOOLONG: ps4 = 63; break;
    case ENOTEMPTY: ps4 = 66; break;
    case EOVERFLOW: ps4 = 84; break;
    default: ps4 = 5; break;
    }
    return (int32_t)(UINT32_C(0x80020000) | ps4);
}

static int close_slot(struct FileSlot *slot) {
    int result = 0;
    if (slot->directory) result = closedir(slot->directory);
    else if (slot->fd >= 0) result = close(slot->fd);
    const int error = errno;
#ifdef __SWITCH__
    if (slot->has_direct_fs) {
        fsFileClose(&slot->direct_fs);
        slot->has_direct_fs = false;
    }
#endif
    if (slot->split) {
        gr2_archive_close(&slot->split->archive);
        free(slot->split);
    }
    free(slot->mem_data);
    free(slot->dir_path);
    const pthread_mutex_t saved_lock = slot->io_lock;
    *slot = (struct FileSlot){.io_lock = saved_lock, .fd = -1};
    errno = error;
    return result;
}

static void close_all(void) {
    if (app_root) {
        for (int i = GR2_FD_FIRST; i < GR2_FD_COUNT; ++i) {
            if (files[i].fd >= 0 || files[i].directory || files[i].mem_data) close_slot(&files[i]);
        }
    }
    memset(save_mounts, 0, sizeof(save_mounts));
    app_root = NULL;
    report_open = NULL;
}

void gr2_app0_init(const char *root, void (*diagnostic)(const char *, int)) {
    pthread_mutex_lock(&file_mutex);
    if (!slot_locks_inited) {
        for (int i = 0; i < GR2_FD_COUNT; ++i)
            pthread_mutex_init(&files[i].io_lock, NULL);
        slot_locks_inited = true;
    }
    close_all();
    for (int i = GR2_FD_FIRST; i < GR2_FD_COUNT; ++i) files[i].fd = -1;
    app_root = root;
    report_open = diagnostic;
    pthread_mutex_unlock(&file_mutex);
}

void gr2_app0_close(void) {
    pthread_mutex_lock(&file_mutex);
    close_all();
    pthread_mutex_unlock(&file_mutex);
    gr2_archive_shutdown();
}

void gr2_app0_set_savedata_mount(const char *mount_point, const char *host_dir) {
    if (!mount_point || !host_dir) return;
    pthread_mutex_lock(&file_mutex);
    int free_idx = -1;
    for (int i = 0; i < (int)(sizeof(save_mounts) / sizeof(*save_mounts)); ++i) {
        if (save_mounts[i].used && strcmp(save_mounts[i].mount, mount_point) == 0) {
            snprintf(save_mounts[i].host, sizeof(save_mounts[i].host), "%s", host_dir);
            pthread_mutex_unlock(&file_mutex);
            return;
        }
        if (!save_mounts[i].used && free_idx < 0) free_idx = i;
    }
    if (free_idx >= 0) {
        save_mounts[free_idx].used = true;
        snprintf(save_mounts[free_idx].mount, sizeof(save_mounts[free_idx].mount), "%s", mount_point);
        snprintf(save_mounts[free_idx].host, sizeof(save_mounts[free_idx].host), "%s", host_dir);
    }
    pthread_mutex_unlock(&file_mutex);
}

void gr2_app0_clear_savedata_mount(const char *mount_point) {
    if (!mount_point) return;
    pthread_mutex_lock(&file_mutex);
    for (int i = 0; i < (int)(sizeof(save_mounts) / sizeof(*save_mounts)); ++i) {
        if (save_mounts[i].used && strcmp(save_mounts[i].mount, mount_point) == 0)
            save_mounts[i].used = false;
    }
    pthread_mutex_unlock(&file_mutex);
}

static int validate_rel(const char *rel) {
    for (const char *start = rel; *start;) {
        ++start;
        const char *end = start;
        while (*end && *end != '/') {
            if (*end == '\\' || *end == ':' || (unsigned char)*end < 32) return EACCES;
            ++end;
        }
        const size_t size = (size_t)(end - start);
        if (!size && *end) return EACCES;
        if ((size == 1 && start[0] == '.') || (size == 2 && !memcmp(start, "..", 2))) return EACCES;
        start = end;
    }
    return 0;
}

static int local_path_ex(const char *guest, char *local, size_t capacity, bool *writable_out) {
    if (writable_out) *writable_out = false;
    if (!guest) return EFAULT;
    const size_t length = strnlen(guest, 256);
    if (length == 256) return ENAMETOOLONG;
    for (size_t i = 0; i < sizeof(save_mounts) / sizeof(*save_mounts); ++i) {
        if (!save_mounts[i].used) continue;
        const size_t mlen = strlen(save_mounts[i].mount);
        if (mlen > 0 && length >= mlen && memcmp(guest, save_mounts[i].mount, mlen) == 0 &&
            (guest[mlen] == '\0' || guest[mlen] == '/')) {
            const int check = validate_rel(guest + mlen);
            if (check) return check;
            const char *rel = (guest[mlen] == '/' && !guest[mlen + 1]) ? "" : guest + mlen;
            const int count = snprintf(local, capacity, "%s%s", save_mounts[i].host, rel);
            if (count < 0 || (size_t)count >= capacity) return ENAMETOOLONG;
            if (writable_out) *writable_out = true;
            return 0;
        }
    }
    if (length < 5 || memcmp(guest, "/app0", 5) || (guest[5] && guest[5] != '/')) return ENOENT;
    if (!app_root) return ENOENT;
    const int check = validate_rel(guest + 5);
    if (check) return check;
    const char *rel = (guest[5] == '/' && !guest[6]) ? "" : guest + 5;
    int count = snprintf(local, capacity, "%s%s", app_root, rel);
    if (count < 0 || (size_t)count >= capacity) return ENAMETOOLONG;
    if (guest[5] == '/' && guest[6]) {
        struct stat st;
        if (stat(local, &st) != 0) {
            for (size_t i = 0; i < sizeof(psarc_aliases) / sizeof(*psarc_aliases); ++i) {
                if (strcmp(guest + 6, psarc_aliases[i].root_name) != 0) continue;
                char alt[512];
                const int alt_count = snprintf(alt, sizeof(alt), "%s%s", app_root,
                                               psarc_aliases[i].staged_rel);
                if (alt_count > 0 && (size_t)alt_count < capacity && stat(alt, &st) == 0) {
                    memcpy(local, alt, (size_t)alt_count + 1);
                }
                break;
            }
        }
    }
    return 0;
}

static int local_path(const char *guest, char *local, size_t capacity) {
    return local_path_ex(guest, local, capacity, NULL);
}

static struct FileSlot *file_slot(int32_t guest) {
    if (!app_root || guest < GR2_FD_FIRST || guest >= GR2_FD_COUNT) return NULL;
    struct FileSlot *slot = &files[guest];
    if (slot->closing) return NULL;
    return slot->fd >= 0 || slot->directory || slot->mem_data ? slot : NULL;
}

extern int32_t gr2_system_language(void) __attribute__((weak));

static bool eq_nocase_ascii(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

static void normalize_region_token(const char *raw, char *out_tok, size_t cap) {
    if (!out_tok || cap == 0) return;
    snprintf(out_tok, cap, "auto");
    if (!raw) return;
    char tok[16];
    size_t n = 0;
    for (size_t i = 0; raw[i] && n + 1 < sizeof(tok); ++i) {
        const char c = raw[i];
        if (c == '#' || c == '\r' || c == '\n') break;
        if (c == ' ' || c == '\t') {
            if (n > 0) break;
            continue;
        }
        tok[n++] = c;
    }
    tok[n] = '\0';
    if (n == 0 || eq_nocase_ascii(tok, "auto")) snprintf(out_tok, cap, "auto");
    else if (eq_nocase_ascii(tok, "E") || eq_nocase_ascii(tok, "EU")) snprintf(out_tok, cap, "E");
    else if (eq_nocase_ascii(tok, "U") || eq_nocase_ascii(tok, "US")) snprintf(out_tok, cap, "U");
    else if (eq_nocase_ascii(tok, "J") || eq_nocase_ascii(tok, "JP")) snprintf(out_tok, cap, "J");
    else if (eq_nocase_ascii(tok, "Asia")) snprintf(out_tok, cap, "Asia");
    else if (eq_nocase_ascii(tok, "Free") || eq_nocase_ascii(tok, "CN") ||
             eq_nocase_ascii(tok, "China"))
        snprintf(out_tok, cap, "Free");
}

int gr2_region_get_override(char *out_tok, size_t cap) {
    if (!out_tok || cap == 0) return 0;
    snprintf(out_tok, cap, "auto");
#ifdef __SWITCH__
    FILE *rf = fopen("sdmc:/switch/gr2port/region.txt", "r");
    if (rf) {
        char buf[64] = {0};
        if (fgets(buf, sizeof(buf), rf)) {
            normalize_region_token(buf, out_tok, cap);
        }
        fclose(rf);
    }
#endif
    return strcmp(out_tok, "auto") != 0 ? 1 : 0;
}

bool gr2_region_set_override(const char *tok) {
    char norm[16];
    normalize_region_token(tok, norm, sizeof(norm));
#ifdef __SWITCH__
    FILE *rf = fopen("sdmc:/switch/gr2port/region.txt", "w");
    if (!rf) return false;
    fprintf(rf, "%s\n", norm);
    fclose(rf);
    return true;
#else
    return false;
#endif
}

static bool is_args_txt_path(const char *guest) {
    return guest && strcmp(guest, "/app0/args.txt") == 0;
}

static bool is_arg_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int filter_args_buffer(const char *raw, size_t n, bool has_region_ovr,
                              const char *region_ovr, int32_t lang,
                              char **out_data, size_t *out_size) {
    const bool is_auto = !has_region_ovr || !region_ovr || !region_ovr[0] ||
                         strcmp(region_ovr, "auto") == 0;
    const bool strip_region = !is_auto && strcmp(region_ovr, "Free") == 0;
    const char *want_region = NULL;
    if (!is_auto && !strip_region) {
        want_region = region_ovr;
    } else if (is_auto && (lang == 9 || lang == 10)) {
        want_region = "Asia";
    }

    char filtered[4096];
    size_t out_len = 0;
    const char *p = raw;
    const char *end = raw + n;
    bool emitted_region = false;

    while (p < end && out_len < sizeof(filtered)) {
        if (is_arg_space(*p)) {
            filtered[out_len++] = *p++;
            continue;
        }
        const char *tok = p;
        while (p < end && !is_arg_space(*p)) {
            ++p;
        }
        const size_t tok_len = (size_t)(p - tok);
        if ((want_region || strip_region) && tok_len == 7 && memcmp(tok, "-region", 7) == 0) {
            const char *after_ws = p;
            while (after_ws < end && (*after_ws == ' ' || *after_ws == '\t')) {
                ++after_ws;
            }
            if (after_ws < end && !is_arg_space(*after_ws)) {
                p = after_ws;
                while (p < end && !is_arg_space(*p)) {
                    ++p;
                }
            }
            if (want_region && !emitted_region) {
                char rep[32];
                const int rlen = snprintf(rep, sizeof(rep), "-region %s", want_region);
                if (rlen > 0 && out_len + (size_t)rlen <= sizeof(filtered)) {
                    memcpy(filtered + out_len, rep, (size_t)rlen);
                    out_len += (size_t)rlen;
                    emitted_region = true;
                }
            } else {
                if (p < end && (*p == ' ' || *p == '\t')) {
                    ++p;
                } else if (out_len > 0 && (filtered[out_len - 1] == ' ' || filtered[out_len - 1] == '\t')) {
                    --out_len;
                }
            }
            continue;
        }
        if (out_len + tok_len > sizeof(filtered)) {
            break;
        }
        memcpy(filtered + out_len, tok, tok_len);
        out_len += tok_len;
    }

    if (want_region && !emitted_region) {
        while (out_len > 0 && (filtered[out_len - 1] == ' ' || filtered[out_len - 1] == '\t')) {
            --out_len;
        }
        char rep[40];
        const bool need_space = (out_len > 0 && !is_arg_space(filtered[out_len - 1]));
        const int rlen = snprintf(rep, sizeof(rep), "%s-region %s", need_space ? " " : "", want_region);
        if (rlen > 0 && out_len + (size_t)rlen <= sizeof(filtered)) {
            memcpy(filtered + out_len, rep, (size_t)rlen);
            out_len += (size_t)rlen;
        }
    }

    char *copy = malloc(out_len ? out_len : 1);
    if (!copy) return ENOMEM;
    if (out_len) memcpy(copy, filtered, out_len);
    *out_data = copy;
    *out_size = out_len;
    return 0;
}

static int build_filtered_args(const char *local, char **out_data, size_t *out_size) {
    FILE *f = NULL;
#ifdef __SWITCH__
    f = fopen("sdmc:/switch/gr2port/args-override.txt", "rb");
    if (f) {
        if (fseek(f, 0, SEEK_END) != 0 || ftell(f) <= 0) {
            fclose(f);
            f = NULL;
        } else {
            rewind(f);
        }
    }
#endif
    if (!f) f = fopen(local, "rb");
    if (!f) return errno;
    char raw[4096];
    const size_t n = fread(raw, 1, sizeof(raw) - 1, f);
    const int read_err = ferror(f) ? EIO : 0;
    fclose(f);
    if (read_err) return read_err;
    raw[n] = '\0';

    char region_ovr[16];
    const bool has_region_ovr = (gr2_region_get_override(region_ovr, sizeof(region_ovr)) != 0);
    const int32_t lang = gr2_system_language ? gr2_system_language() : -1;
    return filter_args_buffer(raw, n, has_region_ovr, region_ovr, lang, out_data, out_size);
}

static uint64_t little_u64(const unsigned char *bytes) {
    uint64_t result = 0;
    for (unsigned i = 0; i < 8; ++i) result |= (uint64_t)bytes[i] << (i * 8);
    return result;
}

/* A small PSARC manifest at the original path keeps file discovery and stat intact. */
static int split_manifest(const char *path, struct stat *state, uint64_t *part_size) {
    unsigned char header[24];
    const size_t length = strlen(path);
    *part_size = 0;
    if (!S_ISREG(state->st_mode) || state->st_size != (off_t)sizeof(header) ||
        length < 6 || strcmp(path + length - 6, ".psarc") != 0) return 0;
    FILE *file = fopen(path, "rb");
    if (!file) return errno;
    const size_t count = fread(header, 1, sizeof(header), file);
    fclose(file);
    if (count != sizeof(header)) return EIO;
    if (memcmp(header, "GR2PART1", 8) != 0) return 0;
    const uint64_t size = little_u64(header + 8);
    const uint64_t part = little_u64(header + 16);
    if (size == 0 || size > INT64_MAX || part == 0 || part >= (UINT64_C(1) << 32) - 12)
        return EINVAL;
    state->st_size = (off_t)size;
    state->st_blocks = (blkcnt_t)(size / 512 + (size % 512 != 0));
    *part_size = part;
    return 0;
}

static int open_file(const char *path, struct stat *info, struct FileSlot *slot) {
    uint64_t part = 0;
    const int error = split_manifest(path, info, &part);
    if (error) return error;
    if (part) {
        const size_t length = strlen(path) + 1;
        slot->split = malloc(sizeof(*slot->split) + length);
        if (!slot->split) return ENOMEM;
        memcpy(slot->split->path, path, length);
        slot->split->archive = (struct gr2_archive){
            .path = slot->split->path, .size = (uint64_t)info->st_size, .part_size = part,
        };
        slot->split->position = 0;
    }
    slot->fd = open(path, O_RDONLY);
    if (slot->fd >= 0) {
#ifdef __SWITCH__
        if (!slot->split) {
            FsFileSystem *fs = NULL;
            char fs_path[FS_MAX_PATH];
            if (fsdevTranslatePath(path, &fs, fs_path) == 0 && fs &&
                R_SUCCEEDED(fsFsOpenFile(fs, fs_path, FsOpenMode_Read, &slot->direct_fs))) {
                s64 fsz = 0;
                if (R_SUCCEEDED(fsFileGetSize(&slot->direct_fs, &fsz)) && fsz >= 0) {
                    slot->has_direct_fs = true;
                    slot->direct_size = (uint64_t)fsz;
                    slot->direct_pos = 0;
                } else {
                    fsFileClose(&slot->direct_fs);
                }
            }
        }
#endif
        return 0;
    }
    const int open_error = errno;
    free(slot->split);
    slot->split = NULL;
    return open_error;
}

static int64_t read_split(struct SplitFile *file, void *out, size_t bytes, uint64_t position) {
    const uint64_t size = file->archive.size;
    if (position >= size || bytes == 0) return 0;
    if (bytes > size - position) bytes = (size_t)(size - position);
    const int error = gr2_archive_read_at(&file->archive, position, out, bytes);
    return error ? kernel_error(error) : (int64_t)bytes;
}

static int ps4_to_host_flags(uint32_t ps4) {
    const uint32_t acc = ps4 & 3u;
    int host = (acc == 1u) ? O_WRONLY : (acc == 2u) ? O_RDWR : O_RDONLY;
    if (ps4 & UINT32_C(0x0008)) host |= O_APPEND;
    if (ps4 & UINT32_C(0x0200)) host |= O_CREAT;
    if (ps4 & UINT32_C(0x0400)) host |= O_TRUNC;
    if (ps4 & UINT32_C(0x0800)) host |= O_EXCL;
    return host;
}

int32_t gr2_kernel_open(const char *path, int32_t flags, uint32_t mode) {
    (void)mode;
    /* FreeBSD/PS4 O_NONBLOCK, locking, sync, symlink, O_DIRECT, O_DIRECTORY and O_CLOEXEC. */
    static const uint32_t allowed = UINT32_C(0x00000004) | UINT32_C(0x00000010) |
        UINT32_C(0x00000020) | UINT32_C(0x00000080) | UINT32_C(0x00000100) |
        UINT32_C(0x00010000) | UINT32_C(0x00020000) | UINT32_C(0x00100000);
    static const uint32_t write_flags = UINT32_C(0x00000e0b);
    if ((uint32_t)flags & ~(allowed | write_flags)) return kernel_error(EINVAL);
    char local[512];
    bool writable = false;
    pthread_mutex_lock(&file_mutex);
    int code = local_path_ex(path, local, sizeof(local), &writable);
    if (!code && !writable && ((uint32_t)flags & write_flags)) code = EROFS;
    int result = -1;
    if (!code) {
        int index;
        for (index = GR2_FD_FIRST; index < GR2_FD_COUNT && file_slot(index); ++index) {}
        if (index == GR2_FD_COUNT) {
            code = EMFILE;
        } else {
            struct FileSlot *slot = &files[index];
            struct stat info;
            const int st_rc = stat(local, &info);
            if (st_rc == 0 && S_ISDIR(info.st_mode)) {
                slot->directory = opendir(local);
                if (!slot->directory) code = errno;
                else {
                    slot->directory_info = info;
                    slot->dir_path = strdup(local);
                    slot->is_app0_root = (app_root && strcmp(local, app_root) == 0);
                    slot->virtual_index = 0;
                    slot->seen_aliases = 0;
                }
            } else if ((uint32_t)flags & UINT32_C(0x00020000)) {
                code = st_rc == 0 ? ENOTDIR : errno;
            } else if (writable) {
                slot->fd = open(local, ps4_to_host_flags((uint32_t)flags), 0666);
                if (slot->fd < 0) code = errno;
            } else if (st_rc < 0) {
                code = errno;
            } else if (is_args_txt_path(path) && S_ISREG(info.st_mode)) {
                code = build_filtered_args(local, &slot->mem_data, &slot->mem_size);
                if (!code) {
                    slot->fd = -1;
                    slot->mem_pos = 0;
                    slot->mem_info = info;
                    slot->mem_info.st_size = (off_t)slot->mem_size;
                    slot->mem_info.st_blocks =
                        (blkcnt_t)(slot->mem_size / 512 + (slot->mem_size % 512 != 0));
                }
            } else {
                code = open_file(local, &info, slot);
            }
            if (!code) result = index;
        }
    }
    void (*notification)(const char *, int) = report_open;
    pthread_mutex_unlock(&file_mutex);
    if (notification && path) notification(path, code);
    return code ? kernel_error(code) : result;
}

int32_t gr2_kernel_close(int32_t fd) {
    pthread_mutex_lock(&file_mutex);
    struct FileSlot *slot = file_slot(fd);
    int code = 0;
    if (!slot) {
        code = EBADF;
    } else if (slot->in_flight > 0) {
        slot->closing = true;
    } else if (close_slot(slot) < 0) {
        code = errno;
    }
    pthread_mutex_unlock(&file_mutex);
    return code ? kernel_error(code) : 0;
}

#ifdef __SWITCH__
static int64_t read_direct_fs(FsFile *f, uint64_t size, int64_t position, void *out, size_t bytes) {
    if (position < 0) return kernel_error(EINVAL);
    if ((uint64_t)position >= size || bytes == 0) return 0;
    if (bytes > size - (uint64_t)position) bytes = (size_t)(size - (uint64_t)position);
    size_t done = 0;
    uint64_t total_us = 0;
    while (done < bytes) {
        u64 got = 0;
        const u64 t0 = armGetSystemTick();
        const Result rc = fsFileRead(f, (s64)((uint64_t)position + done),
                                     (uint8_t *)out + done, (u64)(bytes - done),
                                     FsReadOption_None, &got);
        total_us += armTicksToNs(armGetSystemTick() - t0) / 1000u;
        if (R_FAILED(rc)) return kernel_error(EIO);
        if (got == 0) break;
        done += (size_t)got;
    }
    gr2_archive_record_raw_io(bytes, done, total_us);
    return (int64_t)done;
}
#endif

static void finish_slot_io(struct FileSlot *slot) {
    pthread_mutex_lock(&file_mutex);
    if (slot->in_flight > 0) --slot->in_flight;
    if (slot->closing && slot->in_flight == 0)
        close_slot(slot);
    pthread_mutex_unlock(&file_mutex);
}

int64_t gr2_kernel_read(int32_t fd, void *out, size_t bytes) {
    if (bytes && !out) return kernel_error(EFAULT);
    if (bytes > PTRDIFF_MAX) return kernel_error(EINVAL);
    pthread_mutex_lock(&file_mutex);
    struct FileSlot *slot = file_slot(fd);
    if (slot && slot->mem_data) {
        const size_t remaining = slot->mem_pos < slot->mem_size ? slot->mem_size - slot->mem_pos : 0;
        const size_t avail = bytes < remaining ? bytes : remaining;
        if (avail) {
            memcpy(out, slot->mem_data + slot->mem_pos, avail);
            slot->mem_pos += avail;
        }
        pthread_mutex_unlock(&file_mutex);
        return (int64_t)avail;
    }
#ifdef __SWITCH__
    if (slot && (slot->split || slot->has_direct_fs)) {
        const bool is_split = slot->split != NULL;
        ++slot->in_flight;
        pthread_mutex_unlock(&file_mutex);
        pthread_mutex_lock(&slot->io_lock);
        int64_t count;
        if (is_split) {
            struct SplitFile *file = slot->split;
            count = read_split(file, out, bytes, file->position);
            if (count > 0) file->position += (uint64_t)count;
        } else {
            count = read_direct_fs(&slot->direct_fs, slot->direct_size, slot->direct_pos, out, bytes);
            if (count > 0) slot->direct_pos += count;
        }
        pthread_mutex_unlock(&slot->io_lock);
        finish_slot_io(slot);
        return count;
    }
#else
    if (slot && slot->split) {
        struct SplitFile *file = slot->split;
        ++slot->in_flight;
        pthread_mutex_unlock(&file_mutex);
        pthread_mutex_lock(&slot->io_lock);
        const int64_t count = read_split(file, out, bytes, file->position);
        if (count > 0) file->position += (uint64_t)count;
        pthread_mutex_unlock(&slot->io_lock);
        finish_slot_io(slot);
        return count;
    }
#endif
    const ssize_t count = slot && !slot->directory ? read(slot->fd, out, bytes) : -1;
    const int code = !slot ? EBADF : (slot->directory ? EISDIR : errno);
    pthread_mutex_unlock(&file_mutex);
    return count < 0 ? kernel_error(code) : count;
}

int64_t gr2_kernel_pread(int32_t fd, void *out, size_t bytes, int64_t position) {
    if (bytes && !out) return kernel_error(EFAULT);
    if (position < 0 || bytes > PTRDIFF_MAX) return kernel_error(EINVAL);
    pthread_mutex_lock(&file_mutex);
    struct FileSlot *slot = file_slot(fd);
    if (slot && slot->mem_data) {
        const size_t pos = (size_t)position;
        const size_t remaining = pos < slot->mem_size ? slot->mem_size - pos : 0;
        const size_t avail = bytes < remaining ? bytes : remaining;
        if (avail) memcpy(out, slot->mem_data + pos, avail);
        pthread_mutex_unlock(&file_mutex);
        return (int64_t)avail;
    }
#ifdef __SWITCH__
    if (slot && (slot->split || slot->has_direct_fs)) {
        const bool is_split = slot->split != NULL;
        ++slot->in_flight;
        pthread_mutex_unlock(&file_mutex);
        pthread_mutex_lock(&slot->io_lock);
        int64_t count;
        if (is_split) {
            count = read_split(slot->split, out, bytes, (uint64_t)position);
        } else {
            count = read_direct_fs(&slot->direct_fs, slot->direct_size, position, out, bytes);
        }
        pthread_mutex_unlock(&slot->io_lock);
        finish_slot_io(slot);
        return count;
    }
#else
    if (slot && slot->split) {
        ++slot->in_flight;
        pthread_mutex_unlock(&file_mutex);
        pthread_mutex_lock(&slot->io_lock);
        const int64_t count = read_split(slot->split, out, bytes, (uint64_t)position);
        pthread_mutex_unlock(&slot->io_lock);
        finish_slot_io(slot);
        return count;
    }
#endif
    ssize_t count = -1;
    int code = slot ? EISDIR : EBADF;
    if (slot && !slot->directory) {
        const int native = slot->fd;
#ifdef __SWITCH__
        /* libounce newlib has no pread. Preserve the cursor under the file lock. */
        const off_t original = lseek(native, 0, SEEK_CUR);
        if (original >= 0 && lseek(native, (off_t)position, SEEK_SET) >= 0) {
            count = read(native, out, bytes);
            code = errno;
            if (lseek(native, original, SEEK_SET) < 0) {
                count = -1;
                code = errno;
            }
        } else {
            code = errno;
        }
#else
        count = pread(native, out, bytes, (off_t)position);
        code = errno;
#endif
    }
    pthread_mutex_unlock(&file_mutex);
    return count < 0 ? kernel_error(code) : count;
}

int64_t gr2_kernel_lseek(int32_t fd, int64_t position, int32_t origin) {
    static const int host_origins[] = {SEEK_SET, SEEK_CUR, SEEK_END};
    if (origin < 0 || origin > 2) return kernel_error(EINVAL);
    pthread_mutex_lock(&file_mutex);
    struct FileSlot *slot = file_slot(fd);
    off_t next = -1;
    int code = EBADF;
    if (slot && slot->mem_data) {
        const int64_t base = (int64_t)(origin == 2 ? slot->mem_size :
                                       origin == 1 ? slot->mem_pos : 0);
        code = EINVAL;
        if (position >= -base && (uint64_t)(base + position) <= (uint64_t)INT64_MAX) {
            slot->mem_pos = (size_t)(base + position);
            next = (off_t)slot->mem_pos;
        }
    } else if (slot && slot->split) {
        struct SplitFile *file = slot->split;
        const int64_t base = (int64_t)(origin == 2 ? file->archive.size :
                                       origin == 1 ? file->position : 0);
        code = EINVAL;
        if (position >= -base && position <= INT64_MAX - base) {
            file->position = (uint64_t)(base + position);
            next = (off_t)file->position;
        }
#ifdef __SWITCH__
    } else if (slot && slot->has_direct_fs) {
        const int64_t base = (int64_t)(origin == 2 ? slot->direct_size :
                                       origin == 1 ? slot->direct_pos : 0);
        code = EINVAL;
        if (position >= -base && position <= INT64_MAX - base) {
            slot->direct_pos = base + position;
            next = (off_t)slot->direct_pos;
        }
#endif
    } else if (slot && !slot->directory) {
        next = lseek(slot->fd, (off_t)position, host_origins[origin]);
        code = errno;
    } else if (slot) {
        code = EINVAL;
        if (position == 0 && origin == 0) {
            rewinddir(slot->directory);
            slot->pending = NULL;
            slot->directory_position = 0;
            slot->virtual_index = 0;
            slot->seen_aliases = 0;
            next = 0;
        } else if (position == 0 && origin == 1) {
            next = slot->directory_position;
        }
    }
    pthread_mutex_unlock(&file_mutex);
    return next < 0 ? kernel_error(code) : next;
}

static void copy_stat(struct gr2_kernel_stat *result, const struct stat *state) {
    const struct gr2_kernel_stat output = {
        .device = state->st_dev, .inode = state->st_ino, .mode = state->st_mode,
        .links = state->st_nlink, .uid = state->st_uid, .gid = state->st_gid, .rdev = state->st_rdev,
        .atime_sec = state->st_atime, .mtime_sec = state->st_mtime, .ctime_sec = state->st_ctime,
        .size = state->st_size, .blocks = state->st_blocks, .block_size = state->st_blksize,
    };
    memcpy(result, &output, sizeof(output));
}

int32_t gr2_kernel_stat(const char *path, struct gr2_kernel_stat *result) {
    if (!result) return kernel_error(EFAULT);
    char local[512];
    struct stat state;
    pthread_mutex_lock(&file_mutex);
    int code = local_path(path, local, sizeof(local));
    if (!code && stat(local, &state) < 0) code = errno;
    uint64_t part = 0;
    if (!code) code = split_manifest(local, &state, &part);
    if (!code && is_args_txt_path(path) && S_ISREG(state.st_mode)) {
        char *tmp = NULL;
        size_t sz = 0;
        if (build_filtered_args(local, &tmp, &sz) == 0) {
            state.st_size = (off_t)sz;
            state.st_blocks = (blkcnt_t)(sz / 512 + (sz % 512 != 0));
            free(tmp);
        }
    }
    pthread_mutex_unlock(&file_mutex);
    if (code) return kernel_error(code);
    copy_stat(result, &state);
    return 0;
}

int32_t gr2_kernel_fstat(int32_t fd, struct gr2_kernel_stat *result) {
    if (!result) return kernel_error(EFAULT);
    struct stat state;
    pthread_mutex_lock(&file_mutex);
    const struct FileSlot *slot = file_slot(fd);
    int code = 0;
    if (!slot) code = EBADF;
    else if (slot->directory) state = slot->directory_info;
    else if (slot->mem_data) state = slot->mem_info;
    else if (fstat(slot->fd, &state) < 0) code = errno;
    else if (slot->split) {
        const uint64_t size = slot->split->archive.size;
        state.st_size = (off_t)size;
        state.st_blocks = (blkcnt_t)(size / 512 + (size % 512 != 0));
    }
    pthread_mutex_unlock(&file_mutex);
    if (code) return kernel_error(code);
    copy_stat(result, &state);
    return 0;
}

static bool write_dirent(uint8_t *out, size_t capacity, size_t *written, uint32_t inode,
                         uint8_t d_type, const char *name, size_t length) {
    /* PS4 uses the pre-FreeBSD 12 32-bit inode format. */
    const uint16_t record_size = (uint16_t)((8 + length + 1 + 3) & ~(size_t)3);
    if (record_size > capacity - *written) return false;
    uint8_t *record = out + *written;
    memset(record, 0, record_size);
    memcpy(record, &inode, sizeof(inode));
    memcpy(record + 4, &record_size, sizeof(record_size));
    record[6] = d_type;
    record[7] = (uint8_t)length;
    memcpy(record + 8, name, length);
    *written += record_size;
    return true;
}

static int64_t pack_directory_entries(struct FileSlot *slot, uint8_t *out, size_t capacity) {
    size_t written = 0;
    while (written < capacity) {
        if (!slot->pending) {
            errno = 0;
            slot->pending = readdir(slot->directory);
            if (!slot->pending) {
                if (errno && !written) return kernel_error(errno);
                break;
            }
        }
        const struct dirent *entry = slot->pending;
        const size_t length = strlen(entry->d_name);
        if (length > UINT8_MAX || strncmp(entry->d_name, "._", 2) == 0) {
            slot->pending = NULL;
            continue;
        }
        if (slot->is_app0_root) {
            for (size_t i = 0; i < sizeof(psarc_aliases) / sizeof(*psarc_aliases); ++i) {
                if (strcmp(entry->d_name, psarc_aliases[i].root_name) == 0)
                    slot->seen_aliases |= (UINT32_C(1) << i);
            }
        }
        uint8_t d_type = entry->d_type;
        if ((d_type == DT_LNK || d_type == DT_UNKNOWN) && slot->dir_path) {
            char full[768];
            if (snprintf(full, sizeof(full), "%s/%s", slot->dir_path, entry->d_name) < (int)sizeof(full)) {
                struct stat st;
                if (stat(full, &st) == 0) {
                    if (S_ISDIR(st.st_mode)) d_type = DT_DIR;
                    else if (S_ISREG(st.st_mode)) d_type = DT_REG;
                }
            }
        }
        uint32_t inode = (uint32_t)entry->d_ino;
        if (!inode) inode = (uint32_t)(slot->directory_position + written) + 1;
        if (!write_dirent(out, capacity, &written, inode, d_type, entry->d_name, length))
            break;
        slot->pending = NULL;
    }
    if (slot->is_app0_root && !slot->pending) {
        const size_t alias_count = sizeof(psarc_aliases) / sizeof(*psarc_aliases);
        while (slot->virtual_index < alias_count && written < capacity) {
            const unsigned idx = slot->virtual_index;
            if (slot->seen_aliases & (UINT32_C(1) << idx)) {
                ++slot->virtual_index;
                continue;
            }
            char staged[512];
            struct stat st;
            if (snprintf(staged, sizeof(staged), "%s%s", app_root, psarc_aliases[idx].staged_rel) >= (int)sizeof(staged) ||
                stat(staged, &st) != 0) {
                ++slot->virtual_index;
                continue;
            }
            const size_t length = strlen(psarc_aliases[idx].root_name);
            const uint32_t inode = (uint32_t)(slot->directory_position + written) + 0x1000u + idx;
            if (!write_dirent(out, capacity, &written, inode, DT_REG,
                              psarc_aliases[idx].root_name, length))
                break;
            ++slot->virtual_index;
        }
    }
    return (int64_t)written;
}

int64_t gr2_kernel_write(int32_t fd, const void *buf, size_t bytes) {
    if (bytes && !buf) return kernel_error(EFAULT);
    if (bytes > PTRDIFF_MAX) return kernel_error(EINVAL);
    if (fd == 1 || fd == 2) {
        if (bytes) fwrite(buf, 1, bytes, stderr);
        return (int64_t)bytes;
    }
    pthread_mutex_lock(&file_mutex);
    const struct FileSlot *slot = file_slot(fd);
    const ssize_t count = slot && !slot->directory && !slot->split && !slot->mem_data ? write(slot->fd, buf, bytes) : -1;
    const int code = !slot ? EBADF : (slot->directory ? EISDIR : ((slot->split || slot->mem_data) ? EROFS : errno));
    pthread_mutex_unlock(&file_mutex);
    return count < 0 ? kernel_error(code) : count;
}

int64_t gr2_kernel_pwrite(int32_t fd, const void *buf, size_t bytes, int64_t position) {
    if (bytes && !buf) return kernel_error(EFAULT);
    if (position < 0 || bytes > PTRDIFF_MAX) return kernel_error(EINVAL);
    pthread_mutex_lock(&file_mutex);
    const struct FileSlot *slot = file_slot(fd);
    ssize_t count = -1;
    int code = !slot ? EBADF : (slot->directory ? EISDIR : ((slot->split || slot->mem_data) ? EROFS : 0));
    if (slot && !slot->directory && !slot->split && !slot->mem_data) {
        const int native = slot->fd;
#ifdef __SWITCH__
        const off_t original = lseek(native, 0, SEEK_CUR);
        if (original >= 0 && lseek(native, (off_t)position, SEEK_SET) >= 0) {
            count = write(native, buf, bytes);
            code = errno;
            if (lseek(native, original, SEEK_SET) < 0) {
                count = -1;
                code = errno;
            }
        } else {
            code = errno;
        }
#else
        count = pwrite(native, buf, bytes, (off_t)position);
        code = errno;
#endif
    }
    pthread_mutex_unlock(&file_mutex);
    return count < 0 ? kernel_error(code) : count;
}

int64_t gr2_kernel_getdirentries(int32_t fd, void *out, size_t bytes, int64_t *base) {
    if (!out) return kernel_error(EFAULT);
    if (bytes < 512 || bytes > PTRDIFF_MAX) return kernel_error(EINVAL);
    pthread_mutex_lock(&file_mutex);
    struct FileSlot *slot = file_slot(fd);
    int64_t count;
    if (!slot || !slot->directory) {
        count = kernel_error(slot ? ENOTDIR : EBADF);
    } else {
        const int64_t position = slot->directory_position;
        count = pack_directory_entries(slot, out, bytes);
        if (count >= 0) {
            if (base) memcpy(base, &position, sizeof(position));
            slot->directory_position += count;
        }
    }
    pthread_mutex_unlock(&file_mutex);
    return count;
}

int64_t gr2_kernel_getdents(int32_t fd, void *out, size_t bytes) {
    return gr2_kernel_getdirentries(fd, out, bytes, NULL);
}

int32_t gr2_kernel_mkdir(const char *path, uint32_t mode) {
    (void)mode;
    char local[512];
    bool writable = false;
    pthread_mutex_lock(&file_mutex);
    int code = local_path_ex(path, local, sizeof(local), &writable);
    if (!code && !writable) code = EROFS;
    if (!code && mkdir(local, 0777) < 0) code = errno;
    pthread_mutex_unlock(&file_mutex);
    return code ? kernel_error(code) : 0;
}

int32_t gr2_kernel_unlink(const char *path) {
    char local[512];
    bool writable = false;
    pthread_mutex_lock(&file_mutex);
    int code = local_path_ex(path, local, sizeof(local), &writable);
    if (!code && !writable) code = EROFS;
    if (!code && unlink(local) < 0) code = errno;
    pthread_mutex_unlock(&file_mutex);
    return code ? kernel_error(code) : 0;
}

int32_t gr2_kernel_rename(const char *oldpath, const char *newpath) {
    char old_local[512], new_local[512];
    bool old_w = false, new_w = false;
    pthread_mutex_lock(&file_mutex);
    int code = local_path_ex(oldpath, old_local, sizeof(old_local), &old_w);
    if (!code) code = local_path_ex(newpath, new_local, sizeof(new_local), &new_w);
    if (!code && (!old_w || !new_w)) code = EROFS;
    if (!code && rename(old_local, new_local) < 0) code = errno;
    pthread_mutex_unlock(&file_mutex);
    return code ? kernel_error(code) : 0;
}

int32_t gr2_kernel_rmdir(const char *path) {
    char local[512];
    bool writable = false;
    pthread_mutex_lock(&file_mutex);
    int code = local_path_ex(path, local, sizeof(local), &writable);
    if (!code && !writable) code = EROFS;
    if (!code && rmdir(local) < 0) code = errno;
    pthread_mutex_unlock(&file_mutex);
    return code ? kernel_error(code) : 0;
}

int32_t gr2_kernel_ftruncate(int32_t fd, int64_t length) {
    if (length < 0) return kernel_error(EINVAL);
    pthread_mutex_lock(&file_mutex);
    const struct FileSlot *slot = file_slot(fd);
    int code = !slot ? EBADF : (slot->directory ? EISDIR : ((slot->split || slot->mem_data) ? EROFS : 0));
    if (!code && ftruncate(slot->fd, (off_t)length) < 0) code = errno;
    pthread_mutex_unlock(&file_mutex);
    return code ? kernel_error(code) : 0;
}

int32_t gr2_kernel_truncate(const char *path, int64_t length) {
    if (length < 0) return kernel_error(EINVAL);
    char local[512];
    bool writable = false;
    pthread_mutex_lock(&file_mutex);
    int code = local_path_ex(path, local, sizeof(local), &writable);
    if (!code && !writable) code = EROFS;
    if (!code) {
        const int fd = open(local, O_WRONLY);
        if (fd < 0) code = errno;
        else {
            if (ftruncate(fd, (off_t)length) < 0) code = errno;
            close(fd);
        }
    }
    pthread_mutex_unlock(&file_mutex);
    return code ? kernel_error(code) : 0;
}

int32_t gr2_kernel_fsync(int32_t fd) {
    pthread_mutex_lock(&file_mutex);
    const struct FileSlot *slot = file_slot(fd);
    int code = !slot ? EBADF : (slot->directory ? EISDIR : 0);
    if (!code && !slot->split && !slot->mem_data && fsync(slot->fd) < 0) code = errno;
    pthread_mutex_unlock(&file_mutex);
    return code ? kernel_error(code) : 0;
}

size_t gr2_app0_format_io_stats(char *buf, size_t cap) {
    if (!buf || !cap) return 0;
    struct gr2_io_stats st;
    gr2_archive_get_io_stats(&st);
    const double req_mb = (double)st.req_bytes / (1024.0 * 1024.0);
    const double raw_mb = (double)st.raw_bytes / (1024.0 * 1024.0);
    const double hit_pct = st.req_reads ? (100.0 * (double)st.cache_hits / (double)st.req_reads) : 0.0;
    const double raw_s = (double)st.raw_us / 1000000.0;
    const double mbps = raw_s > 0.0001 ? (raw_mb / raw_s) : 0.0;
    const double avg_ms = st.raw_reads ? ((double)st.raw_us / 1000.0 / (double)st.raw_reads) : 0.0;
    const double max_ms = (double)st.max_raw_us / 1000.0;
    const char *backing_str = st.cache_backing == 1 ? "phys" :
                              st.cache_backing == 2 ? "heap" : "off";
    const unsigned cache_mb = (unsigned)(st.cache_bytes >> 20);
    const int n = snprintf(buf, cap,
                           "io: req=%llu (%.1f MB) cache_hit=%llu (%.1f%%) cache=%uMB(%s) "
                           "raw=%llu (%.1f MB) sd_speed=%.1f MB/s avg=%.2fms max=%.2fms part_opens=%llu\n",
                           (unsigned long long)st.req_reads, req_mb,
                           (unsigned long long)st.cache_hits, hit_pct,
                           cache_mb, backing_str,
                           (unsigned long long)st.raw_reads, raw_mb,
                           mbps, avg_ms, max_ms,
                           (unsigned long long)st.part_opens);
    if (n <= 0) return 0;
    return (size_t)n < cap ? (size_t)n : cap - 1u;
}

void gr2_app0_get_io_summary(double *sd_mbps, double *hit_pct, double *req_mb) {
    struct gr2_io_stats st;
    gr2_archive_get_io_stats(&st);
    const double r_mb = (double)st.req_bytes / (1024.0 * 1024.0);
    const double raw_mb = (double)st.raw_bytes / (1024.0 * 1024.0);
    const double h_pct = st.req_reads ? (100.0 * (double)st.cache_hits / (double)st.req_reads) : 0.0;
    const double raw_s = (double)st.raw_us / 1000000.0;
    const double mbps = raw_s > 0.0001 ? (raw_mb / raw_s) : 0.0;
    if (sd_mbps) *sd_mbps = mbps;
    if (hit_pct) *hit_pct = h_pct;
    if (req_mb) *req_mb = r_mb;
}

