/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef PW_WMV_H
#define PW_WMV_H

#include <libavcodec/avcodec.h>

struct pw_wmv;

int pw_wmv_open(struct pw_wmv **out, enum AVCodecID codec_id, unsigned int width, unsigned int height,
                const unsigned char *extra, unsigned int extra_size, char *error, unsigned int error_size);
int pw_wmv_decode(struct pw_wmv *decoder, const unsigned char *data, unsigned int size,
                  long long pts, long long duration);
int pw_wmv_receive(struct pw_wmv *decoder, AVFrame *frame);
int pw_wmv_drain(struct pw_wmv *decoder);
void pw_wmv_flush(struct pw_wmv *decoder);
void pw_wmv_close(struct pw_wmv *decoder);

#endif
