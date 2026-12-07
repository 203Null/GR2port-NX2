// SPDX-License-Identifier: GPL-2.0-or-later
// Core callback ABI for Switch builds that link guest-cpu without the desktop loader.
#include "core/recompiled/recompiled.h"
#include "cpu/guest_cpu.h"

#ifdef __SWITCH__
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cxxabi.h>
#include <exception>

extern "C" uintptr_t gr2_native_load_base(void);
extern "C" void gr2_native_crash_record_detail(const char* reason, uintptr_t lr,
                                               const char* detail);

namespace {
struct TerminateHook {
    TerminateHook() {
        std::set_terminate([]() {
            static std::atomic<bool> in_terminate{false};
            if (in_terminate.exchange(true, std::memory_order_acq_rel)) {
                std::abort();
            }

            const char* raw_type = "none";
            char* demangled = nullptr;
            if (const std::type_info* ti = abi::__cxa_current_exception_type()) {
                raw_type = ti->name();
                int status = -1;
                demangled = abi::__cxa_demangle(raw_type, nullptr, nullptr, &status);
                if (status != 0) {
                    std::free(demangled);
                    demangled = nullptr;
                }
            }
            const char* exc_type = demangled ? demangled : raw_type;

            const char* what = "none";
            char what_buf[256]{};
            try {
                if (std::exception_ptr ep = std::current_exception()) {
                    std::rethrow_exception(ep);
                }
            } catch (const std::exception& e) {
                std::snprintf(what_buf, sizeof(what_buf), "%s", e.what() ? e.what() : "");
                what = what_buf;
            } catch (...) {
                what = "non-std::exception";
            }

            const uintptr_t base = gr2_native_load_base();
            uintptr_t first_lr = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
            char detail[1024]{};
            int pos = std::snprintf(detail, sizeof(detail), "exc_type=%s\nwhat=%s\nbt=",
                                    exc_type, what);
            if (pos < 0 || static_cast<size_t>(pos) >= sizeof(detail)) {
                pos = sizeof(detail) - 1;
            }

            uintptr_t fp = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
            bool captured_lr = false;
            for (int depth = 0; depth < 16 && fp != 0; ++depth) {
                if ((fp & 0xfu) != 0 || fp < 0x100000u) {
                    break;
                }
                const auto* frame = reinterpret_cast<const uintptr_t*>(fp);
                const uintptr_t next_fp = frame[0];
                const uintptr_t ret_lr = frame[1];
                if (ret_lr != 0) {
                    if (!captured_lr) {
                        first_lr = ret_lr;
                        captured_lr = true;
                    }
                    const uintptr_t off = ret_lr >= base ? ret_lr - base : 0;
                    const int n = std::snprintf(
                        detail + pos, sizeof(detail) - static_cast<size_t>(pos),
                        "%s%#llx", depth == 0 ? "" : " ",
                        static_cast<unsigned long long>(off != 0 ? off : ret_lr));
                    if (n > 0) {
                        const size_t avail = sizeof(detail) - 1 - static_cast<size_t>(pos);
                        pos += static_cast<size_t>(n) < avail ? n : static_cast<int>(avail);
                    }
                }
                if (next_fp <= fp || (next_fp - fp) >= 65536u) {
                    break;
                }
                fp = next_fp;
            }

            std::fprintf(stderr, "[NATIVE TERMINATE] std::terminate invoked\n%s\n", detail);
            std::fflush(stderr);
            gr2_native_crash_record_detail("terminate", first_lr, detail);
            std::free(demangled);
            std::abort();
        });
    }
} terminate_hook;
} // namespace
#endif

namespace Core::Recompiled {

bool Enabled() {
    return guest_cpu_enabled() != 0;
}

bool IsGuestCode(VAddr address) {
    return guest_cpu_is_guest(address) != 0;
}

void CallGuest(VAddr function, GuestRegisters& registers) {
    guest_cpu_call_full(function, registers.gpr, registers.xmm, registers.out_gpr, registers.out_xmm);
}

void CallGuestWithStackArgument(VAddr function, GuestRegisters& registers) {
    guest_cpu_call_full_stack(function, registers.gpr, registers.xmm, &registers.stack_argument,
                              1, registers.out_gpr, registers.out_xmm);
}

} // namespace Core::Recompiled
