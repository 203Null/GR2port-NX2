/* SPDX-License-Identifier: ISC */
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <pthread.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <switch.h>
#include "mtp.h"
#include "status.h"
#include "asset-usb.h"
#include "gr2_usb_live.h"

#define USB_ROOT "sdmc:/switch/gr2port"
#define BRIDGE "sdmc:/switch/GR2port-Switch2-USB.nro"

static void export_log(const char *name) {
    char source[120], destination[120];
    snprintf(source, sizeof(source), "sdmc:/%s", name);
    snprintf(destination, sizeof(destination), USB_ROOT "/%s", name);
    FILE *in = fopen(source, "rb");
    if (!in) return;
    FILE *out = fopen(destination, "wb");
    if (out) {
        char chunk[4096];
        size_t count;
        while ((count = fread(chunk, 1, sizeof(chunk), in)) != 0) {
            if (fwrite(chunk, 1, count, out) != count) break;
        }
        fclose(out);
    }
    fclose(in);
}

static void write_status(void) {
    FILE *file = fopen(USB_ROOT "/usb-status.txt", "w");
    if (!file) return;
    fputs("GR2port Switch 2 USB v1.1.0\n", file);
    fprintf(file, "Runtime session %016" PRIx64 "\n", (uint64_t)armGetSystemTick());
    fprintf(file, "Loader chainload supported: %s\n", envHasNextLoad() ? "yes" : "no");
    struct statvfs v;
    if (statvfs(USB_ROOT, &v) == 0) {
        fprintf(file, "SD available bytes: %" PRIu64 "\n", (uint64_t)v.f_bavail * v.f_frsize);
        fprintf(file, "SD capacity bytes: %" PRIu64 "\n", (uint64_t)v.f_blocks * v.f_frsize);
    }
    fclose(file);
}

static bool request(char *target, size_t capacity) {
    const char *manifest = USB_ROOT "/launch.txt";
    char name[96];
    FILE *file = fopen(manifest, "r");
    if (!file) return false;
    bool line = fgets(name, sizeof(name), file) != NULL;
    fclose(file);
    remove(manifest);
    if (!line) return false;
    name[strcspn(name, "\r\n")] = 0;
    const size_t length = strlen(name);
    if (length < 13 || strncmp(name, "GR2port-", 8) || strcmp(name + length - 4, ".nro")) {
        puts("Launch rejected: expected a GR2port NRO name.");
        return false;
    }
    for (size_t i = 8; i < length - 4; ++i) {
        if (!isalnum((unsigned char)name[i]) && name[i] != '-') {
            puts("Launch rejected: invalid filename.");
            return false;
        }
    }
    snprintf(target, capacity, USB_ROOT "/%s", name);
    if (!strcmp(name, "GR2port-Switch2-USB.nro")) {
        snprintf(target, capacity, "%s", BRIDGE);
    }
    unsigned char header[20];
    FILE *nro = fopen(target, "rb");
    if (!nro) {
        puts("Launch rejected: NRO missing.");
        return false;
    }
    const bool valid = fread(header, 1, sizeof(header), nro) == sizeof(header) &&
                       !memcmp(header + 16, "NRO0", 4);
    fclose(nro);
    if (!valid) {
        puts("Launch rejected: invalid NRO header.");
    }
    return valid;
}

static const char *live_report;
static bool usb_active;
static uint64_t last_transfer;
static char restart_target[160];

enum { LIVE_REPORT_CAPACITY = 114688 };
static pthread_mutex_t live_lock = PTHREAD_MUTEX_INITIALIZER;
static char live_snapshot[LIVE_REPORT_CAPACITY];
static size_t live_bytes;

