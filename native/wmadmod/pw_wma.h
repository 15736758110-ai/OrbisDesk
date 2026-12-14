/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* The WMA decoding core of OrbisDesk's wmadmod.dll (issue #226): FFmpeg's libavcodec behind a small C
 * interface, so that the COM side (wma_decoder.c, built with Wine's headers) never includes FFmpeg's
 * headers and pw_wma_ffmpeg.c (built with FFmpeg's) never includes Wine's. Built by tools/build-wmadmod-hw.py. */
#ifndef PW_WMA_H
#define PW_WMA_H

struct pw_wma;

/* format_tag: the WAVEFORMATEX tag of the input: 0x160 (WMA 1), 0x161 (WMA 2, also xWMA), 0x162 (WMA Pro),
 * 0x163 (WMA Lossless), 0x166 (XMA2). extra/extra_size: the bytes after the WAVEFORMATEX (cbSize of them).
 * float_output: 1 for 32-bit float samples, 0 for 16-bit integer ones, interleaved, out_channels of them.
 * Returns 0, or a negative error with a description in error (size error_size). */
int pw_wma_open(struct pw_wma **out, unsigned int format_tag, unsigned int rate, unsigned int channels,
                unsigned int block_align, unsigned int avg_bytes_per_sec, const unsigned char *extra,
                unsigned int extra_size, int float_output, unsigned int out_channels, char *error,
                unsigned int error_size);

/* Decodes one packet (block_align bytes for WMA 1/2/Pro/Lossless; XMA2 packets are 2048 bytes).
 * Its output joins the pending output. Returns 0, or a negative FFmpeg error (the packet was dropped:
 * a damaged packet should not end the stream). */
int pw_wma_decode(struct pw_wma *wma, const unsigned char *data, unsigned int size);

/* Moves up to capacity bytes of pending output (whole sample frames) to dst. Returns the bytes copied. */
unsigned int pw_wma_read(struct pw_wma *wma, unsigned char *dst, unsigned int capacity);

/* Bytes of pending output. */
unsigned int pw_wma_pending(const struct pw_wma *wma);

/* Bytes of one output sample frame (all channels). */
unsigned int pw_wma_frame_bytes(const struct pw_wma *wma);

/* End of stream: decodes what the decoder still holds (its last frame) into the pending output, and makes
 * it ready for a new stream. Returns 0 or a negative FFmpeg error. */
int pw_wma_drain(struct pw_wma *wma);

/* Drops pending output and the decoder's state (a seek or a new stream). */
void pw_wma_flush(struct pw_wma *wma);

/* Output sample frames produced since open, those a flush dropped included. */
unsigned long long pw_wma_frames_out(const struct pw_wma *wma);

/* A description of an error pw_wma_decode returned. */
void pw_wma_strerror(int error, char *text, unsigned int size);

void pw_wma_close(struct pw_wma *wma);

#endif
