/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "gr2_audio.h"
#include "audioout-switch.h"
#include <stddef.h>
#include <string.h>
#include <switch.h>

static Gr2AudioMix feed;
static Gr2AudioReport notify;
static void *context;

void gr_audioout_mix(float *stereo, uint32_t frames) {
    if (feed) feed(stereo, frames, context);
    else memset(stereo, 0, frames * 2 * sizeof(*stereo));
}

void gr_report_audio(const char *action, const char *detail) {
    if (notify) notify(action, detail, context);
}

void gr_audioout_device_lost(void) {
    gr_report_audio("device", "Horizon audio worker stopped");
}

uint32_t gr2_audio_start(Gr2AudioMix mix, Gr2AudioReport report, void *object) {
    if (!mix || feed) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    feed = mix;
    notify = report;
    context = object;
    const uint32_t rc = gr_switch_audio_start();
    if (rc) {
        feed = NULL;
        notify = NULL;
        context = NULL;
    }
    return rc;
}

void gr2_audio_stop(void) {
    gr_switch_audio_stop();
    feed = NULL;
    notify = NULL;
    context = NULL;
}
