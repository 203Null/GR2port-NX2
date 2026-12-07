// SPDX-License-Identifier: GPL-2.0-or-later
#include "audioout-switch.h"
void gr_report_audio(const char *action, const char *detail);
#include "host.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

enum { QUEUE_DEPTH = 3, AUDIO_FRAMES = 256, CHANNELS = 2, AUDIO_PAGE = 0x1000 };

static _Alignas(AUDIO_PAGE) int16_t pcm[QUEUE_DEPTH][AUDIO_PAGE / sizeof(int16_t)];
static AudioOutBuffer output[QUEUE_DEPTH];
static GrHostThread mixer;
static atomic_bool stopping;
static bool running;
static Result output_error;

static void audio_mix_thread(void *unused) {
    (void)unused;
    float samples[AUDIO_FRAMES * CHANNELS];
    while (!atomic_load_explicit(&stopping, memory_order_relaxed)) {
        AudioOutBuffer *released = NULL;
        uint32_t released_count = 0;
        const Result wait = audoutWaitPlayFinish(&released, &released_count, 20 * 1000 * 1000);
        if (R_VALUE(wait) == MAKERESULT(Module_Kernel, KernelError_TimedOut)) continue;
        if (R_FAILED(wait)) {
            output_error = wait;
            break;
        }
        if (!released_count || !released) continue;
        gr_audioout_mix(samples, AUDIO_FRAMES);
        int16_t *dst = released->buffer;
        for (unsigned i = 0; i < AUDIO_FRAMES * CHANNELS; ++i) {
            const float x = samples[i];
            dst[i] = x <= -1.0f ? INT16_MIN : x >= 1.0f ? INT16_MAX : (int16_t)(x * INT16_MAX);
        }
        armDCacheFlush(dst, AUDIO_PAGE);
        output_error = audoutAppendAudioOutBuffer(released);
        if (R_FAILED(output_error)) break;
    }
    gr_audioout_device_lost();
}

uint32_t gr_switch_audio_start(void) {
    Result rc = audoutInitialize();
    if (R_FAILED(rc)) return rc;
    if (audoutGetSampleRate() != 48000 || audoutGetChannelCount() != CHANNELS ||
        audoutGetPcmFormat() != PcmFormat_Int16) {
        audoutExit();
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    }
    memset(pcm, 0, sizeof(pcm));
    for (unsigned i = 0; i < QUEUE_DEPTH; ++i) {
        output[i] = (AudioOutBuffer){
            .buffer = pcm[i], .buffer_size = AUDIO_PAGE, .data_size = AUDIO_FRAMES * CHANNELS * sizeof(int16_t),
        };
        armDCacheFlush(pcm[i], AUDIO_PAGE);
        rc = audoutAppendAudioOutBuffer(&output[i]);
        if (R_FAILED(rc)) {
            audoutExit();
            return rc;
        }
    }
    rc = audoutStartAudioOut();
    if (R_FAILED(rc)) {
        audoutExit();
        return rc;
    }
    atomic_store_explicit(&stopping, false, memory_order_relaxed);
    output_error = 0;
    if (!gr_host_start(&mixer, audio_mix_thread, NULL)) {
        audoutStopAudioOut();
        audoutExit();
        return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    }
    running = true;
    return 0;
}

void gr_switch_audio_stop(void) {
    if (!running) return;
    atomic_store_explicit(&stopping, true, memory_order_relaxed);
    gr_host_join(&mixer);
    uint64_t played;
    if (R_SUCCEEDED(audoutGetAudioOutPlayedSampleCount(&played))) {
        char detail[96];
        snprintf(detail, sizeof(detail), "%llu frames played by audout", (unsigned long long)played);
        gr_report_audio("stopped", detail);
    }
    if (R_FAILED(output_error)) {
        char detail[36];
        snprintf(detail, sizeof(detail), "Horizon result 0x%08x", output_error);
        gr_report_audio("backend error", detail);
    }
    audoutStopAudioOut();
    audoutExit();
    running = false;
}

