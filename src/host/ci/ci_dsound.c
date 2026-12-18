/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* Our DirectSound for the Chaos Island host (doc/chaosisland.md): IDirectSound and its buffers, mixed in
 * software into 44100 Hz 16-bit stereo and played with waveOut.  A mixer thread keeps 8 blocks of 10 ms
 * queued; each buffer that plays is resampled (linear) from its own rate, set to its volume and pan (both in
 * hundredths of a decibel, as DirectSound) and added in, clipping like DirectSound's own mixer.
 *
 * The play cursor a buffer reports is how far the mixer has read it (up to 80 ms before it is heard), so a
 * game refilling behind the play cursor never overwrites what is still to be mixed; the write cursor is
 * 10 ms after it.  ci_stream_* are queues of samples the host pushes (the Smacker videos' soundtracks).
 * Methods are in dsound.h slot order (DirectX 5); the ones not needed yet log "unimplemented". */
#include "ci.h"

#include <mmsystem.h>
#include <dsound.h>
#include <intrin.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* CI_DSTRACE=MS (environment): log the first 600 buffer calls from MS on (tests) */
static int dst(void)
{
    static LONG n; static DWORD from = 0xFFFFFFFF;
    if (from == 0xFFFFFFFF) { char e[16]; from = GetEnvironmentVariableA("CI_DSTRACE", e, sizeof e) ? strtoul(e, NULL, 10) : 0xFFFFFFFE; }
    return ci_ms() >= from && InterlockedIncrement(&n) <= 600;
}

#define FIRST(name) do { static int f_; if (!f_ || g_trace) { f_ = 1; lg("dsound %s", name); } } while (0)
#define OUT_RATE 44100
#define BLOCK 441                       /* frames per waveOut block: 10 ms */
#define NBLOCKS 8

typedef struct shared { LONG ref; BYTE *data; DWORD size; } shared;
typedef struct dsbuf {
    void **vt;
    LONG ref;
    int primary;
    WAVEFORMATEX fmt;
    shared *sh;
    DWORD flags;
    double pos;                         /* in frames */
    DWORD freq;                         /* 0 = the format's */
    LONG vol, pan;
    int playing, looping;
    struct dsbuf *next;
} dsbuf;

typedef struct ds { void **vt; LONG ref; } ds;

struct ci_stream {
    int rate, ch, bits;
    short *q;                           /* ring of mono or stereo 16-bit frames */
    int cap, rd, n;                     /* in frames */
    double frac;
    float vol;
    int on;
    struct ci_stream *next;
};

static CRITICAL_SECTION g_cs;
static dsbuf *g_bufs;
static ci_stream *g_streams;
static ds g_ds;
static int g_up;
static HWAVEOUT g_wo;
static int g_mute;
static HANDLE g_wav;
static DWORD g_wav_bytes;
static HWND g_coop;                     /* SetCooperativeLevel's window: its focus decides who is heard */

/* Focus: while the cooperative window (or one it owns) isn't the foreground window, buffers made without
   DSBCAPS_GLOBALFOCUS or DSBCAPS_STICKYFOCUS are silent.  DirectSound lets them go on playing unheard; we pause
   them instead (ours).  The game streams Ian's Notes and the like through a 2 s looping buffer that it tops up
   every 250 ms at its own write position, and it stops topping up while it hasn't got focus.  Played on (the
   first fix), the play position ran ahead of the writes, so after focus came back up to 2 s of old sound was
   heard again; paused, it carries on where it stopped.  The videos' soundtracks run on unheard (they follow
   the video's clock). */
volatile LONG g_test_unfocused;

static int has_focus(void)
{
    if (g_test_unfocused) return 0;
    if (!g_coop || g_scripted) return 1;
    HWND f = GetForegroundWindow();
    return f && (f == g_coop || GetAncestor(f, GA_ROOTOWNER) == g_coop);
}

/* --mute: mix but send silence; --wav FILE: also write the mix to FILE (tests) */
void ci_audio_options(int mute, const char *wav)
{
    g_mute = mute;
    if (wav) {
        char full[MAX_PATH];
        GetFullPathNameA(wav, sizeof full, full, NULL);     /* the game changes folder */
        g_wav = CreateFileA(full, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
        if (g_wav == INVALID_HANDLE_VALUE) { g_wav = NULL; lg("dsound: can't write %s", full); }
        else { BYTE head[44] = {0}; DWORD n; WriteFile(g_wav, head, 44, &n, NULL); }
    }
}

/* the WAV header, rewritten with the length so far (so a killed run still leaves a playable file) */
static void wav_header(void)
{
    BYTE h[44];
    DWORD n, v;
    memcpy(h, "RIFF", 4); v = 36 + g_wav_bytes; memcpy(h + 4, &v, 4); memcpy(h + 8, "WAVEfmt ", 8);
    v = 16; memcpy(h + 16, &v, 4);
    WAVEFORMATEX f = {WAVE_FORMAT_PCM, 2, OUT_RATE, OUT_RATE * 4, 4, 16, 0};
    memcpy(h + 20, &f, 16);
    memcpy(h + 36, "data", 4); memcpy(h + 40, &g_wav_bytes, 4);
    LONG hi = 0;
    DWORD at = SetFilePointer(g_wav, 0, &hi, FILE_CURRENT);
    SetFilePointer(g_wav, 0, &hi, FILE_BEGIN);
    WriteFile(g_wav, h, 44, &n, NULL);
    SetFilePointer(g_wav, (LONG)at, &hi, FILE_BEGIN);
}

/* --- mixing ---------------------------------------------------------------------------------------------- */

static float db(LONG hundredths) { return hundredths >= 0 ? 1.0f : hundredths <= -10000 ? 0.0f : powf(10.0f, hundredths / 2000.0f); }

static void sample_at(const dsbuf *b, DWORD frame, float *l, float *r)
{
    const BYTE *p = b->sh->data + (size_t)frame * b->fmt.nBlockAlign;
    if (b->fmt.wBitsPerSample == 16) {
        *l = ((const short *)p)[0] / 32768.0f;
        *r = b->fmt.nChannels == 2 ? ((const short *)p)[1] / 32768.0f : *l;
    } else {
        *l = (p[0] - 128) / 128.0f;
        *r = b->fmt.nChannels == 2 ? (p[1] - 128) / 128.0f : *l;
    }
}

static void mix_buf(dsbuf *b, float *out, int n)
{
    DWORD frames = b->fmt.nBlockAlign ? b->sh->size / b->fmt.nBlockAlign : 0;
    if (!frames) { b->playing = 0; return; }
    double step = (double)(b->freq ? b->freq : b->fmt.nSamplesPerSec) / OUT_RATE;
    float g = db(b->vol), gl = g * (b->pan > 0 ? db(-b->pan) : 1.0f), gr = g * (b->pan < 0 ? db(b->pan) : 1.0f);
    for (int i = 0; i < n; i++) {
        DWORD f0 = (DWORD)b->pos, f1 = f0 + 1;
        if (f1 >= frames) f1 = b->looping ? 0 : f0;
        float t = (float)(b->pos - f0), l0, r0, l1, r1;
        sample_at(b, f0, &l0, &r0);
        sample_at(b, f1, &l1, &r1);
        out[2 * i] += (l0 + (l1 - l0) * t) * gl;
        out[2 * i + 1] += (r0 + (r1 - r0) * t) * gr;
        b->pos += step;
        if (b->pos >= frames) {
            if (b->looping) b->pos -= frames * floor(b->pos / frames);
            else { b->playing = 0; b->pos = 0; return; }
        }
    }
}

static void mix_stream(ci_stream *s, float *out, int n)
{
    double step = (double)s->rate / OUT_RATE;
    for (int i = 0; i < n && s->n > 0; i++) {
        const short *f = s->q + (size_t)s->rd * s->ch;
        float l = f[0] / 32768.0f, r = s->ch == 2 ? f[1] / 32768.0f : l;
        out[2 * i] += l * s->vol;
        out[2 * i + 1] += r * s->vol;
        s->frac += step;
        while (s->frac >= 1.0 && s->n > 0) { s->frac -= 1.0; s->rd = (s->rd + 1) % s->cap; s->n--; }
    }
}

static void mix(short *dst, int n)
{
    float acc[2 * BLOCK], unheard[2 * BLOCK];
    memset(acc, 0, sizeof acc);
    memset(unheard, 0, sizeof unheard);
    int focus = has_focus();
    EnterCriticalSection(&g_cs);
    for (dsbuf *b = g_bufs; b; b = b->next)
        if (b->playing && !b->primary)
            if (focus || (b->flags & (DSBCAPS_GLOBALFOCUS | DSBCAPS_STICKYFOCUS))) mix_buf(b, acc, n);
    for (ci_stream *s = g_streams; s; s = s->next)
        if (s->on) mix_stream(s, focus ? acc : unheard, n);
    LeaveCriticalSection(&g_cs);
    for (int i = 0; i < 2 * n; i++) {
        float v = acc[i] * 32768.0f;
        dst[i] = (short)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : v);
    }
    if (g_wav) {
        DWORD w;
        WriteFile(g_wav, dst, (DWORD)n * 4, &w, NULL);
        g_wav_bytes += w;
        if (g_wav_bytes % (OUT_RATE * 4) < (DWORD)n * 4) wav_header();      /* about once a second */
    }
    if (g_mute) memset(dst, 0, (size_t)n * 4);
}

static DWORD WINAPI mixer(void *arg)
{
    UNUSED(arg);
    static short pcm[NBLOCKS][2 * BLOCK];
    WAVEHDR h[NBLOCKS];
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    memset(h, 0, sizeof h);
    for (int i = 0; i < NBLOCKS; i++) {
        h[i].lpData = (LPSTR)pcm[i];
        h[i].dwBufferLength = sizeof pcm[i];
        mix(pcm[i], BLOCK);
        waveOutPrepareHeader(g_wo, &h[i], sizeof h[i]);
        waveOutWrite(g_wo, &h[i], sizeof h[i]);
    }
    for (;;) {
        for (int i = 0; i < NBLOCKS; i++)
            if (h[i].dwFlags & WHDR_DONE) {
                mix(pcm[i], BLOCK);
                h[i].dwFlags &= ~WHDR_DONE;
                waveOutWrite(g_wo, &h[i], sizeof h[i]);
            }
        Sleep(2);
    }
}

static void init_lock(void)
{
    static LONG once;
    if (!InterlockedExchange(&once, 1)) InitializeCriticalSection(&g_cs);
}

static int start_audio(void)
{
    init_lock();
    if (g_up) return 0;
    WAVEFORMATEX f = {WAVE_FORMAT_PCM, 2, OUT_RATE, OUT_RATE * 4, 4, 16, 0};
    MMRESULT r = waveOutOpen(&g_wo, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL);
    if (r != MMSYSERR_NOERROR) { lg("dsound: waveOutOpen failed (%u): no sound", r); return -1; }
    g_up = 1;
    CloseHandle(CreateThread(NULL, 0, mixer, NULL, 0, NULL));
    lg("dsound: mixing at %d Hz, 16-bit stereo, %d ms queued", OUT_RATE, NBLOCKS * 10);
    return 0;
}

/* --- streams (the videos' soundtracks) ------------------------------------------------------------------- */

ci_stream *ci_stream_new(int rate, int ch, int bits)
{
    ci_stream *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->rate = rate; s->ch = ch; s->bits = bits; s->vol = 1.0f; s->on = 1;
    s->cap = rate * 4;                  /* 4 s */
    s->q = calloc((size_t)s->cap * ch, sizeof *s->q);
    if (!s->q) { free(s); return NULL; }
    start_audio();
    EnterCriticalSection(&g_cs);
    s->next = g_streams; g_streams = s;
    LeaveCriticalSection(&g_cs);
    return s;
}

void ci_stream_push(ci_stream *s, const void *data, int frames)
{
    if (!s || !data) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < frames; i++) {
        if (s->n == s->cap) break;      /* full: drop (4 s ahead) */
        short *f = s->q + (size_t)((s->rd + s->n) % s->cap) * s->ch;
        for (int c = 0; c < s->ch; c++)
            f[c] = s->bits == 16 ? ((const short *)data)[i * s->ch + c]
                                 : (short)((((const BYTE *)data)[i * s->ch + c] - 128) << 8);
        s->n++;
    }
    LeaveCriticalSection(&g_cs);
}

