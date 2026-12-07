#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#include "gr2_archive.h"

#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef __SWITCH__
#include <switch.h>
#include <switch2/memory/heap.h>
#endif

_Static_assert(sizeof(off_t) >= 8, "Archive offsets require a 64-bit off_t");

#define GR2_CACHE_INVALID UINT32_MAX
#define GR2_CACHE_MAX_BUCKETS 4096u

struct gr2_cache_entry {
    uint64_t key_hi;
    uint64_t key_lo;
    uint32_t len;
    uint32_t lru_prev;
    uint32_t lru_next;
    uint32_t hash_next;
};

struct gr2_global_cache {
    bool init_attempted;
    uint8_t *pool;
    uint64_t pool_bytes;
    uint32_t slot_count;
    uint32_t bucket_count;
    uint32_t backing; /* 0 = none, 1 = Switch 2 svcMapPhysicalMemory, 2 = malloc heap */
#ifdef __SWITCH__
    VirtmemReservation *reservation;
#endif
    struct gr2_cache_entry *entries;
    uint32_t *buckets;
    uint32_t lru_head;
    uint32_t lru_tail;
    uint32_t free_head;
};

static _Atomic uint64_t g_io_req_reads;
static _Atomic uint64_t g_io_req_bytes;
static _Atomic uint64_t g_io_cache_hits;
static _Atomic uint64_t g_io_raw_reads;
static _Atomic uint64_t g_io_raw_bytes;
static _Atomic uint64_t g_io_raw_us;
static _Atomic uint64_t g_io_max_raw_us;
static _Atomic uint64_t g_io_part_opens;
static _Atomic uint64_t g_io_cache_bytes;
static _Atomic uint32_t g_io_cache_slots;
static _Atomic uint32_t g_io_cache_backing;

static pthread_mutex_t g_archive_cache_lock = PTHREAD_MUTEX_INITIALIZER;
static struct gr2_global_cache g_cache = {
    .lru_head = GR2_CACHE_INVALID,
    .lru_tail = GR2_CACHE_INVALID,
    .free_head = GR2_CACHE_INVALID,
};

static void record_max_us(uint64_t elapsed_us) {
    uint64_t prev = atomic_load_explicit(&g_io_max_raw_us, memory_order_relaxed);
    while (elapsed_us > prev &&
           !atomic_compare_exchange_weak_explicit(&g_io_max_raw_us, &prev, elapsed_us,
                                                  memory_order_relaxed, memory_order_relaxed)) {
    }
}

void gr2_archive_record_raw_io(uint64_t req_bytes, uint64_t raw_bytes, uint64_t elapsed_us) {
    atomic_fetch_add_explicit(&g_io_req_reads, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_io_req_bytes, req_bytes, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_io_raw_reads, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_io_raw_bytes, raw_bytes, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_io_raw_us, elapsed_us, memory_order_relaxed);
    record_max_us(elapsed_us);
}

void gr2_archive_get_io_stats(struct gr2_io_stats *out) {
    if (!out) return;
    out->req_reads = atomic_load_explicit(&g_io_req_reads, memory_order_relaxed);
    out->req_bytes = atomic_load_explicit(&g_io_req_bytes, memory_order_relaxed);
    out->cache_hits = atomic_load_explicit(&g_io_cache_hits, memory_order_relaxed);
    out->raw_reads = atomic_load_explicit(&g_io_raw_reads, memory_order_relaxed);
    out->raw_bytes = atomic_load_explicit(&g_io_raw_bytes, memory_order_relaxed);
    out->raw_us = atomic_load_explicit(&g_io_raw_us, memory_order_relaxed);
    out->max_raw_us = atomic_load_explicit(&g_io_max_raw_us, memory_order_relaxed);
    out->part_opens = atomic_load_explicit(&g_io_part_opens, memory_order_relaxed);
    out->cache_bytes = atomic_load_explicit(&g_io_cache_bytes, memory_order_relaxed);
    out->cache_slots = atomic_load_explicit(&g_io_cache_slots, memory_order_relaxed);
    out->cache_backing = atomic_load_explicit(&g_io_cache_backing, memory_order_relaxed);
}

static uint64_t mix64(uint64_t x) {
    x += UINT64_C(0x9e3779b97f4a7c15);
    x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);
    return x ^ (x >> 31);
}

