// SPDX-License-Identifier: GPL-2.0-or-later
#include "native-crash.h"

#include <fcntl.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

/* GRR's polling crash recorder. The exception stack only records registers and
 * waits briefly. A regular thread owns all filesystem operations. */
enum CrashState { DISABLED, ARMED, WRITING, READY, STOPPING, SAVED };
enum { POLL_NS = 10000000, WAIT_NS = 2000000000 };
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "The exception handler needs lock-free atomics");

_Alignas(16) u8 __nx_exception_stack[16384];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
extern char __start__[];
extern void gr2UsbPublish(const char *data, size_t size) __attribute__((weak));
extern void __real_abort(void) __attribute__((noreturn));

static struct {
    u64 pc, lr, sp, fp, far, x[4];
    u32 esr, error_desc, cpsr;
} fault;
static _Atomic unsigned state;
static _Atomic unsigned abort_seen;
static _Atomic unsigned exit_logged;
static u64 crash_session;
static Thread writer;
static int crash_fd = -1;
static uintptr_t cached_load_base;
static void (*periodic_fn)(void);

uintptr_t gr2_native_load_base(void) {
    uintptr_t base = __atomic_load_n(&cached_load_base, __ATOMIC_RELAXED);
    if (base)
        return base;
    MemoryInfo info = {0};
    u32 page_info = 0;
    if (R_SUCCEEDED(svcQueryMemory(&info, &page_info, (u64)(uintptr_t)&gr2_native_load_base)) &&
        info.addr != 0) {
        base = (uintptr_t)info.addr;
    } else {
        base = (uintptr_t)__start__;
    }
    __atomic_store_n(&cached_load_base, base, __ATOMIC_RELAXED);
    return base;
}

void gr2_native_crash_set_periodic(void (*fn)(void)) {
    __atomic_store_n(&periodic_fn, fn, __ATOMIC_RELEASE);
}

void __libnx_exception_handler(ThreadExceptionDump *dump) {
    unsigned expected = ARMED;
    if (!atomic_compare_exchange_strong_explicit(&state, &expected, WRITING,
                                                 memory_order_acquire, memory_order_relaxed)) return;
    fault.pc = dump->pc.x;
    fault.lr = dump->lr.x;
    fault.sp = dump->sp.x;
    fault.fp = dump->fp.x;
    fault.far = dump->far.x;
    for (int i = 0; i < 4; ++i)
        fault.x[i] = dump->cpu_gprs[i].x;
    fault.esr = dump->esr;
    fault.error_desc = dump->error_desc;
    fault.cpsr = dump->pstate;
    atomic_store_explicit(&state, READY, memory_order_release);

    const u64 start = armGetSystemTick();
    const u64 budget = armNsToTicks(WAIT_NS);
    for (unsigned i = 0; i < WAIT_NS / POLL_NS; ++i) {
        if (atomic_load_explicit(&state, memory_order_acquire) == SAVED) break;
        const u64 elapsed = armGetSystemTick() - start;
        if (elapsed >= budget) break;
        const u64 remaining = armTicksToNs(budget - elapsed);
        svcSleepThread(remaining < POLL_NS ? remaining : POLL_NS);
    }
}

static void publish_crash_text(const char *text, int len) {
    if (gr2UsbPublish && len > 0)
        gr2UsbPublish(text, (size_t)len);
}

static void write_fd_and_commit(const char *text, int len) {
    if (len <= 0)
        return;
    int fd = crash_fd;
    if (fd >= 0) {
        lseek(fd, 0, SEEK_SET);
        crash_fd = -1;
    } else {
        fd = open("sdmc:/switch/gr2port/gr2port-switch2-native-crash.log",
                  O_WRONLY | O_CREAT | O_TRUNC, 0666);
    }
    if (fd >= 0) {
        size_t off = 0;
        const size_t total = (size_t)len;
        while (off < total) {
            const ssize_t w = write(fd, text + off, total - off);
            if (w <= 0) break;
            off += (size_t)w;
        }
        close(fd);
        fsdevCommitDevice("sdmc");
    }
}

