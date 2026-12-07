// SPDX-License-Identifier: GPL-2.0-or-later
#include "frame-hook.h"

#include <string.h>
#include "cpu/guest_cpu.h"

// The same GNM packet writers as graphics/gr2port/gpu_writes.cpp, as RVAs from Hooks::CodeBase.
enum GpuWriter { EndOfPipe, EndOfShader, DataInline, ReleaseMem, GpuWriterCount };
static const uintptr_t writer_rvas[GpuWriterCount] = {0x164d0, 0x16f50, 0x12000, 0x29910};
static const uint8_t prologue[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57};
static const uint64_t gpu_address_mask = UINT64_C(0xffffffffff);

static Gr2GuestReadable read_guest;
static Gr2GuestWrite write_guest;
static Gr2ReadGpuClock gpu_clock;
static void *guest_context;
static bool attempted;

static bool Range(uintptr_t address, size_t size) {
    return address && size && size - 1 <= UINTPTR_MAX - address;
}

static void Write(uintptr_t address, const void *value, size_t size) {
    if (Range(address, size)) write_guest(address, value, size, guest_context);
}

static void WriteSelected(uint64_t address, uint32_t source, uint64_t value) {
    uintptr_t dst = address & gpu_address_mask;
    switch (source) {
    case 1: {
        const uint32_t low = (uint32_t)value;
        Write(dst & ~(uintptr_t)3, &low, sizeof(low));
        return;
    }
    case 2:
        break;
    case 3:
        value = gpu_clock(Gr2GpuGlobalClock, guest_context);
        break;
    case 4:
        value = gpu_clock(Gr2GpuCoreClock, guest_context);
        break;
    default:
        return;
    }
    Write(dst & ~(uintptr_t)7, &value, sizeof(value));
}

static uint64_t Complete(void) {
    return 0;
}

static void GpuWrite(GuestHookCpu *cpu, void *opaque, void (*original)(GuestHookCpu *)) {
    if (!write_guest) {
        original(cpu);
        return;
    }
    // Guest integer arguments are rdi, rsi, rdx, rcx, r8, r9.
    enum { Rdi = 7, Rsi = 6, Rdx = 2, Rcx = 1, R8 = 8, R9 = 9 };
    const enum GpuWriter writer = *(const enum GpuWriter *)opaque;
    switch (writer) {
    case EndOfPipe:
    case ReleaseMem:
        WriteSelected(cpu->r[Rcx], (uint32_t)cpu->r[R8], cpu->r[R9]);
        break;
    case EndOfShader: {
        const uint32_t value = (uint32_t)cpu->r[Rcx];
        const uintptr_t address = cpu->r[Rdx] & gpu_address_mask & ~(uintptr_t)3;
        Write(address, &value, sizeof(value));
        break;
    }
    case DataInline: {
        const uintptr_t source = cpu->r[Rdx];
        const size_t size = (size_t)(uint32_t)cpu->r[Rcx] * sizeof(uint32_t);
        if (Range(source, size) && read_guest(source, size, guest_context))
            Write(cpu->r[Rsi] & ~(uintptr_t)3, (const void *)source, size);
        break;
    }
    case GpuWriterCount:
        break;
    }
    guest_cpu_hook_call_host(cpu, (const void *)&Complete);
}

int gr2_install_gpu_writes(uintptr_t main_image_base, Gr2GuestReadable readable, Gr2GuestWrite write,
                          Gr2ReadGpuClock clock, void *context) {
    static const enum GpuWriter writers[GpuWriterCount] = {EndOfPipe, EndOfShader, DataInline, ReleaseMem};
    if (attempted || !main_image_base || !readable || !write || !clock)
        return -1;
    for (size_t i = 0; i < GpuWriterCount; ++i) {
        if (writer_rvas[i] > UINTPTR_MAX - main_image_base) return -1;
        const uintptr_t entry = main_image_base + writer_rvas[i];
        if (!Range(entry, sizeof(prologue)) || !readable(entry, sizeof(prologue), context) ||
            memcmp((const void *)entry, prologue, sizeof(prologue))) {
            return -1;
        }
    }
    attempted = true;
    for (size_t i = 0; i < GpuWriterCount; ++i) {
        if (!guest_cpu_recomp_hook_entry(main_image_base + writer_rvas[i], GpuWrite, (void *)&writers[i], 0))
            return -2;
    }
    read_guest = readable;
    gpu_clock = clock;
    guest_context = context;
    write_guest = write;
    return 0;
}