static uint64_t archive_key(struct gr2_archive *archive) {
    if (archive->path_hash != 0) {
        return archive->path_hash;
    }
    uint64_t h = UINT64_C(14695981039346656037);
    if (archive->path) {
        for (const unsigned char *p = (const unsigned char *)archive->path; *p; ++p) {
            h ^= *p;
            h *= UINT64_C(1099511628211);
        }
    }
    h ^= mix64(archive->size);
    h = mix64(h ^ archive->part_size);
    if (h == 0) h = 1;
    archive->path_hash = h;
    return h;
}

static uint32_t hash_bucket_idx(uint64_t key_hi, uint64_t key_lo, uint32_t bucket_count) {
    const uint64_t h = mix64(key_hi ^ (key_lo * UINT64_C(0x9e3779b97f4a7c15)));
    return (uint32_t)(h & (uint64_t)(bucket_count - 1u));
}

static void lru_unlink_locked(uint32_t slot) {
    struct gr2_cache_entry *e = &g_cache.entries[slot];
    const uint32_t prev = e->lru_prev;
    const uint32_t next = e->lru_next;
    if (prev != GR2_CACHE_INVALID) {
        g_cache.entries[prev].lru_next = next;
    } else if (g_cache.lru_head == slot) {
        g_cache.lru_head = next;
    }
    if (next != GR2_CACHE_INVALID) {
        g_cache.entries[next].lru_prev = prev;
    } else if (g_cache.lru_tail == slot) {
        g_cache.lru_tail = prev;
    }
    e->lru_prev = GR2_CACHE_INVALID;
    e->lru_next = GR2_CACHE_INVALID;
}

static void lru_push_front_locked(uint32_t slot) {
    struct gr2_cache_entry *e = &g_cache.entries[slot];
    e->lru_prev = GR2_CACHE_INVALID;
    e->lru_next = g_cache.lru_head;
    if (g_cache.lru_head != GR2_CACHE_INVALID) {
        g_cache.entries[g_cache.lru_head].lru_prev = slot;
    } else {
        g_cache.lru_tail = slot;
    }
    g_cache.lru_head = slot;
}

static uint32_t hash_find_locked(uint64_t key_hi, uint64_t key_lo) {
    const uint32_t b = hash_bucket_idx(key_hi, key_lo, g_cache.bucket_count);
    uint32_t cur = g_cache.buckets[b];
    while (cur != GR2_CACHE_INVALID) {
        const struct gr2_cache_entry *e = &g_cache.entries[cur];
        if (e->len > 0 && e->key_hi == key_hi && e->key_lo == key_lo) {
            return cur;
        }
        cur = e->hash_next;
    }
    return GR2_CACHE_INVALID;
}

static void hash_remove_locked(uint32_t slot) {
    struct gr2_cache_entry *e = &g_cache.entries[slot];
    const uint32_t b = hash_bucket_idx(e->key_hi, e->key_lo, g_cache.bucket_count);
    uint32_t *link = &g_cache.buckets[b];
    while (*link != GR2_CACHE_INVALID) {
        if (*link == slot) {
            *link = e->hash_next;
            e->hash_next = GR2_CACHE_INVALID;
            return;
        }
        link = &g_cache.entries[*link].hash_next;
    }
}

static void hash_insert_locked(uint32_t slot) {
    struct gr2_cache_entry *e = &g_cache.entries[slot];
    const uint32_t b = hash_bucket_idx(e->key_hi, e->key_lo, g_cache.bucket_count);
    e->hash_next = g_cache.buckets[b];
    g_cache.buckets[b] = slot;
}

#ifdef __SWITCH__
static void *find_alias_64k(uint64_t length) {
    uint64_t base = 0, size = 0;
    if (R_FAILED(svcGetInfo(&base, InfoType_AliasRegionAddress, CUR_PROCESS_HANDLE, 0)) ||
        R_FAILED(svcGetInfo(&size, InfoType_AliasRegionSize, CUR_PROCESS_HANDLE, 0)) ||
        size > UINT64_MAX - base) {
        return NULL;
    }
    const uint64_t end = base + size;
    const uint64_t align_mask = (UINT64_C(64) << 10) - 1u;
    uint64_t cursor = base;
    while (cursor < end) {
        MemoryInfo info;
        uint32_t page = 0;
        if (R_FAILED(svcQueryMemory(&info, &page, cursor)) || info.addr + info.size <= cursor) {
            return NULL;
        }
        uint64_t free_end = info.addr + info.size;
        if (free_end > end) free_end = end;
        const uint64_t candidate = (cursor + align_mask) & ~align_mask;
        if (info.type == MemType_Unmapped && candidate >= cursor && candidate < free_end &&
            length <= free_end - candidate) {
            return (void *)(uintptr_t)candidate;
        }
        cursor = free_end;
    }
    return NULL;
}

