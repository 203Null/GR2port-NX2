#include "asset-usb.h"
#include "mtp.h"
#include "status.h"
#include "transport.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <switch.h>
#include <sys/stat.h>

static Thread usb_worker;
static volatile int stop_requested;

static void run_usb(void *arg) {
    (void)arg;
    mtp_run();
}

bool asset_usb_open(const char *root, char *message, size_t capacity) {
    return asset_usb_open_with_log(root, message, capacity, NULL, 0);
}

bool asset_usb_open_with_log(const char *root, char *message, size_t capacity,
                             size_t (*read_log)(char *, size_t), size_t log_capacity) {
    if (mkdir(root, 0777) != 0 && errno != EEXIST) {
        snprintf(message, capacity, "USB asset transfer: unable to create the staging folder (%d)\n", errno);
        return false;
    }
    stop_requested = 0;
    status_init();
    tp_set_stop_flag(&stop_requested);
    const char serial[] = "GR2PORT-CUSA04943";
    tp_set_serial(serial);
    const mtp_config_t config = {
        .root_path = root, .storage_desc = "GR2port", .manufacturer = "Nintendo",
        .model = "Switch 2", .friendly_name = "GR2port Switch 2 USB", .version = "1.0",
        .serial = "GR2PORT-CUSA04943", .stop = &stop_requested,
        .read_runtime_log = read_log, .runtime_log_capacity = log_capacity,
    };
    if (!mtp_init(&config)) {
        mtp_exit();
        snprintf(message, capacity, "USB asset transfer: could not initialize MTP\n");
        return false;
    }
    if (tp_init() != TP_OK) {
        snprintf(message, capacity, "USB asset transfer: %s failed (0x%08x)\n", tp_last_step(), tp_last_result());
        mtp_exit();
        return false;
    }
    Result started = threadCreate(&usb_worker, run_usb, NULL, NULL, 0x20000, 0x2b, -2);
    if (R_SUCCEEDED(started)) {
        started = threadStart(&usb_worker);
        if (R_FAILED(started)) threadClose(&usb_worker);
    }
    if (R_FAILED(started)) {
        tp_exit();
        mtp_exit();
        snprintf(message, capacity, "USB asset transfer: transfer thread failed (0x%08x)\n", started);
        return false;
    }
    snprintf(message, capacity, "USB asset transfer: MTP ready (GR2port)\n");
    return true;
}

void asset_usb_close(void) {
    stop_requested = 1;
    threadWaitForExit(&usb_worker);
    threadClose(&usb_worker);
    tp_exit();
    mtp_exit();
}

void asset_usb_report(char *message, size_t capacity) {
    app_status_t status;
    status_snapshot(&status);
    if (status.state == ST_TRANSFER) {
        snprintf(message, capacity, "USB transfer: %s (%" PRIu64 "/%" PRIu64 " bytes)\n",
                 status.name, status.done, status.total);
    } else if (status.state == ST_ERROR) {
        snprintf(message, capacity, "USB transfer error: %s\n", status.error);
    } else if (status.usb_speed_mps) {
        snprintf(message, capacity, "USB connection: %u-byte bulk packets; received %" PRIu32 " files (%" PRIu64 " bytes)\n",
                 status.usb_speed_mps, status.files_to_switch, status.bytes_to_switch);
    }
}

