// SPDX-License-Identifier: GPL-2.0-or-later
#include "graphics/gr2port/capture.h"
#include "graphics/gr2port/movies.h"
#include "graphics/gr2port/photo_ui.h"
#include "graphics/gr2port/switch2/frame-hook.h"
#include "graphics/gr2port/ui_capture.h"

#include "common/logging/log.h"
#include "common/memory_patcher.h"

namespace Gr2Port::Meshes {
bool InstallSwitch2(VAddr base, Gr2GuestReadable readable, void* context);
}
namespace Gr2Port::Textures {
bool InstallSwitch2(VAddr base, Gr2GuestReadable readable, void* context);
}
namespace Gr2Port::UiCapture {
bool InstallSwitch2(VAddr base, Gr2GuestReadable readable, void* context);
}
namespace Gr2Port::UiItems {
bool InstallSwitch2(VAddr base, Gr2GuestReadable readable, void* context);
}
namespace Gr2Port::FrameGraphDraws {
bool InstallSwitch2(VAddr base, Gr2GuestReadable readable, void* context);
}

namespace {

void WorldFrame(Gr2FramePhase phase, const Gr2FrameSample* sample, void*) {
    if (phase == Gr2FrameBegin) {
        Gr2Port::Capture::OnFrame(sample->frame_graph, sample->view);
    } else if (phase == Gr2FramePublish) {
        Gr2Port::Capture::OnWorldFrameEnd();
    }
}

int StartCapture(uintptr_t base, Gr2GuestReadable readable, void* context, bool screen_draws) {
    if (!base || !readable || (MemoryPatcher::g_eboot_address && MemoryPatcher::g_eboot_address != base))
        return -1;
    if (!Gr2Port::Meshes::InstallSwitch2(base, readable, context) ||
        !Gr2Port::Textures::InstallSwitch2(base, readable, context)) {
        return -2;
    }
    if (screen_draws && (!Gr2Port::UiCapture::InstallSwitch2(base, readable, context) ||
                        !Gr2Port::UiItems::InstallSwitch2(base, readable, context))) {
        return -3;
    }
    if (screen_draws && !Gr2Port::Movies::InstallSwitch2(base)) {
        LOG_WARNING(Render_Vulkan, "GR2port movies: Switch2 hook install failed; continuing without movie textures");
    }
    if (screen_draws) {
        Gr2Port::PhotoUi::Install(base);
        Gr2Port::FrameGraphDraws::InstallSwitch2(base, readable, context);
    }
    const auto sink = screen_draws ? &gr2_capture_frame_event : &WorldFrame;
    const int result = gr2_install_frame_hooks(base, readable, context, sink, nullptr);
    if (result == 0) MemoryPatcher::g_eboot_address = base;
    return result;
}

} // namespace

extern "C" int gr2_start_world_capture(uintptr_t base, Gr2GuestReadable readable, void* context) {
    return StartCapture(base, readable, context, false);
}

extern "C" int gr2_start_game_capture(uintptr_t base, Gr2GuestReadable readable, void* context) {
    return StartCapture(base, readable, context, true);
}

extern "C" void gr2_set_capture_enabled(bool enabled) {
    Gr2Port::Capture::SetCaptureEnabled(enabled);
}

extern "C" void gr2_capture_frame_event(Gr2FramePhase phase, const Gr2FrameSample* sample, void*) {
    switch (phase) {
    case Gr2FrameBegin:
        Gr2Port::Capture::OnFrame(sample->frame_graph, sample->view);
        break;
    case Gr2FrameGraphComplete:
        Gr2Port::UiCapture::OnFrameGraphEnd();
        break;
    case Gr2FramePublish:
        Gr2Port::Capture::OnFrameEnd();
        break;
    case Gr2FrameUnreadable:
        break;
    }
}
