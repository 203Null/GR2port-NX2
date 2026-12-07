// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstring>
#include <limits>
#include "cpu/guest_cpu.h"
#include "graphics/gr2port/hooks.h"
#include "graphics/gr2port/switch2/frame-hook.h"

namespace Gr2Port::Switch2 {

enum Register { Rax, Rcx, Rdx, Rbx, Rsp, Rbp, Rsi, Rdi, R8, R9, R10, R11 };
struct ObserverMemory {
    Gr2GuestReadable readable;
    void* context;
};

inline VAddr CheckedEntry(VAddr base, const Hooks::Entry& entry, Gr2GuestReadable readable,
                          void* context) {
    if (!base || !readable || entry.address < Hooks::CodeBase || entry.size == 0 ||
        entry.address - Hooks::CodeBase > std::numeric_limits<VAddr>::max() - base) {
        return 0;
    }
    const VAddr address = base + (entry.address - Hooks::CodeBase);
    if (!readable(address, entry.size, context) ||
        std::memcmp(reinterpret_cast<const void*>(address), entry.bytes.data(), entry.size)) {
        return 0;
    }
    return address;
}

template <Hooks::ReturnObserver observer>
bool ObserveReturn(VAddr address) {
    return address && guest_cpu_recomp_hook_entry(address,
        [](GuestHookCpu* cpu, void*, void (*original)(GuestHookCpu*)) {
            const Hooks::Arguments args{cpu->r[R9], cpu->r[R8], cpu->r[Rcx], cpu->r[Rdx],
                                        cpu->r[Rsi], cpu->r[Rdi]};
            original(cpu);
            observer(0, &args, cpu->r[Rax]);
        }, nullptr, 0);
}

template <Hooks::EntryObserver observer, bool need_return = false>
bool ObserveEntry(VAddr address, ObserverMemory* memory = nullptr) {
    return address && guest_cpu_recomp_hook_entry(address,
        [](GuestHookCpu* cpu, void* opaque, void (*original)(GuestHookCpu*)) {
            Hooks::Registers regs{};
            std::memcpy(&regs.xmm0, cpu->v[0], sizeof(regs.xmm0));
            regs.r11 = cpu->r[R11];
            regs.r10 = cpu->r[R10];
            regs.rax = cpu->r[Rax];
            regs.r9 = cpu->r[R9];
            regs.r8 = cpu->r[R8];
            regs.rcx = cpu->r[Rcx];
            regs.rdx = cpu->r[Rdx];
            regs.rsi = cpu->r[Rsi];
            regs.rdi = cpu->r[Rdi];
            if constexpr (need_return) {
                auto& vm = *static_cast<ObserverMemory*>(opaque);
                if (vm.readable(cpu->r[Rsp], sizeof(regs.ret), vm.context)) {
                    std::memcpy(&regs.ret, reinterpret_cast<const void*>(cpu->r[Rsp]), sizeof(regs.ret));
                    regs.ret = guest_cpu_guest_return(regs.ret);
                }
            }
            observer(0, &regs, cpu->r[Rbp]);
            original(cpu);
        }, memory, 0);
}

inline bool ReturnVoid(VAddr address) {
    return address && guest_cpu_recomp_return_void(address) != 0;
}

} // namespace Gr2Port::Switch2
