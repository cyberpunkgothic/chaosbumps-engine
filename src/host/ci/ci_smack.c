/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* Our smackw32.dll for the Chaos Island host (doc/chaosisland.md): the 12 functions CIsland.exe imports, on
 * FFmpeg's Smacker decoder (src/core/ffmpeg/cb_smk.c).
 *
 * What the game does with them (gb.exe-style reading with Ghidra, CIsland.exe 0x44B5C0-0x44BD40): it opens
 * the video through a file handle inside its archive (flags 0xFF040 = all audio tracks, file handle, need
 * volume), centres it with Width / Height, and loops: PeekMessage, else if !SmackWait: (NewPalette? take
 * Smack->Palette into its own palette, SmackColorRemap to the same) SmackToBuffer(its locked buffer),
 * SmackDoFrame, copy each SmackToBufferRect rectangle on, and SmackNextFrame until FrameNum == Frames - 1.
 *
 * So, as RAD's library does, a frame is decoded when it becomes current (SmackOpen, SmackNextFrame,
 * SmackGoto), its palette is in Smack->Palette with NewPalette set before SmackDoFrame, and SmackDoFrame
 * writes it into the buffer.  Interlaced videos (header flag 2: the cinematics, 640 x 240 / 172) report
 * twice their stored height and fill every other line, leaving the rest as the buffer had it (the
 * original's look; ours: both lines unless that look is chosen with F9); doubled ones (flag 4) fill both.  The sound goes to a ci_stream as each frame is decoded (Smacker files carry
 * their sound ahead of the pictures), so it plays from the start of the video. */
#include "ci.h"
#include "../../core/ffmpeg/cb_smk.h"
#ifdef CB_SOLDIERS
#include "../ss/ss_video.h"
#define SS_DIRECT16 0x80000000u
#endif

#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* RAD's struct, as smack.h lays it out (the game reads +4, +8, +0xC, +0x68, +0x6C, +0x374, +0x380-0x38C) */
typedef struct Smack {
    DWORD Version, Width, Height, Frames, MSPerFrame, SmackerType;
    DWORD LargestInTrack[7], tablesize, codesize, absize, detailsize, typesize;
    DWORD TrackType[7];
    DWORD extra, NewPalette;
    BYTE Palette[772];
    DWORD PalType, FrameNum, FrameSize, SndSize;
    LONG LastRectx, LastRecty, LastRectw, LastRecth;
    DWORD OpenFlags, LeftOfs, TopOfs, LargestFrameSize, Highest1SecRate, Highest1SecFrame, ReadError, addr32;
} Smack;

typedef struct smk {
    Smack s;                    /* first: the game's pointer is ours */
    cb_smk *v;
    BYTE *file;
    int yscale;                 /* 1, or 2 for interlaced / doubled */
    BYTE *buf;                  /* SmackToBuffer */
    DWORD left, top, pitch, bh, bflags;
    int rect_pending;
    DWORD t0;                   /* when frame 0 was due */
    int sound_on;
    int filled_both;            /* the last frame filled the in-between lines too (line doubling) */
    int remap_on;               /* SmackColorRemap: the frame's colours go through remap[] */
    BYTE remap[256];
    ci_stream *snd;             /* track 0's sound (the only one the videos have) */
    float vol;
} smk;

#define SMACKFILEHANDLE 0x1000
int ci_smack_old_layout;

/* --- the interlaced cinematics' look: line doubling (default) or the original's black lines -------------- */

static volatile LONG g_orig_lines;               /* 1 = every other line left as the buffer had it (black) */

void ci_video_settings_load(void)
{
    g_orig_lines = ci_setting_get("interlaced", 0) != 0;
    lg("settings: cinematics %s (F9 switches)", g_orig_lines ? "interlaced as the original" : "line-doubled");
}

void ci_video_toggle_lines(void)
{
    g_orig_lines = !g_orig_lines;
    ci_setting_set("interlaced", (int)g_orig_lines);
    lg("F9: cinematics now %s", g_orig_lines ? "interlaced as the original" : "line-doubled");
}

static void take_palette(smk *m)
{
    const uint32_t *p = cb_smk_palette(m->v);
    for (int i = 0; i < 256; i++) {
        m->s.Palette[i * 3 + 0] = (BYTE)(p[i] >> 16);
        m->s.Palette[i * 3 + 1] = (BYTE)(p[i] >> 8);
        m->s.Palette[i * 3 + 2] = (BYTE)p[i];
    }
}

