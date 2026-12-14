/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* WMA decoding for OrbisDesk's wmadmod.dll with FFmpeg's libavcodec (issue #226). See pw_wma.h.
 *
 * Wine's wmadmod.dll hands decoding to winegstreamer, and the PS4 runtime has no GStreamer: XAudio2's xWMA
 * voices (FAudio's WMADEC path) and WMA in DirectShow/Media Foundation played nothing. Skyrim Special
 * Edition's music and voices are xWMA (05.38 run-0097: wmadmod.dll failed to load 177 times).
 *
 * libavcodec and libavutil are FFmpeg 9.1 built with only the wmav1, wmav2, wmapro, wmalossless and xma2
 * decoders (LGPL-2.1-or-later, no external libraries), as DLLs with the "-pw" build suffix
 * (avcodec-pw-63.dll, avutil-pw-61.dll) so that a game's own FFmpeg DLLs are never confused with these.
 * Built by tools/build-wmadmod-hw.py with the mingw-w64 compiler and FFmpeg's headers only. */
#include <string.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avstring.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <libavutil/samplefmt.h>

#include "pw_wma.h"

struct pw_wma
{
    AVCodecContext *context;
    AVPacket *packet;
    AVFrame *frame;
    unsigned char *input;        /* one packet, with AV_INPUT_BUFFER_PADDING_SIZE zero bytes after it */
    unsigned int input_size;
    unsigned char *output;       /* pending output, interleaved */
    unsigned int output_size;    /* allocated */
    unsigned int output_start;   /* first byte not yet read */
    unsigned int output_end;     /* end of the written bytes */
    int float_output;
    unsigned int out_channels;
    unsigned long long frames_out;
};

static void describe(char *text, unsigned int size, const char *what, int error)
{
    char reason[AV_ERROR_MAX_STRING_SIZE] = "";

    if (!text || !size) return;
    if (error) av_strerror(error, reason, sizeof(reason));
    /* libavutil's string helpers, not the C library's: this object links against Wine's ucrtbase */
    av_strlcpy(text, what, size);
    if (error) av_strlcatf(text, size, ": %s", reason);
}

static enum AVCodecID codec_for_tag(unsigned int tag)
{
    switch (tag)
    {
    case 0x160: return AV_CODEC_ID_WMAV1;
    case 0x161: return AV_CODEC_ID_WMAV2;
    case 0x162: return AV_CODEC_ID_WMAPRO;
    case 0x163: return AV_CODEC_ID_WMALOSSLESS;
    case 0x166: return AV_CODEC_ID_XMA2;
    default: return AV_CODEC_ID_NONE;
    }
}

int pw_wma_open(struct pw_wma **out, unsigned int format_tag, unsigned int rate, unsigned int channels,
                unsigned int block_align, unsigned int avg_bytes_per_sec, const unsigned char *extra,
                unsigned int extra_size, int float_output, unsigned int out_channels, char *error,
                unsigned int error_size)
{
    enum AVCodecID id = codec_for_tag(format_tag);
    const AVCodec *codec;
    struct pw_wma *wma;
    int ret;

    *out = NULL;
    if (id == AV_CODEC_ID_NONE)
    {
        describe(error, error_size, "format tag not decoded here", 0);
        return AVERROR(EINVAL);
    }
    if (!(codec = avcodec_find_decoder(id)))
    {
        describe(error, error_size, "decoder not built into avcodec", 0);
        return AVERROR_DECODER_NOT_FOUND;
    }
    if (!rate || !channels || !out_channels || channels > 64 || out_channels > 64)
    {
        describe(error, error_size, "bad rate or channel count", 0);
        return AVERROR(EINVAL);
    }
    if (!(wma = av_mallocz(sizeof(*wma))))
        return AVERROR(ENOMEM);
    wma->float_output = float_output;
    wma->out_channels = out_channels;
    if (!(wma->context = avcodec_alloc_context3(codec)) || !(wma->packet = av_packet_alloc())
            || !(wma->frame = av_frame_alloc()))
    {
        pw_wma_close(wma);
        return AVERROR(ENOMEM);
    }
    wma->context->sample_rate = rate;
    av_channel_layout_default(&wma->context->ch_layout, channels);
    wma->context->block_align = block_align;
    wma->context->bit_rate = (int64_t)avg_bytes_per_sec * 8;
    if (extra_size)
    {
        if (!(wma->context->extradata = av_mallocz(extra_size + AV_INPUT_BUFFER_PADDING_SIZE)))
        {
            pw_wma_close(wma);
            return AVERROR(ENOMEM);
        }
        memcpy(wma->context->extradata, extra, extra_size);
        wma->context->extradata_size = extra_size;
    }
    if ((ret = avcodec_open2(wma->context, codec, NULL)) < 0)
    {
        describe(error, error_size, "avcodec_open2", ret);
        pw_wma_close(wma);
        return ret;
    }
    *out = wma;
    return 0;
}

unsigned int pw_wma_frame_bytes(const struct pw_wma *wma)
{
    return wma->out_channels * (wma->float_output ? 4 : 2);
}

/* Room for bytes more output, moving the pending bytes to the front first. */
static int reserve(struct pw_wma *wma, unsigned int bytes)
{
    unsigned int pending = wma->output_end - wma->output_start, size;
    unsigned char *grown;

    if (wma->output_start)
    {
        memmove(wma->output, wma->output + wma->output_start, pending);
        wma->output_start = 0;
        wma->output_end = pending;
    }
    if (pending + bytes <= wma->output_size) return 0;
    size = wma->output_size ? wma->output_size : 65536;
    while (size < pending + bytes) size *= 2;
    if (!(grown = av_realloc(wma->output, size))) return AVERROR(ENOMEM);
    wma->output = grown;
    wma->output_size = size;
    return 0;
}

static float clamp_float(float value)
{
    return value > 1.0f ? 1.0f : value < -1.0f ? -1.0f : value;
}

/* One sample of frame channel c at index i, as a float in [-1, 1]. */
static float sample_at(const AVFrame *frame, int c, int i, int channels)
{
    enum AVSampleFormat format = frame->format;
    int planar = av_sample_fmt_is_planar(format);
    const unsigned char *base = frame->extended_data[planar ? c : 0];
    int index = planar ? i : i * channels + c;

    switch (av_get_packed_sample_fmt(format))
    {
    case AV_SAMPLE_FMT_FLT: return ((const float *)base)[index];
    case AV_SAMPLE_FMT_DBL: return (float)((const double *)base)[index];
    case AV_SAMPLE_FMT_S16: return ((const int16_t *)base)[index] / 32768.0f;
    case AV_SAMPLE_FMT_S32: return ((const int32_t *)base)[index] / 2147483648.0f;
    case AV_SAMPLE_FMT_U8: return (((const uint8_t *)base)[index] - 128) / 128.0f;
    default: return 0.0f;
    }
}

/* Appends a decoded frame to the pending output, interleaved, in the output format and channel count.
 * Channels the frame does not have are silent; channels beyond out_channels are dropped. */
static int append_frame(struct pw_wma *wma, const AVFrame *frame)
{
    int channels = frame->ch_layout.nb_channels, i, c, ret;
    unsigned int frame_bytes = pw_wma_frame_bytes(wma);
    unsigned char *dst;

    if (frame->nb_samples <= 0) return 0;
    if ((ret = reserve(wma, (unsigned int)frame->nb_samples * frame_bytes)) < 0) return ret;
    dst = wma->output + wma->output_end;
    for (i = 0; i < frame->nb_samples; i++)
    {
        for (c = 0; c < (int)wma->out_channels; c++)
        {
            float value = c < channels ? clamp_float(sample_at(frame, c, i, channels)) : 0.0f;

            if (wma->float_output)
            {
                memcpy(dst, &value, 4);
                dst += 4;
            }
            else
            {
                int16_t s = (int16_t)(value >= 0 ? value * 32767.0f + 0.5f : value * 32768.0f - 0.5f);
                memcpy(dst, &s, 2);
                dst += 2;
            }
        }
    }
    wma->output_end += (unsigned int)frame->nb_samples * frame_bytes;
    wma->frames_out += (unsigned int)frame->nb_samples;
    return 0;
}

/* Moves every frame the decoder has ready to the pending output. */
static int receive_frames(struct pw_wma *wma)
{
    for (;;)
    {
        int got = avcodec_receive_frame(wma->context, wma->frame);

        if (got == AVERROR(EAGAIN) || got == AVERROR_EOF) return 0;
        if (got < 0) return got;
        got = append_frame(wma, wma->frame);
        av_frame_unref(wma->frame);
        if (got < 0) return got;
    }
}

int pw_wma_drain(struct pw_wma *wma)
{
    int ret = avcodec_send_packet(wma->context, NULL), got;

    got = ret < 0 && ret != AVERROR_EOF ? 0 : receive_frames(wma);
    /* after the end of stream the decoder takes packets again only once flushed; pending output stays */
    avcodec_flush_buffers(wma->context);
    return ret < 0 && ret != AVERROR_EOF ? ret : got;
}

int pw_wma_decode(struct pw_wma *wma, const unsigned char *data, unsigned int size)
{
    int ret, got;

    if (!size) return 0;
    if (size > wma->input_size)
    {
        av_freep(&wma->input);
        wma->input_size = 0;
        if (!(wma->input = av_malloc(size + AV_INPUT_BUFFER_PADDING_SIZE))) return AVERROR(ENOMEM);
        wma->input_size = size;
    }
    memcpy(wma->input, data, size);
    memset(wma->input + size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    av_packet_unref(wma->packet);
    wma->packet->data = wma->input;
    wma->packet->size = size;
    ret = avcodec_send_packet(wma->context, wma->packet);
    /* EAGAIN: the decoder still holds output; take it, then send this packet again instead of dropping it */
    if (ret == AVERROR(EAGAIN))
    {
        if ((got = receive_frames(wma)) < 0) return got;
        ret = avcodec_send_packet(wma->context, wma->packet);
    }
    wma->packet->data = NULL;
    wma->packet->size = 0;
    if (ret < 0 && ret != AVERROR(EAGAIN)) return ret;
    if ((got = receive_frames(wma)) < 0) return got;
    return ret < 0 ? ret : 0;
}

unsigned int pw_wma_read(struct pw_wma *wma, unsigned char *dst, unsigned int capacity)
{
    unsigned int frame_bytes = pw_wma_frame_bytes(wma);
    unsigned int bytes = wma->output_end - wma->output_start;

    if (bytes > capacity) bytes = capacity - capacity % frame_bytes;
    memcpy(dst, wma->output + wma->output_start, bytes);
    wma->output_start += bytes;
    if (wma->output_start == wma->output_end) wma->output_start = wma->output_end = 0;
    return bytes;
}

unsigned int pw_wma_pending(const struct pw_wma *wma)
{
    return wma->output_end - wma->output_start;
}

void pw_wma_flush(struct pw_wma *wma)
{
    avcodec_flush_buffers(wma->context);
    wma->output_start = wma->output_end = 0;
}

unsigned long long pw_wma_frames_out(const struct pw_wma *wma)
{
    return wma->frames_out;
}

void pw_wma_strerror(int error, char *text, unsigned int size)
{
    describe(text, size, "decode", error);
}

void pw_wma_close(struct pw_wma *wma)
{
    if (!wma) return;
    avcodec_free_context(&wma->context);
    av_packet_free(&wma->packet);
    av_frame_free(&wma->frame);
    av_freep(&wma->input);
    av_freep(&wma->output);
    av_free(wma);
}
