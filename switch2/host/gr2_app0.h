#ifndef GR2_APP0_H
#define GR2_APP0_H

#include <stdint.h>
#include <stddef.h>

struct gr2_kernel_stat {
    uint32_t device, inode;
    uint16_t mode, links;
    uint32_t uid, gid, rdev;
    int64_t atime_sec, atime_ns, mtime_sec, mtime_ns, ctime_sec, ctime_ns;
    int64_t size, blocks;
    uint32_t block_size, flags, generation;
    int32_t spare;
    int64_t birth_sec, birth_ns;
};

/* Root must be a stable NUL-terminated path with no trailing slash. */
void gr2_app0_init(const char *root, void (*diagnostic)(const char *, int));
void gr2_app0_close(void);
void gr2_app0_set_savedata_mount(const char *mount_point, const char *host_dir);
void gr2_app0_clear_savedata_mount(const char *mount_point);
int32_t gr2_kernel_open(const char *path, int32_t flags, uint32_t mode);
int32_t gr2_kernel_close(int32_t fd);
int64_t gr2_kernel_read(int32_t fd, void *out, size_t bytes);
int64_t gr2_kernel_pread(int32_t fd, void *out, size_t bytes, int64_t position);
int64_t gr2_kernel_write(int32_t fd, const void *buf, size_t bytes);
int64_t gr2_kernel_pwrite(int32_t fd, const void *buf, size_t bytes, int64_t position);
int64_t gr2_kernel_lseek(int32_t fd, int64_t position, int32_t origin);
int64_t gr2_kernel_getdirentries(int32_t fd, void *out, size_t bytes, int64_t *base);
int64_t gr2_kernel_getdents(int32_t fd, void *out, size_t bytes);
int32_t gr2_kernel_stat(const char *path, struct gr2_kernel_stat *result);
int32_t gr2_kernel_fstat(int32_t fd, struct gr2_kernel_stat *result);
int32_t gr2_kernel_mkdir(const char *path, uint32_t mode);
int32_t gr2_kernel_unlink(const char *path);
int32_t gr2_kernel_rename(const char *oldpath, const char *newpath);
int32_t gr2_kernel_rmdir(const char *path);
int32_t gr2_kernel_truncate(const char *path, int64_t length);
int32_t gr2_kernel_ftruncate(int32_t fd, int64_t length);
int32_t gr2_kernel_fsync(int32_t fd);
size_t gr2_app0_format_io_stats(char *buf, size_t cap);
void gr2_app0_get_io_summary(double *sd_mbps, double *hit_pct, double *req_mb);

#endif
