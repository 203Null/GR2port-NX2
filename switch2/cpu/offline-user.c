// SPDX-License-Identifier: GPL-2.0-or-later
// Offline PS4 service profile. No PSN account, identity or online entitlement is assigned.
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cpu/guest_cpu.h"

enum { LocalGameUser = 1, NpSignedOut = 1, NpUnavailable = 0 };
enum {
    NetPoolFirst = 3000,
    NetPoolCount = 31,
    NetCallbackCount = 8,
    HttpContextCount = 16,
    HttpTemplateFirst = 100,
    HttpTemplateCount = 64,
    HttpConnFirst = 200,
    HttpConnCount = 64,
    HttpReqFirst = 300,
    HttpReqCount = 64,
};
#define NP_ARGUMENT ((int32_t)UINT32_C(0x80550003))
#define NP_SIGNED_OUT ((int32_t)UINT32_C(0x80550006))
#define NP_CALLBACK_NOT_REGISTERED ((int32_t)UINT32_C(0x80550009))
#define NP_INVALID_SIZE ((int32_t)UINT32_C(0x80550011))
#define USER_NOT_INITIALIZED ((int32_t)UINT32_C(0x80960002))
#define USER_ARGUMENT ((int32_t)UINT32_C(0x80960005))
#define USER_NO_EVENT ((int32_t)UINT32_C(0x80960007))
#define NET_BAD_POOL ((int32_t)UINT32_C(0x80410109))
#define NET_EFAULT ((int32_t)UINT32_C(0x8041010e))
#define NET_BAD_ARGUMENT ((int32_t)UINT32_C(0x80410116))
#define NET_POOL_LIMIT ((int32_t)UINT32_C(0x80410117))
#define NET_EMFILE ((int32_t)UINT32_C(0x80410118))
#define NET_ENETUNREACH ((int32_t)UINT32_C(0x80410133))
#define NET_BAD_NAME ((int32_t)UINT32_C(0x8041013f))
#define NET_RESOLVER_ENOHOST ((int32_t)UINT32_C(0x804101c1))
#define NETCTL_CALLBACK_LIMIT ((int32_t)UINT32_C(0x80412103))
#define NETCTL_ID_NOT_FOUND ((int32_t)UINT32_C(0x80412104))
#define NETCTL_INVALID_ID ((int32_t)UINT32_C(0x80412105))
#define NETCTL_INVALID_ADDR ((int32_t)UINT32_C(0x80412107))
#define NETCTL_DISCONNECTED ((int32_t)UINT32_C(0x80412108))
#define NETCTL_INVALID_SIZE ((int32_t)UINT32_C(0x80412111))
#define SSL_INVALID_ARGUMENT ((int32_t)UINT32_C(0x8095f007))
#define HTTP_INVALID_ARGUMENT ((int32_t)UINT32_C(0x80020016))
#define HTTP_BEFORE_INIT ((int32_t)UINT32_C(0x80431001))
#define HTTP_OUT_OF_MEMORY ((int32_t)UINT32_C(0x80431022))
#define HTTP_ERROR_NETWORK ((int32_t)UINT32_C(0x80431063))
#define HTTP_ERROR_BEFORE_SEND ((int32_t)UINT32_C(0x80431065))
#define HTTP_UNKNOWN_METHOD ((int32_t)UINT32_C(0x8043106b))
#define HTTP_INVALID_ID ((int32_t)UINT32_C(0x80431100))
#define HTTP_INVALID_VALUE ((int32_t)UINT32_C(0x804311fe))
#define HTTP_PARSE_NOT_FOUND ((int32_t)UINT32_C(0x80432025))
#define HTTP_PARSE_INVALID_RESPONSE ((int32_t)UINT32_C(0x80432060))
#define HTTP_PARSE_INVALID_VALUE ((int32_t)UINT32_C(0x804321fe))
#define SIGNIN_NOT_INITIALIZED ((int32_t)UINT32_C(0x81350001))
#define SIGNIN_INVALID_ARGUMENT ((int32_t)UINT32_C(0x81350003))

typedef struct {
    uint64_t size;
    int8_t age;
    char padding[3];
    int32_t country_count;
    uintptr_t countries;
} NpRestriction;

typedef struct {
    uintptr_t entry;
    uintptr_t userdata;
    bool pending;
} OfflineCallback;

typedef struct {
    bool used;
    int32_t ctx_id;
} HttpTemplate;

typedef struct {
    bool used;
    int32_t ctx_id;
    int32_t tmpl_id;
} HttpConnection;

typedef struct {
    bool used;
    int32_t ctx_id;
    int32_t conn_id;
    bool sent;
    bool aborted;
    int32_t last_errno;
} HttpRequest;

static int (*check_guest)(uintptr_t, size_t);
static int user_service_initialized;
static _Atomic bool user_login_event_pending;
static pthread_mutex_t np_callback_lock = PTHREAD_MUTEX_INITIALIZER;
static OfflineCallback np_reachability;
static OfflineCallback np_toolkit_state;
static pthread_mutex_t offline_net_lock = PTHREAD_MUTEX_INITIALIZER;
static bool net_pools[NetPoolCount];
static bool net_epolls[16];
static bool net_resolvers[16];
static bool net_sockets[64];
static bool np_requests[64];
static _Thread_local int32_t offline_net_errno;
static OfflineCallback net_callbacks[NetCallbackCount];
static int32_t ssl_context_id;
static bool http_contexts[HttpContextCount];
static HttpTemplate http_templates[HttpTemplateCount];
static HttpConnection http_connections[HttpConnCount];
static HttpRequest http_requests[HttpReqCount];
static bool signin_initialized;
static bool signin_open;

void gr2_offline_user_configure(int (*check)(uintptr_t, size_t)) {
    check_guest = check;
}

static int valid(const void *pointer, size_t bytes) {
    return check_guest && check_guest((uintptr_t)pointer, bytes);
}

static int32_t user_terminate(void) {
    atomic_store_explicit(&user_login_event_pending, false, memory_order_release);
    user_service_initialized = 0;
    return 0;
}

static int32_t np_content_restriction(const NpRestriction *input) {
    if (!valid(input, sizeof(*input)))
        return NP_ARGUMENT;
    NpRestriction restriction;
    memcpy(&restriction, input, sizeof(restriction));
    if (restriction.size != sizeof(restriction))
        return NP_INVALID_SIZE;
    if (restriction.age < 0 || restriction.country_count < 0 || restriction.country_count > 0x100 ||
        (restriction.country_count && !valid((const void *)restriction.countries,
                                            (size_t)restriction.country_count * 8)))
        return NP_ARGUMENT;
    /* The offline profile exposes no PSN or age-gated online content. */
    return 0;
}

static int32_t np_state(int32_t user, uint32_t *out) {
    if (user < -1 || !valid(out, sizeof(*out)))
        return NP_ARGUMENT;
    const uint32_t signed_out = NpSignedOut;
    memcpy(out, &signed_out, sizeof(signed_out));
    return 0;
}

static int32_t np_identity(int32_t user, void *out) {
    if (user < 0 || !valid(out, 1))
        return NP_ARGUMENT;
    return NP_SIGNED_OUT;
}

static int32_t np_register(OfflineCallback *callback, uintptr_t entry, uintptr_t userdata) {
    if (!entry || !guest_cpu_is_guest(entry))
        return NP_ARGUMENT;
    pthread_mutex_lock(&np_callback_lock);
    *callback = (OfflineCallback){.entry = entry, .userdata = userdata, .pending = true};
    pthread_mutex_unlock(&np_callback_lock);
    return 0;
}

static int32_t np_unregister(OfflineCallback *callback) {
    pthread_mutex_lock(&np_callback_lock);
    const int32_t result = callback->entry ? 0 : NP_CALLBACK_NOT_REGISTERED;
    *callback = (OfflineCallback){0};
    pthread_mutex_unlock(&np_callback_lock);
    return result;
}

static int32_t np_register_reachability(uintptr_t entry, uintptr_t userdata) {
    return np_register(&np_reachability, entry, userdata);
}

static int32_t np_unregister_reachability(void) {
    return np_unregister(&np_reachability);
}

