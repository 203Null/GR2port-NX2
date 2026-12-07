// SPDX-License-Identifier: GPL-2.0-or-later
// Base-game AppContent for the verified CUSA04943 1.11 boot input.
#include <stdint.h>
#include <stdlib.h>
#include <stddef.h>
#include <stdatomic.h>
#include <string.h>

enum { AppContentModule = 0xb4, FiberModule = 0x6 };
#define MODULE_INVALID_ID ((int32_t)UINT32_C(0x805a1000))
#define MODULE_NOT_LOADED ((int32_t)UINT32_C(0x805a1001))
static atomic_uint app_content_refs;
static atomic_uint fiber_refs;
static atomic_uint platform_modules[256];
static int app_content_initialized;
static int (*check_guest)(uintptr_t, size_t);
static int32_t (*platform_module_load)(uint32_t);

void gr2_app_content_configure(int (*check)(uintptr_t, size_t), int32_t (*start_module)(uint32_t)) {
    check_guest = check;
    platform_module_load = start_module;
}

static int valid(const void *pointer, size_t bytes) {
    return check_guest && check_guest((uintptr_t)pointer, bytes);
}

static int32_t sysmodule_load(uint32_t id) {
    if (id == FiberModule) {
        ++fiber_refs;
        return 0;
    }
    if (id != AppContentModule) {
        if (!platform_module_load)
            return MODULE_INVALID_ID;
        const int32_t result = platform_module_load(id);
        if (result == 0 && id < sizeof(platform_modules) / sizeof(*platform_modules))
            atomic_store(&platform_modules[id], 1);
        return result;
    }
    ++app_content_refs;
    return 0;
}

static int32_t sysmodule_unload(uint32_t id) {
    atomic_uint *refs = id == FiberModule ? &fiber_refs : &app_content_refs;
    if (id != FiberModule && id != AppContentModule)
        return MODULE_NOT_LOADED;
    unsigned previous = atomic_load(refs);
    while (previous && !atomic_compare_exchange_weak(refs, &previous, previous - 1)) {
    }
    if (!previous)
        return MODULE_NOT_LOADED;
    if (id == AppContentModule && previous == 1)
        app_content_initialized = 0;
    return 0;
}

static int32_t sysmodule_is_loaded(uint32_t id) {
    if (!id)
        return MODULE_INVALID_ID;
    if (id == AppContentModule)
        return app_content_refs ? 0 : MODULE_NOT_LOADED;
    if (id == FiberModule)
        return fiber_refs ? 0 : MODULE_NOT_LOADED;
    if (id < sizeof(platform_modules) / sizeof(*platform_modules) && atomic_load(&platform_modules[id]))
        return 0;
    return MODULE_NOT_LOADED;
}

static int32_t app_content_init(const void *input, void *boot) {
    if (!app_content_refs)
        return (int32_t)UINT32_C(0x80d90001);
    if (app_content_initialized)
        return (int32_t)UINT32_C(0x80d90003);
    if (!valid(input, 32) || !valid(boot, 40))
        return (int32_t)UINT32_C(0x80d90002);
    memset(boot, 0, 40);
    app_content_initialized = 1;
    return 0;
}

static int32_t app_content_param(uint32_t id, int32_t *out) {
    if (id > 4 || !valid(out, sizeof(*out)))
        return (int32_t)UINT32_C(0x80d90002);
    /* Full retail base SKU; USER_DEFINED_PARAM_1=111 from the actual patch SFO. */
    const int32_t values[] = {3, 111, 0, 0, 0};
    memcpy(out, &values[id], sizeof(*out));
    return 0;
}

static int32_t app_content_list(uint32_t label, void *list, uint32_t length, uint32_t *count) {
    (void)list;
    (void)length;
    if (!app_content_initialized)
        return (int32_t)UINT32_C(0x80d90001);
    if (label > 7 || !valid(count, sizeof(*count)))
        return (int32_t)UINT32_C(0x80d90002);
    /* This diagnostic mounts the base game and update only. */
    const uint32_t no_addons = 0;
    memcpy(count, &no_addons, sizeof(*count));
    return 0;
}

static int32_t app_content_entitlement_key(uint32_t service_label, const void *entitlement_label,
                                           void *key) {
    if (service_label > 7 || !valid(entitlement_label, 16) || !valid(key, 16))
        return (int32_t)UINT32_C(0x80d90002);
    if (!app_content_initialized)
        return (int32_t)UINT32_C(0x80d90001);
    return (int32_t)UINT32_C(0x80d90007);
}

static int32_t app_content_temp_mount2(uint32_t option, void *mount_point) {
    (void)option;
    if (!app_content_initialized)
        return (int32_t)UINT32_C(0x80d90001);
    if (!valid(mount_point, 16))
        return (int32_t)UINT32_C(0x80d90002);
    return (int32_t)UINT32_C(0x80d90005);
}

static int32_t app_content_temp_unmount(const void *mount_point) {
    if (!app_content_initialized)
        return (int32_t)UINT32_C(0x80d90001);
    if (!valid(mount_point, 16))
        return (int32_t)UINT32_C(0x80d90002);
    return 0;
}

uintptr_t gr2_app_content_import(const char *module, const char *nid) {
    if (strcmp(module, "libSceSysmodule") == 0) {
        if (strcmp(nid, "g8cM39EUZ6o") == 0)
            return (uintptr_t)sysmodule_load;
        if (strcmp(nid, "eR2bZFAAU0Q") == 0)
            return (uintptr_t)sysmodule_unload;
        if (strcmp(nid, "fMP5NHUOaMk") == 0)
            return (uintptr_t)sysmodule_is_loaded;
    }
    if (strcmp(module, "libSceAppContentUtil") == 0 || strcmp(module, "libSceAppContent") == 0) {
        if (strcmp(nid, "R9lA82OraNs") == 0)
            return (uintptr_t)app_content_init;
        if (strcmp(nid, "99b82IKXpH4") == 0)
            return (uintptr_t)app_content_param;
        if (strcmp(nid, "xnd8BJzAxmk") == 0)
            return (uintptr_t)app_content_list;
        if (strcmp(nid, "XTWR0UXvcgs") == 0)
            return (uintptr_t)app_content_entitlement_key;
        if (strcmp(nid, "buYbeLOGWmA") == 0)
            return (uintptr_t)app_content_temp_mount2;
        if (strcmp(nid, "bcolXMmp6qQ") == 0)
            return (uintptr_t)app_content_temp_unmount;
    }
    return 0;
}
