/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* HorrorLand .gsf scene files: every object type, pictures, sprites and the link table
 * (doc/formats.md, "HorrorLand .gsf scene files"; reference: tools/gsf.py). */
#ifndef CB_GSF_H
#define CB_GSF_H

#include "cb_types.h"

enum {
    CB_T_IMAGE = 1, CB_T_ANIM = 2, CB_T_PLACED = 3, CB_T_OVERLAY = 4, CB_T_FRAMES = 5, CB_T_TRIGGER = 6,
    CB_T_SCENE = 8, CB_T_VIDEO = 9, CB_T_LINK = 0x0B, CB_T_TEXT = 0x0C, CB_T_BASE_D = 0x0D, CB_T_BASE_E = 0x0E,
    CB_T_HOTSPOT = 0x11, CB_T_SCRIPT = 0x15, CB_T_VARS = 0x16, CB_T_SOUND = 0x18, CB_T_STREAM = 0x19
};

typedef struct cb_rect { s16 l, t, r, b; } cb_rect;

typedef struct cb_blob {        /* unpacked data */
    const u8 *p;
    u32 n;
} cb_blob;

typedef struct cb_frame {
    cb_rect rect;
    cb_blob pic;
} cb_frame;

typedef struct cb_obj cb_obj;
struct cb_obj {
    u32 type, at;
    /* base part (0x41A4B0) */
    u32 name;                   /* +0x24 hash */
    int x, y;                   /* +0x0C screen position (int: the interpreter may move it anywhere) */
    s16 bw, bh;                 /* +0x10 box size */
    cb_rect rect;               /* picture rect, relative to x, y */
    u16 flags;
    cb_blob extra;
    /* pictures (types 1, 2, 3, 4, 5, 0C) */
    u32 f48;                    /* parallax divisor */
    u32 f34;
    cb_blob data;
    u32 nframes;
    cb_frame *frames;
    s32 cur;                    /* current frame (type 2 starts at f50, -1 = none; 3 and 5 at 0) */
    /* type 2 */
    u32 f68, f70, f50;
    u32 na, nb;
    u16 (*seq_a)[7];
    u16 (*seq_b)[3];
    cb_blob extra2;
    /* type 4 */
    u8 f4c;
    cb_obj *video, *dropped;
    /* type 6 */
    u8 f2e;
    u16 f2c;
    /* type 9 */
    char file[64];
    /* type 0B */
    u32 npairs;
    u32 (*pairs)[2];
    /* type 0C */
    char *text;
    u32 f154, f15c;
    const u8 *table;            /* 255 bytes or NULL */
    cb_obj *font;
    /* type 11 */
    u32 f_a, nlist;
    u32 *list;
    /* type 15 */
    u32 nent;
    u32 (*ents)[2];             /* name hash, code offset */
    const u8 *code;
    u32 code_len;
    cb_blob source;
    /* type 16 */
    u16 nbits, nnums;
    /* types 18 / 19 */
    u8 f30;
    u32 f38;
    u16 wfx_tag, wfx_channels, wfx_align, wfx_bits;
    u32 wfx_rate, wfx_bps;
    cb_blob ref;
    /* type 8 (a scene picture) */
    u32 w, h, ver, bits, f58, f54, pf34;
    const u8 *shade;            /* 26 bytes or NULL */
    const u8 *pixels;           /* w * h, or NULL */
    u8 palette[768];
    u32 nchildren;
    cb_obj **children;
    /* run time (cb_vm) */
    int x0, y0;                 /* the position from the file */
    s64 ticks, count;           /* type 2 sequence state */
    s32 seq;
    u8 playing;                 /* overlay playing (+0x4C & 1) */
    struct cb_overlay *ov;
    struct cb_sound *snd, *ovsnd;   /* the sound object's state; an overlay's soundtrack */
    struct cb_file *owner;      /* the loaded file the object lives in */
    const char *video_file;     /* op 1E sub 0 replaces an overlay's video */
    s64 scale;
    s32 clip[4];
    int hot_frame;              /* hot spots: the video frame that gave them */
    /* type 0E, the rope (ms210's fishing line; 0x40C860, cb_vm.c), in the rope's own coordinates: the length
     * (+0x2C), how much runs from the hand to the pulley (+0x30), what hangs below it (+0x38), the hand (+0x3C,
     * +0x40), the pulley (+0x44, top) and the magnet end (+0x4C, +0x50) */
    s32 rope_len, rope_cur, rope_slack, rope_hx, rope_hy, rope_ax, rope_tx, rope_ty;
    /* type 0D, the tank game (cb_tank.c), made on first use; freed with the file */
    struct cb_tank *tank;
};

typedef struct cb_gsf {
    cb_arena arena;
    u8 *file;                   /* the file's bytes (owned) */
    size_t size;
    u32 nobjs;
    cb_obj **objs;              /* top level, NULL = an end-of-list marker */
    char err[160];
} cb_gsf;

/* Parse a whole file (takes ownership of `file`, malloc'd).  0 = ok, else err is set. */
int cb_gsf_load(cb_gsf *g, u8 *file, size_t size);
void cb_gsf_free(cb_gsf *g);

cb_obj *cb_gsf_scene(const cb_gsf *g);          /* the first type 8 object */
cb_obj *cb_scene_find(const cb_obj *scene, u32 name);   /* last child with that name, as gb.exe's lists */
void cb_gsf_link(cb_gsf *g, cb_obj *scene);     /* apply the type 0B link tables (0x41E420) */

/* LZSS (0x402FE0).  Returns bytes made; *used = source bytes used. */
size_t cb_lzss(const u8 *src, size_t srclen, u8 *dst, size_t dstlen, size_t *used);

/* Sprite pixels into pix/mask (w*h each; mask 1 = opaque, 2 = shadow).  0 = ok. */
int cb_sprite(const u8 *data, u32 n, int w, int h, int shadow, u8 *pix, u8 *mask);

/* What the object shows now: 1 and *rect/*pic set, or 0. */
int cb_current_picture(const cb_obj *o, cb_rect *rect, cb_blob *pic);

#endif
