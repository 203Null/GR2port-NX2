// SPDX-License-Identifier: GPL-2.0-or-later
#include "import-audio.h"

#include <string.h>

#include "cpu/guest_cpu.h"
#include "execution.h"
#include "gr_context.h"
#include "ps4_ngs2.h"

bool gr_call_guest_allocator(GuestContext *context, uint64_t address, uint64_t info, int32_t *result) {
    if (!guest_cpu_is_guest((uintptr_t)address)) return false;
    const uint64_t args[] = {info, context->rsi, context->rdx, context->rcx};
    *result = (int32_t)guest_cpu_call((uintptr_t)address, 4, args);
    return true;
}

static int32_t ngs_call(void (*shim)(GuestContext *), uint64_t a0, uint64_t a1, uint64_t a2,
                        uint64_t a3, uint64_t a4) {
    GuestContext context = {
        .rdi = a0, .rsi = a1, .rdx = a2, .rcx = a3, .r8 = a4,
        .rsp = guest_cpu_import_stack(), .mem_size = UINT64_MAX,
    };
    shim(&context);
    return (int32_t)context.rax;
}

static bool valid_allocator(const OrbisNgs2BufferAllocator *allocator) {
    return gr_guest_range((uintptr_t)allocator, sizeof(*allocator), 1) &&
           guest_cpu_is_guest((uintptr_t)allocator->allocHandler) &&
           (!allocator->freeHandler || guest_cpu_is_guest((uintptr_t)allocator->freeHandler));
}

static int32_t system_create(const OrbisNgs2SystemOption *option,
                             const OrbisNgs2BufferAllocator *allocator, OrbisNgs2Handle *out) {
    if (!valid_allocator(allocator)) return (int32_t)ORBIS_NGS2_ERROR_INVALID_BUFFER_ALLOCATOR;
    return ngs_call(shim_sceNgs2SystemCreateWithAllocator, (uintptr_t)option,
                    (uintptr_t)allocator, (uintptr_t)out, 0, 0);
}

static int32_t system_destroy(OrbisNgs2Handle system, OrbisNgs2ContextBufferInfo *out) {
    if (out && !gr_guest_range((uintptr_t)out, sizeof(*out), 2))
        return (int32_t)ORBIS_NGS2_ERROR_INVALID_OUT_ADDRESS;
    return ngs_call(shim_sceNgs2SystemDestroy, system, (uintptr_t)out, 0, 0, 0);
}

static int32_t system_render(OrbisNgs2Handle system, const OrbisNgs2RenderBufferInfo *buffers,
                             uint32_t count) {
    if (count && !gr_guest_range((uintptr_t)buffers, (size_t)count * sizeof(*buffers), 1))
        return (int32_t)ORBIS_NGS2_ERROR_INVALID_BUFFER_INFO;
    for (uint32_t i = 0; i < count; ++i) {
        if (buffers[i].buffer && !gr_guest_range(buffers[i].buffer, buffers[i].bufferSize, 2))
            return (int32_t)ORBIS_NGS2_ERROR_INVALID_BUFFER_ADDRESS;
    }
    return ngs_call(shim_sceNgs2SystemRender, system, (uintptr_t)buffers, count, 0, 0);
}

static int32_t rack_create(OrbisNgs2Handle system, uint32_t kind, const OrbisNgs2RackOption *option,
                           const OrbisNgs2ContextBufferInfo *info, OrbisNgs2Handle *out) {
    if (option && !gr_guest_range((uintptr_t)option, sizeof(*option), 1))
        return (int32_t)ORBIS_NGS2_ERROR_INVALID_OPTION_ADDRESS;
    if (!gr_guest_range((uintptr_t)out, sizeof(*out), 2))
        return (int32_t)ORBIS_NGS2_ERROR_INVALID_OUT_ADDRESS;
    return ngs_call(shim_sceNgs2RackCreate, system, kind, (uintptr_t)option, (uintptr_t)info,
                    (uintptr_t)out);
}

