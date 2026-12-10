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

static inline unsigned get_bits(GetBitContext *s, int n)
{
    /* big-endian 32-bit window at index >> 3, as FFmpeg's AV_RB32 reader */
    const uint8_t *p = s->buffer + (s->index >> 3);
    uint32_t w = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    unsigned v = (w << (s->index & 7)) >> (32 - n);
    s->index = FFMIN(s->size_in_bits_plus8, s->index + n);
    return v;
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

/* the only AVCodecContext fields indeo3.c needs */
typedef struct AVCodecContext {
    int width, height;
    int flags;
    void *priv_data;
} AVCodecContext;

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
