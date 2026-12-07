/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "gr2_movie.h"
#include "gr2_app0.h"

#include <errno.h>
#include <stdbool.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#ifdef __SWITCH2__
#include <pthread.h>
#include <stdio.h>
#include <switch2/video/decoder.h>
#endif
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

struct gr2_track {
    AVCodecContext *codec;
    int index;
    int flushed;
};

struct gr2_movie {
    int32_t file;
    struct gr2_movie_io source;
    uint64_t position, source_size;
    bool source_opened;
    AVFormatContext *format;
    AVIOContext *io;
    AVPacket *packet;
    AVFrame *frame;
    struct gr2_track tracks[2];
    struct SwsContext *scaler;
    SwrContext *resampler;
    int active, ended, last_kind;
#ifdef __SWITCH2__
    bool hw_video;
    bool hw_frame_held;
    bool hw_eos_sent;
    bool hw_eos_seen;
    VideoDecoder hw_dec;
    VideoFrame hw_frame;
    AVBSFContext *hw_bsf;
    AVPacket *hw_pkt;
    int hw_width;
    int hw_height;
#endif
};

#ifdef __SWITCH2__
static pthread_mutex_t g_hw_dec_lock = PTHREAD_MUTEX_INITIALIZER;

static int try_open_hw_h264(struct gr2_movie *movie, int index) {
    AVStream *stream = movie->format->streams[index];
    const AVCodecParameters *par = stream->codecpar;
    if (par->codec_id != AV_CODEC_ID_H264) return -1;
    const int w = par->width;
    const int h = par->height;
    if (w < 16 || h < 16 || w > 1920 || h > 1088) return -1;

    const AVBitStreamFilter *bsf_desc = av_bsf_get_by_name("h264_mp4toannexb");
    if (!bsf_desc) return -1;
    AVBSFContext *bsf = NULL;
    if (av_bsf_alloc(bsf_desc, &bsf) < 0 || !bsf) return -1;
    if (avcodec_parameters_copy(bsf->par_in, par) < 0 || av_bsf_init(bsf) < 0) {
        av_bsf_free(&bsf);
        return -1;
    }
    if (!bsf->par_out || !bsf->par_out->extradata || bsf->par_out->extradata_size < 4) {
        av_bsf_free(&bsf);
        return -1;
    }

    uint32_t fps = 30u;
    AVRational rate = stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0
                          ? stream->avg_frame_rate
                          : stream->r_frame_rate;
    if (rate.num > 0 && rate.den > 0) {
        const int64_t r = av_rescale(rate.num, 1, rate.den);
        if (r >= 1 && r <= VIDEO_DECODER_MAX_FRAME_RATE) fps = (uint32_t)r;
        else if (r > VIDEO_DECODER_MAX_FRAME_RATE) fps = VIDEO_DECODER_MAX_FRAME_RATE;
    }

    AVPacket *hw_pkt = av_packet_alloc();
    if (!hw_pkt) {
        av_bsf_free(&bsf);
        return -1;
    }

    const VideoDecoderConfig cfg = {
        .codec = ViddecCodec_H264,
        .width = (u32)w,
        .height = (u32)h,
        .image_count = VIDEO_DECODER_DEFAULT_IMAGES,
        .frame_rate = fps,
        .tiling = ViddecTilingMode_PitchLinear,
        .color_policy = (w >= 1920 || h >= 1080) ? 3u : 1u,
        .max_sample_size = (w >= 1280) ? (1024u * 1024u) : (256u * 1024u),
        .codec_config = bsf->par_out->extradata,
        .codec_config_size = (size_t)bsf->par_out->extradata_size,
    };

    memset(&movie->hw_dec, 0, sizeof(movie->hw_dec));
    pthread_mutex_lock(&g_hw_dec_lock);
    const Result rc = videoDecoderCreate(&movie->hw_dec, &cfg);
    pthread_mutex_unlock(&g_hw_dec_lock);
    if (R_FAILED(rc)) {
        fprintf(stderr, "[gr2_movie] Switch2 HW H264 init failed (%dx%d rc=0x%x); using SW h264\n",
                w, h, rc);
        av_packet_free(&hw_pkt);
        av_bsf_free(&bsf);
        return -1;
    }

    movie->hw_video = true;
    movie->hw_frame_held = false;
    movie->hw_eos_sent = false;
    movie->hw_eos_seen = false;
    movie->hw_bsf = bsf;
    movie->hw_pkt = hw_pkt;
    movie->hw_width = w;
    movie->hw_height = h;
    movie->tracks[0].index = index;
    movie->tracks[0].codec = NULL;
    movie->tracks[0].flushed = 0;
    return 0;
}
#endif

