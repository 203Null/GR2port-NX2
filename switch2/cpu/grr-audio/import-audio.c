// SPDX-License-Identifier: GPL-2.0-or-later
#include "import-audio.h"

#include <string.h>

#include "execution.h"
#include "ps4_audio3d.h"
#include "ps4_audioout.h"
#include "ps4_audioout_internal.h"
#ifdef __SWITCH__
#include "audioout-switch.h"
#endif

/* GRR uses a global lock around guest execution. GR2 calls the same mixer
 * from its own pthreads. The shared audio core owns its queues and locks. */
void gr_lock_runtime(void) {}
void gr_unlock_runtime(void) {}
void gr_check_stop(void) {}

static int32_t audio3d_default_parameters(void *out) {
    if (!gr_guest_range((uintptr_t)out, 0x20, 2)) return PS4_AUDIO3D_ERROR_INVALID_PARAMETER;
    return ps4_audio3d_get_default_open_parameters(out);
}

static int32_t audio3d_open(int32_t user, const void *params, uint32_t *port) {
    uint64_t size;
    if (!gr_guest_range((uintptr_t)port, sizeof(*port), 2)) return PS4_AUDIO3D_ERROR_INVALID_PARAMETER;
    *port = UINT32_MAX;
    if (!gr_guest_range((uintptr_t)params, sizeof(size), 1)) return PS4_AUDIO3D_ERROR_INVALID_PARAMETER;
    memcpy(&size, params, sizeof(size));
    size &= ~UINT64_C(7);
    if (size < 0x10 || size > 0x28 || !gr_guest_range((uintptr_t)params, (size_t)size, 1))
        return PS4_AUDIO3D_ERROR_INVALID_PARAMETER;
    return ps4_audio3d_port_open(user, params, port);
}

static int32_t audio3d_attribute(uint32_t port, uint32_t kind, const void *value, uint64_t size) {
    if (size == sizeof(uint32_t) && !gr_guest_range((uintptr_t)value, sizeof(uint32_t), 1))
        return PS4_AUDIO3D_ERROR_INVALID_PARAMETER;
    return ps4_audio3d_port_set_attribute(port, kind, value, size);
}

static int32_t audio3d_queue_level(uint32_t port, uint32_t *level, uint32_t *available) {
    if ((level && !gr_guest_range((uintptr_t)level, sizeof(*level), 2)) ||
        (available && !gr_guest_range((uintptr_t)available, sizeof(*available), 2)))
        return PS4_AUDIO3D_ERROR_INVALID_PARAMETER;
    return ps4_audio3d_port_get_queue_level(port, level, available);
}

static int32_t audio3d_object_reserve(uint32_t port, uint32_t *object) {
    if (!gr_guest_range((uintptr_t)object, sizeof(*object), 2)) return PS4_AUDIO3D_ERROR_INVALID_PARAMETER;
    return ps4_audio3d_object_reserve(port, object);
}

static int32_t audio3d_object_attributes(uint32_t port, uint32_t object, uint64_t count,
                                         const Ps4Audio3dAttribute *attributes) {
    if (count > SIZE_MAX / sizeof(*attributes) ||
        !gr_guest_range((uintptr_t)attributes, (size_t)count * sizeof(*attributes), 1))
        return PS4_AUDIO3D_ERROR_INVALID_PARAMETER;
    for (uint64_t i = 0; i < count; ++i) {
        const Ps4Audio3dAttribute *attribute = &attributes[i];
        const size_t size = (size_t)attribute->value_size;
        if (attribute->value && size && !gr_guest_range(attribute->value, size, 1))
            return PS4_AUDIO3D_ERROR_INVALID_PARAMETER;
        if (attribute->attribute_id == PS4_AUDIO3D_ATTR_PCM && attribute->value &&
            size >= sizeof(Ps4Audio3dPcm)) {
            Ps4Audio3dPcm pcm;
            memcpy(&pcm, (const void *)(uintptr_t)attribute->value, sizeof(pcm));
            const size_t sample_size =
                pcm.format == PS4_AUDIO3D_FORMAT_FLOAT ? sizeof(float) : sizeof(int16_t);
            if (!gr_guest_range(pcm.sample_buffer, pcm.num_samples * sample_size, 1))
                return PS4_AUDIO3D_ERROR_INVALID_PARAMETER;
        }
    }
    return ps4_audio3d_object_set_attributes(port, object, count, attributes, 0);
}

