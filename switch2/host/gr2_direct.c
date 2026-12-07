/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "gr2_direct.h"
#include "direct.h"

#include <pthread.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifdef __SWITCH__
#include <switch.h>
#include <switch2/memory/heap.h>
#else
#include <sys/mman.h>
#endif

#define GR_ORBIS_EBUSY ((int32_t)UINT32_C(0x80020010))
#define GR_ORBIS_EIO ((int32_t)UINT32_C(0x80020005))

struct Gr2DirectMapping {
    void *address;
    uint64_t physical, size;
    unsigned backing, cpu_protection;
    bool flexible;
#ifdef __SWITCH__
    VirtmemReservation *reservation;
#endif
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct GrDirectPool pool;
static uint64_t flex_limit, flex_mapped;
static struct Gr2DirectMapping mappings[GR_DIRECT_BLOCKS];

static bool power_of_two(uint64_t value) {
    return value && !(value & (value - 1));
}

static uintptr_t round_address(uintptr_t address, uint64_t alignment) {
    return (address + alignment - 1) & ~(alignment - 1);
}

bool gr2DirectInit(uint64_t aperture) {
    if (!aperture || aperture > INT64_MAX || aperture % GR_PS4_PAGE) return false;
    pthread_mutex_lock(&lock);
    bool ready = !pool.size;
    if (ready) pool.size = aperture;
    pthread_mutex_unlock(&lock);
    return ready;
}

uint64_t gr2DirectSize(void) {
    pthread_mutex_lock(&lock);
    uint64_t size = pool.size;
    pthread_mutex_unlock(&lock);
    return size;
}

int32_t gr2DirectAllocate(int64_t start, int64_t end, uint64_t length,
                         uint64_t alignment, int32_t type, uint64_t *physical) {
    pthread_mutex_lock(&lock);
    int32_t result = (int32_t)gr_direct_allocate(&pool, start, end, length, alignment, type, physical);
    pthread_mutex_unlock(&lock);
    return result;
}

int32_t gr2DirectAllocateMain(uint64_t length, uint64_t alignment, int32_t type, uint64_t *physical) {
    return gr2DirectAllocate(0, (int64_t)gr2DirectSize(), length, alignment, type, physical);
}

static bool allocated(uint64_t address, uint64_t bytes) {
    for (size_t i = 0; i < GR_DIRECT_BLOCKS; ++i) {
        const struct GrDirectBlock *block = &pool.blocks[i];
        if (block->size && address >= block->start && address - block->start < block->size &&
            bytes <= block->size - (address - block->start)) return true;
    }
    return false;
}

#ifdef __SWITCH__
static void *find_alias(uintptr_t wanted, uint64_t length, uint64_t alignment, bool fixed) {
    uint64_t base, size;
    if (R_FAILED(svcGetInfo(&base, InfoType_AliasRegionAddress, CUR_PROCESS_HANDLE, 0)) ||
        R_FAILED(svcGetInfo(&size, InfoType_AliasRegionSize, CUR_PROCESS_HANDLE, 0)) ||
        size > UINT64_MAX - base) return NULL;
    const uint64_t end = base + size;
    if (fixed && (wanted < base || wanted >= end || length > end - wanted)) return NULL;
    uint64_t cursor = fixed ? wanted : base;
    while (cursor < end) {
        MemoryInfo info;
        uint32_t page;
        if (R_FAILED(svcQueryMemory(&info, &page, cursor)) || info.addr + info.size <= cursor) return NULL;
        uint64_t free_end = info.addr + info.size;
        if (free_end > end) free_end = end;
        const uint64_t candidate = round_address(cursor, alignment);
        if (info.type == MemType_Unmapped && candidate >= cursor && candidate < free_end &&
            length <= free_end - candidate) return (void *)(uintptr_t)candidate;
        if (fixed) return NULL;
        cursor = free_end;
    }
    return NULL;
}

static bool map_backed_heap(struct Gr2DirectMapping *next, uint64_t alignment) {
    const uint64_t library_reserve = UINT64_C(128) << 20;
    if (next->cpu_protection != Perm_Rw || next->size > UINT64_MAX - library_reserve - alignment ||
        next->size > SIZE_MAX - alignment + 1 ||
        heapGetFreeSize() < next->size + library_reserve + alignment) return false;
    size_t bytes = (size_t)round_address(next->size, alignment);
    next->address = aligned_alloc((size_t)alignment, bytes);
    if (!next->address) return false;
    memset(next->address, 0, (size_t)next->size);
    next->backing = GR2_DIRECT_HORIZON_HEAP;
    return true;
}

static bool map_host(struct Gr2DirectMapping *next, uintptr_t wanted, uint64_t alignment, bool fixed) {
    /* Preserve physical headroom for the guest's later fixed VideoOut mappings. */
    if (!fixed && map_backed_heap(next, alignment)) return true;

    uint64_t total=0, used=0;
    const bool have_room =
        R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalNonSystemMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        R_SUCCEEDED(svcGetInfo(&used, InfoType_UsedNonSystemMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        total >= used && total - used >= next->size;
    if (have_room && envIsSyscallHinted(0x2c) && envIsSyscallHinted(0x2d)) {
        virtmemLock();
        void *address = find_alias(wanted, next->size, alignment, fixed);
        VirtmemReservation *reserved = address ? virtmemAddReservation(address, next->size) : NULL;
        if (reserved) {
            Result result = svcMapPhysicalMemory(address, next->size);
            if (R_SUCCEEDED(result) && next->cpu_protection != Perm_Rw) {
                result = svcSetMemoryPermission(address, next->size, next->cpu_protection);
                if (R_FAILED(result)) svcUnmapPhysicalMemory(address, next->size);
            }
            if (R_SUCCEEDED(result)) {
                next->address = address;
                next->reservation = reserved;
                next->backing = GR2_DIRECT_HORIZON_PHYSICAL;
            } else {
                virtmemRemoveReservation(reserved);
            }
        }
        virtmemUnlock();
        if (next->address) return true;
    }

    return false;
}

static bool unmap_host(struct Gr2DirectMapping *mapping) {
    if (mapping->backing == GR2_DIRECT_HORIZON_HEAP) {
        free(mapping->address);
        return true;
    }
    if (R_FAILED(svcUnmapPhysicalMemory(mapping->address, mapping->size))) return false;
    virtmemLock();
    virtmemRemoveReservation(mapping->reservation);
    virtmemUnlock();
    return true;
}
#else
static bool map_host(struct Gr2DirectMapping *next, uintptr_t wanted, uint64_t alignment, bool fixed) {
    const unsigned ps4 = next->cpu_protection;
    const int permission = ((ps4 & 1) ? PROT_READ : 0) | ((ps4 & 2) ? PROT_WRITE : 0);
    void *base;
    if (fixed) {
        base = mmap((void *)wanted, next->size, permission, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (base == MAP_FAILED) return false;
        if ((uintptr_t)base != wanted) {
            munmap(base, next->size);
            return false;
        }
        next->address = base;
    } else {
        /* The guest's actual libc mspace rejects addresses above 0xfbffffffff. */
        const uintptr_t range_end = UINT64_C(0xfc00000000);
        const uintptr_t rounded = round_address(next->size, alignment);
        const uintptr_t minimum_stride = UINT64_C(64) << 20;
        const uintptr_t stride = rounded > minimum_stride ? rounded : minimum_stride;
        for (uintptr_t candidate = round_address(UINT64_C(0x1000000000), alignment);
             candidate < range_end && next->size <= range_end - candidate; candidate += stride) {
            base = mmap((void *)candidate, next->size, permission,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
            if (base == MAP_FAILED) {
                if (errno != EEXIST) break;
                continue;
            }
            if ((uintptr_t)base != candidate) {
                munmap(base, next->size);
                break;
            }
            next->address = base;
            break;
        }
        if (!next->address) return false;
    }
    next->backing = GR2_DIRECT_HOST_MMAP;
    return true;
}

static bool unmap_host(struct Gr2DirectMapping *mapping) {
    return munmap(mapping->address, mapping->size) == 0;
}
#endif

int32_t gr2DirectMap(void **address, uint64_t length, uint32_t protection, uint32_t flags,
                    uint64_t physical, uint64_t alignment) {
    if (!alignment) alignment = GR_PS4_PAGE;
    const bool fixed = (flags & 0x10) != 0;
    if (!address || !length || length % GR_PS4_PAGE || physical % GR_PS4_PAGE ||
        alignment < GR_PS4_PAGE || !power_of_two(alignment) || alignment > (UINT64_C(1) << 32) ||
        (flags & ~UINT32_C(0x90)) || (protection & 4) ||
        (fixed && (!*address || (uintptr_t)*address % alignment))) return (int32_t)GR_ORBIS_EINVAL;
    pthread_mutex_lock(&lock);
    int32_t result = (int32_t)GR_ORBIS_EINVAL;
    if (allocated(physical, length)) {
        struct Gr2DirectMapping *slot = NULL;
        bool alias = false;
        for (size_t i = 0; i < GR_DIRECT_BLOCKS; ++i) {
            struct Gr2DirectMapping *mapping = &mappings[i];
            if (!mapping->address && !slot) slot = mapping;
            if (mapping->address && !mapping->flexible && physical < mapping->physical + mapping->size &&
                mapping->physical < physical + length) alias = true;
        }
        result = alias ? GR_ORBIS_EBUSY : (int32_t)GR_ORBIS_ENOMEM;
        if (slot && !alias) {
            struct Gr2DirectMapping next = {.physical = physical, .size = length, .cpu_protection = protection & 3};
            if (map_host(&next, fixed ? (uintptr_t)*address : 0, alignment, fixed)) {
                *slot = next;
                *address = next.address;
                result = 0;
            }
        }
    }
    pthread_mutex_unlock(&lock);
    return result;
}

static int32_t unmap(void *address, uint64_t length, bool flexible) {
    pthread_mutex_lock(&lock);
    int32_t result = (int32_t)GR_ORBIS_EINVAL;
    for (size_t i = 0; i < GR_DIRECT_BLOCKS; ++i) {
        struct Gr2DirectMapping *mapping = &mappings[i];
        if (address && mapping->address == address && mapping->size == length && mapping->flexible == flexible) {
            result = GR_ORBIS_EIO;
            if (unmap_host(mapping)) {
                if (flexible) flex_mapped -= mapping->size;
                *mapping = (struct Gr2DirectMapping){0};
                result = 0;
            }
            break;
        }
    }
    pthread_mutex_unlock(&lock);
    return result;
}

int32_t gr2DirectUnmap(void *address, uint64_t length) {
    return unmap(address, length, false);
}

int32_t gr2FlexUnmap(void *address, uint64_t length) {
    return unmap(address, length, true);
}

int32_t gr2DirectRelease(uint64_t physical, uint64_t length) {
    pthread_mutex_lock(&lock);
    int32_t result = (int32_t)GR_ORBIS_EINVAL;
    for (size_t i = 0; length && i < GR_DIRECT_BLOCKS; ++i) {
        struct GrDirectBlock *block = &pool.blocks[i];
        if (block->start != physical || block->size != length) continue;
        bool busy = false;
        for (size_t j = 0; j < GR_DIRECT_BLOCKS; ++j) {
            const struct Gr2DirectMapping *mapping = &mappings[j];
            if (mapping->address && !mapping->flexible && physical < mapping->physical + mapping->size &&
                mapping->physical < physical + length) busy = true;
        }
        result = busy ? GR_ORBIS_EBUSY : 0;
        if (!busy) *block = (struct GrDirectBlock){0};
        break;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

static const struct Gr2DirectMapping *containing(const void *address, size_t length) {
    uintptr_t at = (uintptr_t)address;
    for (size_t i = 0; i < GR_DIRECT_BLOCKS; ++i) {
        const struct Gr2DirectMapping *mapping = &mappings[i];
        uintptr_t base = (uintptr_t)mapping->address;
        if (base && at >= base && at - base < mapping->size && length <= mapping->size - (at - base)) {
            return mapping;
        }
    }
    return NULL;
}

bool gr2DirectContains(const void *address, size_t length, unsigned protection) {
    pthread_mutex_lock(&lock);
    const struct Gr2DirectMapping *mapping = containing(address, length);
    const bool valid = mapping && !mapping->flexible && !(protection & ~mapping->cpu_protection);
    pthread_mutex_unlock(&lock);
    return valid;
}

unsigned gr2DirectBacking(const void *address) {
    pthread_mutex_lock(&lock);
    const struct Gr2DirectMapping *mapping = containing(address, 1);
    const unsigned backing = mapping ? mapping->backing : GR2_DIRECT_NONE;
    pthread_mutex_unlock(&lock);
    return backing;
}

void gr2DirectClose(void) {
    pthread_mutex_lock(&lock);
    bool empty = true;
    for (size_t i = 0; i < GR_DIRECT_BLOCKS; ++i) {
        if (!mappings[i].address) continue;
        if (!unmap_host(&mappings[i])) {
            empty = false;
            continue;
        }
        mappings[i] = (struct Gr2DirectMapping){0};
    }
    if (empty) {
        pool = (struct GrDirectPool){0};
        flex_limit = 0;
        flex_mapped = 0;
    }
    pthread_mutex_unlock(&lock);
}



bool gr2FlexInit(uint64_t aperture) {
    if (!aperture || aperture > INT64_MAX || aperture % GR_PS4_PAGE) return false;
    pthread_mutex_lock(&lock);
    const bool ready = !flex_limit;
    if (ready) flex_limit = aperture;
    pthread_mutex_unlock(&lock);
    return ready;
}

uint64_t gr2FlexAvailable(void) {
    pthread_mutex_lock(&lock);
    const uint64_t remaining = flex_limit - flex_mapped;
    pthread_mutex_unlock(&lock);
    return remaining;
}

int32_t gr2FlexMap(void **address, uint64_t length, uint32_t protection, uint32_t flags) {
    const bool fixed = (flags & 0x10) != 0;
    if (!address || !length || length % GR_PS4_PAGE || (flags & ~UINT32_C(0x90)) || (protection & 4) ||
        (fixed && (!*address || (uintptr_t)*address % GR_PS4_PAGE))) return (int32_t)GR_ORBIS_EINVAL;
    pthread_mutex_lock(&lock);
    int32_t result = (int32_t)GR_ORBIS_ENOMEM;
    if (length <= flex_limit - flex_mapped) {
        for (size_t i = 0; i < GR_DIRECT_BLOCKS; ++i) {
            if (mappings[i].address) continue;
            struct Gr2DirectMapping next = {.size = length, .cpu_protection = protection & 3, .flexible = true};
            if (map_host(&next, fixed ? (uintptr_t)*address : 0, GR_PS4_PAGE, fixed)) {
                mappings[i] = next;
                *address = next.address;
                flex_mapped += length;
                result = 0;
            }
            break;
        }
    }
    pthread_mutex_unlock(&lock);
    return result;
}

bool gr2FlexContains(const void *address, size_t length, unsigned protection) {
    pthread_mutex_lock(&lock);
    const struct Gr2DirectMapping *mapping = containing(address, length);
    const bool valid = mapping && mapping->flexible && !(protection & ~mapping->cpu_protection);
    pthread_mutex_unlock(&lock);
    return valid;
}

