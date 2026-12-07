#ifndef GR2_ARCHIVE_H
#define GR2_ARCHIVE_H

#include <stdint.h>
#include <stdio.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

#define GR2_ARCHIVE_MAX_PARTS 32
#define GR2_ARCHIVE_CACHE_BLOCK (128u * 1024u)
#define GR2_ARCHIVE_CACHE_MAX_READ (1024u * 1024u)

struct gr2_archive {
    const char *path;
    uint64_t size;
    uint64_t part_size; /* Zero uses one regular archive file. */
#ifdef __SWITCH__
    FsFile parts[GR2_ARCHIVE_MAX_PARTS];
    uint8_t part_open[GR2_ARCHIVE_MAX_PARTS];
    uint64_t part_sizes[GR2_ARCHIVE_MAX_PARTS];
#else
    FILE *parts[GR2_ARCHIVE_MAX_PARTS];
#endif
    uint8_t *io_buf;
    uint64_t path_hash;
};

struct gr2_io_stats {
    uint64_t req_reads;
    uint64_t req_bytes;
    uint64_t cache_hits;
    uint64_t raw_reads;
    uint64_t raw_bytes;
    uint64_t raw_us;
    uint64_t max_raw_us;
    uint64_t part_opens;
    uint64_t cache_bytes;
    uint32_t cache_slots;
    uint32_t cache_backing;
};

/* Initialize with the original archive path and exact bytes from the manifest. */
int gr2_archive_read_at(struct gr2_archive *archive, uint64_t offset, void *output, size_t bytes);
void gr2_archive_close(struct gr2_archive *archive);
void gr2_archive_shutdown(void);
void gr2_archive_get_io_stats(struct gr2_io_stats *out);
void gr2_archive_record_raw_io(uint64_t req_bytes, uint64_t raw_bytes, uint64_t elapsed_us);

#endif