static int read_app0(void *opaque, uint8_t *output, int size) {
    struct gr2_movie *movie = opaque;
    if (movie->source_opened) {
        const uint64_t left = movie->source_size - movie->position;
        const uint32_t amount = left < (uint32_t)size ? (uint32_t)left : (uint32_t)size;
        if (!amount) return AVERROR_EOF;
        const int32_t seen = movie->source.read_offset(movie->source.object, output, movie->position, amount);
        if (seen < 0 || (uint32_t)seen > amount) return AVERROR(EIO);
        movie->position += (uint32_t)seen;
        return seen ? seen : AVERROR_EOF;
    }
    int64_t bytes = gr2_kernel_read(movie->file, output, (size_t)size);
    if (bytes < 0) return AVERROR(EIO);
    return bytes ? (int)bytes : AVERROR_EOF;
}

static int64_t seek_app0(void *opaque, int64_t offset, int whence) {
    struct gr2_movie *movie = opaque;
    whence &= ~AVSEEK_FORCE;
    if (movie->source_opened) {
        if (whence == AVSEEK_SIZE) return (int64_t)movie->source_size;
        int64_t base, seek;
        switch (whence) {
        case SEEK_SET: base = 0; break;
        case SEEK_CUR: base = (int64_t)movie->position; break;
        case SEEK_END: base = (int64_t)movie->source_size; break;
        default: return AVERROR(EINVAL);
        }
        if (__builtin_add_overflow(base, offset, &seek) || seek < 0 || (uint64_t)seek > movie->source_size)
            return AVERROR(EINVAL);
        movie->position = (uint64_t)seek;
        return seek;
    }
    if (whence == AVSEEK_SIZE) {
        struct gr2_kernel_stat status;
        return gr2_kernel_fstat(movie->file, &status) ? AVERROR(EIO) : status.size;
    }
    if (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END) return AVERROR(EINVAL);
    int64_t pos = gr2_kernel_lseek(movie->file, offset, whence);
    return pos < 0 ? AVERROR(EIO) : pos;
}

static int open_track(struct gr2_movie *movie, int slot, enum AVMediaType kind) {
    struct gr2_track *track = &movie->tracks[slot];
    const AVCodec *codec = NULL;
    int index = av_find_best_stream(movie->format, kind, -1, -1, &codec, 0);
    if (index < 0) return index;
#ifdef __SWITCH2__
    if (slot == 0 && kind == AVMEDIA_TYPE_VIDEO && try_open_hw_h264(movie, index) == 0) {
        return 0;
    }
#endif
    track->codec = avcodec_alloc_context3(codec);
    if (!track->codec) return AVERROR(ENOMEM);
    AVStream *stream = movie->format->streams[index];
    int rc = avcodec_parameters_to_context(track->codec, stream->codecpar);
    if (rc >= 0 && kind == AVMEDIA_TYPE_VIDEO) {
        track->codec->thread_count = (stream->codecpar->width >= 960) ? 3 : 1;
        track->codec->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    }
    if (rc >= 0) rc = avcodec_open2(track->codec, codec, NULL);
    if (rc < 0) avcodec_free_context(&track->codec);
    else track->index = index;
    return rc;
}