/* decode the next frame and make it current; Smacker frames carry their own palette changes */
static void advance(smk *m)
{
    uint32_t i = m->v->cur;
    int newpal = i < m->v->frames && ((m->v->frm_flags[i] & 1) || i == 0);
    if (cb_smk_next(m->v) < 0) lg("smack: frame %u didn't decode", (unsigned)i);
    if (m->snd && m->v->audio[0]) ci_stream_push(m->snd, m->v->audio[0], m->v->audio_samples[0]);
    m->s.NewPalette = (DWORD)newpal;
    if (newpal) take_palette(m);
}

static BYTE *read_all(HANDLE h, DWORD *out)
{
    BYTE head[104];
    DWORD got;
    LONG hi = 0;
    DWORD start = SetFilePointer(h, 0, &hi, FILE_CURRENT);
    if (!ReadFile(h, head, sizeof head, &got, NULL) || got != sizeof head) return NULL;
    DWORD frames = head[12] | head[13] << 8 | head[14] << 16 | (DWORD)head[15] << 24;
    DWORD flags = head[20] | head[21] << 8 | head[22] << 16 | (DWORD)head[23] << 24;
    DWORD tree = head[52] | head[53] << 8 | head[54] << 16 | (DWORD)head[55] << 24;
    if (flags & 1) frames++;
    if (frames > 0xFFFFFF || tree > 0x4000000) return NULL;
    DWORD *sizes = malloc(frames * 4 + 4);
    if (!sizes || !ReadFile(h, sizes, frames * 4, &got, NULL) || got != frames * 4) { free(sizes); return NULL; }
    unsigned long long total = 104 + (unsigned long long)frames * 5 + tree;
    for (DWORD i = 0; i < frames; i++) total += sizes[i] & ~3u;
    free(sizes);
    if (total > 0x20000000) return NULL;
    BYTE *d = malloc((size_t)total);
    SetFilePointer(h, (LONG)start, &hi, FILE_BEGIN);
    if (!d || !ReadFile(h, d, (DWORD)total, &got, NULL) || got != total) { free(d); return NULL; }
    *out = (DWORD)total;
    return d;
}

void *WINAPI ci_SmackOpen(const char *name, DWORD flags, DWORD extra)
{
    BYTE *d = NULL;
    DWORD n = 0;
    static int swapped;
    char swap[MAX_PATH];
    if (!swapped && GetEnvironmentVariableA("CI_SMKFILE", swap, sizeof swap)) {   /* tests: play this file in place of the first video */
        swapped = 1;
        HANDLE h = CreateFileA(swap, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) { d = read_all(h, &n); CloseHandle(h); lg("SmackOpen: CI_SMKFILE %s in its place", swap); }
    }
    if (d) {
    } else if (flags & SMACKFILEHANDLE) {
        d = read_all((HANDLE)name, &n);
    } else {
        HANDLE h = CreateFileA(name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) { d = read_all(h, &n); CloseHandle(h); }
    }
    cb_smk *v = d ? cb_smk_open(d, n) : NULL;
    if (!v) {
        lg("SmackOpen(%s, %#lx, %#lx): can't read it", (flags & SMACKFILEHANDLE) ? "a file handle" : name,
           (unsigned long)flags, (unsigned long)extra);
        free(d);
        return NULL;
    }
    smk *m = calloc(1, sizeof *m);
    if (!m) { cb_smk_close(v); free(d); return NULL; }
    m->v = v; m->file = d;
    m->yscale = (v->flags & (CB_SMK_Y_INTERLACE | CB_SMK_Y_DOUBLE)) ? 2 : 1;
    m->s.Version = v->tag;
    m->s.Width = v->width;
    m->s.Height = v->height * (DWORD)m->yscale;
    m->s.Frames = v->frames;
    m->s.MSPerFrame = (DWORD)(v->ms_per_frame + 0.5);
    m->s.SmackerType = v->flags;
    for (int i = 0; i < 7; i++) {
        m->s.LargestInTrack[i] = v->track[i].largest;
        m->s.TrackType[i] = v->track[i].rate ? (v->track[i].rate | (v->track[i].packed ? 0x80000000u : 0) |
                            (v->track[i].bits == 16 ? 0x20000000u : 0) | (v->track[i].channels == 2 ? 0x10000000u : 0)) : 0;
    }
    m->s.OpenFlags = flags;
    m->sound_on = 1;
    m->vol = 1.0f;
    if (v->track[0].rate) m->snd = ci_stream_new((int)v->track[0].rate, v->track[0].channels, v->track[0].bits);
    advance(m);
    m->t0 = timeGetTime();                      /* 1 ms steps (GetTickCount moves in 15.6 ms ones) */
    lg("SmackOpen: %lu x %lu (stored %lu high%s), %lu frames, %lu ms a frame", (unsigned long)m->s.Width,
       (unsigned long)m->s.Height, (unsigned long)v->height, m->yscale == 2 ? ", interlaced" : "",
       (unsigned long)m->s.Frames, (unsigned long)m->s.MSPerFrame);
    return m;
}