static void write_report(void) {
    const uintptr_t base = gr2_native_load_base();
    const uintptr_t pc_off = fault.pc >= base ? (uintptr_t)fault.pc - base : 0;
    const uintptr_t lr_off = fault.lr >= base ? (uintptr_t)fault.lr - base : 0;
    char buf[768];
    const int len = snprintf(buf, sizeof(buf),
        "format=1\nsession=%016llx\nbase=%016llx\npc=%016llx\npc_offset=%016llx\n"
        "lr=%016llx\nlr_offset=%016llx\nsp=%016llx\n"
        "fp=%016llx\nfar=%016llx\nesr=%08x\nerror_desc=%08x\ncpsr=%08x\n"
        "x0=%016llx\nx1=%016llx\nx2=%016llx\nx3=%016llx\n",
        (unsigned long long)crash_session, (unsigned long long)base,
        (unsigned long long)fault.pc, (unsigned long long)pc_off,
        (unsigned long long)fault.lr, (unsigned long long)lr_off,
        (unsigned long long)fault.sp, (unsigned long long)fault.fp,
        (unsigned long long)fault.far, fault.esr, fault.error_desc,
        fault.cpsr, (unsigned long long)fault.x[0], (unsigned long long)fault.x[1],
        (unsigned long long)fault.x[2], (unsigned long long)fault.x[3]);
    publish_crash_text(buf, len);
    write_fd_and_commit(buf, len);
}

void gr2_native_crash_record_detail(const char *reason, uintptr_t lr, const char *detail) {
    atomic_store_explicit(&abort_seen, 1, memory_order_release);
    atomic_store_explicit(&exit_logged, 1, memory_order_release);
    const uintptr_t base = gr2_native_load_base();
    const uintptr_t lr_offset = lr >= base ? lr - base : 0;
    char buf[1536];
    int len = snprintf(buf, sizeof(buf),
        "format=2\nreason=%s\nsession=%016llx\nbase=%016llx\nlr=%016llx\nlr_offset=%016llx\n%s%s",
        reason ? reason : "unknown", (unsigned long long)crash_session,
        (unsigned long long)base, (unsigned long long)lr, (unsigned long long)lr_offset,
        (detail && detail[0]) ? detail : "",
        (detail && detail[0]) ? "\n" : "");
    if (len < 0)
        len = 0;
    else if ((size_t)len >= sizeof(buf))
        len = (int)sizeof(buf) - 1;
    publish_crash_text(buf, len);
    fflush(stdout);
    fflush(stderr);
    write_fd_and_commit(buf, len);
}

void gr2_native_crash_record_abort(const char *reason, uintptr_t lr) {
    const uintptr_t base = gr2_native_load_base();
    const uintptr_t lr_offset = lr >= base ? lr - base : 0;
    char buf[512];
    int len = snprintf(buf, sizeof(buf),
        "format=2\nreason=%s\nsession=%016llx\nbase=%016llx\nlr=%016llx\nlr_offset=%016llx\n",
        reason ? reason : "unknown", (unsigned long long)crash_session,
        (unsigned long long)base, (unsigned long long)lr, (unsigned long long)lr_offset);
    if (len < 0)
        len = 0;
    else if ((size_t)len >= sizeof(buf))
        len = (int)sizeof(buf) - 1;
    publish_crash_text(buf, len);
    fflush(stdout);
    fflush(stderr);
    write_fd_and_commit(buf, len);
}

void __wrap_abort(void) {
    if (atomic_exchange_explicit(&abort_seen, 1, memory_order_acq_rel))
        __real_abort();
    const uintptr_t lr = (uintptr_t)__builtin_return_address(0);
    const uintptr_t base = gr2_native_load_base();
    fprintf(stderr, "[NATIVE ABORT] lr=%#llx offset=%#llx\n",
            (unsigned long long)lr, (unsigned long long)(lr >= base ? lr - base : 0));
    gr2_native_crash_record_abort("abort", lr);
    __real_abort();
}

extern void __real__exit(int status) __attribute__((noreturn));
extern void __real__Exit(int status) __attribute__((noreturn));
extern void __real_exit(int status) __attribute__((noreturn));
extern Result __real_svcBreak(u32 breakReason, uintptr_t address, uintptr_t size);

void __wrap__exit(int status) {
    if (!atomic_load_explicit(&abort_seen, memory_order_acquire) &&
        !atomic_exchange_explicit(&exit_logged, 1, memory_order_acq_rel)) {
        const uintptr_t lr = (uintptr_t)__builtin_return_address(0);
        const uintptr_t base = gr2_native_load_base();
        fprintf(stderr, "[NATIVE _exit] status=%d lr=%#llx off=%#llx\n",
                status, (unsigned long long)lr, (unsigned long long)(lr >= base ? lr - base : 0));
        gr2_native_crash_record_abort("_exit", lr);
    }
    __real__exit(status);
}