static int32_t np_register_toolkit_state(uintptr_t entry, uintptr_t userdata) {
    return np_register(&np_toolkit_state, entry, userdata);
}

static int32_t np_unregister_toolkit_state(void) {
    return np_unregister(&np_toolkit_state);
}

static void np_deliver(OfflineCallback *callback, uint64_t state) {
    pthread_mutex_lock(&np_callback_lock);
    const OfflineCallback pending = *callback;
    callback->pending = false;
    pthread_mutex_unlock(&np_callback_lock);
    if (pending.pending) {
        const uint64_t args[] = {LocalGameUser, state, pending.userdata};
        guest_cpu_call(pending.entry, 3, args);
    }
}

static int32_t np_check_callbacks(void) {
    np_deliver(&np_toolkit_state, NpSignedOut);
    np_deliver(&np_reachability, NpUnavailable);
    return 0;
}

static int32_t net_pool_alloc(bool *pool, size_t count, int32_t fail_code);
static bool net_pool_has(const bool *pool, size_t count, int32_t id);
static int32_t net_pool_free(bool *pool, size_t count, int32_t id);
static unsigned char http_ascii_lower(unsigned char c);

static int32_t np_create_request(void) {
    return net_pool_alloc(np_requests, sizeof(np_requests) / sizeof(*np_requests), NP_ARGUMENT);
}

static int32_t np_create_async_request(const void *param) {
    (void)param;
    return np_create_request();
}

static int32_t np_delete_request(int32_t id) {
    return net_pool_free(np_requests, sizeof(np_requests) / sizeof(*np_requests), id) == 0
        ? 0 : NP_ARGUMENT;
}

static int32_t np_abort_request(int32_t id) {
    return net_pool_has(np_requests, sizeof(np_requests) / sizeof(*np_requests), id) ? 0 : NP_ARGUMENT;
}

static int32_t np_poll_or_wait_async(int32_t id, int32_t *result) {
    if (!net_pool_has(np_requests, sizeof(np_requests) / sizeof(*np_requests), id))
        return NP_ARGUMENT;
    if (result) {
        if (!valid(result, sizeof(*result)))
            return NP_ARGUMENT;
        const int32_t code = NP_SIGNED_OUT;
        memcpy(result, &code, sizeof(code));
    }
    return 0;
}

static _Atomic uint64_t g_np_signed_out_stub_calls;

uint64_t gr2_offline_np_stub_calls(void) {
    return atomic_load_explicit(&g_np_signed_out_stub_calls, memory_order_relaxed);
}

static int32_t np_signed_out_stub(void) {
    atomic_fetch_add_explicit(&g_np_signed_out_stub_calls, 1u, memory_order_relaxed);
    return NP_SIGNED_OUT;
}

static int32_t np_cmp_np_id(const void *a, const void *b) {
    if (!valid(a, 36) || !valid(b, 36))
        return NP_ARGUMENT;
    return memcmp(a, b, 36);
}

static int32_t np_cmp_online_id(const char *a, const char *b) {
    if (!valid(a, 16) || !valid(b, 16))
        return NP_ARGUMENT;
    for (size_t i = 0; i < 16; ++i) {
        const unsigned char ca = http_ascii_lower((unsigned char)a[i]);
        const unsigned char cb = http_ascii_lower((unsigned char)b[i]);
        if (ca != cb)
            return ca < cb ? -1 : 1;
        if (!ca)
            break;
    }
    return 0;
}

#define TROPHY_INVALID_ARG ((int32_t)UINT32_C(0x80551600))
#define TROPHY_ICON_NOT_FOUND ((int32_t)UINT32_C(0x80551610))

typedef struct {
    uint64_t size;
    uint32_t num_groups;
    uint32_t num_trophies;
    uint32_t num_platinum;
    uint32_t num_gold;
    uint32_t num_silver;
    uint32_t num_bronze;
    char title[128];
    char description[1024];
} NpTrophyGameDetails;
_Static_assert(sizeof(NpTrophyGameDetails) == 1184, "OrbisNpTrophyGameDetails size");

typedef struct {
    uint64_t size;
    uint32_t unlocked_trophies;
    uint32_t unlocked_platinum;
    uint32_t unlocked_gold;
    uint32_t unlocked_silver;
    uint32_t unlocked_bronze;
    uint32_t progress_percentage;
} NpTrophyGameData;
_Static_assert(sizeof(NpTrophyGameData) == 32, "OrbisNpTrophyGameData size");

typedef struct {
    uint64_t size;
    int32_t group_id;
    uint32_t num_trophies;
    uint32_t num_platinum;
    uint32_t num_gold;
    uint32_t num_silver;
    uint32_t num_bronze;
    char title[128];
    char description[1024];
} NpTrophyGroupDetails;
_Static_assert(sizeof(NpTrophyGroupDetails) == 1184, "OrbisNpTrophyGroupDetails size");

typedef struct {
    uint64_t size;
    int32_t group_id;
    uint32_t unlocked_trophies;
    uint32_t unlocked_platinum;
    uint32_t unlocked_gold;
    uint32_t unlocked_silver;
    uint32_t unlocked_bronze;
    uint32_t progress_percentage;
    uint8_t reserved[4];
} NpTrophyGroupData;
_Static_assert(sizeof(NpTrophyGroupData) == 40, "OrbisNpTrophyGroupData size");

typedef struct {
    uint64_t size;
    int32_t trophy_id;
    int32_t trophy_grade;
    int32_t group_id;
    uint8_t hidden;
    uint8_t reserved[3];
    char name[128];
    char description[1024];
} NpTrophyDetails;
_Static_assert(sizeof(NpTrophyDetails) == 1176, "OrbisNpTrophyDetails size");

typedef struct {
    uint64_t size;
    int32_t trophy_id;
    uint8_t unlocked;
    uint8_t reserved[3];
    uint64_t timestamp;
} NpTrophyData;
_Static_assert(sizeof(NpTrophyData) == 24, "OrbisNpTrophyData size");

static int32_t trophy_create_handle_out(int32_t *out) {
    if (!valid(out, sizeof(*out)))
        return TROPHY_INVALID_ARG;
    const int32_t one = 1;
    memcpy(out, &one, sizeof(one));
    return 0;
}

static int32_t trophy_create_context(int32_t *ctx, int32_t user, uint32_t label, uint64_t opt) {
    (void)user;
    (void)label;
    (void)opt;
    return trophy_create_handle_out(ctx);
}

static int32_t trophy_unlock(int32_t ctx, int32_t handle, int32_t trophy_id, int32_t *platinum_id) {
    (void)ctx;
    (void)handle;
    (void)trophy_id;
    if (platinum_id && valid(platinum_id, sizeof(*platinum_id))) {
        const int32_t inv = -1;
        memcpy(platinum_id, &inv, sizeof(inv));
    }
    return 0;
}

static int32_t trophy_get_game_info(int32_t ctx, int32_t handle, void *details_out, void *data_out) {
    (void)ctx;
    (void)handle;
    if (!details_out && !data_out)
        return TROPHY_INVALID_ARG;
    if (details_out) {
        if (!valid(details_out, sizeof(NpTrophyGameDetails)))
            return TROPHY_INVALID_ARG;
        NpTrophyGameDetails det = {0};
        det.size = sizeof(det);
        det.num_groups = 1;
        det.num_trophies = 37;
        det.num_platinum = 1;
        det.num_gold = 5;
        det.num_silver = 10;
        det.num_bronze = 21;
        snprintf(det.title, sizeof(det.title), "Gravity Rush 2");
        memcpy(details_out, &det, sizeof(det));
    }
    if (data_out) {
        if (!valid(data_out, sizeof(NpTrophyGameData)))
            return TROPHY_INVALID_ARG;
        NpTrophyGameData gd = {0};
        gd.size = sizeof(gd);
        memcpy(data_out, &gd, sizeof(gd));
    }
    return 0;
}

