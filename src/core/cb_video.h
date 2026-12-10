/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* Video pictures: any .gvd frame as 32-bit colour (doc/formats.md, "HorrorLand .gvd video").  Indeo 3
 * (FFmpeg's decoder, BT.601 to RGB), 8-bit BI_RLE8 (drawn over the last picture, as Video for Windows did)
 * and RRAG sprite frames (their own rectangle and transparency). */
#ifndef CB_VIDEO_H
#define CB_VIDEO_H

#include "cb_gvd.h"

enum { CB_VID_INDEO, CB_VID_RLE8, CB_VID_RRAG, CB_VID_OTHER };

typedef struct cb_vdec cb_vdec;

cb_vdec *cb_vdec_new(cb_gvd *g);
void cb_vdec_free(cb_vdec *d);
int cb_vdec_kind(const cb_vdec *d);

/* Bring the picture to frame i (decoding from the last key frame if need be).  A frame that does not decode
 * leaves the last good picture (dc850r1's 777).  Returns 1 if there is a picture. */
int cb_vdec_seek(cb_vdec *d, s64 i);

/* The picture: w x h pixels 0x00RRGGBB, top row first; mask (1 = drawn) or NULL = all; for RRAG frames the
 * rectangle inside the video frame (else 0, 0, w, h). */
typedef struct cb_vpic {
    const u32 *rgb;
    const u8 *mask;
    int w, h;                   /* of rgb / mask */
    int left, top;              /* where it goes inside the video frame */
} cb_vpic;
int cb_vdec_picture(const cb_vdec *d, cb_vpic *p);

/* The chunk's matte (overlay videos; 0x41CF20 / 0x402830) as a mask in displayed size: returns 1 and sets
 * rect (l, t, r, b) and mask ((r-l) x (b-t), malloc'd), 0 if the frame has no matte, < 0 if it is bad. */
int cb_gvd_matte(cb_gvd *g, u32 i, int rect[4], u8 **mask);

#endif