void WINAPI ci_SmackClose(void *p)
{
    smk *m = p;
    if (!m) return;
    ci_stream_free(m->snd);
    cb_smk_close(m->v);
    free(m->file);
    free(m);
}

DWORD WINAPI ci_SmackSoundUseDirectSound(void *ds) { UNUSED(ds); return 1; }

/* RAD: volume 32768 = as recorded (up to 65536 = twice); pan 32768 = centre (one track, mono: ignored) */
void WINAPI ci_SmackVolumePan(void *p, DWORD tracks, DWORD vol, DWORD pan)
{
    UNUSED(tracks); UNUSED(pan);
    smk *m = p;
    m->vol = vol / 32768.0f;
    ci_stream_volume(m->snd, m->vol, m->sound_on);
}

/* nonzero while it isn't time for the current frame yet */
DWORD WINAPI ci_SmackWait(void *p)
{
    smk *m = p;
    double due = m->t0 + m->s.FrameNum * m->v->ms_per_frame;
    if ((double)timeGetTime() >= due) return 0;
    Sleep(1);                                   /* ours: the game polls in a tight loop */
    return 1;
}

/* The game calls this on every palette change, with its own palette built from the video's (PALETTEENTRY
 * r, g, b, flags).  Its copy loop (0x44B5D0) fills only entries 0-254, so entry 255 is whatever the stack held:
 * on screen, every pure white pixel of a video (the shipwreck's beach and lightning) took that leftover colour.
 * RAD's library maps each of the video's colours to the nearest colour of the palette given, which moves
 * those pixels to the nearest proper white; we do the same (an exact match keeps its own number). */
void WINAPI ci_SmackColorRemap(void *p, const void *pal, DWORD n, DWORD type)
{
    /* type 4: PALETTEENTRY (4 bytes; Chaos Island); 0: RGB triples as in Smack->Palette (Attack of the Mutant
       passes the video's own palette) */
    smk *m = p;
    const BYTE *e = pal;
    int st = type == 4 ? 4 : 3;
    if (!m || !e || !n) return;
    if (n > 256) n = 256;
    int moved = 0;
    for (int i = 0; i < 256; i++) {
        int r = m->s.Palette[i * 3], g = m->s.Palette[i * 3 + 1], b = m->s.Palette[i * 3 + 2];
        int best = 0, bd = 1 << 30;
        if ((DWORD)i < n && e[i * st] == r && e[i * st + 1] == g && e[i * st + 2] == b) best = i, bd = 0;
        for (DWORD j = 0; bd && j < n; j++) {
            int dr = e[j * st] - r, dg = e[j * st + 1] - g, db = e[j * st + 2] - b, d = dr * dr + dg * dg + db * db;
            if (d < bd) { bd = d; best = (int)j; }
        }
        m->remap[i] = (BYTE)best;
        moved += best != i;
    }
    m->remap_on = moved != 0;
    if (moved) { static int said; if (!said) { said = 1; lg("SmackColorRemap: %d colour%s moved (first seen)", moved, moved == 1 ? "" : "s"); } }
}

DWORD WINAPI ci_SmackSoundOnOff(void *p, DWORD on)
{
    smk *m = p;
    m->sound_on = (int)on;
    ci_stream_volume(m->snd, m->vol, m->sound_on);
    return 1;
}

DWORD WINAPI ci_SmackGoto(void *p, DWORD frame)
{
    smk *m = p;
    cb_smk_rewind(m->v);
    ci_stream_clear(m->snd);
    if (frame >= m->s.Frames) frame = m->s.Frames ? m->s.Frames - 1 : 0;
    BYTE pal[772];
    int newpal = 0;
    for (DWORD i = 0; i <= frame; i++) {
        advance(m);
        if (m->s.NewPalette) { newpal = 1; memcpy(pal, m->s.Palette, sizeof pal); }
    }
    if (newpal) { memcpy(m->s.Palette, pal, sizeof pal); m->s.NewPalette = 1; }
    m->s.FrameNum = frame;
    m->t0 = timeGetTime() - (DWORD)(frame * m->v->ms_per_frame);
    return 0;
}

void WINAPI ci_SmackToBuffer(void *p, DWORD left, DWORD top, DWORD pitch, DWORD h, void *buf, DWORD flags)
{
    smk *m = p;
    m->left = left; m->top = top; m->pitch = pitch; m->bh = h; m->buf = buf; m->bflags = flags;
}