void ci_stream_volume(ci_stream *s, float vol, int on) { if (s) { s->vol = vol; s->on = on; } }

int ci_stream_queued_ms(ci_stream *s) { return s && s->rate ? (int)((long long)s->n * 1000 / s->rate) : -1; }

void ci_stream_clear(ci_stream *s)
{
    if (!s) return;
    EnterCriticalSection(&g_cs);
    s->n = 0; s->rd = 0; s->frac = 0;
    LeaveCriticalSection(&g_cs);
}

void ci_stream_free(ci_stream *s)
{
    if (!s) return;
    EnterCriticalSection(&g_cs);
    for (ci_stream **p = &g_streams; *p; p = &(*p)->next)
        if (*p == s) { *p = s->next; break; }
    LeaveCriticalSection(&g_cs);
    free(s->q);
    free(s);
}

/* --- buffers ----------------------------------------------------------------------------------------------- */

static void unimpl(const char *n) { lg("dsound %s: unimplemented", n); }
#define U1(N) static HRESULT WINAPI N(void *t, DWORD a) { UNUSED(t); UNUSED(a); unimpl(#N); return E_NOTIMPL; }
#define U2(N) static HRESULT WINAPI N(void *t, DWORD a, DWORD b) { UNUSED(t); UNUSED(a); UNUSED(b); unimpl(#N); return E_NOTIMPL; }
U2(b_Initialize) U1(d_Initialize)