void gr2_movie_close(struct gr2_movie *movie) {
    if (!movie) return;
#ifdef __SWITCH2__
    if (movie->hw_video) {
        if (movie->hw_frame_held) {
            videoDecoderReleaseFrame(&movie->hw_dec, &movie->hw_frame);
            movie->hw_frame_held = false;
        }
        pthread_mutex_lock(&g_hw_dec_lock);
        videoDecoderClose(&movie->hw_dec);
        pthread_mutex_unlock(&g_hw_dec_lock);
        movie->hw_video = false;
    }
    av_bsf_free(&movie->hw_bsf);
    av_packet_free(&movie->hw_pkt);
#endif
    swr_free(&movie->resampler);
    sws_freeContext(movie->scaler);
    avcodec_free_context(&movie->tracks[0].codec);
    avcodec_free_context(&movie->tracks[1].codec);
    av_frame_free(&movie->frame);
    av_packet_free(&movie->packet);
    avformat_close_input(&movie->format);
    if (movie->io) {
        av_freep(&movie->io->buffer);
        avio_context_free(&movie->io);
    }
    if (movie->file >= 0) gr2_kernel_close(movie->file);
    if (movie->source_opened) movie->source.close(movie->source.object);
    free(movie);
}

struct gr2_movie *gr2_movie_open(const char *guest_path, int *error) {
    return gr2_movie_open_io(guest_path, NULL, error);
}

struct gr2_movie *gr2_movie_open_io(const char *guest_path, const struct gr2_movie_io *input, int *error) {
    int rc = AVERROR(ENOMEM);
    struct gr2_movie *movie = calloc(1, sizeof(*movie));
    if (!movie) goto failed;
    movie->active = -1;
    movie->tracks[0].index = movie->tracks[1].index = -1;
    movie->file = -1;
    if (input) {
        rc = AVERROR(EINVAL);
        if (!guest_path || !input->open || !input->close || !input->read_offset || !input->size) goto failed;
        movie->source = *input;
        rc = AVERROR(EIO);
        if (movie->source.open(movie->source.object, guest_path) < 0) goto failed;
        movie->source_opened = true;
        movie->source_size = movie->source.size(movie->source.object);
        if (!movie->source_size || movie->source_size > INT64_MAX) goto failed;
    } else {
        movie->file = gr2_kernel_open(guest_path, 0, 0);
        if (movie->file < 0) {
            rc = AVERROR(ENOENT);
            goto failed;
        }
    }
    movie->format = avformat_alloc_context();
    movie->packet = av_packet_alloc();
    movie->frame = av_frame_alloc();
    if (!movie->format || !movie->packet || !movie->frame) goto failed;
    const int io_size = 64 * 1024;
    uint8_t *buffer = av_malloc(io_size);
    if (!buffer) goto failed;
    movie->io = avio_alloc_context(buffer, io_size, 0, movie, read_app0, NULL, seek_app0);
    if (!movie->io) {
        av_free(buffer);
        goto failed;
    }
    movie->format->pb = movie->io;
    movie->format->flags |= AVFMT_FLAG_CUSTOM_IO;
    const AVInputFormat *mp4 = av_find_input_format("mov");
    if (!mp4) {
        rc = AVERROR_DEMUXER_NOT_FOUND;
        goto failed;
    }
    rc = avformat_open_input(&movie->format, NULL, mp4, NULL);
    if (rc < 0) goto failed;
    rc = avformat_find_stream_info(movie->format, NULL);
    if (rc < 0) goto failed;
    rc = open_track(movie, 0, AVMEDIA_TYPE_VIDEO);
    if (rc < 0) goto failed;
    rc = open_track(movie, 1, AVMEDIA_TYPE_AUDIO);
    if (rc < 0 && rc != AVERROR_STREAM_NOT_FOUND) goto failed;
    if (error) *error = 0;
    return movie;
failed:
    if (error) *error = rc;
    gr2_movie_close(movie);
    return NULL;
}

int gr2_movie_track(const struct gr2_movie *movie, enum gr2_movie_kind kind, struct gr2_movie_track *out) {
    if (!movie || !out || (kind != GR2_MOVIE_VIDEO && kind != GR2_MOVIE_AUDIO)) return AVERROR(EINVAL);
#ifdef __SWITCH2__
    if (kind == GR2_MOVIE_VIDEO && movie->hw_video) {
        *out = (struct gr2_movie_track){
            .decoder = "h264_nx2_hw", .width = movie->hw_width, .height = movie->hw_height,
        };
        return 0;
    }
#endif
    const AVCodecContext *codec = movie->tracks[kind - 1].codec;
    if (!codec) return AVERROR_STREAM_NOT_FOUND;
    *out = (struct gr2_movie_track){
        .decoder = codec->codec->name, .width = codec->width, .height = codec->height,
        .channels = codec->ch_layout.nb_channels, .sample_rate = codec->sample_rate,
    };
    return 0;
}

