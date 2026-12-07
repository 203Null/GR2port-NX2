// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stdint.h>

/* The audio modules use these registers and a flat address base.
 * Supply their shim context without pulling in PS4Recomp's Linux runtime. */
#define RECOMP_RUNTIME_H
typedef struct GuestContext {
    uint64_t rax, rdi, rsi, rdx, rcx, r8, r9, rsp;
    uint8_t *mem_base;
    uint64_t mem_size;
} GuestContext;

#define SHIM_RETURN() do { ctx->rsp += 8; return; } while (0)
#define MEM_U8(addr) (*(uint8_t *)((ctx)->mem_base + (uint64_t)(addr)))
#define MEM_U32(addr) (*(uint32_t *)((ctx)->mem_base + (uint64_t)(addr)))