static void *vt_buf[21], *vt_ds[11];

static DWORD frames_of(const dsbuf *b) { return b->fmt.nBlockAlign ? b->sh->size / b->fmt.nBlockAlign : 0; }

static HRESULT WINAPI b_QueryInterface(dsbuf *b, const GUID *iid, void **out) { UNUSED(b); UNUSED(iid); *out = NULL; FIRST("Buffer::QueryInterface"); return E_NOINTERFACE; }
static ULONG WINAPI b_AddRef(dsbuf *b) { return (ULONG)InterlockedIncrement(&b->ref); }
int ci_ds_focus(void) { return has_focus(); }
int ci_ds_playing(const void *buf)
{
    int r = 0;
    EnterCriticalSection(&g_cs);
    for (dsbuf *b = g_bufs; b; b = b->next)
        if (b == buf) { r = b->playing != 0; break; }
    LeaveCriticalSection(&g_cs);
    return r;
}
void ci_ds_stop(const void *buf)
{
    EnterCriticalSection(&g_cs);
    for (dsbuf *b = g_bufs; b; b = b->next)
        if (b == buf) { b->playing = 0; break; }
    LeaveCriticalSection(&g_cs);
}

static ULONG WINAPI b_Release(dsbuf *b)
{
    LONG n = InterlockedDecrement(&b->ref);
    if (n) return (ULONG)n;
    EnterCriticalSection(&g_cs);
    for (dsbuf **p = &g_bufs; *p; p = &(*p)->next)
        if (*p == b) { *p = b->next; break; }
    LeaveCriticalSection(&g_cs);
    if (b->sh && !InterlockedDecrement(&b->sh->ref)) { free(b->sh->data); free(b->sh); }
    free(b);
    return 0;
}

