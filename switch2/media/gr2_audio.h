#ifndef GR2_MOVIE_AUDIO_OUT_H
#define GR2_MOVIE_AUDIO_OUT_H
#include <stdint.h>

/* Supply the actual game mixer. The SDK worker consumes interleaved 48 kHz stereo. */
typedef void (*Gr2AudioMix)(float *stereo, uint32_t frames, void *object);
typedef void (*Gr2AudioReport)(const char *state, const char *detail, void *object);
uint32_t gr2_audio_start(Gr2AudioMix mix, Gr2AudioReport report, void *object);
void gr2_audio_stop(void);

#endif
