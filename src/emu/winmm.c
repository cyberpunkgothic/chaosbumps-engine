/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* winmm: sound out, timers, the joystick, and reading WAV files. */
#include "emu.h"

#include <SDL3/SDL.h>
#include <unistd.h>

/* --- sound out ---------------------------------------------------------------------------------------------------------------
 * The program's blocks go to SDL at once; a block is done when SDL has taken all of it, which the watcher below looks for
 * every 2 ms, as the hosts and the games poll the block's "done" flag or wait to be told. */

typedef struct {
    int open, paused, frame;
    u32 cb, inst, how;
    SDL_AudioStream *s;
    SDL_Mutex *m;
    i64 put, taken0;                                    /* bytes given to SDL since the last reset */
    struct { u32 h; i64 end; } q[256];
    int qn;
} out;
static out g_out[8];
#define HWO(n) (0x50001u + (u32)(n))
static out *out_of(u32 h) { u32 n = h - 0x50001; return n < 8 && g_out[n].open ? &g_out[n] : NULL; }

static void tell(thr *t, const out *o, u32 h, u32 msg, u32 p)    /* MM_WOM_OPEN 0x3BB, CLOSE 0x3BC, DONE 0x3BD */
{
    switch (o->how & 0x70000) {
    case 0x10000: { u32 f = api_find("user32", "PostMessageA"), v[4] = {o->cb, msg, h, p}; guest_call(&t->cpu, f, 4, v); break; }
    case 0x30000: { u32 v[5] = {h, msg, o->inst, p, 0}; guest_call(&t->cpu, o->cb, 5, v); break; }
    case 0x50000: { obj *e = handle_get(o->cb, H_EVENT); if (e) { e->set = 1; sync_bump(); } break; }
    }
}

static void watcher(thr *t, void *arg)
{
    (void)arg;
    for (;;) {
        SDL_DelayNS(2000000);
        for (int n = 0; n < 8; n++) {
            out *o = &g_out[n];
            if (!o->open || !o->qn) continue;
            u32 done[256];
            int k = 0;
            SDL_LockMutex(o->m);
            if (o->open && o->s) {
                i64 taken = o->put - SDL_GetAudioStreamQueued(o->s);
                while (k < o->qn && o->q[k].end <= taken) { done[k] = o->q[k].h; k++; }
                memmove(o->q, o->q + k, (size_t)(o->qn - k) * sizeof *o->q);
                o->qn -= k;
                for (int i = 0; i < k; i++) G32(done[i] + 16) = (G32(done[i] + 16) & ~0x10u) | 1;       /* not queued; done */
            }
            SDL_UnlockMutex(o->m);
            if (k && o->how & 0x70000) { gil_lock(); for (int i = 0; i < k; i++) tell(t, o, HWO(n), 0x3BD, done[i]); gil_unlock(); }
        }
    }
}

