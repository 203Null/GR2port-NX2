#ifndef GR_AUDIOOUT_SWITCH_H
#define GR_AUDIOOUT_SWITCH_H

#include <stdint.h>

uint32_t gr_switch_audio_start(void);
void gr_switch_audio_stop(void);
void gr_audioout_mix(float *stereo, uint32_t frames);
void gr_audioout_device_lost(void);

#endif