int gr2_movie_info(const struct gr2_movie *movie, uint64_t *duration_ms, uint32_t *fps_x100) {
    if (!movie || !movie->format) return AVERROR(EINVAL);
    uint64_t dur = 0;
    if (movie->format->duration != AV_NOPTS_VALUE && movie->format->duration > 0) {
        dur = (uint64_t)(movie->format->duration / 1000);
    } else if (movie->tracks[0].index >= 0) {
        const AVStream *st = movie->format->streams[movie->tracks[0].index];
        if (st->duration != AV_NOPTS_VALUE && st->duration > 0) {
            const int64_t ms = av_rescale_q(st->duration, st->time_base, (AVRational){1, 1000});
            if (ms > 0) dur = (uint64_t)ms;
        }
    }
    uint32_t fps = 3000u;
    if (movie->tracks[0].index >= 0) {
        const AVStream *st = movie->format->streams[movie->tracks[0].index];
        AVRational r = st->avg_frame_rate.num > 0 && st->avg_frame_rate.den > 0
                           ? st->avg_frame_rate
                           : st->r_frame_rate;
        if (r.num > 0 && r.den > 0) {
            const int64_t scaled = av_rescale(r.num, 100, r.den);
            if (scaled > 0 && scaled <= 24000) fps = (uint32_t)scaled;
        }
    }
    if (duration_ms) *duration_ms = dur;
    if (fps_x100) *fps_x100 = fps;
    return 0;
}

static int copy_frame(struct gr2_movie *movie, struct gr2_movie_frame *out, int slot) {
    AVFrame *frame = movie->frame;
    AVStream *stream = movie->format->streams[movie->tracks[slot].index];
    *out = (struct gr2_movie_frame){
        .kind = slot + 1,
        .timestamp_ms = frame->best_effort_timestamp == AV_NOPTS_VALUE ? INT64_MIN :
            av_rescale_q(frame->best_effort_timestamp, stream->time_base, (AVRational){1,1000}),
        .width = frame->width, .height = frame->height, .channels = frame->ch_layout.nb_channels,
        .sample_rate = frame->sample_rate, .samples = frame->nb_samples, .pixel_format = frame->format,
    };
    for (int i=0; i<8; ++i) {
        out->planes[i] = frame->data[i];
        out->stride[i] = frame->linesize[i];
    }
    movie->last_kind = out->kind;
    return out->kind;
}

#ifdef __SWITCH2__
static int copy_hw_frame(struct gr2_movie *movie, struct gr2_movie_frame *out) {
    const VideoFrame *vf = &movie->hw_frame;
    const int64_t ms = vf->timestamp_ns >= 0 ? (vf->timestamp_ns / 1000000LL) : INT64_MIN;
    *out = (struct gr2_movie_frame){
        .kind = GR2_MOVIE_VIDEO,
        .timestamp_ms = ms,
        .width = (int)vf->width,
        .height = (int)vf->height,
        .pixel_format = AV_PIX_FMT_NV12,
    };
    out->planes[0] = vf->planes[0];
    out->planes[1] = vf->planes[1];
    out->stride[0] = (int)vf->pitches[0];
    out->stride[1] = (int)vf->pitches[1];
    movie->last_kind = GR2_MOVIE_VIDEO;
    return GR2_MOVIE_VIDEO;
}
#endif