static int32_t audio_init(void) {
    GuestContext context = {0};
    shim_sceAudioOutInit(&context);
    return (int32_t)context.rax;
}

static int32_t audio_get_port_state(int32_t port, void *state) {
    if (!gr_guest_range((uintptr_t)state, 32, 2)) return PS4_AUDIO_OUT_ERROR_INVALID_POINTER;
    GuestContext context = {.rdi = (uint32_t)port, .rsi = (uintptr_t)state};
    shim_sceAudioOutGetPortState(&context);
    return (int32_t)context.rax;
}

static int32_t audio_output(int32_t port, const void *samples) {
    GuestContext context = {.rdi = (uint32_t)port, .rsi = (uintptr_t)samples};
    shim_sceAudioOutOutput(&context);
    return (int32_t)context.rax;
}

static int32_t audio_outputs(const void *batch, uint32_t count) {
    GuestContext context = {.rdi = (uintptr_t)batch, .rsi = count};
    shim_sceAudioOutOutputs(&context);
    return (int32_t)context.rax;
}

uintptr_t gr2_audio_import(const char *module, const char *nid) {
    if (strcmp(module, "libSceAudio3d") == 0) {
        if (strcmp(nid, "UmCvjSmuZIw") == 0) return (uintptr_t)ps4_audio3d_initialize;
        if (strcmp(nid, "Im+jOoa5WAI") == 0) return (uintptr_t)audio3d_default_parameters;
        if (strcmp(nid, "XeDDK0xJWQA") == 0) return (uintptr_t)audio3d_open;
        if (strcmp(nid, "OyVqOeVNtSk") == 0) return (uintptr_t)ps4_audio3d_port_close;
        if (strcmp(nid, "Yq9bfUQ0uJg") == 0) return (uintptr_t)audio3d_attribute;
        if (strcmp(nid, "YaaDbDwKpFM") == 0) return (uintptr_t)audio3d_queue_level;
        if (strcmp(nid, "lw0qrdSjZt8") == 0) return (uintptr_t)ps4_audio3d_port_advance;
        if (strcmp(nid, "VEVhZ9qd4ZY") == 0) return (uintptr_t)ps4_audio3d_port_push;
        if (strcmp(nid, "jO2tec4dJ2M") == 0) return (uintptr_t)audio3d_object_reserve;
        if (strcmp(nid, "1HXxo-+1qCw") == 0) return (uintptr_t)ps4_audio3d_object_unreserve;
        if (strcmp(nid, "4uyHN9q4ZeU") == 0) return (uintptr_t)audio3d_object_attributes;
        if (strcmp(nid, "WW1TS2iz5yc") == 0) return (uintptr_t)ps4_audio3d_terminate;
    }
    if (strcmp(module, "libSceAudioOut") == 0) {
        if (strcmp(nid, "JfEPXVxhFqA") == 0) return (uintptr_t)audio_init;
        if (strcmp(nid, "ekNvsT22rsY") == 0) return (uintptr_t)ps4_audioout_port_open;
        if (strcmp(nid, "s1--uE9mBFw") == 0) return (uintptr_t)ps4_audioout_port_close;
        if (strcmp(nid, "GrQ9s4IrNaQ") == 0) return (uintptr_t)audio_get_port_state;
        if (strcmp(nid, "QOQtbeDqsT4") == 0) return (uintptr_t)audio_output;
        if (strcmp(nid, "w3PdaSTSwGE") == 0) return (uintptr_t)audio_outputs;
        if (strcmp(nid, "wVwPU50pS1c") == 0) return (uintptr_t)ps4_audioout_port_set_mix_level_padspk;
    }
    return 0;
}

void gr2_audio_shutdown(void) {
    ps4_audio3d_terminate();
#ifdef __SWITCH__
    gr_switch_audio_stop();
#endif
}
