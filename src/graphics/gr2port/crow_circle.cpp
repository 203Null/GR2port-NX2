// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <bit>
#include <xbyak/xbyak.h>

#include "common/logging/log.h"
#include "graphics/gr2port/crow_circle.h"
#include "graphics/gr2port/hooks.h"

namespace Gr2Port::CrowCircle {

namespace {

// The game step's time in seconds, a float.
constexpr VAddr StepTime = 0x1efb104;

// FUN_00d25930, with the angle's address in rax: vpermilps xmm11, xmm2, 0xd2, then mov r15d, [rax]
// loads the angle. The stub reads the angle through xmm11 before it runs the vpermilps.
constexpr Hooks::Entry Turn{0xd259b4, 9, {0xc4, 0x63, 0x79, 0x04, 0xda, 0xd2, 0x44, 0x8b, 0x38}};
constexpr VAddr TurnNext = 0xd259bd;

// FUN_011283f0, with the size of the impulse toward the point in xmm0: vpermilps xmm0, xmm0, 0
// spreads it to the four lanes. The game tests the flags after it.
constexpr Hooks::Entry Pull{0x1128968, 6, {0xc4, 0xe3, 0x79, 0x04, 0xc0, 0x00}};
constexpr VAddr PullNext = 0x112896e;

// FUN_0112c0d0, with the distance the player moved since the last game step in xmm0: vucomiss
// xmm0, [StillDistance] compares it with 0.05, and the jae after it starts the count of the time
// the player stands still again. The code after it does not read xmm1.
constexpr Hooks::Entry Still{0x112c81b, 8, {0xc5, 0xf8, 0x2e, 0x05, 0xdd, 0x5d, 0x79, 0x00}};
constexpr VAddr StillDistance = 0x18c2600;
constexpr VAddr StillNext = 0x112c823;

// The frames per second the turn, the impulse and the distance are made for.
constexpr float FrameRate = 30.0f;

// The stubs and their constant.
constexpr size_t StubBytes = 128;

} // namespace

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    using namespace Xbyak::util;
    const auto code = [module_base](VAddr address) { return Hooks::Code(module_base, address); };
    if (capacity - c.getSize() < StubBytes) {
        LOG_ERROR(Render_Vulkan, "GR2port: no room for the crow's hooks");
        return false;
    }
    Xbyak::Label frame_rate;
    const void* turn = c.getCurr();
    c.vmovss(xmm11, dword[rax]);
    c.vmulss(xmm11, xmm11, dword[rip + code(StepTime)]);
    c.vmulss(xmm11, xmm11, dword[rip + frame_rate]);
    c.vmovd(r15d, xmm11);
    c.vpermilps(xmm11, xmm2, 0xd2);
    c.jmp(code(TurnNext));
    // The stub leaves the flags alone.
    const void* pull = c.getCurr();
    c.vmulss(xmm0, xmm0, dword[rip + code(StepTime)]);
    c.vmulss(xmm0, xmm0, dword[rip + frame_rate]);
    c.vpermilps(xmm0, xmm0, 0);
    c.jmp(code(PullNext));
    // The stub sets the flags for the jae.
    const void* still = c.getCurr();
    c.vmovss(xmm1, dword[rip + code(StepTime)]);
    c.vmulss(xmm1, xmm1, dword[rip + frame_rate]);
    c.vmulss(xmm1, xmm1, dword[rip + code(StillDistance)]);
    c.vucomiss(xmm0, xmm1);
    c.jmp(code(StillNext));
    c.L(frame_rate);
    c.dd(std::bit_cast<u32>(FrameRate));
    if (Hooks::Replace(module_base, Turn, c, capacity, turn) != Hooks::Result::Hooked ||
        Hooks::Replace(module_base, Pull, c, capacity, pull) != Hooks::Result::Hooked ||
        Hooks::Replace(module_base, Still, c, capacity, still) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GR2port: the crow's code is not the expected code");
        return false;
    }
    return true;
}

} // namespace Gr2Port::CrowCircle