int gr2_movie_next(struct gr2_movie *movie, struct gr2_movie_frame *out) {
    if (!movie || !out) return AVERROR(EINVAL);
#ifdef __SWITCH2__
    if (movie->hw_video && movie->hw_frame_held) {
        videoDecoderReleaseFrame(&movie->hw_dec, &movie->hw_frame);
        movie->hw_frame_held = false;
    }
#endif
    av_frame_unref(movie->frame);
    movie->last_kind = GR2_MOVIE_END;
    for (;;) {
        if (movie->active >= 0) {
            const int slot = movie->active;
#ifdef __SWITCH2__
            if (slot == 0 && movie->hw_video) {
                const u64 wait_ns = movie->hw_eos_sent ? 50000000ULL : 2000000ULL;
                const Result vrc = videoDecoderGetFrame(&movie->hw_dec, &movie->hw_frame, wait_ns);
                if (R_SUCCEEDED(vrc)) {
                    if (movie->hw_frame.end_of_stream) movie->hw_eos_seen = true;
                    if (movie->hw_frame.planes[0] && movie->hw_frame.planes[1]) {
                        movie->hw_frame_held = true;
                        return copy_hw_frame(movie, out);
                    }
                    videoDecoderReleaseFrame(&movie->hw_dec, &movie->hw_frame);
                    movie->active = -1;
                    continue;
                }
                if (movie->hw_eos_sent) movie->hw_eos_seen = true;
                movie->active = -1;
                continue;
            }
#endif
            int rc = avcodec_receive_frame(movie->tracks[slot].codec, movie->frame);
            if (rc >= 0) return copy_frame(movie, out, slot);
            if (rc != AVERROR(EAGAIN) && rc != AVERROR_EOF) return rc;
            movie->active = -1;
        }
        if (movie->ended) {
#ifdef __SWITCH2__
            if (movie->hw_video && !movie->tracks[0].flushed) {
                movie->tracks[0].flushed = 1;
                movie->hw_eos_sent = true;
                av_bsf_send_packet(movie->hw_bsf, NULL);
                AVStream *st0 = movie->format->streams[movie->tracks[0].index];
                while (av_bsf_receive_packet(movie->hw_bsf, movie->hw_pkt) == 0) {
                    const int64_t ts = movie->hw_pkt->pts != AV_NOPTS_VALUE
                                           ? movie->hw_pkt->pts
                                           : movie->hw_pkt->dts;
                    const s64 ts_ns =
                        ts != AV_NOPTS_VALUE
                            ? av_rescale_q(ts, st0->time_base, (AVRational){1, 1000000000})
                            : 0;
                    videoDecoderSubmit(&movie->hw_dec, movie->hw_pkt->data,
                                       (size_t)movie->hw_pkt->size, ts_ns, false, 500000000ULL);
                    av_packet_unref(movie->hw_pkt);
                }
                videoDecoderSubmit(&movie->hw_dec, NULL, 0, 0, true, 500000000ULL);
                movie->active = 0;
                continue;
            }
            if (movie->hw_video && movie->hw_eos_sent && !movie->hw_eos_seen) {
                movie->active = 0;
                continue;
            }
#endif
            int pending = -1;
            for (int i=0; i<2; ++i) if (movie->tracks[i].codec && !movie->tracks[i].flushed) {
                pending = i;
                break;
            }
            if (pending < 0) return GR2_MOVIE_END;
            struct gr2_track *track = &movie->tracks[pending];
            track->flushed = 1;
            int rc = avcodec_send_packet(track->codec, NULL);
            if (rc < 0 && rc != AVERROR_EOF) return rc;
            movie->active = pending;
            continue;
        }
        int rc = av_read_frame(movie->format, movie->packet);
        if (rc == AVERROR_EOF) {
            movie->ended = 1;
            continue;
        }
        if (rc < 0) return rc;
        for (int i=0; i<2; ++i) {
            if (movie->packet->stream_index == movie->tracks[i].index) {
#ifdef __SWITCH2__
                if (i == 0 && movie->hw_video) {
                    rc = av_bsf_send_packet(movie->hw_bsf, movie->packet);
                    if (rc >= 0) {
                        AVStream *st0 = movie->format->streams[movie->tracks[0].index];
                        while (av_bsf_receive_packet(movie->hw_bsf, movie->hw_pkt) == 0) {
                            const int64_t ts = movie->hw_pkt->pts != AV_NOPTS_VALUE
                                                   ? movie->hw_pkt->pts
                                                   : movie->hw_pkt->dts;
                            const s64 ts_ns =
                                ts != AV_NOPTS_VALUE
                                    ? av_rescale_q(ts, st0->time_base, (AVRational){1, 1000000000})
                                    : 0;
                            videoDecoderSubmit(&movie->hw_dec, movie->hw_pkt->data,
                                               (size_t)movie->hw_pkt->size, ts_ns, false,
                                               500000000ULL);
                            av_packet_unref(movie->hw_pkt);
                        }
                        rc = 0;
                    }
                    movie->active = 0;
                    break;
                }
#endif
                rc = avcodec_send_packet(movie->tracks[i].codec, movie->packet);
                movie->active = i;
                break;
            }
        }
        av_packet_unref(movie->packet);
        if (rc < 0) return rc;
    }
}