static HRESULT WINAPI b_GetCaps(dsbuf *b, DSBCAPS *c)
{
    c->dwFlags = b->flags; c->dwBufferBytes = b->sh ? b->sh->size : 0;
    c->dwUnlockTransferRate = 0; c->dwPlayCpuOverhead = 0;
    return DS_OK;
}

static HRESULT WINAPI b_GetCurrentPosition(dsbuf *b, DWORD *play, DWORD *write)
{
    FIRST("Buffer::GetCurrentPosition");
    if (b->primary) { if (play) *play = 0; if (write) *write = 0; return DS_OK; }
    EnterCriticalSection(&g_cs);
    DWORD p = (DWORD)b->pos * b->fmt.nBlockAlign;
    LeaveCriticalSection(&g_cs);
    DWORD ahead = (b->freq ? b->freq : b->fmt.nSamplesPerSec) / 100 * b->fmt.nBlockAlign;
    if (play) *play = p;
    if (write) *write = b->sh->size ? (p + ahead) % b->sh->size : 0;
    if (dst()) lg("ds %p GetCurrentPosition = %lu", (void *)b, (unsigned long)p);
    return DS_OK;
}

static HRESULT WINAPI b_GetFormat(dsbuf *b, WAVEFORMATEX *f, DWORD size, DWORD *written)
{
    DWORD n = sizeof(WAVEFORMATEX) < size ? sizeof(WAVEFORMATEX) : size;
    if (f) memcpy(f, &b->fmt, n);
    if (written) *written = f ? n : sizeof(WAVEFORMATEX);
    return DS_OK;
}