static int32_t trophy_get_group_info(int32_t ctx, int32_t handle, int32_t group_id,
                                     void *details_out, void *data_out) {
    (void)ctx;
    (void)handle;
    if (!details_out && !data_out)
        return TROPHY_INVALID_ARG;
    if (details_out) {
        if (!valid(details_out, sizeof(NpTrophyGroupDetails)))
            return TROPHY_INVALID_ARG;
        NpTrophyGroupDetails det = {0};
        det.size = sizeof(det);
        det.group_id = group_id;
        memcpy(details_out, &det, sizeof(det));
    }
    if (data_out) {
        if (!valid(data_out, sizeof(NpTrophyGroupData)))
            return TROPHY_INVALID_ARG;
        NpTrophyGroupData gd = {0};
        gd.size = sizeof(gd);
        gd.group_id = group_id;
        memcpy(data_out, &gd, sizeof(gd));
    }
    return 0;
}

static int32_t trophy_get_trophy_info(int32_t ctx, int32_t handle, int32_t trophy_id,
                                      void *details_out, void *data_out) {
    (void)ctx;
    (void)handle;
    if (!details_out && !data_out)
        return TROPHY_INVALID_ARG;
    if (details_out) {
        if (!valid(details_out, sizeof(NpTrophyDetails)))
            return TROPHY_INVALID_ARG;
        NpTrophyDetails det = {0};
        det.size = sizeof(det);
        det.trophy_id = trophy_id;
        det.trophy_grade = 4; /* Bronze */
        det.group_id = -1;
        memcpy(details_out, &det, sizeof(det));
    }
    if (data_out) {
        if (!valid(data_out, sizeof(NpTrophyData)))
            return TROPHY_INVALID_ARG;
        NpTrophyData td = {0};
        td.size = sizeof(td);
        td.trophy_id = trophy_id;
        td.unlocked = 0;
        memcpy(data_out, &td, sizeof(td));
    }
    return 0;
}

static int32_t trophy_get_icon(int32_t ctx, int32_t handle, void *buf, uint64_t *size) {
    (void)ctx;
    (void)handle;
    (void)buf;
    if (size && valid(size, sizeof(*size))) {
        const uint64_t zero = 0;
        memcpy(size, &zero, sizeof(zero));
    }
    return TROPHY_ICON_NOT_FOUND;
}

static int32_t trophy_get_id_icon(int32_t ctx, int32_t handle, int32_t id,
                                  void *buf, uint64_t *size) {
    (void)id;
    return trophy_get_icon(ctx, handle, buf, size);
}

static int32_t offline_net_lifecycle(void) {
    /* The toolkit can initialize its local state while the profile stays disconnected. */
    return 0;
}

static int32_t net_pool_create(const char *name, int32_t size, int32_t flags) {
    if (flags || size < 4096)
        return NET_BAD_ARGUMENT;
    if (name) {
        for (unsigned i = 0; ; ++i) {
            if (!valid(name + i, 1))
                return NET_BAD_ARGUMENT;
            if (!name[i])
                break;
            if (i == 31)
                return NET_BAD_NAME;
        }
    }
    pthread_mutex_lock(&offline_net_lock);
    for (int32_t i = 0; i < NetPoolCount; ++i) {
        if (!net_pools[i]) {
            net_pools[i] = true;
            pthread_mutex_unlock(&offline_net_lock);
            return NetPoolFirst + i;
        }
    }
    pthread_mutex_unlock(&offline_net_lock);
    return NET_POOL_LIMIT;
}

