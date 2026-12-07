# Horizon USB report and update endpoint

The Switch 2 port uses the same OunceMTP responder and read-only virtual report interface exercised in the original Gravity Rush port. GR2port exposes only its own SD staging directory. It keeps the Windows-visible storage name, serial, and file layout constant across diagnostic builds.

A Switch 2 CMake target can include this directory and link the object target. Set GR2PORT_LIBOUNCE_INCLUDE_DIR to the libounce headers before including it. Keep the existing Switch 2 architecture, newlib, libounce, and ELF-to-NRO link settings on the caller.

The early-start interface is in gr2_usb_live.h. Call gr2UsbOpen before beginning guest execution, then gr2UsbPublish each time the report snapshot changes. This snapshot is independent of an SD log still being written. Use a bounded text buffer so readback includes the current stage. Poll gr2UsbPollReload in the foreground loop. If it reports a staged reboot, ask the guest to stop, join guest workers, and then call gr2UsbScheduleReload and gr2UsbClose. Short diagnostics can call gr2UsbMain after a controlled return and keep the already-started worker.

The legacy original-port updater also used HTTP to authorize activation. This port uses the USB staging marker and the same Homebrew Loader next-load API. No network service is needed after the bridge is active.