static HRESULT WINAPI b_GetVolume(dsbuf *b, LONG *v) { *v = b->vol; return DS_OK; }
static HRESULT WINAPI b_GetPan(dsbuf *b, LONG *v) { *v = b->pan; return DS_OK; }
static HRESULT WINAPI b_GetFrequency(dsbuf *b, DWORD *v) { *v = b->freq ? b->freq : b->fmt.nSamplesPerSec; return DS_OK; }
static HRESULT WINAPI b_GetStatus(dsbuf *b, DWORD *s)
{
    *s = (b->playing ? DSBSTATUS_PLAYING : 0) | (b->playing && b->looping ? DSBSTATUS_LOOPING : 0);
    return DS_OK;
}

static HRESULT WINAPI b_Lock(dsbuf *b, DWORD off, DWORD bytes, void **p1, DWORD *n1, void **p2, DWORD *n2, DWORD flags)
{
    FIRST("Buffer::Lock");
    if (b->primary || !b->sh) return DSERR_INVALIDCALL;
    DWORD size = b->sh->size;
    if (flags & DSBLOCK_FROMWRITECURSOR) { DWORD w; b_GetCurrentPosition(b, NULL, &w); off = w; }
    if (flags & DSBLOCK_ENTIREBUFFER) bytes = size;
    if (off >= size || bytes > size) return DSERR_INVALIDPARAM;
    if (dst()) lg("ds %p Lock %lu + %lu (size %lu) flags %#lx", (void *)b, (unsigned long)off, (unsigned long)bytes, (unsigned long)size, (unsigned long)flags);
    *p1 = b->sh->data + off;
    if (off + bytes <= size) { *n1 = bytes; if (p2) *p2 = NULL; if (n2) *n2 = 0; }
    else { *n1 = size - off; if (p2) *p2 = b->sh->data; if (n2) *n2 = bytes - (size - off); }
    return DS_OK;
}

static HRESULT WINAPI b_Play(dsbuf *b, DWORD r1, DWORD prio, DWORD flags)
{
    UNUSED(r1); UNUSED(prio);
    FIRST("Buffer::Play");
    if (b->primary) return DS_OK;
    if (dst()) lg("ds %p Play flags %#lx (pos %.0f) from %p", (void *)b, (unsigned long)flags, b->pos, _ReturnAddress());
    EnterCriticalSection(&g_cs);
    b->playing = 1;
    b->looping = (flags & DSBPLAY_LOOPING) != 0;
    LeaveCriticalSection(&g_cs);
    return DS_OK;
}

static HRESULT WINAPI b_SetCurrentPosition(dsbuf *b, DWORD p)
{
    if (b->primary || !b->fmt.nBlockAlign) return DS_OK;
    if (dst()) lg("ds %p SetCurrentPosition %lu", (void *)b, (unsigned long)p);
    EnterCriticalSection(&g_cs);
    b->pos = (double)(p / b->fmt.nBlockAlign);
    if (b->pos >= frames_of(b)) b->pos = 0;
    LeaveCriticalSection(&g_cs);
    return DS_OK;
}

