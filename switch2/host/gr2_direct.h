#ifndef GR2_HORIZON_DIRECT_H
#define GR2_HORIZON_DIRECT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    GR2_DIRECT_NONE,
    GR2_DIRECT_HORIZON_PHYSICAL,
    GR2_DIRECT_HORIZON_HEAP,
    GR2_DIRECT_HOST_MMAP,
};

bool gr2DirectInit(uint64_t aperture);
void gr2DirectClose(void);
uint64_t gr2DirectSize(void);
int32_t gr2DirectAllocate(int64_t start, int64_t end, uint64_t length,
                         uint64_t alignment, int32_t type, uint64_t *physical);
int32_t gr2DirectAllocateMain(uint64_t length, uint64_t alignment, int32_t type, uint64_t *physical);
int32_t gr2DirectMap(void **address, uint64_t length, uint32_t protection,
                    uint32_t flags, uint64_t physical, uint64_t alignment);
int32_t gr2DirectUnmap(void *address, uint64_t length);
int32_t gr2DirectRelease(uint64_t physical, uint64_t length);
bool gr2DirectContains(const void *address, size_t length, unsigned protection);
unsigned gr2DirectBacking(const void *address);

bool gr2FlexInit(uint64_t aperture);
uint64_t gr2FlexAvailable(void);
int32_t gr2FlexMap(void **address, uint64_t length, uint32_t protection, uint32_t flags);
bool gr2FlexContains(const void *address, size_t length, unsigned protection);
int32_t gr2FlexUnmap(void *address, uint64_t length);
#endif