void gr2UsbPublish(const char *snapshot, size_t bytes) {
    if (!snapshot) return;
    if (bytes > sizeof(live_snapshot)) {
        snapshot += bytes - sizeof(live_snapshot);
        bytes = sizeof(live_snapshot);
        const char *next_line = memchr(snapshot, '\n', bytes);
        if (next_line && (size_t)(next_line - snapshot) < bytes - 1) {
            const size_t skipped = (size_t)(next_line - snapshot) + 1;
            snapshot += skipped;
            bytes -= skipped;
        }
    }
    pthread_mutex_lock(&live_lock);
    memcpy(live_snapshot, snapshot, bytes);
    live_bytes = bytes;
    pthread_mutex_unlock(&live_lock);
}

static size_t read_runtime_log(char *destination, size_t capacity) {
    pthread_mutex_lock(&live_lock);
    const size_t found = live_bytes < capacity ? live_bytes : capacity;
    if (found) memcpy(destination, live_snapshot, found);
    pthread_mutex_unlock(&live_lock);
    if (found) return found;
    FILE *log = live_report ? fopen(live_report, "rb") : NULL;
    if (!log) log = fopen(USB_ROOT "/gr2port-switch2-runtime.log", "rb");
    if (!log) log = fopen(USB_ROOT "/gr2port-switch2-dispatch.log", "rb");
    if (!log) log = fopen(USB_ROOT "/gr2port-switch2-probe.log", "rb");
    if (!log) return 0;
    const size_t size = fread(destination, 1, capacity, log);
    fclose(log);
    return size;
}

bool gr2UsbOpen(const char *report_path) {
    if (usb_active) return true;
    if (mkdir(USB_ROOT, 0777) != 0 && errno != EEXIST) return false;
    export_log("gr2port-switch2-probe.log");
    export_log("gr2port-switch2-dispatch.log");
    export_log("gr2port-switch2-runtime.log");
    live_report = report_path;
    write_status();

    char message[160];
    usb_active = asset_usb_open_with_log(USB_ROOT, message, sizeof(message), read_runtime_log, LIVE_REPORT_CAPACITY);
    fputs(message, stdout);
    if (!usb_active) return false;
    restart_target[0] = '\0';
    last_transfer = status_now_ms();
    appletSetMediaPlaybackState(true);
    return true;
}

bool gr2UsbPollReload(void) {
    if (!usb_active || !envHasNextLoad()) return false;
    if (restart_target[0]) return true;
    app_status_t state;
    status_snapshot(&state);
    const uint64_t now = status_now_ms();
    if (state.state == ST_TRANSFER) last_transfer = now;
    if ((state.state != ST_SESSION && state.state != ST_CONNECTED) || now - last_transfer < 1500) return false;
    char candidate[sizeof(restart_target)];
    if (!request(candidate, sizeof(candidate))) return false;
    snprintf(restart_target, sizeof(restart_target), "%s", candidate);
    return true;
}

uint32_t gr2UsbScheduleReload(void) {
    if (!restart_target[0]) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    const Result result = envSetNextLoad(restart_target, restart_target);
    if (R_FAILED(result)) {
        printf("Loader could not schedule the NRO (0x%08x).\n", result);
        restart_target[0] = '\0';
    }
    return result;
}

uint32_t gr2UsbReturnToBridge(void) {
    if (!envHasNextLoad()) return MAKERESULT(Module_Libnx, LibnxError_ShouldNotHappen);
    const Result result = envSetNextLoad(BRIDGE, BRIDGE);
    if (R_FAILED(result)) {
        printf("Loader could not schedule return to USB bridge (0x%08x).\n", result);
    }
    return result;
}

void gr2UsbClose(void) {
    if (usb_active) {
        asset_usb_close();
        appletSetMediaPlaybackState(false);
    }
    usb_active = false;
    live_report = NULL;
}

int gr2UsbMain(void) {
    consoleInit(NULL);
    puts("GR2port Switch 2 USB");
    gr2UsbOpen("sdmc:/gr2port-switch2-runtime.log");
    puts("Press + to return to Homebrew Menu.");
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        if (gr2UsbPollReload() && R_SUCCEEDED(gr2UsbScheduleReload())) break;
        consoleUpdate(NULL);
        svcSleepThread(50000000);
    }
    gr2UsbClose();
    consoleExit(NULL);
    return 0;
}




