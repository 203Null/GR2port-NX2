#ifndef GR2_HORIZON_PAD_H
#define GR2_HORIZON_PAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum Gr2PadSource { GR2_PAD_NO_DEVICE, GR2_PAD_HID, GR2_PAD_REPLAY };
enum { GR2_PAD_SAMPLE_BYTES = 120, GR2_PAD_INFO_BYTES = 28 };

void gr2PadConfigure(bool (*validate)(const void *, size_t, unsigned),
                     void (*trace)(enum Gr2PadSource, const char *, uint32_t));
bool gr2PadStartReplay(const char *path, uint32_t skip_ms);
void gr2PadReset(void);
int32_t gr2PadInit(void);
int32_t gr2PadOpen(int32_t user, int32_t type, int32_t index, const void *parameter);
int32_t gr2PadGetHandle(int32_t user, int32_t type, int32_t index);
int32_t gr2PadClose(int32_t handle);
int32_t gr2PadRead(int32_t handle, void *sample, int32_t count);
int32_t gr2PadReadState(int32_t handle, void *sample);
int32_t gr2PadInformation(int32_t handle, void *info);

int32_t gr2PadVibration(int32_t handle, const void *motors);
int32_t gr2PadMotion(int32_t handle, int32_t enabled);
int32_t gr2PadTilt(int32_t handle, int32_t enabled);
int32_t gr2PadDeadband(int32_t handle, int32_t enabled);
int32_t gr2PadResetOrientation(int32_t handle);
#endif