API(winmm, waveOutOpen, 6)
{
    const u16_u *f = GP(a[2]);
    u32 rate = G32(a[2] + 4);
    if (f[0] != 1 || f[1] < 1 || f[1] > 2 || (f[7] != 8 && f[7] != 16)) return 32;      /* WAVERR_BADFORMAT */
    if (a[5] & 1) return 0;                             /* only asking */
    int n = 0;
    while (n < 8 && g_out[n].open) n++;
    if (n == 8) return 4;
    out *o = &g_out[n];
    SDL_AudioSpec s = {f[7] == 8 ? SDL_AUDIO_U8 : SDL_AUDIO_S16LE, f[1], (int)rate};
    SDL_AudioStream *as = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &s, NULL, NULL);
    if (!as) { say("no sound: %s", SDL_GetError()); return 6; }
    if (!o->m) o->m = SDL_CreateMutex();
    o->s = as; o->put = 0; o->qn = 0; o->paused = 0; o->frame = f[1] * f[7] / 8;
    o->cb = a[3]; o->inst = a[4]; o->how = a[5];
    o->open = 1;
    SDL_ResumeAudioStreamDevice(as);
    static int watching;
    if (!watching) { watching = 1; thread_native(watcher, NULL); }
    put32(a[0], HWO(n));
    tell(g_me, o, HWO(n), 0x3BB, 0);
    return 0;
}
API(winmm, waveOutPrepareHeader, 3) { G32(a[1] + 16) |= 2; return 0; }
API(winmm, waveOutUnprepareHeader, 3) { if (G32(a[1] + 16) & 0x10) return 33; G32(a[1] + 16) &= ~2u; return 0; }
API(winmm, waveOutWrite, 3)
{
    out *o = out_of(a[0]);
    u32 *h = GP(a[1]);
    if (!o) return 5;
    if (!(h[4] & 2)) return 34;
    SDL_LockMutex(o->m);
    if (o->qn == 256) { SDL_UnlockMutex(o->m); return 1; }
    h[4] = (h[4] & ~1u) | 0x10;
    SDL_PutAudioStreamData(o->s, GP(h[0]), (int)h[1]);
    o->put += h[1];
    o->q[o->qn].h = a[1]; o->q[o->qn++].end = o->put;
    SDL_UnlockMutex(o->m);
    return 0;
}
static void let_go(u32 h, out *o)                       /* everything still waiting comes back at once */
{
    u32 done[256];
    SDL_LockMutex(o->m);
    SDL_ClearAudioStream(o->s);
    int k = o->qn;
    for (int i = 0; i < k; i++) { done[i] = o->q[i].h; G32(done[i] + 16) = (G32(done[i] + 16) & ~0x10u) | 1; }
    o->qn = 0; o->put = 0;
    SDL_UnlockMutex(o->m);
    for (int i = 0; i < k; i++) tell(g_me, o, h, 0x3BD, done[i]);
}
API(winmm, waveOutReset, 1) { out *o = out_of(a[0]); if (!o) return 5; let_go(a[0], o); if (o->paused) { o->paused = 0; SDL_ResumeAudioStreamDevice(o->s); } return 0; }
API(winmm, waveOutClose, 1)
{
    out *o = out_of(a[0]);
    if (!o) return 5;
    if (o->qn) return 33;
    SDL_LockMutex(o->m);
    SDL_DestroyAudioStream(o->s);
    o->s = NULL;
    SDL_UnlockMutex(o->m);
    tell(g_me, o, a[0], 0x3BC, 0);
    o->open = 0;
    return 0;
}
API(winmm, waveOutPause, 1) { out *o = out_of(a[0]); if (!o) return 5; o->paused = 1; SDL_PauseAudioStreamDevice(o->s); return 0; }
API(winmm, waveOutRestart, 1) { out *o = out_of(a[0]); if (!o) return 5; o->paused = 0; SDL_ResumeAudioStreamDevice(o->s); return 0; }
API(winmm, waveOutSetVolume, 2) { out *o = out_of(a[0]); if (o) SDL_SetAudioStreamGain(o->s, (float)((a[1] & 0xFFFF) + (a[1] >> 16)) / 131070.0f); return 0; }
API(winmm, waveOutGetPosition, 3)                       /* in samples or bytes; anything else is given as bytes */
{
    out *o = out_of(a[0]);
    if (!o) return 5;
    u32 *t = GP(a[1]);
    i64 b = o->put - SDL_GetAudioStreamQueued(o->s);
    if (t[0] == 2) t[1] = (u32)(b / o->frame); else { t[0] = 4; t[1] = (u32)b; }
    return 0;
}

/* --- timers that call the program ------------------------------------------------------------------------------------------------ */

typedef struct { int on; u32 ms, fn, user, how, id; } ticker;
static ticker g_tick[8];
static void tick(thr *t, void *arg)
{
    ticker *k = arg;
    i64 due = now_ns();
    do {
        due += (i64)k->ms * 1000000;
        i64 left = due - now_ns();
        if (left > 0) SDL_DelayNS((u64)left);
        if (!k->on) break;
        gil_lock();
        if (k->on) {
            if (k->how & 0x30) { obj *e = handle_get(k->fn, H_EVENT); if (e) { e->set = 1; sync_bump(); } }
            else { u32 v[5] = {k->id, 0, k->user, 0, 0}; guest_call(&t->cpu, k->fn, 5, v); }
        }
        gil_unlock();
    } while (k->how & 1 && k->on);
    k->id = 0; k->on = 0;
}
API(winmm, timeSetEvent, 5)
{
    for (u32 n = 0; n < 8; n++)
        if (!g_tick[n].id) {
            g_tick[n] = (ticker){1, a[0] ? a[0] : 1, a[2], a[3], a[4], n + 1};
            thread_native(tick, &g_tick[n]);
            return n + 1;
        }
    return 0;
}
API(winmm, timeKillEvent, 1) { if (a[0] < 1 || a[0] > 8 || !g_tick[a[0] - 1].on) return 97; g_tick[a[0] - 1].on = 0; return 0; }

