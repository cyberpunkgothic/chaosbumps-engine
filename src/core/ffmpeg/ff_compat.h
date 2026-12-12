/*
 * Stand-ins for the FFmpeg internals used by indeo3.c, so it builds on its own in ChaosBumps Engine.
 * Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine.
 *
 * Written to behave as FFmpeg's own versions (libavutil/intreadwrite.h, libavcodec/get_bits.h with the
 * safe bitstream reader, libavcodec/bytestream.h, libavcodec/copy_block.h, libavcodec/hpeldsp.h put_pixels)
 * for what indeo3.c needs; little-endian hosts only, like the rest of the engine.
 *
 * This file is free software; you can redistribute it and/or modify it under the terms of the GNU Lesser
 * General Public License as published by the Free Software Foundation; either version 2.1 of the License,
 * or (at your option) any later version (see COPYING.LGPLv2.1), the licence of the code it serves.
 */
#ifndef FF_COMPAT_H
#define FF_COMPAT_H

#include <stddef.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define HAVE_BIGENDIAN 0

#define av_cold
#define av_fallthrough
#define av_unused
#define av_assert2(x) ((void)0)
#define av_log(ctx, level, ...) ((void)0)
#define ff_dlog(ctx, ...) ((void)0)
#define avpriv_request_sample(ctx, ...) ((void)0)
#define AV_LOG_ERROR 16
#define AV_LOG_DEBUG 48

#define AVERROR(e) (-(e))
#define AVERROR_INVALIDDATA (-0x41444E49)
#define AVERROR_PATCHWELCOME (-0x45574350)
#ifndef ENOMEM
#define ENOMEM 12
#endif

#define FFALIGN(x, a) (((x) + (a) - 1) & ~((a) - 1))
#define FFMIN(a, b) ((a) > (b) ? (b) : (a))
#define FFMAX(a, b) ((a) > (b) ? (a) : (b))
#define FFMIN3(a, b, c) FFMIN(FFMIN(a, b), c)
#define FFMAX3(a, b, c) FFMAX(FFMAX(a, b), c)
#define FFSWAP(type, a, b) do { type SWAP_tmp = b; b = a; a = SWAP_tmp; } while (0)
#define MKBETAG(a, b, c, d) ((unsigned)(d) | ((unsigned)(c) << 8) | ((unsigned)(b) << 16) | ((unsigned)(a) << 24))

static inline void *av_malloc(size_t n) { return malloc(n ? n : 1); }
static inline void av_freep(void *pp) { void **p = (void **)pp; free(*p); *p = NULL; }