static int32_t net_pool_destroy(int32_t pool) {
    if (pool < NetPoolFirst || pool >= NetPoolFirst + NetPoolCount)
        return NET_BAD_POOL;
    pthread_mutex_lock(&offline_net_lock);
    bool *used = &net_pools[pool - NetPoolFirst];
    const int32_t result = *used ? 0 : NET_BAD_POOL;
    *used = false;
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t net_pool_alloc(bool *pool, size_t count, int32_t fail_code) {
    pthread_mutex_lock(&offline_net_lock);
    for (size_t i = 0; i < count; ++i) {
        if (!pool[i]) {
            pool[i] = true;
            pthread_mutex_unlock(&offline_net_lock);
            return (int32_t)(i + 1);
        }
    }
    pthread_mutex_unlock(&offline_net_lock);
    return fail_code;
}

static bool net_pool_has(const bool *pool, size_t count, int32_t id) {
    if (id < 1 || (size_t)id > count)
        return false;
    pthread_mutex_lock(&offline_net_lock);
    const bool active = pool[id - 1];
    pthread_mutex_unlock(&offline_net_lock);
    return active;
}

static int32_t net_pool_free(bool *pool, size_t count, int32_t id) {
    if (id < 1 || (size_t)id > count)
        return NET_BAD_POOL;
    pthread_mutex_lock(&offline_net_lock);
    const int32_t result = pool[id - 1] ? 0 : NET_BAD_POOL;
    pool[id - 1] = false;
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t *net_errno_loc(void) {
    return &offline_net_errno;
}

static int32_t net_get_mac_address(unsigned char addr[6], int32_t flags) {
    (void)flags;
    if (!valid(addr, 6))
        return NET_EFAULT;
    const unsigned char mac[6] = {0x02, 0x00, 0x00, 0x47, 0x52, 0x32};
    memcpy(addr, mac, sizeof(mac));
    return 0;
}

static uint16_t net_swap16(uint16_t v) {
    return (uint16_t)((v >> 8) | (v << 8));
}

static const char *net_inet_ntop(int32_t af, const void *src, char *dst, uint32_t size) {
    if (af != 2 || !src || !dst || !valid(src, 4) || size == 0 || !valid(dst, size)) {
        offline_net_errno = 22;
        return NULL;
    }
    unsigned char b[4];
    memcpy(b, src, sizeof(b));
    char buf[16];
    const int n = snprintf(buf, sizeof(buf), "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    if (n < 0 || (uint32_t)(n + 1) > size) {
        offline_net_errno = 28;
        return NULL;
    }
    memcpy(dst, buf, (size_t)n + 1);
    return dst;
}

static int32_t net_inet_pton(int32_t af, const char *src, void *dst) {
    if (af != 2) {
        offline_net_errno = 47;
        return -1;
    }
    if (!src || !dst || !valid(dst, 4)) {
        offline_net_errno = 14;
        return -1;
    }
    char buf[33];
    size_t len = 0;
    for (;;) {
        if (len >= sizeof(buf) - 1 || !valid(src + len, 1))
            return 0;
        buf[len] = src[len];
        if (!buf[len])
            break;
        ++len;
    }
    unsigned char out[4];
    size_t pos = 0;
    for (int part = 0; part < 4; ++part) {
        if (pos >= len || buf[pos] < '0' || buf[pos] > '9')
            return 0;
        uint32_t val = 0;
        size_t digits = 0;
        while (pos < len && buf[pos] >= '0' && buf[pos] <= '9') {
            val = val * 10 + (uint32_t)(buf[pos] - '0');
            if (val > 255 || ++digits > 3)
                return 0;
            ++pos;
        }
        out[part] = (unsigned char)val;
        if (part < 3) {
            if (pos >= len || buf[pos] != '.')
                return 0;
            ++pos;
        }
    }
    if (pos != len)
        return 0;
    memcpy(dst, out, sizeof(out));
    return 1;
}

static int32_t net_epoll_create(const char *name, int32_t flags) {
    (void)name;
    (void)flags;
    return net_pool_alloc(net_epolls, sizeof(net_epolls) / sizeof(*net_epolls), NET_EMFILE);
}

static int32_t net_epoll_destroy(int32_t eid) {
    return net_pool_free(net_epolls, sizeof(net_epolls) / sizeof(*net_epolls), eid);
}

static int32_t net_epoll_control(int32_t eid, int32_t op, int32_t id, void *ev) {
    (void)op;
    (void)id;
    (void)ev;
    return net_pool_has(net_epolls, sizeof(net_epolls) / sizeof(*net_epolls), eid) ? 0 : NET_BAD_POOL;
}

static int32_t net_epoll_wait(int32_t eid, void *events, int32_t maxevents, int32_t timeout) {
    (void)events;
    (void)maxevents;
    (void)timeout;
    return net_pool_has(net_epolls, sizeof(net_epolls) / sizeof(*net_epolls), eid) ? 0 : NET_BAD_POOL;
}

static int32_t net_epoll_abort(int32_t eid, int32_t flags) {
    (void)flags;
    return net_pool_has(net_epolls, sizeof(net_epolls) / sizeof(*net_epolls), eid) ? 0 : NET_BAD_POOL;
}

static int32_t net_resolver_create(const char *name, int32_t memid, int32_t flags) {
    (void)name;
    (void)memid;
    (void)flags;
    return net_pool_alloc(net_resolvers, sizeof(net_resolvers) / sizeof(*net_resolvers), NET_EMFILE);
}

static int32_t net_resolver_abort(int32_t rid, int32_t flags) {
    (void)flags;
    return net_pool_has(net_resolvers, sizeof(net_resolvers) / sizeof(*net_resolvers), rid) ? 0 : NET_BAD_POOL;
}

static int32_t net_resolver_get_error(int32_t rid, int32_t *err) {
    if (!net_pool_has(net_resolvers, sizeof(net_resolvers) / sizeof(*net_resolvers), rid))
        return NET_BAD_POOL;
    if (err && valid(err, sizeof(*err))) {
        const int32_t code = NET_RESOLVER_ENOHOST;
        memcpy(err, &code, sizeof(code));
    }
    return 0;
}

static int32_t net_resolver_start_ntoa_multi(int32_t rid, const char *hostname, void *addrs,
                                             int32_t *count, int32_t timeout, int32_t retry,
                                             int32_t flags) {
    (void)hostname;
    (void)addrs;
    (void)timeout;
    (void)retry;
    (void)flags;
    if (!net_pool_has(net_resolvers, sizeof(net_resolvers) / sizeof(*net_resolvers), rid))
        return NET_BAD_POOL;
    if (count && valid(count, sizeof(*count))) {
        const int32_t zero = 0;
        memcpy(count, &zero, sizeof(zero));
    }
    return NET_RESOLVER_ENOHOST;
}

static int32_t net_socket(const char *name, int32_t family, int32_t type, int32_t protocol) {
    (void)name;
    (void)family;
    (void)type;
    (void)protocol;
    return net_pool_alloc(net_sockets, sizeof(net_sockets) / sizeof(*net_sockets), NET_EMFILE);
}

static int32_t net_socket_close(int32_t s) {
    return net_pool_free(net_sockets, sizeof(net_sockets) / sizeof(*net_sockets), s);
}

static int32_t net_socket_noop(int32_t s) {
    return net_pool_has(net_sockets, sizeof(net_sockets) / sizeof(*net_sockets), s) ? 0 : NET_BAD_POOL;
}

static int32_t net_socket_unreach(int32_t s) {
    if (!net_pool_has(net_sockets, sizeof(net_sockets) / sizeof(*net_sockets), s))
        return NET_BAD_POOL;
    offline_net_errno = 51;
    return NET_ENETUNREACH;
}

static int32_t netctl_get_state(int32_t *out) {
    if (!valid(out, sizeof(*out)))
        return NETCTL_INVALID_ADDR;
    const int32_t disconnected = 0;
    memcpy(out, &disconnected, sizeof(disconnected));
    return 0;
}

static int32_t netctl_get_result(int32_t event, int32_t *out) {
    (void)event;
    if (!valid(out, sizeof(*out)))
        return NETCTL_INVALID_ADDR;
    const int32_t no_event_error = 0;
    memcpy(out, &no_event_error, sizeof(no_event_error));
    return 0;
}

static int32_t netctl_get_info(int32_t code, void *out) {
    (void)code;
    (void)out;
    return NETCTL_DISCONNECTED;
}

static int32_t netctl_get_nat_info(void *out) {
    const struct {
        uint32_t size, stun_status, nat_type;
        unsigned char address[4];
    } info = {16, 0, 0, {127, 0, 0, 1}};
    if (!valid(out, sizeof(info)))
        return NETCTL_INVALID_ADDR;
    uint32_t size;
    memcpy(&size, out, sizeof(size));
    if (size != sizeof(info))
        return NETCTL_INVALID_SIZE;
    memcpy(out, &info, sizeof(info));
    return 0;
}

static int32_t netctl_register(uintptr_t entry, uintptr_t userdata, int32_t *out) {
    if (!valid(out, sizeof(*out)) || !entry || !guest_cpu_is_guest(entry))
        return NETCTL_INVALID_ADDR;
    pthread_mutex_lock(&offline_net_lock);
    for (int32_t i = 0; i < NetCallbackCount; ++i) {
        if (!net_callbacks[i].entry) {
            net_callbacks[i] = (OfflineCallback){.entry = entry, .userdata = userdata, .pending = true};
            memcpy(out, &i, sizeof(i));
            pthread_mutex_unlock(&offline_net_lock);
            return 0;
        }
    }
    pthread_mutex_unlock(&offline_net_lock);
    return NETCTL_CALLBACK_LIMIT;
}

static int32_t netctl_unregister(int32_t id) {
    if (id < 0 || id >= NetCallbackCount)
        return NETCTL_INVALID_ID;
    pthread_mutex_lock(&offline_net_lock);
    const int32_t result = net_callbacks[id].entry ? 0 : NETCTL_ID_NOT_FOUND;
    net_callbacks[id] = (OfflineCallback){0};
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t netctl_check(void) {
    OfflineCallback due[NetCallbackCount];
    size_t count = 0;
    pthread_mutex_lock(&offline_net_lock);
    for (size_t i = 0; i < NetCallbackCount; ++i) {
        if (net_callbacks[i].pending) {
            due[count++] = net_callbacks[i];
            net_callbacks[i].pending = false;
        }
    }
    pthread_mutex_unlock(&offline_net_lock);
    /* GRR's callback pump delivers the initial state once per registration. */
    for (size_t i = 0; i < count; ++i) {
        const uint64_t args[] = {1, due[i].userdata}; /* disconnected event */
        guest_cpu_call(due[i].entry, 2, args);
    }
    return 0;
}

static int32_t offline_ssl_init(size_t pool_size) {
    (void)pool_size;
    pthread_mutex_lock(&offline_net_lock);
    const int32_t id = ssl_context_id < INT32_MAX ? ++ssl_context_id : SSL_INVALID_ARGUMENT;
    pthread_mutex_unlock(&offline_net_lock);
    return id;
}

static int32_t offline_http_init(int32_t net, int32_t ssl, uint64_t pool_size) {
    (void)net;
    (void)ssl;
    if (!pool_size)
        return HTTP_INVALID_ARGUMENT;
    pthread_mutex_lock(&offline_net_lock);
    for (int32_t i = 0; i < HttpContextCount; ++i) {
        if (!http_contexts[i]) {
            http_contexts[i] = true;
            pthread_mutex_unlock(&offline_net_lock);
            return i + 1;
        }
    }
    pthread_mutex_unlock(&offline_net_lock);
    return HTTP_OUT_OF_MEMORY;
}

static HttpTemplate *http_find_template_locked(int32_t id) {
    if (id < HttpTemplateFirst || id >= HttpTemplateFirst + HttpTemplateCount)
        return NULL;
    HttpTemplate *t = &http_templates[id - HttpTemplateFirst];
    return t->used ? t : NULL;
}

static HttpConnection *http_find_connection_locked(int32_t id) {
    if (id < HttpConnFirst || id >= HttpConnFirst + HttpConnCount)
        return NULL;
    HttpConnection *c = &http_connections[id - HttpConnFirst];
    return c->used ? c : NULL;
}

static HttpRequest *http_find_request_locked(int32_t id) {
    if (id < HttpReqFirst || id >= HttpReqFirst + HttpReqCount)
        return NULL;
    HttpRequest *r = &http_requests[id - HttpReqFirst];
    return r->used ? r : NULL;
}

static bool http_valid_object_locked(int32_t id) {
    return http_find_template_locked(id) != NULL ||
           http_find_connection_locked(id) != NULL ||
           http_find_request_locked(id) != NULL;
}

static bool http_ascii_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}

static unsigned char http_ascii_lower(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

static bool http_strncaseeq(const char *a, const char *b, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        if (http_ascii_lower((unsigned char)a[i]) != http_ascii_lower((unsigned char)b[i]))
            return false;
    }
    return true;
}

static bool http_is_unreserved(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '_' || c == '.' || c == '~';
}

static int32_t offline_http_term(int32_t id) {
    if (id < 1 || id > HttpContextCount)
        return HTTP_INVALID_ID;
    pthread_mutex_lock(&offline_net_lock);
    bool *active = &http_contexts[id - 1];
    const int32_t result = *active ? 0 : HTTP_INVALID_ID;
    *active = false;
    if (result == 0) {
        for (int32_t i = 0; i < HttpTemplateCount; ++i) {
            if (http_templates[i].used && http_templates[i].ctx_id == id)
                http_templates[i] = (HttpTemplate){0};
        }
        for (int32_t i = 0; i < HttpConnCount; ++i) {
            if (http_connections[i].used && http_connections[i].ctx_id == id)
                http_connections[i] = (HttpConnection){0};
        }
        for (int32_t i = 0; i < HttpReqCount; ++i) {
            if (http_requests[i].used && http_requests[i].ctx_id == id)
                http_requests[i] = (HttpRequest){0};
        }
    }
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t http_create_template(int32_t ctx_id, const char *user_agent, int32_t http_ver,
                                    int32_t auto_proxy_conf) {
    (void)http_ver;
    (void)auto_proxy_conf;
    if (!user_agent || !valid(user_agent, 1))
        return HTTP_INVALID_VALUE;
    pthread_mutex_lock(&offline_net_lock);
    int32_t result = HTTP_INVALID_ID;
    if (ctx_id >= 1 && ctx_id <= HttpContextCount && http_contexts[ctx_id - 1]) {
        result = HTTP_OUT_OF_MEMORY;
        for (int32_t i = 0; i < HttpTemplateCount; ++i) {
            if (!http_templates[i].used) {
                http_templates[i] = (HttpTemplate){.used = true, .ctx_id = ctx_id};
                result = HttpTemplateFirst + i;
                break;
            }
        }
    }
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t http_delete_template(int32_t tmpl_id) {
    pthread_mutex_lock(&offline_net_lock);
    HttpTemplate *t = http_find_template_locked(tmpl_id);
    if (!t) {
        pthread_mutex_unlock(&offline_net_lock);
        return HTTP_INVALID_ID;
    }
    *t = (HttpTemplate){0};
    for (int32_t i = 0; i < HttpConnCount; ++i) {
        if (http_connections[i].used && http_connections[i].tmpl_id == tmpl_id) {
            const int32_t conn_id = HttpConnFirst + i;
            for (int32_t j = 0; j < HttpReqCount; ++j) {
                if (http_requests[j].used && http_requests[j].conn_id == conn_id)
                    http_requests[j] = (HttpRequest){0};
            }
            http_connections[i] = (HttpConnection){0};
        }
    }
    pthread_mutex_unlock(&offline_net_lock);
    return 0;
}

static int32_t http_create_connection_with_url(int32_t tmpl_id, const char *url, int32_t keep_alive) {
    (void)keep_alive;
    if (!url || !valid(url, 1))
        return HTTP_INVALID_VALUE;
    pthread_mutex_lock(&offline_net_lock);
    int32_t result = HTTP_INVALID_ID;
    const HttpTemplate *t = http_find_template_locked(tmpl_id);
    if (t) {
        result = HTTP_OUT_OF_MEMORY;
        for (int32_t i = 0; i < HttpConnCount; ++i) {
            if (!http_connections[i].used) {
                http_connections[i] = (HttpConnection){
                    .used = true,
                    .ctx_id = t->ctx_id,
                    .tmpl_id = tmpl_id,
                };
                result = HttpConnFirst + i;
                break;
            }
        }
    }
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t http_delete_connection(int32_t conn_id) {
    pthread_mutex_lock(&offline_net_lock);
    HttpConnection *c = http_find_connection_locked(conn_id);
    if (!c) {
        pthread_mutex_unlock(&offline_net_lock);
        return HTTP_INVALID_ID;
    }
    *c = (HttpConnection){0};
    for (int32_t i = 0; i < HttpReqCount; ++i) {
        if (http_requests[i].used && http_requests[i].conn_id == conn_id)
            http_requests[i] = (HttpRequest){0};
    }
    pthread_mutex_unlock(&offline_net_lock);
    return 0;
}

static int32_t http_create_request_with_url(int32_t conn_id, int32_t method, const char *url,
                                            uint64_t content_length) {
    (void)content_length;
    if (method < 0 || method >= 8)
        return HTTP_UNKNOWN_METHOD;
    if (!url || !valid(url, 1))
        return HTTP_INVALID_VALUE;
    pthread_mutex_lock(&offline_net_lock);
    int32_t result = HTTP_INVALID_ID;
    const HttpConnection *c = http_find_connection_locked(conn_id);
    if (c) {
        result = HTTP_OUT_OF_MEMORY;
        for (int32_t i = 0; i < HttpReqCount; ++i) {
            if (!http_requests[i].used) {
                http_requests[i] = (HttpRequest){
                    .used = true,
                    .ctx_id = c->ctx_id,
                    .conn_id = conn_id,
                    .sent = false,
                    .aborted = false,
                    .last_errno = 0,
                };
                result = HttpReqFirst + i;
                break;
            }
        }
    }
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t http_delete_request(int32_t req_id) {
    pthread_mutex_lock(&offline_net_lock);
    HttpRequest *r = http_find_request_locked(req_id);
    if (!r) {
        pthread_mutex_unlock(&offline_net_lock);
        return HTTP_INVALID_ID;
    }
    *r = (HttpRequest){0};
    pthread_mutex_unlock(&offline_net_lock);
    return 0;
}

static int32_t http_add_request_header(int32_t id, const char *name, const char *value, int32_t mode) {
    (void)name;
    (void)value;
    (void)mode;
    pthread_mutex_lock(&offline_net_lock);
    const int32_t result = http_valid_object_locked(id) ? 0 : HTTP_INVALID_ID;
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t http_send_request(int32_t req_id, const void *post_data, uint64_t size) {
    (void)post_data;
    (void)size;
    pthread_mutex_lock(&offline_net_lock);
    HttpRequest *r = http_find_request_locked(req_id);
    if (!r) {
        pthread_mutex_unlock(&offline_net_lock);
        return HTTP_INVALID_ID;
    }
    r->sent = true;
    r->last_errno = HTTP_ERROR_NETWORK;
    pthread_mutex_unlock(&offline_net_lock);
    return HTTP_ERROR_NETWORK;
}

static int32_t http_abort_request(int32_t req_id) {
    pthread_mutex_lock(&offline_net_lock);
    HttpRequest *r = http_find_request_locked(req_id);
    if (!r) {
        pthread_mutex_unlock(&offline_net_lock);
        return HTTP_INVALID_ID;
    }
    r->aborted = true;
    pthread_mutex_unlock(&offline_net_lock);
    return 0;
}

static int32_t http_get_last_errno(int32_t req_id, int32_t *err_num) {
    pthread_mutex_lock(&offline_net_lock);
    const HttpRequest *r = http_find_request_locked(req_id);
    if (!r) {
        pthread_mutex_unlock(&offline_net_lock);
        return HTTP_INVALID_ID;
    }
    const int32_t err = r->last_errno ? r->last_errno : HTTP_ERROR_NETWORK;
    pthread_mutex_unlock(&offline_net_lock);
    if (err_num) {
        if (!valid(err_num, sizeof(*err_num)))
            return HTTP_INVALID_VALUE;
        memcpy(err_num, &err, sizeof(err));
    }
    return 0;
}

static int32_t http_get_status_code(int32_t req_id, int32_t *status_code) {
    if (!valid(status_code, sizeof(*status_code)))
        return HTTP_INVALID_VALUE;
    pthread_mutex_lock(&offline_net_lock);
    const HttpRequest *r = http_find_request_locked(req_id);
    const int32_t result = !r ? HTTP_INVALID_ID : (r->sent ? HTTP_ERROR_NETWORK : HTTP_ERROR_BEFORE_SEND);
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t http_get_response_content_length(int32_t req_id, int32_t *result_out,
                                                uint64_t *content_length) {
    if (!valid(result_out, sizeof(*result_out)) || !valid(content_length, sizeof(*content_length)))
        return HTTP_INVALID_VALUE;
    pthread_mutex_lock(&offline_net_lock);
    const HttpRequest *r = http_find_request_locked(req_id);
    const int32_t result = !r ? HTTP_INVALID_ID : (r->sent ? HTTP_ERROR_NETWORK : HTTP_ERROR_BEFORE_SEND);
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t http_read_data(int32_t req_id, void *data, uint32_t size) {
    if (!size || !valid(data, size))
        return HTTP_INVALID_VALUE;
    pthread_mutex_lock(&offline_net_lock);
    const HttpRequest *r = http_find_request_locked(req_id);
    const int32_t result = !r ? HTTP_INVALID_ID : (r->sent ? HTTP_ERROR_NETWORK : HTTP_ERROR_BEFORE_SEND);
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t http_get_all_response_headers(int32_t req_id, char **header, uint64_t *header_size) {
    (void)header;
    (void)header_size;
    pthread_mutex_lock(&offline_net_lock);
    const HttpRequest *r = http_find_request_locked(req_id);
    const int32_t result = !r ? HTTP_INVALID_ID : (r->sent ? HTTP_ERROR_NETWORK : HTTP_ERROR_BEFORE_SEND);
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t http_set_option_noop(int32_t id) {
    pthread_mutex_lock(&offline_net_lock);
    const int32_t result = http_valid_object_locked(id) ? 0 : HTTP_INVALID_ID;
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t https_get_ssl_error(int32_t id, int32_t *err_num, uint32_t *detail) {
    pthread_mutex_lock(&offline_net_lock);
    const bool ok = http_valid_object_locked(id);
    pthread_mutex_unlock(&offline_net_lock);
    if (!ok)
        return HTTP_INVALID_ID;
    if (err_num) {
        if (!valid(err_num, sizeof(*err_num)))
            return HTTP_INVALID_VALUE;
        const int32_t zero = 0;
        memcpy(err_num, &zero, sizeof(zero));
    }
    if (detail) {
        if (!valid(detail, sizeof(*detail)))
            return HTTP_INVALID_VALUE;
        const uint32_t zero = 0;
        memcpy(detail, &zero, sizeof(zero));
    }
    return 0;
}

static int32_t http_uri_escape(char *out, uint64_t *require, uint64_t prepare, const char *in) {
    if (!in)
        return HTTP_INVALID_VALUE;
    uint64_t len = 0;
    uint64_t needed = 1;
    for (;;) {
        if (len >= 0x10000 || !valid(in + len, 1))
            return HTTP_INVALID_VALUE;
        const unsigned char c = (unsigned char)in[len];
        if (!c)
            break;
        needed += http_is_unreserved(c) ? 1 : 3;
        ++len;
    }
    if (require) {
        if (!valid(require, sizeof(*require)))
            return HTTP_INVALID_VALUE;
        memcpy(require, &needed, sizeof(needed));
    }
    if (!out)
        return 0;
    if (prepare < needed)
        return HTTP_OUT_OF_MEMORY;
    if (!valid(out, (size_t)needed))
        return HTTP_INVALID_VALUE;
    static const char hex_chars[] = "0123456789ABCDEF";
    char *dst = out;
    for (uint64_t i = 0; i < len; ++i) {
        const unsigned char c = (unsigned char)in[i];
        if (http_is_unreserved(c)) {
            *dst++ = (char)c;
        } else {
            *dst++ = '%';
            *dst++ = hex_chars[(c >> 4) & 0x0F];
            *dst++ = hex_chars[c & 0x0F];
        }
    }
    *dst = '\0';
    return 0;
}

static int32_t http_parse_response_header(const char *header, uint64_t header_len, const char *field_str,
                                          const char **field_value, uint64_t *value_len) {
    if (!header || (header_len > 0 && !valid(header, (size_t)header_len)))
        return HTTP_PARSE_INVALID_RESPONSE;
    if (!field_str || !field_value || !value_len ||
        !valid(field_value, sizeof(*field_value)) || !valid(value_len, sizeof(*value_len)))
        return HTTP_PARSE_INVALID_VALUE;
    uint64_t field_str_len = 0;
    while (field_str_len < 0xfff) {
        if (!valid(field_str + field_str_len, 1))
            return HTTP_PARSE_INVALID_VALUE;
        if (!field_str[field_str_len])
            break;
        ++field_str_len;
    }
    bool at_line_start = true;
    uint64_t value_offset = 0;
    bool found = false;
    if (header_len != 0) {
        uint64_t cur = 0;
        for (;;) {
            if (at_line_start && !http_ascii_space((unsigned char)header[cur])) {
                if (field_str_len < header_len - cur &&
                    http_strncaseeq(field_str, header + cur, (size_t)field_str_len) &&
                    header[cur + field_str_len] == ':') {
                    value_offset = cur + field_str_len + 1;
                    found = true;
                    break;
                }
            }
            at_line_start = (header[cur] == '\n');
            ++cur;
            if (cur >= header_len)
                break;
        }
    }
    if (!found)
        return HTTP_PARSE_NOT_FOUND;

    while (value_offset < header_len) {
        const unsigned char c = (unsigned char)header[value_offset];
        if (!http_ascii_space(c))
            break;
        if (c == '\n') {
            ++value_offset;
            break;
        }
        ++value_offset;
    }

    const uint64_t value_start = value_offset;
    uint64_t scan = value_offset;
    uint64_t line_end = value_offset;
    uint64_t length_end = value_offset;
    if (value_offset < header_len) {
        while (scan < header_len) {
            while (scan < header_len && header[scan] != '\n')
                ++scan;
            if (scan >= header_len) {
                length_end = header_len;
                line_end = header_len;
                break;
            }
            const bool saw_cr = (scan > value_start && header[scan - 1] == '\r');
            const uint64_t after_lf = scan + 1;
            if (after_lf < header_len && (header[after_lf] == ' ' || header[after_lf] == '\t')) {
                scan = after_lf;
                continue;
            }
            line_end = after_lf;
            length_end = saw_cr ? (scan - 1) : scan;
            break;
        }
    } else {
        line_end = header_len;
        length_end = header_len;
    }

    const uint64_t final_len = (length_end > value_start) ? (length_end - value_start) : 0;
    if (final_len == 0) {
        const char *null_val = NULL;
        const uint64_t zero = 0;
        memcpy(field_value, &null_val, sizeof(null_val));
        memcpy(value_len, &zero, sizeof(zero));
        return 0;
    }
    const char *out_val = header + value_start;
    memcpy(field_value, &out_val, sizeof(out_val));
    memcpy(value_len, &final_len, sizeof(final_len));
    return (int32_t)line_end;
}

static int32_t signin_init(void) {
    pthread_mutex_lock(&offline_net_lock);
    signin_initialized = true;
    pthread_mutex_unlock(&offline_net_lock);
    return 0;
}

static int32_t signin_show(void) {
    pthread_mutex_lock(&offline_net_lock);
    const int32_t result = signin_initialized ? 0 : SIGNIN_NOT_INITIALIZED;
    signin_open = signin_initialized;
    pthread_mutex_unlock(&offline_net_lock);
    return result;
}

static int32_t signin_status(void) {
    pthread_mutex_lock(&offline_net_lock);
    const int32_t status = signin_open ? 3 : 0;
    pthread_mutex_unlock(&offline_net_lock);
    return status;
}

static int32_t signin_result(int32_t *out) {
    pthread_mutex_lock(&offline_net_lock);
    const bool initialized = signin_initialized;
    pthread_mutex_unlock(&offline_net_lock);
    if (!initialized)
        return SIGNIN_NOT_INITIALIZED;
    if (!valid(out, 16))
        return SIGNIN_INVALID_ARGUMENT;
    const int32_t canceled = 1;
    memcpy(out, &canceled, sizeof(canceled));
    return 0;
}

static int32_t signin_close(void) {
    pthread_mutex_lock(&offline_net_lock);
    signin_open = false;
    pthread_mutex_unlock(&offline_net_lock);
    return 0;
}

static int32_t signin_term(void) {
    pthread_mutex_lock(&offline_net_lock);
    signin_initialized = false;
    signin_open = false;
    pthread_mutex_unlock(&offline_net_lock);
    return 0;
}

static int32_t user_initialize(const void *param) {
    if (param && !valid(param, sizeof(int32_t)))
        return USER_ARGUMENT;
    if (user_service_initialized)
        return (int32_t)UINT32_C(0x80960001);
    user_service_initialized = 1;
    atomic_store_explicit(&user_login_event_pending, true, memory_order_release);
    return 0;
}

static int32_t user_initial(int32_t *out) {
    if (!valid(out, sizeof(*out)))
        return USER_ARGUMENT;
    const int32_t local_user = LocalGameUser;
    memcpy(out, &local_user, sizeof(local_user));
    return 0;
}

static int32_t user_list(int32_t *out) {
    const int32_t users[] = {LocalGameUser, -1, -1, -1};
    if (!valid(out, sizeof(users)))
        return USER_ARGUMENT;
    memcpy(out, users, sizeof(users));
    return 0;
}

static int32_t user_name(int32_t user, char *out, size_t capacity) {
    const char local_name[] = "Player";
    if (user != LocalGameUser || capacity < sizeof(local_name) || !valid(out, sizeof(local_name)))
        return USER_ARGUMENT;
    memcpy(out, local_name, sizeof(local_name));
    return 0;
}

static int32_t user_events(void *out) {
    if (!user_service_initialized)
        return USER_NOT_INITIALIZED;
    if (!valid(out, 8))
        return USER_ARGUMENT;
    if (atomic_exchange_explicit(&user_login_event_pending, false, memory_order_acq_rel)) {
        const int32_t event[2] = {0, LocalGameUser};
        memcpy(out, event, sizeof(event));
        return 0;
    }
    return USER_NO_EVENT;
}

uintptr_t gr2_offline_user_import(const char *library, const char *nid) {
    if (strcmp(library, "libSceNpManager") == 0) {
        if (strcmp(nid, "A2CQ3kgSopQ") == 0)
            return (uintptr_t)np_content_restriction;
        if (strcmp(nid, "eQH7nWPcAgc") == 0)
            return (uintptr_t)np_state;
        if (strcmp(nid, "p-o74CnoNzY") == 0)
            return (uintptr_t)np_identity;
        if (strcmp(nid, "hw5KNqAAels") == 0)
            return (uintptr_t)np_register_reachability;
        if (strcmp(nid, "cRILAEvn+9M") == 0)
            return (uintptr_t)np_unregister_reachability;
        if (strcmp(nid, "3Zl8BePTh9Y") == 0 || strcmp(nid, "JELHf4xPufo") == 0)
            return (uintptr_t)np_check_callbacks;
        if (strcmp(nid, "GpLQDNKICac") == 0)
            return (uintptr_t)np_create_request;
        if (strcmp(nid, "eiqMCt9UshI") == 0)
            return (uintptr_t)np_create_async_request;
        if (strcmp(nid, "S7QTn72PrDw") == 0)
            return (uintptr_t)np_delete_request;
        if (strcmp(nid, "OzKvTvg3ZYU") == 0)
            return (uintptr_t)np_abort_request;
        if (strcmp(nid, "uqcPJLWL08M") == 0 || strcmp(nid, "jyi5p9XWUSs") == 0)
            return (uintptr_t)np_poll_or_wait_async;
        if (strcmp(nid, "2rsFmlGWleQ") == 0 || strcmp(nid, "Ghz9iWDUtC4") == 0 ||
            strcmp(nid, "a8R9-75u4iM") == 0 || strcmp(nid, "KZ1Mj9yEGYc") == 0 ||
            strcmp(nid, "XDncXQIJUSk") == 0 || strcmp(nid, "ilwLM4zOmu4") == 0 ||
            strcmp(nid, "F6E4ycq9Dbg") == 0)
            return (uintptr_t)np_signed_out_stub;
        if (strcmp(nid, "Ec63y59l9tw") == 0 || strcmp(nid, "xViqJdDgKl0") == 0)
            return (uintptr_t)offline_net_lifecycle;
    } else if (strcmp(library, "libSceNpCommon") == 0) {
        if (strcmp(nid, "i8UmXTSq7N4") == 0)
            return (uintptr_t)np_cmp_np_id;
        if (strcmp(nid, "dj+O5aD2a0Q") == 0)
            return (uintptr_t)np_cmp_online_id;
    } else if (strcmp(library, "libSceNpTrophy") == 0) {
        if (strcmp(nid, "XbkjbobZlCY") == 0)
            return (uintptr_t)trophy_create_context;
        if (strcmp(nid, "q7U6tEAQf7c") == 0)
            return (uintptr_t)trophy_create_handle_out;
        if (strcmp(nid, "E1Wrwd07Lr8") == 0 || strcmp(nid, "GNcF4oidY0Y") == 0 ||
            strcmp(nid, "TJCAxto9SEU") == 0 || strcmp(nid, "aTnHs7W-9Uk") == 0 ||
            strcmp(nid, "cqGkYAN-gRw") == 0)
            return (uintptr_t)offline_net_lifecycle;
        if (strcmp(nid, "28xmRUFao68") == 0)
            return (uintptr_t)trophy_unlock;
        if (strcmp(nid, "YYP3f2W09og") == 0)
            return (uintptr_t)trophy_get_game_info;
        if (strcmp(nid, "wTUwGfspKic") == 0)
            return (uintptr_t)trophy_get_group_info;
        if (strcmp(nid, "qqUVGDgQBm0") == 0)
            return (uintptr_t)trophy_get_trophy_info;
        if (strcmp(nid, "HLwz1fRIycA") == 0)
            return (uintptr_t)trophy_get_icon;
        if (strcmp(nid, "w4uMPmErD4I") == 0 || strcmp(nid, "eBL+l6HG9xk") == 0)
            return (uintptr_t)trophy_get_id_icon;
        return (uintptr_t)offline_net_lifecycle;
    } else if (strcmp(library, "libSceNpManagerForToolkit") == 0) {
        if (strcmp(nid, "0c7HbXRKUt4") == 0)
            return (uintptr_t)np_register_toolkit_state;
        if (strcmp(nid, "YIvqqvJyjEc") == 0)
            return (uintptr_t)np_unregister_toolkit_state;
        if (strcmp(nid, "JELHf4xPufo") == 0)
            return (uintptr_t)np_check_callbacks;
    } else if (strcmp(library, "libSceNet") == 0) {
        if (strcmp(nid, "Nlev7Lg8k3A") == 0 || strcmp(nid, "cTGkc6-TBlI") == 0)
            return (uintptr_t)offline_net_lifecycle;
        if (strcmp(nid, "dgJBaeJnGpo") == 0)
            return (uintptr_t)net_pool_create;
        if (strcmp(nid, "K7RlrTkI-mw") == 0)
            return (uintptr_t)net_pool_destroy;
        if (strcmp(nid, "6Oc0bLsIYe0") == 0)
            return (uintptr_t)net_get_mac_address;
        if (strcmp(nid, "HQOwnfMGipQ") == 0)
            return (uintptr_t)net_errno_loc;
        if (strcmp(nid, "iWQWrwiSt8A") == 0 || strcmp(nid, "Rbvt+5Y2iEw") == 0)
            return (uintptr_t)net_swap16;
        if (strcmp(nid, "9vA2aW+CHuA") == 0)
            return (uintptr_t)net_inet_ntop;
        if (strcmp(nid, "8Kcp5d-q1Uo") == 0)
            return (uintptr_t)net_inet_pton;
        if (strcmp(nid, "SF47kB2MNTo") == 0)
            return (uintptr_t)net_epoll_create;
        if (strcmp(nid, "Inp1lfL+Jdw") == 0)
            return (uintptr_t)net_epoll_destroy;
        if (strcmp(nid, "ZVw46bsasAk") == 0)
            return (uintptr_t)net_epoll_control;
        if (strcmp(nid, "drjIbDbA7UQ") == 0)
            return (uintptr_t)net_epoll_wait;
        if (strcmp(nid, "w21YgGGNtBk") == 0)
            return (uintptr_t)net_epoll_abort;
        if (strcmp(nid, "C4UgDHHPvdw") == 0)
            return (uintptr_t)net_resolver_create;
        if (strcmp(nid, "AzqoBha7js4") == 0)
            return (uintptr_t)net_resolver_abort;
        if (strcmp(nid, "J5i3hiLJMPk") == 0)
            return (uintptr_t)net_resolver_get_error;
        if (strcmp(nid, "RCCY01Xd+58") == 0)
            return (uintptr_t)net_resolver_start_ntoa_multi;
        if (strcmp(nid, "Q4qBuN-c0ZM") == 0)
            return (uintptr_t)net_socket;
        if (strcmp(nid, "45ggEzakPJQ") == 0)
            return (uintptr_t)net_socket_close;
        if (strcmp(nid, "2mKX2Spso7I") == 0 || strcmp(nid, "bErx49PgxyY") == 0 ||
            strcmp(nid, "kOj1HiAGE54") == 0 || strcmp(nid, "TSM6whtekok") == 0)
            return (uintptr_t)net_socket_noop;
        if (strcmp(nid, "OXXX4mUk3uk") == 0 || strcmp(nid, "PIWqhn9oSxc") == 0 ||
            strcmp(nid, "beRjXBn-z+o") == 0 || strcmp(nid, "9wO9XrMsNhc") == 0 ||
            strcmp(nid, "hoOAofhhRvE") == 0 || strcmp(nid, "TCkRD0DWNLg") == 0)
            return (uintptr_t)net_socket_unreach;
    } else if (strcmp(library, "libSceNetCtl") == 0) {
        if (strcmp(nid, "gky0+oaNM4k") == 0 || strcmp(nid, "Z4wwCFiBELQ") == 0)
            return (uintptr_t)offline_net_lifecycle;
        if (strcmp(nid, "iQw3iQPhvUQ") == 0)
            return (uintptr_t)netctl_check;
        if (strcmp(nid, "uBPlr0lbuiI") == 0)
            return (uintptr_t)netctl_get_state;
        if (strcmp(nid, "0cBgduPRR+M") == 0)
            return (uintptr_t)netctl_get_result;
        if (strcmp(nid, "obuxdTiwkF8") == 0)
            return (uintptr_t)netctl_get_info;
        if (strcmp(nid, "JO4yuTuMoKI") == 0)
            return (uintptr_t)netctl_get_nat_info;
        if (strcmp(nid, "UJ+Z7Q+4ck0") == 0)
            return (uintptr_t)netctl_register;
        if (strcmp(nid, "Rqm2OnZMCz0") == 0)
            return (uintptr_t)netctl_unregister;
    } else if (strcmp(library, "libSceSsl") == 0) {
        if (strcmp(nid, "hdpVEUDFW3s") == 0)
            return (uintptr_t)offline_ssl_init;
        if (strcmp(nid, "0K1yQ6Lv-Yc") == 0)
            return (uintptr_t)offline_net_lifecycle;
    } else if (strcmp(library, "libSceHttp") == 0) {
        if (strcmp(nid, "A9cVMUtEp4Y") == 0)
            return (uintptr_t)offline_http_init;
        if (strcmp(nid, "Ik-KpLTlf7Q") == 0)
            return (uintptr_t)offline_http_term;
        if (strcmp(nid, "0gYjPTR-6cY") == 0)
            return (uintptr_t)http_create_template;
        if (strcmp(nid, "4I8vEpuEhZ8") == 0)
            return (uintptr_t)http_delete_template;
        if (strcmp(nid, "qgxDBjorUxs") == 0)
            return (uintptr_t)http_create_connection_with_url;
        if (strcmp(nid, "P6A3ytpsiYc") == 0)
            return (uintptr_t)http_delete_connection;
        if (strcmp(nid, "Aeu5wVKkF9w") == 0)
            return (uintptr_t)http_create_request_with_url;
        if (strcmp(nid, "qe7oZ+v4PWA") == 0)
            return (uintptr_t)http_delete_request;
        if (strcmp(nid, "EY28T2bkN7k") == 0)
            return (uintptr_t)http_add_request_header;
        if (strcmp(nid, "1e2BNwI-XzE") == 0)
            return (uintptr_t)http_send_request;
        if (strcmp(nid, "hvG6GfBMXg8") == 0)
            return (uintptr_t)http_abort_request;
        if (strcmp(nid, "0onIrKx9NIE") == 0)
            return (uintptr_t)http_get_last_errno;
        if (strcmp(nid, "0a2TBNfE3BU") == 0)
            return (uintptr_t)http_get_status_code;
        if (strcmp(nid, "yuO2H2Uvnos") == 0)
            return (uintptr_t)http_get_response_content_length;
        if (strcmp(nid, "P5pdoykPYTk") == 0)
            return (uintptr_t)http_read_data;
        if (strcmp(nid, "aCYPMSUIaP8") == 0)
            return (uintptr_t)http_get_all_response_headers;
        if (strcmp(nid, "hPTXo3bICzI") == 0)
            return (uintptr_t)http_parse_response_header;
        if (strcmp(nid, "YuOW3dDAKYc") == 0)
            return (uintptr_t)http_uri_escape;
        if (strcmp(nid, "qFg2SuyTJJY") == 0 || strcmp(nid, "T-mGo9f3Pu4") == 0 ||
            strcmp(nid, "0S9tTH0uqTU") == 0 || strcmp(nid, "yigr4V0-HTM") == 0 ||
            strcmp(nid, "K1d1LqZRQHQ") == 0 || strcmp(nid, "Tc-hAYDKtQc") == 0 ||
            strcmp(nid, "xegFfZKBVlw") == 0 || strcmp(nid, "mSQCxzWTwVI") == 0 ||
            strcmp(nid, "htyBOoWeS58") == 0)
            return (uintptr_t)http_set_option_noop;
        if (strcmp(nid, "JBN6N-EY+3M") == 0)
            return (uintptr_t)https_get_ssl_error;
    } else if (strcmp(library, "libSceSigninDialog") == 0) {
        if (strcmp(nid, "mlYGfmqE3fQ") == 0)
            return (uintptr_t)signin_init;
        if (strcmp(nid, "JlpJVoRWv7U") == 0)
            return (uintptr_t)signin_show;
        if (strcmp(nid, "2m077aeC+PA") == 0 || strcmp(nid, "Bw31liTFT3A") == 0)
            return (uintptr_t)signin_status;
        if (strcmp(nid, "nqG7rqnYw1U") == 0)
            return (uintptr_t)signin_result;
        if (strcmp(nid, "M3OkENHcyiU") == 0)
            return (uintptr_t)signin_close;
        if (strcmp(nid, "LXlmS6PvJdU") == 0)
            return (uintptr_t)signin_term;
    } else if (strcmp(library, "libSceUserService") == 0) {
        if (strcmp(nid, "j3YMu1MVNNo") == 0)
            return (uintptr_t)user_initialize;
        if (strcmp(nid, "CdWp0oHWGr0") == 0)
            return (uintptr_t)user_initial;
        if (strcmp(nid, "fPhymKNvK-A") == 0)
            return (uintptr_t)user_list;
        if (strcmp(nid, "1xxcMiGu2fo") == 0)
            return (uintptr_t)user_name;
        if (strcmp(nid, "yH17Q6NWtVg") == 0)
            return (uintptr_t)user_events;
        if (strcmp(nid, "bwFjS+bX9mA") == 0)
            return (uintptr_t)user_terminate;
    }
    if (strncmp(library, "libSceNp", 8) == 0 ||
        strcmp(library, "libGameCustomDataDialog") == 0 ||
        strcmp(library, "libSceInvitationDialog") == 0 ||
        strcmp(library, "libSceSsl") == 0) {
        (void)nid;
        return (uintptr_t)np_signed_out_stub;
    }
    return 0;
}
