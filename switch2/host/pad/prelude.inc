#define _POSIX_C_SOURCE 200809L
#include "gr2_pad.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define GR_PS4_INITIAL_USER INT32_C(0x10000000)
#define SHIM_RETURN() return
typedef struct { uint64_t rdi, rsi, rdx, rax; } GuestContext;

static bool (*caller_validate)(const void *, size_t, unsigned);
static void (*caller_trace)(enum Gr2PadSource, const char *, uint32_t);
static enum Gr2PadSource source;
static uint64_t boot_us;

static uint64_t monotonic_us(void) {
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) return 0;
    return (uint64_t)time.tv_sec * 1000000 + (unsigned)time.tv_nsec / 1000;
}

static uint64_t gr_process_time_us(void) {
    const uint64_t now = monotonic_us();
    if (!boot_us) boot_us = now;
    return now >= boot_us ? now - boot_us : 0;
}

static bool gr_guest_range(uint64_t address, size_t size, unsigned protection) {
    return caller_validate && caller_validate((void *)(uintptr_t)address, size, protection);
}

static void gr_report_pad(const char *event, uint32_t buttons) {
    if (caller_trace) caller_trace(source, event, buttons);
}

void gr2PadConfigure(bool (*validate)(const void *, size_t, unsigned),
                     void (*trace)(enum Gr2PadSource, const char *, uint32_t)) {
    caller_validate = validate;
    caller_trace = trace;
}
