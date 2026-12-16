/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Small FFmpeg WMV decoder core for the Media Foundation decoder MFT. */
#include <string.h>
#include <errno.h>
#include <limits.h>

#include <libavcodec/avcodec.h>
#include <libavutil/avstring.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>

#include "pw_wmv.h"

struct pw_wmv
{
    AVCodecContext *context;
    AVPacket *packet;
};

static void describe(char *text, unsigned int size, const char *what, int error)
{
    char reason[AV_ERROR_MAX_STRING_SIZE] = "";

    if (!text || !size) return;
    if (error) av_strerror(error, reason, sizeof(reason));
    av_strlcpy(text, what, size);
    if (error) av_strlcatf(text, size, ": %s", reason);
}

int pw_wmv_open(struct pw_wmv **out, enum AVCodecID codec_id, unsigned int width, unsigned int height,
                const unsigned char *extra, unsigned int extra_size, char *error, unsigned int error_size)
{
    const AVCodec *codec;
    struct pw_wmv *decoder;
    int ret;

    *out = NULL;
    if (codec_id != AV_CODEC_ID_WMV1 && codec_id != AV_CODEC_ID_WMV2 &&
            codec_id != AV_CODEC_ID_WMV3 && codec_id != AV_CODEC_ID_VC1)
    {
        describe(error, error_size, "unsupported WMV codec", 0);
        return AVERROR(EINVAL);
    }
    if (!width || !height || width > 8192 || height > 8192)
    {
        describe(error, error_size, "invalid video dimensions", 0);
        return AVERROR(EINVAL);
    }
    if (!(codec = avcodec_find_decoder(codec_id)))
    {
        describe(error, error_size, "decoder not built into avcodec", 0);
        return AVERROR_DECODER_NOT_FOUND;
    }
    if (!(decoder = av_mallocz(sizeof(*decoder)))) return AVERROR(ENOMEM);
    if (!(decoder->context = avcodec_alloc_context3(codec)) || !(decoder->packet = av_packet_alloc()))
    {
        pw_wmv_close(decoder);
        return AVERROR(ENOMEM);
    }
    decoder->context->width = width;
    decoder->context->height = height;
    decoder->context->thread_count = 1;
    decoder->context->pkt_timebase = (AVRational){1, 10000000};
    if (extra_size)
    {
        if (!extra || !(decoder->context->extradata = av_mallocz(extra_size + AV_INPUT_BUFFER_PADDING_SIZE)))
        {
            pw_wmv_close(decoder);
            return AVERROR(ENOMEM);
        }
        memcpy(decoder->context->extradata, extra, extra_size);
        decoder->context->extradata_size = extra_size;
    }
    if ((ret = avcodec_open2(decoder->context, codec, NULL)) < 0)
    {
        describe(error, error_size, "avcodec_open2", ret);
        pw_wmv_close(decoder);
        return ret;
    }
    *out = decoder;
    return 0;
}

int pw_wmv_decode(struct pw_wmv *decoder, const unsigned char *data, unsigned int size,
                  long long pts, long long duration)
{
    int ret;

    if (!size || size > INT_MAX) return AVERROR(EINVAL);
    av_packet_unref(decoder->packet);
    if ((ret = av_new_packet(decoder->packet, size)) < 0) return ret;
    memcpy(decoder->packet->data, data, size);
    decoder->packet->pts = pts;
    decoder->packet->dts = pts;
    decoder->packet->duration = duration;
    ret = avcodec_send_packet(decoder->context, decoder->packet);
    av_packet_unref(decoder->packet);
    return ret;
}

int pw_wmv_receive(struct pw_wmv *decoder, AVFrame *frame)
{
    int ret = avcodec_receive_frame(decoder->context, frame);

    /* After a drain the codec refuses packets until it is flushed. The drained frames have all been
     * read here, so reset it for the next stream segment (a seek or a new play of the same video). */
    if (ret == AVERROR_EOF) avcodec_flush_buffers(decoder->context);
    return ret;
}

int pw_wmv_drain(struct pw_wmv *decoder)
{
    return avcodec_send_packet(decoder->context, NULL);
}

void pw_wmv_flush(struct pw_wmv *decoder)
{
    avcodec_flush_buffers(decoder->context);
    av_packet_unref(decoder->packet);
}

void pw_wmv_close(struct pw_wmv *decoder)
{
    if (!decoder) return;
    avcodec_free_context(&decoder->context);
    av_packet_free(&decoder->packet);
    av_free(decoder);
}