static bool try_alloc_phys_cache(uint64_t bytes, uint8_t **pool_out, VirtmemReservation **res_out) {
    if (!envIsSyscallHinted(0x2c) || !envIsSyscallHinted(0x2d)) return false;
    virtmemLock();
    void *address = find_alias_64k(bytes);
    VirtmemReservation *reserved = address ? virtmemAddReservation(address, bytes) : NULL;
    if (reserved) {
        const Result rc = svcMapPhysicalMemory(address, bytes);
        if (R_SUCCEEDED(rc)) {
            virtmemUnlock();
            *pool_out = (uint8_t *)address;
            *res_out = reserved;
            return true;
        }
        virtmemRemoveReservation(reserved);
    }
    virtmemUnlock();
    return false;
}
#endif

static uint32_t next_pow2_clamped(uint32_t n) {
    uint32_t p = 16u;
    while (p < n && p < GR2_CACHE_MAX_BUCKETS) {
        p <<= 1;
    }
    if (p > GR2_CACHE_MAX_BUCKETS) p = GR2_CACHE_MAX_BUCKETS;
    return p;
}

static void global_cache_release_pool_locked(void) {
    if (g_cache.pool) {
#ifdef __SWITCH__
        if (g_cache.backing == 1) {
            svcUnmapPhysicalMemory(g_cache.pool, g_cache.pool_bytes);
            if (g_cache.reservation) {
                virtmemLock();
                virtmemRemoveReservation(g_cache.reservation);
                virtmemUnlock();
            }
        } else {
            free(g_cache.pool);
        }
        g_cache.reservation = NULL;
#else
        free(g_cache.pool);
#endif
        g_cache.pool = NULL;
    }
}