void __wrap__Exit(int status) {
    if (!atomic_load_explicit(&abort_seen, memory_order_acquire) &&
        !atomic_exchange_explicit(&exit_logged, 1, memory_order_acq_rel)) {
        const uintptr_t lr = (uintptr_t)__builtin_return_address(0);
        const uintptr_t base = gr2_native_load_base();
        fprintf(stderr, "[NATIVE _Exit] status=%d lr=%#llx off=%#llx\n",
                status, (unsigned long long)lr, (unsigned long long)(lr >= base ? lr - base : 0));
        gr2_native_crash_record_abort("_Exit", lr);
    }
    __real__Exit(status);
}

void __wrap_exit(int status) {
    if (!atomic_load_explicit(&abort_seen, memory_order_acquire) &&
        !atomic_exchange_explicit(&exit_logged, 1, memory_order_acq_rel)) {
        const uintptr_t lr = (uintptr_t)__builtin_return_address(0);
        const uintptr_t base = gr2_native_load_base();
        fprintf(stderr, "[NATIVE exit] status=%d lr=%#llx off=%#llx\n",
                status, (unsigned long long)lr, (unsigned long long)(lr >= base ? lr - base : 0));
        gr2_native_crash_record_abort("exit", lr);
    }
    __real_exit(status);
}

Result __wrap_svcBreak(u32 breakReason, uintptr_t address, uintptr_t size) {
    if (!atomic_exchange_explicit(&exit_logged, 1, memory_order_acq_rel)) {
        const uintptr_t lr = (uintptr_t)__builtin_return_address(0);
        const uintptr_t base = gr2_native_load_base();
        fprintf(stderr, "[NATIVE svcBreak] reason=%#x addr=%#llx size=%#llx lr=%#llx off=%#llx\n",
                breakReason, (unsigned long long)address, (unsigned long long)size,
                (unsigned long long)lr, (unsigned long long)(lr >= base ? lr - base : 0));
        gr2_native_crash_record_abort("svcBreak", lr);
    }
    return __real_svcBreak(breakReason, address, size);
}

static void crash_writer(void *unused) {
    (void)unused;
    unsigned ticks = 0;
    for (;;) {
        const unsigned current = atomic_load_explicit(&state, memory_order_acquire);
        if (current == STOPPING) return;
        if (current == READY) {
            write_report();
            atomic_store_explicit(&state, SAVED, memory_order_release);
            return;
        }
        if ((++ticks % 25u) == 0u) {
            void (*fn)(void) = __atomic_load_n(&periodic_fn, __ATOMIC_ACQUIRE);
            if (fn) fn();
        }
        svcSleepThread(POLL_NS);
    }
}

Result gr2_native_crash_start(u64 session) {
    crash_session = session;
    const uintptr_t base = gr2_native_load_base();
    {
        struct stat st;
        if (stat("sdmc:/switch/gr2port/gr2port-switch2-native-crash.log", &st) == 0 && st.st_size > 0) {
            unlink("sdmc:/switch/gr2port/gr2port-switch2-native-crash-prev.log");
            rename("sdmc:/switch/gr2port/gr2port-switch2-native-crash.log",
                   "sdmc:/switch/gr2port/gr2port-switch2-native-crash-prev.log");
        }
    }
    crash_fd = open("sdmc:/switch/gr2port/gr2port-switch2-native-crash.log",
                    O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (crash_fd >= 0) {
        char hdr[160];
        const int n = snprintf(hdr, sizeof(hdr), "armed session=%016llx base=%016llx\n",
                               (unsigned long long)crash_session,
                               (unsigned long long)base);
        if (n > 0) {
            (void)write(crash_fd, hdr, (size_t)n);
            fsdevCommitDevice("sdmc");
        }
    }
    static const int prios[] = {0x1c, 0x20, 0x2b};
    Result result = MAKERESULT(Module_Libnx, LibnxError_BadInput);
    for (size_t i = 0; i < sizeof(prios) / sizeof(prios[0]); ++i) {
        result = threadCreate(&writer, crash_writer, NULL, NULL, 0x10000, prios[i], -2);
        if (R_SUCCEEDED(result)) break;
    }
    if (R_FAILED(result)) return result;
    result = threadStart(&writer);
    if (R_FAILED(result)) threadClose(&writer);
    else atomic_store_explicit(&state, ARMED, memory_order_release);
    return result;
}

void gr2_native_crash_stop(void) {
    unsigned expected = ARMED;
    if (atomic_compare_exchange_strong_explicit(&state, &expected, STOPPING,
                                                memory_order_acq_rel, memory_order_relaxed)) {
        threadWaitForExit(&writer);
        threadClose(&writer);
        atomic_store_explicit(&state, DISABLED, memory_order_release);
    }
    if (crash_fd >= 0) {
        close(crash_fd);
        crash_fd = -1;
    }
}
