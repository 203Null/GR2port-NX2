// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/arch.h"
#include "common/signal_context.h"

#ifdef _WIN32
#include <windows.h>
#elif defined(__FreeBSD__)
#include <machine/npx.h>
#include <sys/ucontext.h>
#else
#include <sys/ucontext.h>
#endif
#if defined(__linux__) && defined(ARCH_ARM64)
#include <asm/sigcontext.h>
#endif

namespace Common {

#if defined(__linux__) && defined(ARCH_ARM64)
// The fault's syndrome, from the ESR record the kernel puts among the signal frame's records; 0
// when the signal comes from no fault.
static u64 FaultSyndrome(void* ctx) {
    const u8* record = ((ucontext_t*)ctx)->uc_mcontext.__reserved;
    for (;;) {
        const auto* head = reinterpret_cast<const _aarch64_ctx*>(record);
        if (head->magic == 0) {
            return 0;
        }
        if (head->magic == ESR_MAGIC) {
            return reinterpret_cast<const esr_context*>(head)->esr;
        }
        record += head->size;
    }
}
#endif

void* GetRip(void* ctx) {
#if defined(_WIN32)
    return (void*)((EXCEPTION_POINTERS*)ctx)->ContextRecord->Rip;
#elif defined(__APPLE__) && defined(ARCH_X86_64)
    return (void*)((ucontext_t*)ctx)->uc_mcontext->__ss.__rip;
#elif defined(__APPLE__) && defined(ARCH_ARM64)
    return (void*)((ucontext_t*)ctx)->uc_mcontext->__ss.__pc;
#elif defined(__FreeBSD__)
    return (void*)((ucontext_t*)ctx)->uc_mcontext.mc_rip;
#elif defined(ARCH_X86_64)
    return (void*)((ucontext_t*)ctx)->uc_mcontext.gregs[REG_RIP];
#elif defined(__linux__) && defined(ARCH_ARM64)
    return (void*)((ucontext_t*)ctx)->uc_mcontext.pc;
#else
#error "Unsupported architecture"
#endif
}

bool IsWriteError(void* ctx) {
#if defined(_WIN32)
    return ((EXCEPTION_POINTERS*)ctx)->ExceptionRecord->ExceptionInformation[0] == 1;
#elif defined(__APPLE__) && defined(ARCH_X86_64)
    return ((ucontext_t*)ctx)->uc_mcontext->__es.__err & 0x2;
#elif defined(__APPLE__) && defined(ARCH_ARM64)
    return ((ucontext_t*)ctx)->uc_mcontext->__es.__esr & 0x40;
#elif defined(__FreeBSD__) && defined(ARCH_X86_64)
    return ((ucontext_t*)ctx)->uc_mcontext.mc_err & 0x2;
#elif defined(ARCH_X86_64)
    return ((ucontext_t*)ctx)->uc_mcontext.gregs[REG_ERR] & 0x2;
#elif defined(__linux__) && defined(ARCH_ARM64)
    return FaultSyndrome(ctx) & 0x40;
#else
#error "Unsupported architecture"
#endif
}

bool IsExecuteError(void* ctx) {
#if defined(_WIN32)
    return ((EXCEPTION_POINTERS*)ctx)->ExceptionRecord->ExceptionInformation[0] == 0xf;
#elif defined(__APPLE__) && defined(ARCH_X86_64)
    return ((ucontext_t*)ctx)->uc_mcontext->__es.__err & 0x10;
#elif defined(__APPLE__) && defined(ARCH_ARM64)
    // The syndrome's exception class: 0x20 is an instruction abort from user code.
    return (((ucontext_t*)ctx)->uc_mcontext->__es.__esr >> 26) == 0x20;
#elif defined(__FreeBSD__) && defined(ARCH_X86_64)
    return ((ucontext_t*)ctx)->uc_mcontext.mc_err & 0x10;
#elif defined(ARCH_X86_64)
    return ((ucontext_t*)ctx)->uc_mcontext.gregs[REG_ERR] & 0x10;
#elif defined(__linux__) && defined(ARCH_ARM64)
    // The exception class, as on macOS; it is a 6-bit field of a 64-bit syndrome here.
    return ((FaultSyndrome(ctx) >> 26) & 0x3f) == 0x20;
#else
#error "Unsupported architecture"
#endif
}

} // namespace Common