static HRESULT WINAPI b_SetFormat(dsbuf *b, const WAVEFORMATEX *f)
{
    if (f) lg("dsound primary SetFormat(%lu Hz, %u bit, %u ch): we mix at %d Hz", (unsigned long)f->nSamplesPerSec,
              f->wBitsPerSample, f->nChannels, OUT_RATE);
    if (f && b->primary) b->fmt = *f;
    return DS_OK;
}

static HRESULT WINAPI b_SetVolume(dsbuf *b, LONG v) { b->vol = v > 0 ? 0 : v < -10000 ? -10000 : v; return DS_OK; }
static HRESULT WINAPI b_SetPan(dsbuf *b, LONG v) { b->pan = v > 10000 ? 10000 : v < -10000 ? -10000 : v; return DS_OK; }
static HRESULT WINAPI b_SetFrequency(dsbuf *b, DWORD v) { b->freq = v; return DS_OK; }
static HRESULT WINAPI b_Stop(dsbuf *b) { if (dst()) lg("ds %p Stop", (void *)b); EnterCriticalSection(&g_cs); b->playing = 0; LeaveCriticalSection(&g_cs); return DS_OK; }
static HRESULT WINAPI b_Unlock(dsbuf *b, void *p1, DWORD n1, void *p2, DWORD n2) { UNUSED(b); UNUSED(p1); UNUSED(n1); UNUSED(p2); UNUSED(n2); return DS_OK; }
static HRESULT WINAPI b_Restore(dsbuf *b) { UNUSED(b); return DS_OK; }

static dsbuf *buf_new(void)
{
    dsbuf *b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->vt = vt_buf; b->ref = 1;
    EnterCriticalSection(&g_cs);
    b->next = g_bufs; g_bufs = b;
    LeaveCriticalSection(&g_cs);
    return b;
}

/* --- the DirectSound object ---------------------------------------------------------------------------- */

static HRESULT WINAPI d_QueryInterface(ds *d, const GUID *iid, void **out) { UNUSED(d); UNUSED(iid); *out = NULL; FIRST("QueryInterface"); return E_NOINTERFACE; }
static ULONG WINAPI d_AddRef(ds *d) { return (ULONG)InterlockedIncrement(&d->ref); }
static ULONG WINAPI d_Release(ds *d) { return (ULONG)InterlockedDecrement(&d->ref); }

static HRESULT WINAPI d_CreateSoundBuffer(ds *d, const DSBUFFERDESC *desc, dsbuf **out, void *outer)
{
    UNUSED(d); UNUSED(outer);
    dsbuf *b = buf_new();
    if (!b) return DSERR_OUTOFMEMORY;
    b->flags = desc->dwFlags;
    if (desc->dwFlags & DSBCAPS_PRIMARYBUFFER) {
        b->primary = 1;
        WAVEFORMATEX f = {WAVE_FORMAT_PCM, 2, 22050, 22050 * 4, 4, 16, 0};
        b->fmt = f;
        lg("dsound CreateSoundBuffer(primary, flags %#lx)", (unsigned long)desc->dwFlags);
    } else {
        if (!desc->lpwfxFormat || !desc->dwBufferBytes) { b_Release(b); return DSERR_INVALIDPARAM; }
        b->fmt = *desc->lpwfxFormat;
        b->fmt.cbSize = 0;
        b->sh = calloc(1, sizeof *b->sh);
        if (b->sh) { b->sh->ref = 1; b->sh->size = desc->dwBufferBytes; b->sh->data = calloc(desc->dwBufferBytes, 1); }
        if (!b->sh || !b->sh->data) { b_Release(b); return DSERR_OUTOFMEMORY; }
        if (b->fmt.wFormatTag != WAVE_FORMAT_PCM || (b->fmt.wBitsPerSample != 8 && b->fmt.wBitsPerSample != 16) ||
            b->fmt.nChannels < 1 || b->fmt.nChannels > 2)
            lg("dsound CreateSoundBuffer: format %u, %u bit, %u ch not mixed", b->fmt.wFormatTag, b->fmt.wBitsPerSample,
               b->fmt.nChannels);
        if (g_trace)
            lg("dsound CreateSoundBuffer(%lu bytes, %lu Hz, %u bit, %u ch, flags %#lx)", (unsigned long)desc->dwBufferBytes,
               (unsigned long)b->fmt.nSamplesPerSec, b->fmt.wBitsPerSample, b->fmt.nChannels, (unsigned long)desc->dwFlags);
        else FIRST("CreateSoundBuffer (secondary)");
    }
    *out = b;
    return DS_OK;
}

