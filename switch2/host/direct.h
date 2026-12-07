#ifndef GR_DIRECT_MEMORY_H
#define GR_DIRECT_MEMORY_H

#include <stdint.h>

#define GR_PS4_PAGE 0x4000ULL
#define GR_DIRECT_BLOCKS 256
#define GR_ORBIS_EINVAL UINT32_C(0x80020016)
#define GR_ORBIS_EAGAIN UINT32_C(0x80020023)
#define GR_ORBIS_ENOMEM UINT32_C(0x8002000c)

struct GrDirectBlock {
    uint64_t start;
    uint64_t size;
};

struct GrDirectPool {
    uint64_t size;
    struct GrDirectBlock blocks[GR_DIRECT_BLOCKS];
};

uint32_t gr_direct_allocate(struct GrDirectPool *pool, uint64_t low, uint64_t high,
                            uint64_t length, uint64_t alignment, uint64_t type, uint64_t *result);

#endif