static void global_cache_init_locked(void) {
    if (g_cache.init_attempted) return;
    g_cache.init_attempted = true;

    uint8_t *pool = NULL;
    uint64_t pool_bytes = 0;
    uint32_t slot_count = 0;
    uint32_t backing = 0;

#ifdef __SWITCH__
    VirtmemReservation *reservation = NULL;
    uint64_t total = 0, used = 0;
    const uint64_t reserve = UINT64_C(224) << 20;
    if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalNonSystemMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        R_SUCCEEDED(svcGetInfo(&used, InfoType_UsedNonSystemMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        total > used) {
        const uint64_t avail = total - used;
        static const uint32_t cand_mb[] = {256u, 192u, 128u, 64u};
        for (size_t i = 0; i < sizeof(cand_mb) / sizeof(cand_mb[0]); ++i) {
            const uint64_t cand_bytes = (uint64_t)cand_mb[i] << 20;
            if (avail >= cand_bytes + reserve &&
                try_alloc_phys_cache(cand_bytes, &pool, &reservation)) {
                pool_bytes = cand_bytes;
                slot_count = (uint32_t)(cand_bytes / GR2_ARCHIVE_CACHE_BLOCK);
                backing = 1;
                break;
            }
        }
    }
    if (!pool) {
        const uint64_t heap_free = heapGetFreeSize();
        uint32_t fallback_mb = 4u;
        if (heap_free >= (UINT64_C(1024) << 20)) {
            fallback_mb = 64u;
        } else if (heap_free >= (UINT64_C(512) << 20)) {
            fallback_mb = 32u;
        }
        static const uint32_t heap_cand_mb[] = {64u, 32u, 4u};
        for (size_t i = 0; i < sizeof(heap_cand_mb) / sizeof(heap_cand_mb[0]); ++i) {
            if (heap_cand_mb[i] > fallback_mb) continue;
            const uint64_t cand_bytes = (uint64_t)heap_cand_mb[i] << 20;
            pool = malloc((size_t)cand_bytes);
            if (pool) {
                pool_bytes = cand_bytes;
                slot_count = (uint32_t)(cand_bytes / GR2_ARCHIVE_CACHE_BLOCK);
                backing = 2;
                break;
            }
        }
    }
#else
    const char *env_slots = getenv("GR2_ARCHIVE_CACHE_SLOTS_OVERRIDE");
    if (env_slots && env_slots[0]) {
        unsigned long parsed = strtoul(env_slots, NULL, 10);
        if (parsed > 0 && parsed <= 16384ul) {
            const uint64_t cand_bytes = (uint64_t)parsed * GR2_ARCHIVE_CACHE_BLOCK;
            pool = malloc((size_t)cand_bytes);
            if (pool) {
                pool_bytes = cand_bytes;
                slot_count = (uint32_t)parsed;
                backing = 2;
            }
        }
    }
    if (!pool) {
        static const uint32_t host_cand_slots[] = {1024u, 256u, 32u};
        for (size_t i = 0; i < sizeof(host_cand_slots) / sizeof(host_cand_slots[0]); ++i) {
            const uint64_t cand_bytes = (uint64_t)host_cand_slots[i] * GR2_ARCHIVE_CACHE_BLOCK;
            pool = malloc((size_t)cand_bytes);
            if (pool) {
                pool_bytes = cand_bytes;
                slot_count = host_cand_slots[i];
                backing = 2;
                break;
            }
        }
    }
#endif

    if (!pool || slot_count == 0) {
        return;
    }

    const uint32_t bucket_count = next_pow2_clamped(slot_count * 2u);
    struct gr2_cache_entry *entries = calloc(slot_count, sizeof(*entries));
    uint32_t *buckets = malloc((size_t)bucket_count * sizeof(*buckets));
    if (!entries || !buckets) {
        free(entries);
        free(buckets);
        g_cache.pool = pool;
        g_cache.pool_bytes = pool_bytes;
        g_cache.backing = backing;
#ifdef __SWITCH__
        g_cache.reservation = reservation;
#endif
        global_cache_release_pool_locked();
        g_cache.pool_bytes = 0;
        g_cache.backing = 0;
        return;
    }

    for (uint32_t i = 0; i < bucket_count; ++i) {
        buckets[i] = GR2_CACHE_INVALID;
    }
    for (uint32_t i = 0; i < slot_count; ++i) {
        entries[i].lru_prev = GR2_CACHE_INVALID;
        entries[i].lru_next = (i + 1u < slot_count) ? (i + 1u) : GR2_CACHE_INVALID;
        entries[i].hash_next = GR2_CACHE_INVALID;
    }

    g_cache.pool = pool;
    g_cache.pool_bytes = pool_bytes;
    g_cache.slot_count = slot_count;
    g_cache.bucket_count = bucket_count;
    g_cache.backing = backing;
#ifdef __SWITCH__
    g_cache.reservation = reservation;
#endif
    g_cache.entries = entries;
    g_cache.buckets = buckets;
    g_cache.lru_head = GR2_CACHE_INVALID;
    g_cache.lru_tail = GR2_CACHE_INVALID;
    g_cache.free_head = 0u;

    atomic_store_explicit(&g_io_cache_bytes, pool_bytes, memory_order_relaxed);
    atomic_store_explicit(&g_io_cache_slots, slot_count, memory_order_relaxed);
    atomic_store_explicit(&g_io_cache_backing, backing, memory_order_relaxed);
}

void gr2_archive_close(struct gr2_archive *archive) {
    if (!archive) return;
#ifdef __SWITCH__
    for (size_t i = 0; i < GR2_ARCHIVE_MAX_PARTS; ++i) {
        if (archive->part_open[i]) {
            fsFileClose(&archive->parts[i]);
            archive->part_open[i] = 0;
            archive->part_sizes[i] = 0;
        }
    }
#else
    for (size_t i = 0; i < GR2_ARCHIVE_MAX_PARTS; ++i) {
        if (archive->parts[i]) {
            fclose(archive->parts[i]);
            archive->parts[i] = NULL;
        }
    }
#endif
    free(archive->io_buf);
    archive->io_buf = NULL;
    archive->path_hash = 0;
}

void gr2_archive_shutdown(void) {
    pthread_mutex_lock(&g_archive_cache_lock);
    free(g_cache.entries);
    free(g_cache.buckets);
    g_cache.entries = NULL;
    g_cache.buckets = NULL;
    global_cache_release_pool_locked();
    g_cache = (struct gr2_global_cache){
        .lru_head = GR2_CACHE_INVALID,
        .lru_tail = GR2_CACHE_INVALID,
        .free_head = GR2_CACHE_INVALID,
    };
    atomic_store_explicit(&g_io_cache_bytes, 0, memory_order_relaxed);
    atomic_store_explicit(&g_io_cache_slots, 0, memory_order_relaxed);
    atomic_store_explicit(&g_io_cache_backing, 0, memory_order_relaxed);
    pthread_mutex_unlock(&g_archive_cache_lock);
}

static int open_part(struct gr2_archive *archive, uint64_t part) {
    if (part >= GR2_ARCHIVE_MAX_PARTS) return EINVAL;
#ifdef __SWITCH__
    if (archive->part_open[part]) return 0;
#else
    if (archive->parts[part]) return 0;
#endif
    char path[4096];
    const char *name = archive->path;
    uint64_t size = archive->size;
    if (archive->part_size) {
        int count = snprintf(path, sizeof(path), "%s.part%04" PRIu64, name, part);
        if (count < 0 || (size_t)count >= sizeof(path)) return ENAMETOOLONG;
        name = path;
        size -= part * archive->part_size;
        if (size > archive->part_size) size = archive->part_size;
    }
#ifdef __SWITCH__
    FsFileSystem *fs = NULL;
    char fs_path[FS_MAX_PATH];
    if (fsdevTranslatePath(name, &fs, fs_path) != 0 || !fs) return ENOENT;
    FsFile f = {0};
    if (R_FAILED(fsFsOpenFile(fs, fs_path, FsOpenMode_Read, &f))) return ENOENT;
    s64 actual_size = 0;
    if (R_FAILED(fsFileGetSize(&f, &actual_size)) || actual_size < 0 ||
        (uint64_t)actual_size != size) {
        fsFileClose(&f);
        return EINVAL;
    }
    archive->parts[part] = f;
    archive->part_open[part] = 1;
    archive->part_sizes[part] = (uint64_t)actual_size;
#else
    FILE *stream = fopen(name, "rb");
    if (!stream) return errno;
    struct stat state;
    if (fstat(fileno(stream), &state) != 0 || state.st_size < 0 ||
        (uint64_t)state.st_size != size) {
        fclose(stream);
        return EINVAL;
    }
    archive->parts[part] = stream;
#endif
    atomic_fetch_add_explicit(&g_io_part_opens, 1, memory_order_relaxed);
    return 0;
}

static int read_raw_parts(struct gr2_archive *archive, uint64_t offset, void *output, size_t bytes) {
    unsigned char *destination = output;
    size_t remaining = bytes;
    uint64_t total_us = 0;
    size_t raw_chunks = 0;
    while (remaining) {
        const uint64_t part = archive->part_size ? offset / archive->part_size : 0;
        const uint64_t part_offset = archive->part_size ? offset % archive->part_size : offset;
        size_t count = remaining;
        if (archive->part_size && archive->part_size - part_offset < count) {
            count = (size_t)(archive->part_size - part_offset);
        }
        const int error = open_part(archive, part);
        if (error) return error;
#ifdef __SWITCH__
        size_t chunk_done = 0;
        while (chunk_done < count) {
            u64 got = 0;
            const u64 t0 = armGetSystemTick();
            const Result rc = fsFileRead(&archive->parts[part],
                                         (s64)(part_offset + chunk_done),
                                         destination + chunk_done,
                                         (u64)(count - chunk_done),
                                         FsReadOption_None, &got);
            const u64 elapsed_us = armTicksToNs(armGetSystemTick() - t0) / 1000u;
            total_us += elapsed_us;
            record_max_us(elapsed_us);
            ++raw_chunks;
            if (R_FAILED(rc) || got == 0) return EIO;
            chunk_done += (size_t)got;
        }
#else
        if (part_offset > INT64_MAX || fseeko(archive->parts[part], (off_t)part_offset, SEEK_SET) != 0 ||
            fread(destination, 1, count, archive->parts[part]) != count) {
            return EIO;
        }
        ++raw_chunks;
#endif
        offset += count;
        destination += count;
        remaining -= count;
    }
    atomic_fetch_add_explicit(&g_io_raw_reads, raw_chunks, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_io_raw_bytes, bytes, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_io_raw_us, total_us, memory_order_relaxed);
    return 0;
}

int gr2_archive_read_at(struct gr2_archive *archive, uint64_t offset, void *output, size_t bytes) {
    if (!archive || offset > archive->size || bytes > archive->size - offset) return EINVAL;
    if (bytes == 0) return 0;
    atomic_fetch_add_explicit(&g_io_req_reads, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_io_req_bytes, bytes, memory_order_relaxed);
    if (bytes > GR2_ARCHIVE_CACHE_MAX_READ) {
        return read_raw_parts(archive, offset, output, bytes);
    }
    if (!archive->io_buf) {
        archive->io_buf = malloc(GR2_ARCHIVE_CACHE_BLOCK);
    }
    if (!archive->io_buf) {
        return read_raw_parts(archive, offset, output, bytes);
    }
    const uint64_t key_hi = archive_key(archive);
    unsigned char *dst = output;
    uint64_t cur_off = offset;
    size_t left = bytes;
    bool all_hit = true;
    while (left > 0) {
        const uint64_t blk_off = cur_off & ~((uint64_t)GR2_ARCHIVE_CACHE_BLOCK - 1u);
        const size_t in_blk = (size_t)(cur_off - blk_off);

        pthread_mutex_lock(&g_archive_cache_lock);
        if (!g_cache.init_attempted) {
            global_cache_init_locked();
        }
        if (!g_cache.pool) {
            pthread_mutex_unlock(&g_archive_cache_lock);
            return read_raw_parts(archive, cur_off, dst, left);
        }
        const uint32_t hit = hash_find_locked(key_hi, blk_off);
        if (hit != GR2_CACHE_INVALID) {
            lru_unlink_locked(hit);
            lru_push_front_locked(hit);
            const uint32_t len = g_cache.entries[hit].len;
            if (in_blk >= len) {
                pthread_mutex_unlock(&g_archive_cache_lock);
                return EIO;
            }
            size_t take = (size_t)len - in_blk;
            if (take > left) take = left;
            memcpy(dst, g_cache.pool + (size_t)hit * GR2_ARCHIVE_CACHE_BLOCK + in_blk, take);
            pthread_mutex_unlock(&g_archive_cache_lock);
            dst += take;
            cur_off += take;
            left -= take;
            continue;
        }
        pthread_mutex_unlock(&g_archive_cache_lock);

        all_hit = false;
        uint64_t fill = archive->size - blk_off;
        if (fill > GR2_ARCHIVE_CACHE_BLOCK) fill = GR2_ARCHIVE_CACHE_BLOCK;
        const int error = read_raw_parts(archive, blk_off, archive->io_buf, (size_t)fill);
        if (error) {
            return error;
        }
        if (in_blk >= fill) {
            return EIO;
        }
        size_t take = (size_t)fill - in_blk;
        if (take > left) take = left;
        memcpy(dst, archive->io_buf + in_blk, take);

        pthread_mutex_lock(&g_archive_cache_lock);
        if (g_cache.pool) {
            const uint32_t existing = hash_find_locked(key_hi, blk_off);
            if (existing != GR2_CACHE_INVALID) {
                lru_unlink_locked(existing);
                lru_push_front_locked(existing);
            } else {
                uint32_t slot = GR2_CACHE_INVALID;
                if (g_cache.free_head != GR2_CACHE_INVALID) {
                    slot = g_cache.free_head;
                    g_cache.free_head = g_cache.entries[slot].lru_next;
                    g_cache.entries[slot].lru_next = GR2_CACHE_INVALID;
                } else if (g_cache.lru_tail != GR2_CACHE_INVALID) {
                    slot = g_cache.lru_tail;
                    lru_unlink_locked(slot);
                    hash_remove_locked(slot);
                }
                if (slot != GR2_CACHE_INVALID) {
                    memcpy(g_cache.pool + (size_t)slot * GR2_ARCHIVE_CACHE_BLOCK,
                           archive->io_buf, (size_t)fill);
                    g_cache.entries[slot].key_hi = key_hi;
                    g_cache.entries[slot].key_lo = blk_off;
                    g_cache.entries[slot].len = (uint32_t)fill;
                    hash_insert_locked(slot);
                    lru_push_front_locked(slot);
                }
            }
        }
        pthread_mutex_unlock(&g_archive_cache_lock);

        dst += take;
        cur_off += take;
        left -= take;
    }
    if (all_hit) {
        atomic_fetch_add_explicit(&g_io_cache_hits, 1, memory_order_relaxed);
    }
    return 0;
}
