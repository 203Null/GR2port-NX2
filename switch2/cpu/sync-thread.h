// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "sync-mutex.h"
#include <stdbool.h>

typedef struct {
    size_t stack_size;
    uint64_t affinity;
    bool detached;
} Gr2WorkerAttributes;

typedef void *(*Gr2RunWorker)(uintptr_t entry, uintptr_t arg, void *stack, size_t size,
                              uint64_t affinity, const char *name);

void gr2_workers_configure(Gr2CheckPointer valid, int (*is_entry)(uintptr_t), Gr2RunWorker run);
uintptr_t gr2_worker_self(void);
int32_t gr2_worker_thread_id(void);
uintptr_t gr2_worker_import(const char *nid);
bool gr2_worker_stack_contains(uintptr_t address, size_t size);
bool gr2_workers_quiescent(void);
void gr2_workers_begin_shutdown(void);
bool gr2_workers_shutting_down(void);
_Noreturn void gr2_worker_exit_now(void);
void gr2_worker_exit_if_active(void);
size_t gr2_workers_format_live(char *dst, size_t cap);
void gr2_thread_attr_set_pointer_check(Gr2CheckPointer check);
void gr2_thread_attr_set_current(uintptr_t thread, void *stack, size_t size);
uintptr_t gr2_thread_attr_import(const char *nid);
bool gr2_thread_attr_read(const void *pointer, Gr2WorkerAttributes *out);
