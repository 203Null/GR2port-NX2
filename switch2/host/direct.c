#include "direct.h"

#include <stddef.h>

static uint64_t align_up(uint64_t value, uint64_t alignment) {
    const uint64_t mask = alignment - 1;
    return value > UINT64_MAX - mask ? UINT64_MAX : (value + mask) & ~mask;
}

uint32_t gr_direct_allocate(struct GrDirectPool *pool, uint64_t low, uint64_t high,
                            uint64_t length, uint64_t alignment, uint64_t type, uint64_t *result) {
    if (alignment == 0) alignment = GR_PS4_PAGE;
    if (!result || low > INT64_MAX || high > INT64_MAX || length == 0 || length % GR_PS4_PAGE ||
        alignment < GR_PS4_PAGE || (alignment & (alignment - 1)) != 0 || type > 10) {
        return GR_ORBIS_EINVAL;
    }
    const uint64_t end = high < pool->size ? high : pool->size;
    struct GrDirectBlock *free_slot = NULL;
    for (size_t i = 0; i < GR_DIRECT_BLOCKS; i++) {
        if (pool->blocks[i].size == 0) {
            free_slot = &pool->blocks[i];
            break;
        }
    }
    if (!free_slot) return GR_ORBIS_EAGAIN;
    uint64_t start = align_up(low, alignment);
    while (start < end && length <= end - start) {
        uint64_t after = start;
        for (size_t i = 0; i < GR_DIRECT_BLOCKS; i++) {
            const struct GrDirectBlock *block = &pool->blocks[i];
            if (block->size && block->start < start + length && start < block->start + block->size) {
                const uint64_t block_end = block->start + block->size;
                if (block_end > after) after = block_end;
            }
        }
        if (after == start) {
            *free_slot = (struct GrDirectBlock){start, length};
            *result = start;
            return 0;
        }
        start = align_up(after, alignment);
    }
    return GR_ORBIS_EAGAIN;
}
