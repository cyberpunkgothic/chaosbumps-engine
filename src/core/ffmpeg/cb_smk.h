/*
 * Smacker (.smk) files for ChaosBumps Engine: the container, read as FFmpeg's demuxer reads it
 * (libavformat/smacker.c), with the frames decoded by FFmpeg's decoders (smacker.c, cb_smacker.h).
 * Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine.
 *
 * This file is free software; you can redistribute it and/or modify it under the terms of the GNU Lesser
 * General Public License as published by the Free Software Foundation; either version 2.1 of the License,
 * or (at your option) any later version (see COPYING.LGPLv2.1), the licence of the code it follows.
 */
#ifndef CB_SMK_H
#define CB_SMK_H

#include <stddef.h>
#include <stdint.h>

#define CB_SMK_Y_INTERLACE 2    /* header flags: every other line stored (drawn with gaps or doubled) */
#define CB_SMK_Y_DOUBLE 4       /* every line stored once, shown twice */
#define CB_SMK_RING 1           /* one extra frame (the ring frame) after the last */

typedef struct cb_smk_track {
    uint32_t rate;              /* 0 = no track */
    int channels, bits;         /* 1 / 2, 8 / 16 */
    int packed;                 /* Smacker's packed audio (else PCM); Bink audio is not supported */
    uint32_t largest;           /* the header's largest chunk for the track (decoded bytes) */
} cb_smk_track;

typedef struct cb_smk {
    const uint8_t *data;        /* the whole file (the caller's; kept until cb_smk_close) */
    size_t size;
    uint32_t tag, width, height, frames, flags;
    int32_t rate;               /* the header's frame rate field */
    double ms_per_frame;
    cb_smk_track track[7];
    const uint32_t *frm_size;   /* in the file; bit 0 = key frame */
    const uint8_t *frm_flags;   /* bit 0 = palette chunk, bits 1-7 = audio tracks 0-6 */
    size_t data_start;          /* first frame */
    /* playback */
    uint32_t cur;               /* next frame to decode */
    size_t pos;
    uint8_t pal[768];
    int new_palette;
    struct cb_smkv *v;
    struct cb_smka *a[7];
    /* after cb_smk_next: each track's decoded audio for that frame */
    const void *audio[7];
    int audio_samples[7];       /* per channel */
} cb_smk;

/* returns NULL if the data isn't a Smacker file this can play */
cb_smk *cb_smk_open(const uint8_t *data, size_t size);
/* decode the next frame (video and audio); 0 ok, < 0 bad or past the end */
int cb_smk_next(cb_smk *s);
/* go back to frame 0 (palette cleared) */
void cb_smk_rewind(cb_smk *s);
/* the picture after cb_smk_next: width x height 8-bit, and its palette (0x00RRGGBB) */
const uint8_t *cb_smk_pixels(const cb_smk *s, int *stride);
const uint32_t *cb_smk_palette(const cb_smk *s);
void cb_smk_close(cb_smk *s);

#endif
