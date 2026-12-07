/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef GR2_MOVIE_H
#define GR2_MOVIE_H
#include <stddef.h>
#include <stdint.h>

struct gr2_movie;

enum gr2_movie_kind {
    GR2_MOVIE_END = 0,
    GR2_MOVIE_VIDEO = 1,
    GR2_MOVIE_AUDIO = 2,
};

struct gr2_movie_track {
    const char *decoder;
    int width, height, channels, sample_rate;
};

struct gr2_movie_frame {
    enum gr2_movie_kind kind;
    int64_t timestamp_ms;
    int width, height, channels, sample_rate, samples;
    int pixel_format;
    const uint8_t *planes[8];
    int stride[8];
};

/* The caller owns the callback adapter and its context until the movie closes. */
struct gr2_movie_io {
    void *object;
    int32_t (*open)(void *object, const char *path);
    int32_t (*close)(void *object);
    int32_t (*read_offset)(void *object, uint8_t *buffer, uint64_t position, uint32_t bytes);
    uint64_t (*size)(void *object);
};

/* Local PS4 path; the gr2_app0 ABI must already have been configured. */
struct gr2_movie *gr2_movie_open(const char *guest_path, int *error);
struct gr2_movie *gr2_movie_open_io(const char *guest_path, const struct gr2_movie_io *input, int *error);
void gr2_movie_close(struct gr2_movie *movie);
int gr2_movie_track(const struct gr2_movie *movie, enum gr2_movie_kind kind, struct gr2_movie_track *out);
int gr2_movie_info(const struct gr2_movie *movie, uint64_t *duration_ms, uint32_t *fps_x100);
/* Returns a frame kind, zero at movie end, or a negative FFmpeg error. */
int gr2_movie_next(struct gr2_movie *movie, struct gr2_movie_frame *out);
/* The borrowed frame remains valid until gr2_movie_next or close. */
int gr2_movie_rgba(struct gr2_movie *movie, uint8_t *rgba, int pitch);
int gr2_movie_nv12(struct gr2_movie *movie, uint8_t *dst_y, int pitch_y, uint8_t *dst_uv, int pitch_uv);
int gr2_movie_rewind(struct gr2_movie *movie);
int gr2_movie_stereo_48k(struct gr2_movie *movie, int16_t *pcm, int capacity_frames);

#endif