static int32_t rack_create_alloc(OrbisNgs2Handle system, uint32_t kind,
                                 const OrbisNgs2RackOption *option,
                                 const OrbisNgs2BufferAllocator *allocator, OrbisNgs2Handle *out) {
    if (!valid_allocator(allocator)) return (int32_t)ORBIS_NGS2_ERROR_INVALID_BUFFER_ALLOCATOR;
    return ngs_call(shim_sceNgs2RackCreateWithAllocator, system, kind, (uintptr_t)option,
                    (uintptr_t)allocator, (uintptr_t)out);
}

static int32_t rack_destroy(OrbisNgs2Handle rack, OrbisNgs2ContextBufferInfo *out) {
    if (out && !gr_guest_range((uintptr_t)out, sizeof(*out), 2))
        return (int32_t)ORBIS_NGS2_ERROR_INVALID_OUT_ADDRESS;
    return ngs_call(shim_sceNgs2RackDestroy, rack, (uintptr_t)out, 0, 0, 0);
}

static int32_t rack_voice(OrbisNgs2Handle rack, uint32_t voice, OrbisNgs2Handle *out) {
    if (!gr_guest_range((uintptr_t)out, sizeof(*out), 2))
        return (int32_t)ORBIS_NGS2_ERROR_INVALID_OUT_ADDRESS;
    return ngs_call(shim_sceNgs2RackGetVoiceHandle, rack, voice, (uintptr_t)out, 0, 0);
}

static int32_t rack_query(uint32_t kind, const OrbisNgs2RackOption *option,
                          OrbisNgs2ContextBufferInfo *out) {
    if (option && !gr_guest_range((uintptr_t)option, sizeof(*option), 1))
        return (int32_t)ORBIS_NGS2_ERROR_INVALID_OPTION_ADDRESS;
    if (!gr_guest_range((uintptr_t)out, sizeof(*out), 2))
        return (int32_t)ORBIS_NGS2_ERROR_INVALID_OUT_ADDRESS;
    return ngs_call(shim_sceNgs2RackQueryBufferSize, kind, (uintptr_t)option, (uintptr_t)out, 0, 0);
}

static int32_t voice_control(OrbisNgs2Handle voice, const OrbisNgs2VoiceParamHeader *parameters) {
    return ngs_call(shim_sceNgs2VoiceControl, voice, (uintptr_t)parameters, 0, 0, 0);
}

static int32_t voice_state(OrbisNgs2Handle voice, void *out, size_t size) {
    if (!gr_guest_range((uintptr_t)out, size, 2)) return (int32_t)ORBIS_NGS2_ERROR_INVALID_OUT_ADDRESS;
    return ngs_call(shim_sceNgs2VoiceGetState, voice, (uintptr_t)out, size, 0, 0);
}

uintptr_t gr2_ngs2_import(const char *module, const char *nid) {
    if (strcmp(module, "libSceNgs2") != 0) return 0;
    if (strcmp(nid, "mPYgU4oYpuY") == 0) return (uintptr_t)system_create;
    if (strcmp(nid, "u-WrYDaJA3k") == 0) return (uintptr_t)system_destroy;
    if (strcmp(nid, "i0VnXM-C9fc") == 0) return (uintptr_t)system_render;
    if (strcmp(nid, "cLV4aiT9JpA") == 0) return (uintptr_t)rack_create;
    if (strcmp(nid, "U546k6orxQo") == 0) return (uintptr_t)rack_create_alloc;
    if (strcmp(nid, "lCqD7oycmIM") == 0) return (uintptr_t)rack_destroy;
    if (strcmp(nid, "MwmHz8pAdAo") == 0) return (uintptr_t)rack_voice;
    if (strcmp(nid, "0eFLVCfWVds") == 0) return (uintptr_t)rack_query;
    if (strcmp(nid, "uu94irFOGpA") == 0) return (uintptr_t)voice_control;
    if (strcmp(nid, "-TOuuAQ-buE") == 0) return (uintptr_t)voice_state;
    return 0;
}
