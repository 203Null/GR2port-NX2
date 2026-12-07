/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

static _Alignas(16) char emergency_heap[512 * 1024];
static uintptr_t original_base;
static uint64_t original_size;
static uint64_t kept_size;
static bool resized;
static Result resize_result;

uint64_t gr2_heap_previous_size(void) { return original_size; }
uint64_t gr2_heap_kept_size(void) { return kept_size; }
uint32_t gr2_heap_resize_result(void) { return resize_result; }

void __libnx_initheap(void) {
    extern char *fake_heap_start, *fake_heap_end;
    /* The game's fixed VideoOut mappings and Vulkan use physical memory outside newlib's heap. */
    const uint64_t wanted = UINT64_C(5632) << 20;
    const uint64_t step = UINT64_C(2) << 20;
    void *start;
    size_t size;

    if (envHasHeapOverride()) {
        start = envGetHeapOverrideAddr();
        size = envGetHeapOverrideSize();
        MemoryInfo mapping, tail;
        uint32_t page;
        uint64_t heap_base=0;
        const uintptr_t address = (uintptr_t)start;
        if (R_SUCCEEDED(svcGetInfo(&heap_base, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0)) &&
            R_SUCCEEDED(svcQueryMemory(&mapping, &page, address)) &&
            address >= heap_base && size > wanted + step && size <= UINTPTR_MAX - address &&
            mapping.type == MemType_Heap &&
            R_SUCCEEDED(svcQueryMemory(&tail, &page, address + size - 1)) &&
            tail.type == MemType_Heap && tail.addr >= heap_base &&
            tail.size <= UINT64_MAX - tail.addr && tail.addr + tail.size >= address + size) {
            const uint64_t prefix = address - heap_base;
            const uint64_t reduced = (prefix + wanted + step - 1) & ~(step - 1);
            const uint64_t existing = tail.addr + tail.size - heap_base;
            if (reduced < existing && heap_base + reduced >= tail.addr) {
                void *returned = NULL;
                resize_result = svcSetHeapSize(&returned, reduced);
                if (R_SUCCEEDED(resize_result) && (uintptr_t)returned == heap_base) {
                    original_base = heap_base;
                    original_size = existing;
                    kept_size = reduced;
                    size = reduced - prefix;
                    resized = true;
                }
            }
        }
    } else {
        size = wanted;
        resize_result = svcSetHeapSize(&start, size);
        if (R_FAILED(resize_result)) {
            start = emergency_heap;
            size = sizeof(emergency_heap);
        }
    }
    fake_heap_start = start;
    fake_heap_end = (char *)start + size;
}

uint32_t gr2_heap_restore(void) {
    if (!resized) return 0;
    void *restored = NULL;
    const Result result = svcSetHeapSize(&restored, original_size);
    if (R_SUCCEEDED(result) && (uintptr_t)restored == original_base) resized = false;
    return result;
}