static HRESULT WINAPI d_GetCaps(ds *d, DSCAPS *c)
{
    UNUSED(d);
    DWORD size = c->dwSize ? c->dwSize : sizeof *c;
    memset(c, 0, size < sizeof *c ? size : sizeof *c);
    c->dwSize = size;
    c->dwFlags = DSCAPS_PRIMARYMONO | DSCAPS_PRIMARYSTEREO | DSCAPS_PRIMARY8BIT | DSCAPS_PRIMARY16BIT |
                 DSCAPS_SECONDARYMONO | DSCAPS_SECONDARYSTEREO | DSCAPS_SECONDARY8BIT | DSCAPS_SECONDARY16BIT |
                 DSCAPS_CONTINUOUSRATE;
    c->dwMinSecondarySampleRate = 100; c->dwMaxSecondarySampleRate = 100000;
    c->dwPrimaryBuffers = 1;
    return DS_OK;
}

static HRESULT WINAPI d_DuplicateSoundBuffer(ds *d, dsbuf *src, dsbuf **out)
{
    UNUSED(d);
    FIRST("DuplicateSoundBuffer");
    if (!src || src->primary) return DSERR_INVALIDCALL;
    dsbuf *b = buf_new();
    if (!b) return DSERR_OUTOFMEMORY;
    b->fmt = src->fmt; b->flags = src->flags; b->sh = src->sh; InterlockedIncrement(&src->sh->ref);
    b->vol = src->vol; b->pan = src->pan; b->freq = src->freq;
    *out = b;
    return DS_OK;
}

static HRESULT WINAPI d_SetCooperativeLevel(ds *d, HWND w, DWORD level)
{
    UNUSED(d);
    lg("dsound SetCooperativeLevel(%p, %lu)", (void *)w, (unsigned long)level);
    g_coop = w;
    return DS_OK;
}

static HRESULT WINAPI d_Compact(ds *d) { UNUSED(d); return DS_OK; }
static HRESULT WINAPI d_GetSpeakerConfig(ds *d, DWORD *c) { UNUSED(d); *c = DSSPEAKER_STEREO; return DS_OK; }
static HRESULT WINAPI d_SetSpeakerConfig(ds *d, DWORD c) { UNUSED(d); UNUSED(c); return DS_OK; }

HRESULT WINAPI ci_DirectSoundCreate(GUID *guid, void **out, void *outer)
{
    UNUSED(outer);
    lg("DirectSoundCreate(%p): ours", (void *)guid);
    if (!g_ds.vt) {
        void *b[21] = {b_QueryInterface, b_AddRef, b_Release, b_GetCaps, b_GetCurrentPosition, b_GetFormat,
                       b_GetVolume, b_GetPan, b_GetFrequency, b_GetStatus, b_Initialize, b_Lock, b_Play,
                       b_SetCurrentPosition, b_SetFormat, b_SetVolume, b_SetPan, b_SetFrequency, b_Stop, b_Unlock,
                       b_Restore};
        void *d[11] = {d_QueryInterface, d_AddRef, d_Release, d_CreateSoundBuffer, d_GetCaps,
                       d_DuplicateSoundBuffer, d_SetCooperativeLevel, d_Compact, d_GetSpeakerConfig,
                       d_SetSpeakerConfig, d_Initialize};
        memcpy(vt_buf, b, sizeof b);
        memcpy(vt_ds, d, sizeof d);
        if (start_audio()) return DSERR_NODRIVER;
        g_ds.vt = vt_ds;
    }
    InterlockedIncrement(&g_ds.ref);
    *out = &g_ds;
    return DS_OK;
}