/* --- the joystick: the first one or two --------------------------------------------------------------------------------------------- */

static SDL_Joystick *stick(u32 n)
{
    static SDL_Joystick *j[2];
    static i64 looked[2];
    if (n > 1) return NULL;
    if (j[n] && !SDL_JoystickConnected(j[n])) { SDL_CloseJoystick(j[n]); j[n] = NULL; }
    if (!j[n] && (!looked[n] || now_ns() - looked[n] > 2000000000)) {
        int k = 0;
        looked[n] = now_ns();
        SDL_JoystickID *id = SDL_GetJoysticks(&k);
        if (id && (int)n < k) j[n] = SDL_OpenJoystick(id[n]);
        SDL_free(id);
    }
    return j[n];
}
static u32 axis(SDL_Joystick *j, int k) { return (u32)(SDL_GetJoystickAxis(j, k) + 32768); }
API(winmm, joyGetNumDevs, 0) { return 2; }
API(winmm, joyGetDevCapsA, 3)
{
    SDL_Joystick *j = stick(a[0]);
    if (!j) return 167;
    u32 b[101] = {0};
    b[0] = SDL_GetJoystickVendor(j) | (u32)SDL_GetJoystickProduct(j) << 16;
    SDL_strlcpy((char *)(b + 1), SDL_GetJoystickName(j) ? SDL_GetJoystickName(j) : "Joystick", 32);
    b[10] = b[12] = b[14] = 65535; b[15] = (u32)SDL_GetNumJoystickButtons(j); b[16] = 10; b[17] = 1000; b[27] = (u32)SDL_GetNumJoystickAxes(j);
    memcpy(GP(a[1]), b, a[2] < sizeof b ? a[2] : sizeof b);
    return 0;
}
API(winmm, joyGetPos, 2)
{
    SDL_Joystick *j = stick(a[0]);
    if (!j) return 167;
    u32 *p = GP(a[1]);
    p[0] = axis(j, 0); p[1] = axis(j, 1); p[2] = SDL_GetNumJoystickAxes(j) > 2 ? axis(j, 2) : 32768; p[3] = 0;
    for (int k = 0; k < 4; k++) if (SDL_GetJoystickButton(j, k)) p[3] |= 1u << k;
    return 0;
}

/* --- WAV files (Mutant's music), by the mmio functions ----------------------------------------------------------------------------------
 * The program may read through its own copy of the buffer's pointers (mmioGetInfo, mmioAdvance), so a handle is a buffer
 * in its memory, filled from the file piece by piece.  MMIOINFO: +20 size, +24 buffer, +28 next, +32 read end, +40 its
 * place in the file, +44 the file's place. */

typedef struct { int fd; u32 size, buf, next, end, at; } mm;       /* at: where in the file `buf` was filled from */
static mm g_mm[16];
#define MMBUF 8192u
static mm *mm_of(u32 h) { u32 n = h - 0x60001; return n < 16 && g_mm[n].buf ? &g_mm[n] : NULL; }
static u32 mm_tell(const mm *f) { return f->at + (f->next - f->buf); }
static void mm_fill(mm *f, u32 at) { ssize_t k = pread(f->fd, GP(f->buf), MMBUF, at); f->at = at; f->next = f->buf; f->end = f->buf + (k > 0 ? (u32)k : 0); }
static u32 mm_read(mm *f, u32 to, u32 n)
{
    u32 got = 0;
    while (got < n) {
        if (f->next >= f->end) { mm_fill(f, mm_tell(f)); if (f->end == f->buf) break; }
        u32 k = f->end - f->next < n - got ? f->end - f->next : n - got;
        memcpy(GP(to + got), GP(f->next), k);
        f->next += k; got += k;
    }
    return got;
}
static u32 mm_seek(mm *f, u32 at) { if (at >= f->at && at <= f->at + (f->end - f->buf)) f->next = f->buf + (at - f->at); else { f->at = at; f->next = f->end = f->buf; } return at; }

