// SPDX-License-Identifier: GPL-2.0-or-later
#include "boot-entry.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cpu/guest_cpu.h"
#include "recomp/rc.h"

#if defined(GR2_BOOT_PROBE)
#define OPTIONAL_IMAGE __attribute__((weak))
#else
#define OPTIONAL_IMAGE
#endif

#define DECLARE_INIT(image) \
    extern const RcFunction *gr2_##image##_init(const RcApi *, size_t *)
#define DECLARE_FIND(image) \
    extern const RcEntry *gr2_##image##_find(uint64_t)

DECLARE_INIT(eboot);
DECLARE_INIT(libc);
DECLARE_INIT(libSceFios2) OPTIONAL_IMAGE;
DECLARE_INIT(libSceJobManager) OPTIONAL_IMAGE;
DECLARE_INIT(libSceNpToolkit) OPTIONAL_IMAGE;
DECLARE_INIT(libSceSecure) OPTIONAL_IMAGE;
DECLARE_FIND(eboot);
DECLARE_FIND(libc);
DECLARE_FIND(libSceJobManager) OPTIONAL_IMAGE;

struct StaticImage {
    const char *name;
    RcInit init;
    const RcEntry *(*find)(uint64_t);
};

static const struct StaticImage images[] = {
    {"librecomp.so", gr2_eboot_init, gr2_eboot_find},
    {"libc.prx.so", gr2_libc_init, gr2_libc_find},
    {"libSceFios2.prx.so", gr2_libSceFios2_init, NULL},
    {"libSceJobManager.prx.so", gr2_libSceJobManager_init, gr2_libSceJobManager_find},
    {"libSceNpToolkit.prx.so", gr2_libSceNpToolkit_init, NULL},
    {"libSceSecure.prx.so", gr2_libSceSecure_init, NULL},
};

/* Redirect these three functions only while compiling upstream recomp.c.
 * Its address/hash verification and host callback table stay in the runtime. */
void *gr2_static_dlopen(const char *path, int mode) {
    (void)mode;
    if (!path)
        return NULL;
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    for (size_t i = 0; i < sizeof(images) / sizeof(*images); ++i) {
        if (images[i].init && strcmp(images[i].name, name) == 0)
            return (void *)&images[i];
    }
    return NULL;
}

void *gr2_static_dlsym(void *handle, const char *name) {
    const struct StaticImage *image = handle;
    if (!image)
        return NULL;
    if (strcmp(name, GUEST_RECOMP_INIT) == 0)
        return (void *)image->init;
    if (strcmp(name, GUEST_RECOMP_FIND) == 0)
        return (void *)image->find;
    return NULL;
}

/* guest_cpu_recomp_load_module checks readability before opening the library. */
int gr2_static_access(const char *path, int mode) {
    return gr2_static_dlopen(path, mode) ? 0 : -1;
}

char *gr2_static_dlerror(void) {
    return "GR2 static AOT image or symbol is unavailable";
}

int gr2_load_main_aot(uintptr_t image_base) {
    if (!image_base || setenv("GUEST_RECOMP_LIB", images[0].name, 1) != 0)
        return -1;
    guest_cpu_recomp_load(image_base);
    return guest_cpu_recomp_functions() ? 0 : -1;
}

void gr2_load_module_aot(const char *prx_name, uintptr_t image_base) {
    char file[64];
    if (!prx_name || !image_base)
        return;
    int length = snprintf(file, sizeof(file), "%s.so", prx_name);
    if (length > 0 && (size_t)length < sizeof(file))
        guest_cpu_recomp_load_module(file, image_base, prx_name);
}

int gr2_start_guest(uintptr_t entry, const void *params, const void *exit_function,
                    void *stack, size_t stack_size) {
    if (!entry || !params || !exit_function || !stack || stack_size < 4096 ||
        stack_size > UINTPTR_MAX - (uintptr_t)stack)
        return -1;
    uintptr_t rsp = (((uintptr_t)stack + stack_size) & ~(uintptr_t)15) - 24;
    memcpy((void *)rsp, params, 2 * sizeof(uint64_t));
    const uint64_t args[] = {(uintptr_t)params, (uintptr_t)exit_function};
    guest_cpu_start_on_stack(entry, 2, args, rsp, stack, stack_size);
    return -1; /* The PS4 executable entry must terminate through exit_function. */
}