DWORD WINAPI ci_SmackDoFrame(void *p)
{
    smk *m = p;
    int stride;
    const BYTE *px = cb_smk_pixels(m->v, &stride);
    if (!m->buf || !px) return 0;
    DWORD pixel_bytes = 1;
#ifdef CB_SOLDIERS
    /* The rotating unit cards (0x40D0E7) draw straight into a locked 16-bit
     * surface. Cutscenes still pass an indexed SmackBuffer. Pitch is bytes. */
    WORD colours[256];
    if (m->bflags & SS_DIRECT16) {
        pixel_bytes = sizeof(WORD);
        ss_palette565(colours, m->s.Palette);
    }
#endif
    DWORD row = m->pitch / pixel_bytes;
    if (m->left >= row) return 0;
    DWORD w = min(m->v->width, row - m->left);
    BYTE *base = m->buf + (size_t)m->left * pixel_bytes;
    /* doubled videos fill both lines; interlaced ones too unless the original's black lines are wanted */
    int dbl = (m->v->flags & CB_SMK_Y_DOUBLE) || ((m->v->flags & CB_SMK_Y_INTERLACE) && !g_orig_lines);
    if (!dbl && m->filled_both)                 /* switched to the original look: black in-between lines again */
        for (DWORD y = 0; y < m->v->height; y++) {
            DWORD dy = m->top + y * 2 + 1;
            if (dy >= m->bh) break;
            memset(base + (size_t)dy * m->pitch, 0, w * pixel_bytes);
        }
    m->filled_both = dbl;
    for (DWORD y = 0; y < m->v->height; y++) {
        DWORD dy = m->top + y * (DWORD)m->yscale;
        for (int k = 0; k < (dbl ? 2 : 1); k++, dy++) {
            if (dy >= m->bh) break;
            BYTE *o = base + (size_t)dy * m->pitch;
            const BYTE *in = px + (size_t)y * stride;
#ifdef CB_SOLDIERS
            if (pixel_bytes == sizeof(WORD)) {
                for (DWORD x = 0; x < w; x++) ((WORD *)o)[x] = colours[in[x]];
                continue;
            }
#endif
            if (m->remap_on) for (DWORD x = 0; x < w; x++) o[x] = m->remap[in[x]];
            else memcpy(o, in, w);
        }
    }
    /* CI_SMKTIME=1 (tests): every 75 frames, how late frames were shown and how much sound is queued */
    static int timing = -1, late_max, late_n, shown;
    if (timing < 0) timing = getenv("CI_SMKTIME") != NULL;
    if (timing) {
        int late = (int)((double)timeGetTime() - (m->t0 + m->s.FrameNum * m->v->ms_per_frame));
        if (late > late_max) late_max = late;
        if (late > 50) late_n++;
        if (++shown % 75 == 0) {
            lg("smack timing: frame %lu, late now %d ms, worst %d ms, %d frames over 50 ms; sound queued %d ms",
               (unsigned long)m->s.FrameNum, late, late_max, late_n, ci_stream_queued_ms(m->snd));
            late_max = 0; late_n = 0;
        }
    }
    m->rect_pending = 1;
    m->s.LastRectx = (LONG)m->left; m->s.LastRecty = (LONG)m->top;
    m->s.LastRectw = (LONG)m->s.Width; m->s.LastRecth = (LONG)m->s.Height;
    if (m->s.LastRecty + m->s.LastRecth > (LONG)m->bh) m->s.LastRecth = (LONG)m->bh - m->s.LastRecty;
    if (ci_smack_old_layout) {                  /* the 1996 struct: no FrameSize / SndSize, LastRect at +0x378 */
        m->s.FrameSize = (DWORD)m->s.LastRectx; m->s.SndSize = (DWORD)m->s.LastRecty;
        m->s.LastRectx = m->s.LastRectw; m->s.LastRecty = m->s.LastRecth;
    }
    m->s.NewPalette = 0;
    return 0;
}

/* the changed rectangles since SmackDoFrame, one per call: we give the whole frame once */
DWORD WINAPI ci_SmackToBufferRect(void *p, DWORD flags)
{
    UNUSED(flags);
    smk *m = p;
    if (!m->rect_pending) return 0;
    m->rect_pending = 0;
    return 1;
}

void WINAPI ci_SmackNextFrame(void *p)
{
    smk *m = p;
#ifdef CB_SOLDIERS
    /* The extra ring frame represents frame zero. Rewind at its due time,
     * without displaying it twice or leaving SmackWait permanently ready. */
    if ((m->bflags & SS_DIRECT16) && (m->v->flags & CB_SMK_RING) &&
        m->s.FrameNum + 2 >= m->s.Frames) {
        ci_SmackGoto(p, 0);
        m->t0 += m->s.MSPerFrame;
        return;
    }
#endif
    if (m->s.FrameNum + 1 >= m->s.Frames) return;
    m->s.FrameNum++;
    advance(m);
}
