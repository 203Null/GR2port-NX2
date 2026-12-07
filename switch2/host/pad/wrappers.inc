void gr2PadReset(void) {
    free(timeline);
    timeline = NULL;
    source = GR2_PAD_NO_DEVICE;
    boot_us = 0;
    gr_pad_reset();
}

int32_t gr2PadInit(void) {
    return initialize_pad();
}

int32_t gr2PadOpen(int32_t user, int32_t type, int32_t index, const void *parameter) {
    (void)parameter;
    const GuestContext context = {.rdi=(uint32_t)user, .rsi=(uint32_t)type, .rdx=(uint32_t)index};
    return open_pad(&context, false);
}

int32_t gr2PadGetHandle(int32_t user, int32_t type, int32_t index) {
    const GuestContext context = {.rdi=(uint32_t)user, .rsi=(uint32_t)type, .rdx=(uint32_t)index};
    return open_pad(&context, true);
}

int32_t gr2PadClose(int32_t handle) {
    const GuestContext context = {.rdi=(uint32_t)handle};
    return close_pad(&context);
}

int32_t gr2PadRead(int32_t handle, void *sample, int32_t count) {
    const GuestContext context = {.rdi=(uint32_t)handle, .rsi=(uintptr_t)sample, .rdx=(uint32_t)count};
    return read_pad(&context, true);
}

int32_t gr2PadReadState(int32_t handle, void *sample) {
    const GuestContext context = {.rdi=(uint32_t)handle, .rsi=(uintptr_t)sample};
    return read_pad(&context, false);
}

int32_t gr2PadInformation(int32_t handle, void *info) {
    const GuestContext context = {.rdi=(uint32_t)handle, .rsi=(uintptr_t)info};
    return pad_information(&context);
}

int32_t gr2PadVibration(int32_t handle, const void *motors) {
    const GuestContext context = {.rdi=(uint32_t)handle, .rsi=(uintptr_t)motors};
    return set_vibration(&context);
}

int32_t gr2PadMotion(int32_t handle, int32_t enabled) {
    const GuestContext context = {.rdi=(uint32_t)handle, .rsi=(uint32_t)enabled};
    return set_motion_option(&context, &pad.motion.on);
}

int32_t gr2PadTilt(int32_t handle, int32_t enabled) {
    const GuestContext context = {.rdi=(uint32_t)handle, .rsi=(uint32_t)enabled};
    return set_motion_option(&context, &pad.motion.tilt);
}

int32_t gr2PadDeadband(int32_t handle, int32_t enabled) {
    const GuestContext context = {.rdi=(uint32_t)handle, .rsi=(uint32_t)enabled};
    return set_motion_option(&context, &pad.motion.deadband);
}

int32_t gr2PadResetOrientation(int32_t handle) {
    const GuestContext context = {.rdi=(uint32_t)handle};
    return reset_orientation(&context);
}