API(winmm, mmioOpenA, 3)
{
    char p[4096];
    if (!a[0] || a[2] & 3) return 0;                    /* reading from files only */
    to_host(GP(a[0]), p, sizeof p);
    u32 n = 0;
    while (n < 16 && g_mm[n].buf) n++;
    if (n == 16) return 0;
    obj *o;
    u32 v[7] = {a[0], 0x80000000, 0, 0, 3, 0, 0}, h = api_find("kernel32", "CreateFileA");
    int pop;
    h = api_call(c, (h - API_BASE) >> 4, v, &pop);
    if (h == 0xFFFFFFFF || !(o = handle_get(h, H_FILE))) { if (a[1]) G32(a[1] + 12) = 257; return 0; }
    mm *f = &g_mm[n];
    f->fd = o->fd; f->size = h;                         /* (its handle, for closing) */
    f->buf = f->next = f->end = heap_alloc(MMBUF, 1);
    f->at = 0;
    return 0x60001 + n;
}
API(winmm, mmioClose, 2)
{
    mm *f = mm_of(a[0]);
    if (!f) return 5;
    u32 handle_close(u32 h);
    handle_close(f->size);
    heap_free(f->buf);
    f->buf = 0;
    return 0;
}
API(winmm, mmioRead, 3) { mm *f = mm_of(a[0]); return f ? mm_read(f, a[1], a[2]) : 0xFFFFFFFF; }
API(winmm, mmioSeek, 3)
{
    mm *f = mm_of(a[0]);
    if (!f) return 0xFFFFFFFF;
    return mm_seek(f, a[2] == 0 ? a[1] : a[2] == 1 ? mm_tell(f) + a[1] : (u32)lseek(f->fd, 0, SEEK_END) + a[1]);
}
API(winmm, mmioDescend, 4)                              /* MMCKINFO: id, size, type, data place, flags */
{
    mm *f = mm_of(a[0]);
    u32 *k = GP(a[1]), want = k[0], type = k[2], t = heap_alloc(16, 1), end = a[2] ? G32(a[2] + 12) + G32(a[2] + 4) : 0xFFFFFFFF, r = 265;
    while (f) {
        u32 at = mm_tell(f);
        if (at >= end || mm_read(f, t, 8) != 8) break;
        k[0] = G32(t); k[1] = G32(t + 4); k[2] = 0; k[3] = at + 8; k[4] = 0;
        int list = k[0] == 0x46464952 || k[0] == 0x5453494C;        /* RIFF, LIST */
        if (list) { if (mm_read(f, t, 4) != 4) break; k[2] = G32(t); }
        u32 how = a[3] & 0x70;                          /* 10h: this chunk; 20h: this RIFF; 40h: this LIST; 0: whichever */
        if (!how || (how == 0x10 && k[0] == want) || (how == 0x20 && k[0] == 0x46464952 && k[2] == type) || (how == 0x40 && k[0] == 0x5453494C && k[2] == type)) { r = 0; break; }
        mm_seek(f, at + 8 + ((k[1] + 1) & ~1u));
    }
    heap_free(t);
    return r;
}
API(winmm, mmioAscend, 3) { mm *f = mm_of(a[0]); u32 *k = GP(a[1]); if (!f) return 5; mm_seek(f, k[3] + ((k[1] + 1) & ~1u)); return 0; }
API(winmm, mmioGetInfo, 3)
{
    mm *f = mm_of(a[0]);
    if (!f) return 5;
    u32 *i = GP(a[1]);
    memset(i, 0, 72);
    i[5] = MMBUF; i[6] = f->buf; i[7] = f->next; i[8] = f->end; i[9] = f->buf; i[10] = f->at; i[11] = f->at + (f->end - f->buf); i[17] = a[0];
    return 0;
}
API(winmm, mmioSetInfo, 3) { mm *f = mm_of(a[0]); if (!f) return 5; f->next = G32(a[1] + 28); return 0; }
API(winmm, mmioAdvance, 3)
{
    mm *f = mm_of(a[0]);
    if (!f) return 5;
    if (a[1]) f->next = G32(a[1] + 28);
    mm_fill(f, mm_tell(f));
    if (a[1]) { u32 *i = GP(a[1]); i[7] = f->next; i[8] = f->end; i[10] = f->at; i[11] = f->at + (f->end - f->buf); }
    return 0;
}