int gr2_movie_rgba(struct gr2_movie *movie, uint8_t *rgba, int pitch) {
#ifdef __SWITCH2__
    if (movie && movie->last_kind == GR2_MOVIE_VIDEO && movie->hw_video && movie->hw_frame_held &&
        rgba) {
        const int w = (int)movie->hw_frame.width;
        const int h = (int)movie->hw_frame.height;
        if (w <= 0 || w > INT_MAX / 4 || pitch < w * 4 || !movie->hw_frame.planes[0] ||
            !movie->hw_frame.planes[1])
            return AVERROR(EINVAL);
        movie->scaler = sws_getCachedContext(movie->scaler, w, h, AV_PIX_FMT_NV12, w, h,
                                             AV_PIX_FMT_RGBA, SWS_BILINEAR, NULL, NULL, NULL);
        if (!movie->scaler) return AVERROR(ENOMEM);
        const uint8_t *src[] = {movie->hw_frame.planes[0], movie->hw_frame.planes[1]};
        int src_stride[] = {(int)movie->hw_frame.pitches[0], (int)movie->hw_frame.pitches[1]};
        uint8_t *destination[] = {rgba};
        int stride[] = {pitch};
        return sws_scale(movie->scaler, src, src_stride, 0, h, destination, stride);
    }
#endif
    if (!movie || movie->last_kind != GR2_MOVIE_VIDEO || !rgba ||
        movie->frame->width <= 0 || movie->frame->width > INT_MAX/4 || pitch < movie->frame->width*4)
        return AVERROR(EINVAL);
    AVFrame *f = movie->frame;
    movie->scaler = sws_getCachedContext(movie->scaler, f->width, f->height, f->format,
                                         f->width, f->height, AV_PIX_FMT_RGBA, SWS_BILINEAR,
                                         NULL, NULL, NULL);
    if (!movie->scaler) return AVERROR(ENOMEM);
    uint8_t *destination[] = {rgba};
    int stride[] = {pitch};
    return sws_scale(movie->scaler, (const uint8_t *const *)f->data, f->linesize,
                     0, f->height, destination, stride);
}