/* unaligned loads / stores (memcpy compiles to plain moves) */
static inline uint16_t AV_RN16(const void *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static inline uint32_t AV_RN32(const void *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline uint64_t AV_RN64(const void *p) { uint64_t v; memcpy(&v, p, 8); return v; }
#define AV_RN32A AV_RN32
static inline void AV_WN16A(void *p, uint16_t v) { memcpy(p, &v, 2); }
static inline void AV_WN32A(void *p, uint32_t v) { memcpy(p, &v, 4); }
static inline void AV_WN64A(void *p, uint64_t v) { memcpy(p, &v, 8); }
#define AV_COPY32U(d, s) memcpy(d, s, 4)
#define AV_COPY64U(d, s) memcpy(d, s, 8)

/* copy_block.h */
static inline void copy_block4(uint8_t *dst, const uint8_t *src, ptrdiff_t dstStride, ptrdiff_t srcStride, int h)
{
    for (; h > 0; h--, dst += dstStride, src += srcStride)
        memcpy(dst, src, 4);
}

/* hpeldsp.h: only the full-pel copies (put_pixels_tab[n][0], 16 / 8 / 4 pixels wide) */
typedef void (*op_pixels_func)(uint8_t *block, const uint8_t *pixels, ptrdiff_t line_size, int h);
typedef struct HpelDSPContext {
    op_pixels_func put_pixels_tab[4][4];
} HpelDSPContext;

static inline void ff_put_pixels16(uint8_t *b, const uint8_t *p, ptrdiff_t ls, int h)
{ for (; h > 0; h--, b += ls, p += ls) memcpy(b, p, 16); }
static inline void ff_put_pixels8(uint8_t *b, const uint8_t *p, ptrdiff_t ls, int h)
{ for (; h > 0; h--, b += ls, p += ls) memcpy(b, p, 8); }
static inline void ff_put_pixels4(uint8_t *b, const uint8_t *p, ptrdiff_t ls, int h)
{ for (; h > 0; h--, b += ls, p += ls) memcpy(b, p, 4); }

static inline void ff_hpeldsp_init(HpelDSPContext *c, int flags)
{
    (void)flags;
    memset(c, 0, sizeof *c);
    c->put_pixels_tab[0][0] = ff_put_pixels16;
    c->put_pixels_tab[1][0] = ff_put_pixels8;
    c->put_pixels_tab[2][0] = ff_put_pixels4;
}

/* get_bits.h, safe reader: the position is clamped to size + 8 bits, reads past the end see the bytes
 * after the buffer (callers keep 64 bytes of padding, as FFmpeg's packets do) */
typedef struct GetBitContext {
    const uint8_t *buffer, *buffer_end;
    int index;
    int size_in_bits;
    int size_in_bits_plus8;
} GetBitContext;

static inline int init_get_bits(GetBitContext *s, const uint8_t *buffer, int bit_size)
{
    if (bit_size < 0 || !buffer) {
        bit_size = 0;
        buffer = NULL;
    }
    s->buffer = buffer;
    s->size_in_bits = bit_size;
    s->size_in_bits_plus8 = bit_size + 8;
    s->buffer_end = buffer ? buffer + ((bit_size + 7) >> 3) : NULL;
    s->index = 0;
    return buffer ? 0 : AVERROR_INVALIDDATA;
}

#ifdef BITSTREAM_READER_LE
/* ChaosBumps: the little-endian reader (smacker.c), as FFmpeg's with BITSTREAM_READER_LE: a 32-bit
 * little-endian window at index >> 3, shifted right; n <= 25 */
static inline unsigned get_bits(GetBitContext *s, int n)
{
    const uint8_t *p = s->buffer + (s->index >> 3);
    uint32_t w = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    unsigned v = (w >> (s->index & 7)) & ((1u << n) - 1);
    s->index = FFMIN(s->size_in_bits_plus8, s->index + n);
    return v;
}
#else
static inline unsigned get_bits(GetBitContext *s, int n)
{
    /* big-endian 32-bit window at index >> 3, as FFmpeg's AV_RB32 reader */
    const uint8_t *p = s->buffer + (s->index >> 3);
    uint32_t w = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    unsigned v = (w << (s->index & 7)) >> (32 - n);
    s->index = FFMIN(s->size_in_bits_plus8, s->index + n);
    return v;
}
#endif

static inline unsigned get_bits1(GetBitContext *s) { return get_bits(s, 1); }
static inline void skip_bits1(GetBitContext *s) { s->index = FFMIN(s->size_in_bits_plus8, s->index + 1); }
static inline int init_get_bits8(GetBitContext *s, const uint8_t *buffer, int byte_size)
{
    if (byte_size > INT32_MAX / 8 || byte_size < 0) byte_size = -1;
    return init_get_bits(s, buffer, byte_size * 8);
}

/* vlc.h (ChaosBumps, for smacker.c): ff_vlc_init_from_lengths gives the symbols codes in the order given,
 * each the next free code of its length (as FFmpeg's vlc.c); instead of FFmpeg's multi-level lookup tables
 * the codes go into a binary tree read one bit at a time, which decodes the same symbols.  With
 * VLC_INIT_OUTPUT_LE (the only use) the first bit read is the code's top bit, as FFmpeg's bit-reversed
 * tables give for a little-endian reader.  table[2k + b] is node k's child for bit b: > 0 another node,
 * < 0 the symbol -(value + 1), 0 no code (get_vlc2 then returns -1). */
#define VLC_INIT_OUTPUT_LE 8
typedef struct VLC { int *table; int nodes; } VLC;

static inline void ff_vlc_free(VLC *v) { free(v->table); v->table = NULL; v->nodes = 0; }

static inline int ff_vlc_init_from_lengths(VLC *vlc, int nb_bits, int nb_codes, const void *lens, int lens_wrap,
                                           const void *symbols, int symbols_wrap, int symbols_size, int offset,
                                           int flags, void *logctx)
{
    (void)nb_bits; (void)flags; (void)logctx;
    const uint8_t *l = lens, *sy = symbols;
    uint64_t code = 0;
    int cap = 2 * (nb_codes * 32 + 1);
    vlc->table = calloc((size_t)cap, sizeof *vlc->table);
    if (!vlc->table) return AVERROR(ENOMEM);
    vlc->nodes = 1;
    for (int i = 0; i < nb_codes; i++, l += lens_wrap, sy += symbols_wrap) {
        int len = (int8_t)*l;
        int sym = symbols_size == 1 ? *sy : symbols_size == 2 ? *(const uint16_t *)sy : *(const int32_t *)sy;
        int skip = len < 0;
        if (skip) len = -len;
        if (!len) continue;
        if (len > 32 || (code & ((1ull << (32 - len)) - 1))) { ff_vlc_free(vlc); return AVERROR_INVALIDDATA; }
        if (!skip) {
            int node = 0;
            for (int b = 0; b < len; b++) {
                int bit = (int)(code >> (31 - b)) & 1, *slot = &vlc->table[2 * node + bit];
                if (b == len - 1) { if (*slot) { ff_vlc_free(vlc); return AVERROR_INVALIDDATA; } *slot = -(sym + offset + 1); break; }
                if (*slot < 0) { ff_vlc_free(vlc); return AVERROR_INVALIDDATA; }
                if (!*slot) *slot = vlc->nodes++;
                node = *slot;
            }
        }
        code += 1ull << (32 - len);
        if (code > 0xFFFFFFFFull + 1) { ff_vlc_free(vlc); return AVERROR_INVALIDDATA; }
    }
    return 0;
}

static inline int get_vlc2(GetBitContext *s, const int *table, int bits, int max_depth)
{
    (void)bits; (void)max_depth;
    int node = 0;
    for (;;) {
        int next = table[2 * node + (int)get_bits1(s)];
        if (next < 0) return -next - 1;
        if (!next) return -1;
        node = next;
    }
}

static inline int get_bits_count(const GetBitContext *s) { return s->index; }
static inline int get_bits_left(const GetBitContext *s) { return s->size_in_bits - s->index; }
static inline void skip_bits_long(GetBitContext *s, int n)
{
    long long i = (long long)s->index + n;
    if (i < 0) i = 0;
    if (i > s->size_in_bits_plus8) i = s->size_in_bits_plus8;
    s->index = (int)i;
}

/* bytestream.h */
static inline unsigned bytestream_get_byte(const uint8_t **b) { return *(*b)++; }
static inline unsigned bytestream_get_le32(const uint8_t **b)
{
    unsigned v = (unsigned)(*b)[0] | (unsigned)(*b)[1] << 8 | (unsigned)(*b)[2] << 16 | (unsigned)(*b)[3] << 24;
    *b += 4;
    return v;
}

typedef struct GetByteContext {
    const uint8_t *buffer, *buffer_end, *buffer_start;
} GetByteContext;

static inline void bytestream2_init(GetByteContext *g, const uint8_t *buf, int buf_size)
{
    g->buffer = g->buffer_start = buf;
    g->buffer_end = buf + (buf_size > 0 ? buf_size : 0);
}
static inline unsigned bytestream2_get_le32(GetByteContext *g)
{
    if (g->buffer_end - g->buffer < 4) { g->buffer = g->buffer_end; return 0; }
    return bytestream_get_le32(&g->buffer);
}
static inline unsigned bytestream2_get_le16(GetByteContext *g)
{
    if (g->buffer_end - g->buffer < 2) { g->buffer = g->buffer_end; return 0; }
    unsigned v = g->buffer[0] | g->buffer[1] << 8;
    g->buffer += 2;
    return v;
}
static inline unsigned bytestream2_get_byte(GetByteContext *g)
{
    if (g->buffer_end - g->buffer < 1) { g->buffer = g->buffer_end; return 0; }
    return *g->buffer++;
}
static inline void bytestream2_skip(GetByteContext *g, unsigned n)
{
    g->buffer += FFMIN((size_t)(g->buffer_end - g->buffer), n);
}

/* the only AVCodecContext fields indeo3.c and smacker.c need */
typedef struct AVChannelLayout { int nb_channels; } AVChannelLayout;
enum { AV_SAMPLE_FMT_U8 = 0, AV_SAMPLE_FMT_S16 = 1 };
enum { AV_PIX_FMT_PAL8 = 11 };
typedef struct AVCodecContext {
    int width, height;
    int flags;
    void *priv_data;
    uint8_t *extradata;                 /* ChaosBumps: smacker.c from here on */
    int extradata_size;
    unsigned codec_tag;
    AVChannelLayout ch_layout;
    int sample_fmt, bits_per_coded_sample;
    int pix_fmt;
    int frame_bytes;                    /* ff_get_buffer's audio frame: bytes per sample, all channels */
} AVCodecContext;

/* ChaosBumps, for smacker.c: frames and packets, our own buffers.  A video frame is one w x h 8-bit plane
 * plus a 256-entry palette (data[1]), allocated once and kept between frames (ff_reget_buffer, as Smacker's
 * skip blocks need); av_frame_ref only copies the pointers.  An audio frame is nb_samples samples in one
 * buffer that ff_get_buffer (re)allocates. */
#define AV_INPUT_BUFFER_PADDING_SIZE 64
#define AV_FRAME_FLAG_KEY 2
enum { AV_PICTURE_TYPE_I = 1, AV_PICTURE_TYPE_P = 2 };
typedef struct AVFrame {
    uint8_t *data[2];
    int linesize[2];
    int flags, pict_type, nb_samples;
    size_t alloc;
} AVFrame;
typedef struct AVPacket { const uint8_t *data; int size; } AVPacket;

#define av_always_inline inline
#define MKTAG(a, b, c, d) ((unsigned)(a) | ((unsigned)(b) << 8) | ((unsigned)(c) << 16) | ((unsigned)(d) << 24))
static inline void *av_malloc_array(size_t n, size_t s) { return (s && n > SIZE_MAX / s) ? NULL : av_malloc(n * s); }
static inline uint32_t AV_RL32(const void *p) { return AV_RN32(p); }
static inline void AV_WL16(void *p, uint16_t v) { memcpy(p, &v, 2); }
static inline uint16_t av_bswap16(uint16_t v) { return (uint16_t)(v << 8 | v >> 8); }

#define AV_LOG_INFO 32
static inline void av_channel_layout_uninit(AVChannelLayout *l) { l->nb_channels = 0; }
static inline void av_channel_layout_default(AVChannelLayout *l, int n) { l->nb_channels = n; }

static inline AVFrame *av_frame_alloc(void) { return calloc(1, sizeof(AVFrame)); }
static inline void av_frame_free(AVFrame **f)
{
    if (*f) { free((*f)->data[0]); free((*f)->data[1]); }
    free(*f);
    *f = NULL;
}
static inline int ff_reget_buffer(AVCodecContext *avctx, AVFrame *f, int flags)
{
    (void)flags;
    if (!f->data[0]) {
        f->linesize[0] = FFALIGN(avctx->width, 4);
        f->data[0] = calloc((size_t)f->linesize[0] * avctx->height + AV_INPUT_BUFFER_PADDING_SIZE, 1);
        f->data[1] = calloc(256, 4);
        if (!f->data[0] || !f->data[1]) return AVERROR(ENOMEM);
    }
    return 0;
}
static inline int ff_get_buffer(AVCodecContext *avctx, AVFrame *f, int flags)
{
    (void)flags;
    size_t need = (size_t)f->nb_samples * avctx->frame_bytes;
    if (need > f->alloc) {
        void *p = realloc(f->data[0], need);
        if (!p) return AVERROR(ENOMEM);
        f->data[0] = p;
        f->alloc = need;
    }
    return 0;
}
static inline int av_frame_ref(AVFrame *dst, const AVFrame *src) { *dst = *src; return 0; }

static inline unsigned bytestream2_get_byteu(GetByteContext *g) { return *g->buffer++; }
static inline unsigned bytestream2_get_be24u(GetByteContext *g)
{
    unsigned v = (unsigned)g->buffer[0] << 16 | (unsigned)g->buffer[1] << 8 | g->buffer[2];
    g->buffer += 3;
    return v;
}

static inline int av_image_check_size(unsigned w, unsigned h, int log_offset, void *ctx)
{
    (void)log_offset; (void)ctx;
    return (w > 0 && h > 0 && (w + 128) * (uint64_t)(h + 128) < INT32_MAX / 8) ? 0 : AVERROR(22);
}

static inline int ff_set_dimensions(AVCodecContext *s, int width, int height)
{
    s->width = width;
    s->height = height;
    return 0;
}

#endif