int gr2_movie_nv12(struct gr2_movie *movie, uint8_t *dst_y, int pitch_y, uint8_t *dst_uv, int pitch_uv) {
#ifdef __SWITCH2__
    if (movie && movie->last_kind == GR2_MOVIE_VIDEO && movie->hw_video && movie->hw_frame_held &&
        dst_y && dst_uv) {
        const VideoFrame *vf = &movie->hw_frame;
        const int w = (int)vf->width;
        const int h = (int)vf->height;
        if (w <= 0 || h <= 0 || pitch_y < w || pitch_uv < w) return AVERROR(EINVAL);
        if (vf->planes[0] && vf->planes[1]) {
            const size_t sy = vf->pitches[0];
            const size_t suv = vf->pitches[1];
            for (int y = 0; y < h; ++y) {
                memcpy(dst_y + (size_t)y * (size_t)pitch_y, vf->planes[0] + (size_t)y * sy,
                       (size_t)w);
            }
            const int uv_h = h / 2;
            for (int y = 0; y < uv_h; ++y) {
                memcpy(dst_uv + (size_t)y * (size_t)pitch_uv, vf->planes[1] + (size_t)y * suv,
                       (size_t)w);
            }
            return h;
        }
        const Result crc =
            videoDecoderCopyFrame(&movie->hw_dec, vf, dst_y, (size_t)pitch_y, dst_uv,
                                  (size_t)pitch_uv);
        return R_SUCCEEDED(crc) ? h : AVERROR(EIO);
    }
#endif
    if (!movie || movie->last_kind != GR2_MOVIE_VIDEO || !dst_y || !dst_uv ||
        movie->frame->width <= 0 || movie->frame->height <= 0 ||
        pitch_y < movie->frame->width || pitch_uv < movie->frame->width)
        return AVERROR(EINVAL);
    AVFrame *f = movie->frame;
    if (f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P) {
        const int w = f->width;
        const int h = f->height;
        for (int y = 0; y < h; ++y) {
            memcpy(dst_y + (size_t)y * (size_t)pitch_y,
                   f->data[0] + (size_t)y * (size_t)f->linesize[0], (size_t)w);
        }
        const int uv_h = h / 2;
        const int uv_w = w / 2;
        for (int y = 0; y < uv_h; ++y) {
            const uint8_t *u = f->data[1] + (size_t)y * (size_t)f->linesize[1];
            const uint8_t *v = f->data[2] + (size_t)y * (size_t)f->linesize[2];
            uint8_t *uv = dst_uv + (size_t)y * (size_t)pitch_uv;
            int x = 0;
#ifdef __ARM_NEON
            for (; x + 16 <= uv_w; x += 16) {
                uint8x16x2_t pair;
                pair.val[0] = vld1q_u8(u + x);
                pair.val[1] = vld1q_u8(v + x);
                vst2q_u8(uv + 2 * x, pair);
            }
#endif
            for (; x < uv_w; ++x) {
                uv[2 * x + 0] = u[x];
                uv[2 * x + 1] = v[x];
            }
            if (w & 1) {
                uv[2 * uv_w + 0] = u[uv_w];
                uv[2 * uv_w + 1] = 0x80;
            }
        }
        return h;
    }
    movie->scaler = sws_getCachedContext(movie->scaler, f->width, f->height, f->format,
                                         f->width, f->height, AV_PIX_FMT_NV12, SWS_BILINEAR,
                                         NULL, NULL, NULL);
    if (!movie->scaler) return AVERROR(ENOMEM);
    uint8_t *destination[] = {dst_y, dst_uv};
    int stride[] = {pitch_y, pitch_uv};
    return sws_scale(movie->scaler, (const uint8_t *const *)f->data, f->linesize,
                     0, f->height, destination, stride);
}

int gr2_movie_rewind(struct gr2_movie *movie) {
    if (!movie || !movie->format) return AVERROR(EINVAL);
    int rc = av_seek_frame(movie->format, -1, 0, AVSEEK_FLAG_BACKWARD);
    if (rc < 0) return rc;
#ifdef __SWITCH2__
    if (movie->hw_video) {
        if (movie->hw_frame_held) {
            videoDecoderReleaseFrame(&movie->hw_dec, &movie->hw_frame);
            movie->hw_frame_held = false;
        }
        videoDecoderFlush(&movie->hw_dec);
        if (movie->hw_bsf) av_bsf_flush(movie->hw_bsf);
        movie->tracks[0].flushed = 0;
        movie->hw_eos_sent = false;
        movie->hw_eos_seen = false;
    }
#endif
    for (int i = 0; i < 2; ++i) {
        if (movie->tracks[i].codec) {
            avcodec_flush_buffers(movie->tracks[i].codec);
            movie->tracks[i].flushed = 0;
        }
    }
    movie->ended = 0;
    movie->active = -1;
    movie->last_kind = GR2_MOVIE_END;
    return 0;
}

int gr2_movie_stereo_48k(struct gr2_movie *movie, int16_t *pcm, int capacity_frames) {
    if (!movie || movie->last_kind != GR2_MOVIE_AUDIO || !pcm || capacity_frames <= 0) return AVERROR(EINVAL);
    AVFrame *f = movie->frame;
    if (!movie->resampler) {
        AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
        int rc = swr_alloc_set_opts2(&movie->resampler, &stereo, AV_SAMPLE_FMT_S16, 48000,
                                      &f->ch_layout, f->format, f->sample_rate, 0, NULL);
        if (rc >= 0) rc = swr_init(movie->resampler);
        if (rc < 0) {
            swr_free(&movie->resampler);
            return rc;
        }
    }
    uint8_t *output[] = {(uint8_t *)pcm};
    return swr_convert(movie->resampler, output, capacity_frames, (const uint8_t **)f->extended_data, f->nb_samples);
}

