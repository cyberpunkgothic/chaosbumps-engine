/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* Our DirectDraw for the Chaos Island host (step 6b; doc/chaosisland.md).  The game asks for IDirectDraw and
 * then IDirectDraw2, a 640 x 480 x 8 display, surfaces and a palette.  Small Soldiers uses RGB565 instead. Each surface is a DIB
 * section (so GetDC works for the game's GDI text), the "display" is the primary surface, and a presenter
 * thread draws it scaled, keeping its shape, into the game's window about 60 times a second.  The window is
 * made an ordinary resizable one instead of the full-screen pop-up the game asks for; mouse positions are
 * turned back into game pixels (ci_wndproc, ci_GetCursorPos).
 *
 * Methods are written as plain stdcall functions in the slot order of ddraw.h (DirectX 5); the ones the game
 * hasn't needed yet log "unimplemented" and return E_NOTIMPL. */
#include "ci.h"

#include <ddraw.h>
#include <mmsystem.h>
#include <intrin.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* CI_DDTRACE=MS (environment): log the first 400 surface calls from MS on (tests) */
static int ddt(void)
{
    static LONG n; static DWORD from = 0xFFFFFFFF;
    if (from == 0xFFFFFFFF) { char e[16]; from = GetEnvironmentVariableA("CI_DDTRACE", e, sizeof e) ? strtoul(e, NULL, 10) : 0xFFFFFFFE; }
    return ci_ms() >= from && InterlockedIncrement(&n) <= 400;
}
static const char *sname(const void *s);

#define FIRST(name) do { static int f_; if (!f_ || g_trace) { f_ = 1; lg("ddraw %s", name); } } while (0)

static const GUID IID_DD2 = {0xB3A6F3E0, 0x2B43, 0x11CF, {0xA2, 0xDE, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56}};
static const GUID IID_DD1 = {0x6C14DB80, 0xA733, 0x11CE, {0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60}};
static const GUID IID_UNK = {0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

typedef struct pal { void **vt; LONG ref; DWORD caps; PALETTEENTRY e[256]; } pal;

/* Real DirectDraw: a palette made without DDPCAPS_ALLOW256 keeps entry 0 black and 255 white, whatever the game
   sets (Mutant relies on it: the castle's lit windows are index 255; Chaos Island asks for ALLOW256). */
static void pal_lock_ends(pal *p)
{
    if (p->caps & DDPCAPS_ALLOW256) return;
    p->e[0].peRed = p->e[0].peGreen = p->e[0].peBlue = 0; p->e[0].peFlags = 0;
    p->e[255].peRed = p->e[255].peGreen = p->e[255].peBlue = 255; p->e[255].peFlags = 0;
}
typedef struct surf surf;
struct surf {
    void **vt;
    LONG ref;
    int w, h, pitch;
    BYTE *bits;
    HBITMAP dib;
    HDC dc;
    HGDIOBJ dc_old;
    DWORD caps;
    surf *back;                 /* the flip chain: primary -> back buffer -> second back buffer ... */
    surf *front;                /* a back buffer: its primary */
    int nback;                  /* primary: how many back buffers */
    pal *pal;
    DWORD ckey;
    int has_ckey;
};
typedef struct face { void **vt; struct dd *dd; } face;
typedef struct dd {
    face f1, f2;                /* IDirectDraw, IDirectDraw2 */
    LONG ref;
    HWND hwnd;
    surf *primary;
    pal *dpal;                  /* the display palette (set on the primary) */
} dd;
typedef struct clip { void **vt; LONG ref; HWND hwnd; } clip;

static dd *g_dd;
static CRITICAL_SECTION g_cs;           /* the primary's pixels and palette against the presenter */
static volatile LONG g_dirty;
static HWND g_hwnd;
static volatile LONG g_ox, g_oy, g_sw = CI_W, g_sh = CI_H;     /* where the picture sits in the window */

/* --- presenting ------------------------------------------------------------------------------------------- */

#ifndef CB_SOLDIERS
static void fill_quads(RGBQUAD *q, const pal *p)
{
    for (int i = 0; i < 256; i++) {
        q[i].rgbRed = p ? p->e[i].peRed : (BYTE)i;
        q[i].rgbGreen = p ? p->e[i].peGreen : (BYTE)i;
        q[i].rgbBlue = p ? p->e[i].peBlue : (BYTE)i;
        q[i].rgbReserved = 0;
    }
}
#endif

static void layout(HWND w)
{
    RECT r;
    GetClientRect(w, &r);
    int cw = r.right, ch = r.bottom;
    if (cw <= 0 || ch <= 0) return;
    int sw = cw, sh = cw * CI_H / CI_W;
    if (sh > ch) { sh = ch; sw = ch * CI_W / CI_H; }
    g_sw = sw; g_sh = sh; g_ox = (cw - sw) / 2; g_oy = (ch - sh) / 2;
}

/* Each host uses one format throughout. Pitch and Lock offsets are in bytes,
 * while positions, clipping and colour keys work in pixels. */
#ifdef CB_SOLDIERS
typedef WORD pixel;
typedef struct { BITMAPINFOHEADER h; DWORD masks[3]; } info;
#else
typedef BYTE pixel;
typedef struct { BITMAPINFOHEADER h; RGBQUAD q[256]; } info;
#endif
enum { BPP = sizeof(pixel) * 8 };

static void surface_info(info *bi, const surf *s, const pal *pl)
{
    memset(&bi->h, 0, sizeof bi->h);
    bi->h.biSize = sizeof bi->h;
    bi->h.biWidth = s->pitch / sizeof(pixel);
    bi->h.biHeight = -s->h;
    bi->h.biPlanes = 1;
    bi->h.biBitCount = BPP;
#ifdef CB_SOLDIERS
    UNUSED(pl);
    bi->h.biCompression = BI_BITFIELDS;
    bi->masks[0] = 0xf800; bi->masks[1] = 0x07e0; bi->masks[2] = 0x001f;
#else
    bi->h.biClrUsed = 256;
    fill_quads(bi->q, pl);
#endif
}

static void pixel_format(DDPIXELFORMAT *pf)
{
    memset(pf, 0, sizeof *pf);
    pf->dwSize = sizeof *pf; pf->dwRGBBitCount = BPP;
#ifdef CB_SOLDIERS
    pf->dwFlags = DDPF_RGB;
    pf->dwRBitMask = 0xf800; pf->dwGBitMask = 0x07e0; pf->dwBBitMask = 0x001f;
#else
    pf->dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
#endif
}

static pixel *pixels(const surf *s, LONG y) { return (pixel *)(s->bits + y * s->pitch); }

#ifdef CB_SOLDIERS
#include "../ss/ss_video.h"
void ss_video_copy(HDC dc, const BYTE *src, const WORD *palette, DWORD pitch, int x, int y, int w, int h)
{
    if (x < 0 || y < 0 || x >= CI_W || y >= CI_H) return;
    EnterCriticalSection(&g_cs);
    surf *s = g_dd ? g_dd->primary : NULL;
    for (; s && s->dc != dc; s = s->back) {}
    if (!s) FIRST("movie dc is not a DirectDraw surface");
    if (s) {
        w = min(w, s->w - x); h = min(h, s->h - y);
        for (int j = 0; j < h; j++, src += pitch) {
            WORD *line = pixels(s, y + j) + x;
            for (int i = 0; i < w; i++) line[i] = palette[src[i]];
        }
        if (s == g_dd->primary) InterlockedExchange(&g_dirty, 1);
    }
    LeaveCriticalSection(&g_cs);
}
#endif

/* --shot MS:FILE: the primary surface as a BMP once the run is MS old (tests; no screen capture) */
static struct { DWORD ms; char path[MAX_PATH]; int done; } g_shots[32];
static int g_nshots;
static DWORD g_t0;

void ci_shot_at(DWORD ms, const char *path)
{
    if (g_nshots == 32) return;
    g_shots[g_nshots].ms = ms;
    GetFullPathNameA(path, MAX_PATH, g_shots[g_nshots].path, NULL);    /* the game changes folder */
    g_nshots++;
    if (!g_t0) g_t0 = GetTickCount();
}

static int save_bmp(const char *path, const surf *p, const pal *pl)
{
    info bi;
    BITMAPFILEHEADER fh;
    surface_info(&bi, p, pl);
    DWORD img = (DWORD)(p->pitch * p->h);
    memset(&fh, 0, sizeof fh);
    fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof bi; fh.bfSize = fh.bfOffBits + img;
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { lg("shot: can't write %s", path); return 0; }
    DWORD n;
    int ok = WriteFile(f, &fh, sizeof fh, &n, NULL) && n == sizeof fh &&
             WriteFile(f, &bi, sizeof bi, &n, NULL) && n == sizeof bi &&
             WriteFile(f, p->bits, img, &n, NULL) && n == img;
    if (!CloseHandle(f)) ok = 0;
    lg("shot: %s%s", ok ? "" : "write failed: ", path);
    return ok;
}

static void shots(void)
{
    DWORD t = GetTickCount() - g_t0;
    for (int i = 0; i < g_nshots; i++)
        if (!g_shots[i].done && t >= g_shots[i].ms) {
            g_shots[i].done = 1;
            EnterCriticalSection(&g_cs);
            if (g_dd && g_dd->primary) {
                save_bmp(g_shots[i].path, g_dd->primary, g_dd->dpal);
                int k = 1;                          /* and the back buffers, as PATH.back1.bmp ... (tests) */
                for (surf *b = g_dd->primary->back; b; b = b->back, k++) {
                    char p[MAX_PATH + 16];
                    _snprintf(p, sizeof p, "%s.back%d.bmp", g_shots[i].path, k);
                    save_bmp(p, b, g_dd->dpal);
                }
            }
            else lg("shot %s: no screen yet", g_shots[i].path);
            LeaveCriticalSection(&g_cs);
        }
}

/* --record FILE.mp4: the primary surface 60 times a second, from the host's start, piped as raw BGR to ffmpeg
 * (on PATH).  Frames are emitted on a fixed wall-clock grid (repeats when the game hasn't drawn), so the video's
 * time is the log's time.  For comparing frame rates; not for players. */
static void cs_init(void)
{
    static LONG once;
    if (!InterlockedExchange(&once, 1)) InitializeCriticalSection(&g_cs);
}

static HANDLE g_rec, g_rec_proc;
static char g_rec_path[MAX_PATH];
static volatile LONG g_rec_stop;
static HANDLE g_rec_thread;

static DWORD WINAPI recorder(void *arg)
{
    UNUSED(arg);
    static BYTE rgb[CI_W * CI_H * 3];
    timeBeginPeriod(1);
    DWORD t0 = timeGetTime() - ci_ms();             /* the log's zero */
    long long k = 0;
    while (!g_rec_stop) {
        DWORD due = t0 + (DWORD)(k * 1000 / 60);
        LONG wait = (LONG)(due - timeGetTime());
        if (wait > 0) { Sleep((DWORD)wait); continue; }
        EnterCriticalSection(&g_cs);
        dd *d = g_dd;
        if (d && d->primary && d->primary->w == CI_W && d->primary->h == CI_H) {
            const surf *p = d->primary;
            for (int y = 0; y < CI_H; y++) {
                const pixel *s = pixels(p, y);
                BYTE *o = rgb + y * CI_W * 3;
                for (int x = 0; x < CI_W; x++, o += 3) {
#ifdef CB_SOLDIERS
                    o[0] = (BYTE)(s[x] << 3); o[1] = (BYTE)((s[x] >> 3) & 252); o[2] = (BYTE)((s[x] >> 8) & 248);
#else
                    const PALETTEENTRY *e = d->dpal ? &d->dpal->e[s[x]] : NULL;
                    o[0] = e ? e->peBlue : s[x]; o[1] = e ? e->peGreen : s[x]; o[2] = e ? e->peRed : s[x];
#endif
                }
            }
        }
        LeaveCriticalSection(&g_cs);
        DWORD w = 0;
        if (!WriteFile(g_rec, rgb, sizeof rgb, &w, NULL) || w != sizeof rgb) { lg("record: ffmpeg stopped taking frames"); break; }
        k++;
    }
    CloseHandle(g_rec);                             /* ffmpeg sees the end and finishes the file */
    WaitForSingleObject(g_rec_proc, 30000);
    g_rec = NULL;
    lg("record: %s, %lld frames (60 a second)", g_rec_path, k);
    return 0;
}

void ci_record(const char *path)
{
    char cmd[MAX_PATH + 256];
    GetFullPathNameA(path, MAX_PATH, g_rec_path, NULL);
    _snprintf(cmd, sizeof cmd, "ffmpeg -y -loglevel error -f rawvideo -pix_fmt bgr24 -s %dx%d -r 60 -i - "
              "-c:v libx264 -preset veryfast -crf 14 -pix_fmt yuv420p \"%s\"", CI_W, CI_H, g_rec_path);
    /* _popen hangs in a GUI-subsystem program, so: a pipe for ffmpeg's stdin and no console window */
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 1 << 20)) { lg("record: no pipe"); return; }
    SetHandleInformation(wr, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si; PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si); si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = rd;
    si.hStdOutput = si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        lg("record: can't start ffmpeg (error %lu)", (unsigned long)GetLastError());
        CloseHandle(rd); CloseHandle(wr); return;
    }
    CloseHandle(rd); CloseHandle(pi.hThread);
    g_rec = wr; g_rec_proc = pi.hProcess;
    lg("record: %s", g_rec_path);
    cs_init();
    g_rec_thread = CreateThread(NULL, 0, recorder, NULL, 0, NULL);
}

void ci_record_stop(void)
{
    if (!g_rec_thread) return;
    InterlockedExchange(&g_rec_stop, 1);
    WaitForSingleObject(g_rec_thread, 10000);
}

static DWORD WINAPI presenter(void *arg)
{
    UNUSED(arg);
    info bi;
    RECT last = {0, 0, 0, 0};
    for (;;) {
        Sleep(15);
        HWND w = g_hwnd;
        dd *d = g_dd;
        if (g_nshots) shots();
        if (!w || !d || !d->primary) continue;
        RECT r;
        GetClientRect(w, &r);
        int resized = memcmp(&r, &last, sizeof r) != 0;
        if (!resized && !InterlockedExchange(&g_dirty, 0)) continue;
        if (resized) { last = r; layout(w); }
        HDC dc = GetDC(w);
        if (!dc) continue;
        if (resized) FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
        EnterCriticalSection(&g_cs);
        surf *p = d->primary;
        surface_info(&bi, p, d->dpal);
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, g_ox, g_oy, g_sw, g_sh, 0, 0, p->w, p->h, p->bits, (BITMAPINFO *)&bi, DIB_RGB_COLORS,
                      SRCCOPY);
        LeaveCriticalSection(&g_cs);
        ReleaseDC(w, dc);
    }
}

static void dirty(const surf *s) { if (s && (s->caps & DDSCAPS_PRIMARYSURFACE)) InterlockedExchange(&g_dirty, 1); }

/* --- the window and the mouse ------------------------------------------------------------------------------ */

static WNDPROC g_game_proc;

static void to_game(LONG *x, LONG *y)
{
    LONG sw = g_sw ? g_sw : 1, sh = g_sh ? g_sh : 1;
    LONG gx = (*x - g_ox) * CI_W / sw, gy = (*y - g_oy) * CI_H / sh;
    *x = gx < 0 ? 0 : gx >= CI_W ? CI_W - 1 : gx;
    *y = gy < 0 ? 0 : gy >= CI_H ? CI_H - 1 : gy;
}

/* Mouse lock (ours, the developer's request 2026-12-12): the map scrolls when the pointer is at an edge, and in a window
 * it was easy to overshoot onto the desktop.  While the window is active the real pointer is kept inside the
 * picture.  It starts once the pointer is in the window (so a click on the title bar can still drag it), is
 * lifted while the window is moved or sized and when it loses focus; F10 switches it, kept in settings.ini.
 * Scripted test runs never lock. */
int g_scripted;
static int g_lock = -1, g_clipped, g_moving;

static void unclip(void)
{
    if (g_clipped) { ClipCursor(NULL); g_clipped = 0; }
}

static void lock_pointer(HWND w)
{
    if (g_lock < 0) g_lock = ci_setting_get("mouselock", 1) != 0;
    if (!g_lock || g_scripted || g_moving || GetForegroundWindow() != w) { unclip(); return; }
    layout(w);
    POINT a = {g_ox, g_oy}, b = {g_ox + g_sw, g_oy + g_sh};
    ClientToScreen(w, &a);
    ClientToScreen(w, &b);
    RECT r = {a.x, a.y, b.x, b.y};
    if (r.right > r.left && r.bottom > r.top) { ClipCursor(&r); g_clipped = 1; }
}

/* Relative mouse (Mutant; muhost sets ci_mouse_relative).  goose2.exe draws its own pointer and moves it by
 * deltas: every frame it puts the real pointer on a centre point (SetCursorPos; with FullScreen = yes that's
 * 320,240, meant as the middle of a 640 x 480 screen), reads it back (GetCursorPos), and each WM_MOUSEMOVE gives
 * the delta "lParam - that point" (0x497DAA).  In our window 320,240 is a desktop spot, maybe outside it.
 * Ours: SetCursorPos puts the real pointer in the middle of our picture and GetCursorPos hands back the game's
 * own point; WM_MOUSEMOVE becomes that point plus the movement in game pixels (real pixels scaled down to the
 * picture, the part under a game pixel carried over, so slow movement isn't lost).  The real pointer is left
 * alone while the window isn't the active one, is being moved, or with mouse lock off (F10): then the movement
 * is measured from where the pointer was last frame.  Tests (scripted) never touch the real pointer; their
 * moves carry CI_TEST_MOVE in wParam and real ones are dropped. */
int ci_mouse_relative;
#define CI_TEST_MOVE 0x10000
#define CI_MENU_MIN_X 48                             /* a menu pointer's smallest x (0x48120C) */
static LONG g_rel_gx = CI_W / 2, g_rel_gy = CI_H / 2;   /* the game's centre point */
static LONG g_rel_cx = -1, g_rel_cy = -1;            /* where the real pointer was put (client pixels) */
static LONG g_rel_tx, g_rel_ty, g_rel_dx, g_rel_dy;  /* real pixels moved (with carry) / game pixels reported */
static LONG g_carry_x, g_carry_y;

BOOL WINAPI ci_SetCursorPos(int x, int y)
{
    if (!ci_mouse_relative) return SetCursorPos(x, y);
    HWND w = g_hwnd;
    LONG sw = g_sw ? g_sw : CI_W, sh = g_sh ? g_sh : CI_H;
    g_rel_gx = x; g_rel_gy = y;
    g_carry_x = g_rel_tx - g_rel_dx * sw / CI_W;     /* the last report used up dx game pixels; keep the rest */
    g_carry_y = g_rel_ty - g_rel_dy * sh / CI_H;
    g_rel_tx = g_rel_ty = g_rel_dx = g_rel_dy = 0;
    if (!w || g_scripted || GetForegroundWindow() != w) { g_carry_x = g_carry_y = 0; g_rel_cx = -1; return TRUE; }
    if (g_lock < 0) g_lock = ci_setting_get("mouselock", 1) != 0;
    POINT p;
    if (g_moving || !g_lock) {
        GetCursorPos(&p);
        ScreenToClient(w, &p);
        g_rel_cx = p.x; g_rel_cy = p.y;
        return TRUE;
    }
    p.x = g_rel_cx = g_ox + g_sw / 2;
    p.y = g_rel_cy = g_oy + g_sh / 2;
    ClientToScreen(w, &p);
    return SetCursorPos(p.x, p.y);
}

static LPARAM relative_move(LPARAM lp)
{
    LONG sw = g_sw ? g_sw : CI_W, sh = g_sh ? g_sh : CI_H;
    if (g_rel_cx < 0) { g_rel_cx = (short)LOWORD(lp); g_rel_cy = (short)HIWORD(lp); }
    g_rel_tx = (short)LOWORD(lp) - g_rel_cx + g_carry_x;
    g_rel_ty = (short)HIWORD(lp) - g_rel_cy + g_carry_y;
    g_rel_dx = g_rel_tx * CI_W / sw;
    g_rel_dy = g_rel_ty * CI_H / sh;
    LONG x = g_rel_gx + g_rel_dx, y = g_rel_gy + g_rel_dy;
    return MAKELPARAM(x < 0 ? 0 : x, y < 0 ? 0 : y);
}

/* Full screen (ours, the developer's request 2026-12-12): F11 or Alt+Enter, kept in settings.ini as fullscreen=0/1.  Not
 * a display mode change (never a real 640 x 480 switch): the window becomes a border-less pop-up covering its
 * monitor and the presenter scales the picture into it, keeping its shape, as in a window.  Going back restores
 * the window's last place and size. */
static int g_full;
static WINDOWPLACEMENT g_place = {sizeof(WINDOWPLACEMENT)};
static const DWORD WIN_STYLE = WS_OVERLAPPEDWINDOW | WS_VISIBLE;

static void set_fullscreen(HWND w, int on)
{
    if (on == g_full) return;
    if (on) {
        MONITORINFO mi = {sizeof mi};
        GetWindowPlacement(w, &g_place);
        GetMonitorInfoA(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLongA(w, GWL_STYLE, (LONG)(WS_POPUP | WS_VISIBLE));
        SetWindowPos(w, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else {
        SetWindowLongA(w, GWL_STYLE, (LONG)WIN_STYLE);
        SetWindowPlacement(w, &g_place);
        SetWindowPos(w, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    g_full = on;
    layout(w);
    InterlockedExchange(&g_dirty, 1);
    if (g_clipped) lock_pointer(w);
    RECT r;
    GetClientRect(w, &r);
    lg("full screen %s: client %ld x %ld, picture %ld x %ld at %ld,%ld", on ? "on" : "off", r.right, r.bottom,
       (long)g_sw, (long)g_sh, (long)g_ox, (long)g_oy);
}

/* The window's X (ours, the developer's request 2026-12-12).  The game greys out Close in the system menu right after
 * making its window (0x433xxx: EnableMenuItem(GetSystemMenu, SC_CLOSE, MF_GRAYED)) and its window procedure
 * ignores WM_CLOSE: on the real thing the window was a title-less full-screen pop-up.  Ours is an ordinary
 * window, so Close is enabled again, and WM_CLOSE (the X, Alt+F4) asks first, then ends the run as --for does.
 * Not through the game: its WM_COMMAND 0x9C47 only posts WM_QUIT, which its page loops ignore; the menu's QUIT
 * ends the page loop (0x433850, next page -1) and then 0x433620 tears down: it stores an FPS figure, restores
 * the display mode (ours: nothing) and exits.  Settings are already saved as they change and a mission isn't
 * saved on quitting, so nothing is lost by leaving at once.  Scripted runs don't ask. */
static void enable_close(HWND w)
{
    EnableMenuItem(GetSystemMenu(w, FALSE), SC_CLOSE, MF_BYCOMMAND | MF_ENABLED);
}

void (*ci_msg_hook)(UINT m, WPARAM wp, LPARAM lp);  /* a host's look at every message first (Mutant: WASD) */

static LRESULT CALLBACK ci_wndproc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    /* a scripted run isn't paused by whatever the developer does meanwhile, or by other runs beside it (--unfocus still is) */
    if (g_scripted && !g_test_unfocused && ((m == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) || (m == WM_ACTIVATEAPP && !wp)))
        return 0;
    if (ci_msg_hook) ci_msg_hook(m, wp, lp);
    if (ci_mouse_relative && m == WM_MOUSEMOVE) {
        if (wp & CI_TEST_MOVE) wp &= ~(WPARAM)CI_TEST_MOVE;   /* a test's move: already the game's point */
        else if (g_scripted) return 0;               /* the real mouse during a test */
        else {
            if (!g_clipped) lock_pointer(w);
            lp = relative_move(lp);
        }
    } else if (ci_mouse_relative && m > WM_MOUSEMOVE && m <= WM_MBUTTONDBLCLK) {
        lp = MAKELPARAM(g_rel_gx, g_rel_gy);         /* the game reads buttons only */
    } else if (m >= WM_MOUSEMOVE && m <= WM_MBUTTONDBLCLK) {
        if (!g_clipped && m == WM_MOUSEMOVE) lock_pointer(w);
        LONG x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        to_game(&x, &y);
        lp = MAKELPARAM(x, y);
    } else if (m == WM_KEYDOWN && wp == VK_F9) {     /* ours: the cinematics' line doubling on / off */
        if (!(lp & 0x40000000)) ci_video_toggle_lines();
        return 0;
    } else if ((m == WM_KEYDOWN && wp == VK_F11) || (m == WM_SYSKEYDOWN && wp == VK_RETURN && (lp & (1 << 29)))) {
        if (!(lp & 0x40000000)) {                    /* ours: full screen on / off */
            set_fullscreen(w, !g_full);
            ci_setting_set("fullscreen", g_full);
        }
        return 0;
    } else if (m == WM_SYSCHAR && wp == '\r') {      /* Alt+Enter: no beep */
        return 0;
    } else if (m == WM_SYSKEYDOWN && wp == VK_F10) { /* ours: mouse lock on / off (F10 is a "system" key) */
        if (!(lp & 0x40000000)) {
            if (g_lock < 0) g_lock = ci_setting_get("mouselock", 1) != 0;
            g_lock = !g_lock;
            ci_setting_set("mouselock", g_lock);
            lg("F10: mouse lock %s", g_lock ? "on" : "off");
            if (g_lock) lock_pointer(w); else unclip();
        }
        return 0;
    } else if (m == WM_CLOSE) {
        if (!g_scripted) {
            unclip();
            char q[128];
            _snprintf(q, sizeof q, "Quit %s?\n\nAnything since your last save will be lost.", ci_game_name);
            q[sizeof q - 1] = 0;
            if (MessageBoxA(w, q, ci_game_name, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
                return 0;
        }
        lg("close: quitting");
        ci_record_stop();
        ExitProcess(0);                              /* never returns */
    } else if (m == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) {
        unclip();
    } else if (m == WM_ACTIVATE) {
        enable_close(w);
    } else if (m == WM_ENTERSIZEMOVE) {
        g_moving = 1; unclip();
    } else if (m == WM_EXITSIZEMOVE) {
        g_moving = 0;                                /* locks again when the pointer next moves in the window */
    } else if (m == WM_SIZE || m == WM_MOVE) {
        if (m == WM_SIZE) InterlockedExchange(&g_dirty, 1);
        if (g_clipped) lock_pointer(w);
    } else if (m == WM_ERASEBKGND) {
        return 1;
    }
    return CallWindowProcA(g_game_proc, w, m, wp, lp);
}

ATOM WINAPI ci_RegisterClassA(const WNDCLASSA *wc)
{
    WNDCLASSA c = *wc;
    g_game_proc = c.lpfnWndProc;
    c.lpfnWndProc = ci_wndproc;
    c.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    lg("RegisterClass(\"%s\"): window procedure %p wrapped", HIWORD((UINT_PTR)c.lpszClassName) ? c.lpszClassName : "#",
       (void *)g_game_proc);
    return RegisterClassA(&c);
}

/* --click / --key: scripted input for tests.  Once the first one fires, the game's pointer is the scripted one. */
typedef struct { DWORD ms; int key, x, y; } test_input;
static test_input g_in[64];
static int g_nin;
static volatile LONG g_fake, g_fx, g_fy;

static LPARAM client_of(int x, int y)          /* game pixel -> the middle of its spot in the window */
{
    return MAKELPARAM(g_ox + (2 * x + 1) * g_sw / (2 * CI_W), g_oy + (2 * y + 1) * g_sh / (2 * CI_H));
}

enum { TEST_HOVER = -6, TEST_RIGHT = -7 };

static void send_input(test_input e)
{
    HWND w = g_hwnd;
    if (e.key == CI_CLOSE) {
        PostMessageA(w, WM_CLOSE, 0, 0);
        lg("test: close");
        return;
    }
    if (e.key == CI_MOVE) {           /* --move: one raw movement (relative mouse), split to fit */
        int dx = e.x, dy = e.y;
        while (dx || dy) {
            int sx = dx < -g_rel_gx ? -g_rel_gx : dx > 600 ? 600 : dx;
            int sy = dy < -g_rel_gy ? -g_rel_gy : dy > 600 ? 600 : dy;
            PostMessageA(w, WM_MOUSEMOVE, CI_TEST_MOVE, MAKELPARAM(g_rel_gx + sx, g_rel_gy + sy));
            dx -= sx; dy -= sy;
            Sleep(100);
        }
        lg("test: move %d,%d", e.x, e.y);
        return;
    }
    if (ci_mouse_relative && (e.key == 0 || e.key == CI_DCLICK)) {
        /* relative mouse (Mutant): a menu's pointer is 16.16 in its panel (+0x56, +0x5A), moved by the delta
           times 32000 (0x48120C: about 0.49 pixel a unit) and clamped to x 48.., y 0..  A test pushes it
           into that corner (5 frames of the largest move up-left), then moves it by (X - 48, Y) / 0.49 */
        for (int k = 0; k < 5; k++) {
            PostMessageA(w, WM_MOUSEMOVE, CI_TEST_MOVE, MAKELPARAM(0, 0));
            Sleep(100);
        }
        int ux = e.x - CI_MENU_MIN_X < 0 ? 0 : e.x - CI_MENU_MIN_X;
        PostMessageA(w, WM_MOUSEMOVE, CI_TEST_MOVE, MAKELPARAM(g_rel_gx + (ux * 65536 + 31999) / 32000,
                                                               g_rel_gy + (e.y * 65536 + 31999) / 32000));
        Sleep(250);
        int n = e.key == CI_DCLICK ? 2 : 1;
        for (int k = 0; k < n; k++) {
            PostMessageA(w, k ? WM_LBUTTONDBLCLK : WM_LBUTTONDOWN, MK_LBUTTON, 0);
            Sleep(100);
            PostMessageA(w, WM_LBUTTONUP, 0, 0);
            Sleep(100);
        }
        lg("test: %s %d,%d", n == 2 ? "double click" : "click", e.x, e.y);
        return;
    }
    if (e.key == CI_DCLICK) {         /* what Windows sends for a double click (the class has CS_DBLCLKS) */
        g_fx = e.x; g_fy = e.y; g_fake = 1;
        LPARAM lp = client_of(e.x, e.y);
        PostMessageA(w, WM_MOUSEMOVE, 0, lp);
        Sleep(100);
        PostMessageA(w, WM_LBUTTONDOWN, MK_LBUTTON, lp);
        Sleep(60);
        PostMessageA(w, WM_LBUTTONUP, 0, lp);
        Sleep(60);
        PostMessageA(w, WM_LBUTTONDBLCLK, MK_LBUTTON, lp);
        Sleep(60);
        PostMessageA(w, WM_LBUTTONUP, 0, lp);
        lg("test: double click %d,%d", e.x, e.y);
        return;
    }
    if (e.key == CI_UNFOCUS || e.key == CI_REFOCUS) {                  /* --unfocus: what Windows sends a window that loses / gets focus */
        int on = e.key == CI_REFOCUS;
        g_test_unfocused = !on;
        PostMessageA(w, WM_ACTIVATE, on ? WA_ACTIVE : WA_INACTIVE, 0);
        PostMessageA(w, WM_ACTIVATEAPP, (WPARAM)on, 0);
        lg("test: %s", on ? "focus back" : "focus lost");
        return;
    }
    if (e.key > 0 && (e.key & CI_PRESS)) {           /* --press: key down now, up after x ms (repeats as Windows does) */
        int vk = e.key & 0xFFFF;
        UINT sc = MapVirtualKeyA((UINT)vk, 0);
        LPARAM ext = (vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_INSERT || vk == VK_DELETE ? 1 << 24 : 0;
        DWORD end = ci_ms() + (DWORD)e.x;
        PostMessageA(w, WM_KEYDOWN, (WPARAM)vk, 1 | (sc << 16) | ext);
        while (ci_ms() < end) {
            Sleep(33);
            if (ci_ms() < end) PostMessageA(w, WM_KEYDOWN, (WPARAM)vk, 1 | (sc << 16) | ext | 0x40000000);
        }
        PostMessageA(w, WM_KEYUP, (WPARAM)vk, 1 | (sc << 16) | ext | 0xC0000000u);
        lg("test: pressed key %d for %d ms", vk, e.x);
        return;
    }
    if (e.key > 0) {
        UINT sc = MapVirtualKeyA((UINT)e.key, 0);
        PostMessageA(w, WM_KEYDOWN, (WPARAM)e.key, 1 | (sc << 16));
        Sleep(60);
        PostMessageA(w, WM_KEYUP, (WPARAM)e.key, 1 | (sc << 16) | 0xC0000000u);
        lg("test: key %d", e.key);
        return;
    }
    g_fx = e.x; g_fy = e.y; g_fake = 1;
    LPARAM lp = client_of(e.x, e.y);
    PostMessageA(w, WM_MOUSEMOVE, 0, lp);
    if (e.key == TEST_HOVER) return;
    int right = e.key == TEST_RIGHT;
    Sleep(100);
    PostMessageA(w, right ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, right ? MK_RBUTTON : MK_LBUTTON, lp);
    Sleep(100);
    PostMessageA(w, right ? WM_RBUTTONUP : WM_LBUTTONUP, 0, lp);
    lg("test: %sclick %d,%d", right ? "right " : "", e.x, e.y);
}

static DWORD WINAPI input_thread(void *arg)
{
    UNUSED(arg);
    for (int i = 0; i < g_nin; i++) {
        while (ci_ms() < g_in[i].ms || !g_hwnd) Sleep(5);
        send_input(g_in[i]);
    }
    return 0;
}

/* Live tests have their own input source. Read a single command at a time
 * from the parent, acknowledge it on stderr and leave stdout for lg().
 * No paths in commands, and no system-wide inputs or desktop captures. */
static char live_frame[MAX_PATH];
static volatile LONG live_keys[256];

static int playtest_action(const char *line)
{
    char op[16], tail;
    int x, y;
    test_input e = {0};
    if (!strcmp(line, "frame")) {
        EnterCriticalSection(&g_cs);
        int ok = g_dd && g_dd->primary;
        if (ok) ok = save_bmp(live_frame, g_dd->primary, g_dd->dpal);
        LeaveCriticalSection(&g_cs);
        return ok;
    }
    if (!strcmp(line, "blur")) e.key = CI_UNFOCUS;
    else if (!strcmp(line, "focus")) e.key = CI_REFOCUS;
    else if (sscanf(line, "%15s %3d %c", op, &x, &tail) == 2 && x > 0 && x <= 255) {
        if (!strcmp(op, "key")) e.key = x;
        else if (!strcmp(op, "hold") || !strcmp(op, "release")) {
            InterlockedExchange(&live_keys[x], !strcmp(op, "hold"));
            return 1;
        } else return 0;
    }
    else if (sscanf(line, "%15s %4d %4d %c", op, &x, &y, &tail) == 3 &&
             x >= 0 && x < CI_W && y >= 0 && y < CI_H) {
        e.x = x; e.y = y;
        if (!strcmp(op, "hover")) e.key = TEST_HOVER;
        else if (!strcmp(op, "right")) e.key = TEST_RIGHT;
        else if (!strcmp(op, "double")) e.key = CI_DCLICK;
        else if (strcmp(op, "click")) return 0;
    } else return 0;
    send_input(e);
    return 1;
}

static DWORD WINAPI playtest_thread(void *unused)
{
    UNUSED(unused);
    char line[80];
    while (!g_hwnd) Sleep(10);
    fprintf(stderr, "playtest ready\n");
    fflush(stderr);
    while (fgets(line, sizeof line, stdin)) {
        char *end = strchr(line, '\n');
        int ok = 0;
        if (end) {
            line[strcspn(line, "\r\n")] = 0;
            if (!strcmp(line, "close")) break;
            ok = playtest_action(line);
        } else {
            int c;
            do { c = fgetc(stdin); } while (c != '\n' && c != EOF);
        }
        fprintf(stderr, "playtest %s %lu\n", ok ? "ok" : "error", (unsigned long)ci_ms());
        fflush(stderr);
    }
    PostMessageA(g_hwnd, WM_CLOSE, 0, 0);
    return 0;
}

int ci_playtest(const char *file)
{
    DWORD n = GetFullPathNameA(file, MAX_PATH, live_frame, NULL);
    if (!n || n >= MAX_PATH || g_scripted) return 0;
    g_scripted = 1;
    HANDLE t = CreateThread(NULL, 0, playtest_thread, NULL, 0, NULL);
    if (!t) return 0;
    CloseHandle(t);
    return 1;
}

void ci_input_at(DWORD ms, int key, int x, int y)
{
    if (g_nin == 64) return;
    int i = g_nin;                              /* kept in time order (all are given before the game starts) */
    for (; i > 0 && g_in[i - 1].ms > ms; i--) g_in[i] = g_in[i - 1];
    g_in[i].ms = ms; g_in[i].key = key; g_in[i].x = x; g_in[i].y = y;
    g_scripted = 1;
    if (g_nin++ == 0) CloseHandle(CreateThread(NULL, 0, input_thread, NULL, 0, NULL));
}

/* The game's window is a full-screen 640 x 480 pop-up on the real thing, so its rectangle is the game's screen.
 * The game uses it as the drawing area of some pages (the credits pages: 0x445221, 0x4452A4); our window's
 * place on the desktop put those pages off the screen. */
BOOL WINAPI ci_GetWindowRect(HWND w, RECT *r)
{
    if (w && w == g_hwnd) { SetRect(r, 0, 0, CI_W, CI_H); return TRUE; }
    return GetWindowRect(w, r);
}

/* --hold FROM:TO:VK: the game's GetKeyState / GetAsyncKeyState see VK held down from FROM to TO ms (tests; the
 * hidden combinations such as Shift + click on Credits read the key state, which posted messages don't set). */
static struct { DWORD from, to; int vk; } g_hold[8];
static int g_nhold;

void ci_hold_key(DWORD from, DWORD to, int vk)
{
    if (g_nhold == 8) return;
    g_hold[g_nhold].from = from; g_hold[g_nhold].to = to; g_hold[g_nhold].vk = vk;
    g_nhold++;
    g_scripted = 1;
}

static int held(int vk)
{
    if (live_frame[0]) {
        if (vk == VK_SHIFT && (live_keys[VK_LSHIFT] || live_keys[VK_RSHIFT])) return 1;
        if (vk == VK_CONTROL && (live_keys[VK_LCONTROL] || live_keys[VK_RCONTROL])) return 1;
        return (unsigned)vk < 256 && live_keys[vk];
    }
    DWORD now = ci_ms();
    for (int i = 0; i < g_nhold; i++)
        if (g_hold[i].from <= now && now < g_hold[i].to &&
            (g_hold[i].vk == vk || (vk == VK_SHIFT && (g_hold[i].vk == VK_LSHIFT || g_hold[i].vk == VK_RSHIFT)) ||
             (vk == VK_CONTROL && (g_hold[i].vk == VK_LCONTROL || g_hold[i].vk == VK_RCONTROL))))
            return 1;
    return 0;
}

SHORT WINAPI ci_GetKeyState(int vk)
{
    if (held(vk)) return (SHORT)-32768;
    return live_frame[0] ? 0 : GetKeyState(vk);
}

/* GetAsyncKeyState reads the keyboard whatever window is active: Mutant reads all its keys this way, so typing in
 * another window would play the game.  Ours: no keys while the game's window isn't the active one. */
SHORT WINAPI ci_GetAsyncKeyState(int vk)
{
    if (held(vk)) return (SHORT)-32768;
    if (live_frame[0] || (g_hwnd && !g_scripted && GetForegroundWindow() != g_hwnd)) return 0;
    return GetAsyncKeyState(vk);
}

BOOL WINAPI ci_GetCursorPos(POINT *p)
{
    if (ci_mouse_relative) { p->x = g_rel_gx; p->y = g_rel_gy; return TRUE; }
    if (g_fake) { p->x = g_fx; p->y = g_fy; return TRUE; }
    if (!GetCursorPos(p)) return FALSE;
    if (g_hwnd) {
        ScreenToClient(g_hwnd, p);
        to_game(&p->x, &p->y);
    }
    return TRUE;
}

/* The window's name and icons: the game's whole name, and for each place (title bar, taskbar and Alt+Tab) the picture of
 * the right size.  Without --icon the game's own icon stays. */
char ci_icon_path[MAX_PATH];

static void name_window(HWND w)
{
    SetWindowTextA(w, ci_window_title);
    for (int big = 0; big < 2 && ci_icon_path[0]; big++) {
        int n = GetSystemMetrics(big ? SM_CXICON : SM_CXSMICON);
        HANDLE i = LoadImageA(NULL, ci_icon_path, IMAGE_ICON, n, n, LR_LOADFROMFILE);
        if (i) SendMessageA(w, WM_SETICON, big ? ICON_BIG : ICON_SMALL, (LPARAM)i);
        else lg("icon %s (%d): error %lu", ci_icon_path, n, GetLastError());
    }
}

/* the game asks for a full-screen top-most pop-up; we make it an ordinary window, the largest whole multiple
 * of 640 x 480 that fits the desktop's work area (at least 1x), centred */
static void make_window(HWND w)
{
    RECT wa;
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    DWORD style = WIN_STYLE;
    int k = 1;
    for (;;) {
        RECT r = {0, 0, CI_W * (k + 1), CI_H * (k + 1)};
        AdjustWindowRectEx(&r, style, FALSE, 0);
        if (r.right - r.left > wa.right - wa.left || r.bottom - r.top > wa.bottom - wa.top) break;
        k++;
    }
    RECT r = {0, 0, CI_W * k, CI_H * k};
    AdjustWindowRectEx(&r, style, FALSE, 0);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    SetWindowLongA(w, GWL_STYLE, (LONG)style);
    SetWindowLongA(w, GWL_EXSTYLE, 0);
    SetWindowPos(w, HWND_NOTOPMOST, wa.left + (wa.right - wa.left - ww) / 2, wa.top + (wa.bottom - wa.top - wh) / 2,
                 ww, wh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    lg("window made %d x %d (picture %dx)", ww, wh, k);
    name_window(w);
    enable_close(w);
    lg("Close in the system menu: %s", GetMenuState(GetSystemMenu(w, FALSE), SC_CLOSE, MF_BYCOMMAND) & MF_GRAYED
       ? "still greyed" : "enabled");
    if (ci_setting_get("fullscreen", 0)) set_fullscreen(w, 1);    /* as it was left last time */
}

/* --- stubs for what isn't needed yet ------------------------------------------------------------------------ */

static void unimpl(const char *n) { lg("ddraw %s: unimplemented", n); }
#define U0(N) static HRESULT WINAPI N(void *t) { UNUSED(t); unimpl(#N); return E_NOTIMPL; }
#define U1(N) static HRESULT WINAPI N(void *t, DWORD a) { UNUSED(t); UNUSED(a); unimpl(#N); return E_NOTIMPL; }
#define U2(N) static HRESULT WINAPI N(void *t, DWORD a, DWORD b) { UNUSED(t); UNUSED(a); UNUSED(b); unimpl(#N); return E_NOTIMPL; }
#define U3(N) static HRESULT WINAPI N(void *t, DWORD a, DWORD b, DWORD c) { UNUSED(t); UNUSED(a); UNUSED(b); UNUSED(c); unimpl(#N); return E_NOTIMPL; }
#define U4(N) static HRESULT WINAPI N(void *t, DWORD a, DWORD b, DWORD c, DWORD d) { UNUSED(t); UNUSED(a); UNUSED(b); UNUSED(c); UNUSED(d); unimpl(#N); return E_NOTIMPL; }
#define U5(N) static HRESULT WINAPI N(void *t, DWORD a, DWORD b, DWORD c, DWORD d, DWORD e) { UNUSED(t); UNUSED(a); UNUSED(b); UNUSED(c); UNUSED(d); UNUSED(e); unimpl(#N); return E_NOTIMPL; }

U0(dd_Compact) U2(dd_DuplicateSurface) U4(dd_EnumSurfaces) U2(dd_GetFourCCCodes) U1(dd_GetGDISurface)
U1(dd_GetScanLine) U1(dd_Initialize)
U1(s_AddOverlayDirtyRect) U3(s_BltBatch) U2(s_DeleteAttachedSurface)
U2(s_EnumAttachedSurfaces) U3(s_EnumOverlayZOrders) U2(s_GetOverlayPosition) U2(s_Initialize)
U2(s_SetOverlayPosition) U5(s_UpdateOverlay) U1(s_UpdateOverlayDisplay) U2(s_UpdateOverlayZOrder)
U3(p_Initialize) U3(c_GetClipList) U2(c_Initialize) U2(c_SetClipList)

/* --- palettes ------------------------------------------------------------------------------------------------ */

static void *vt_pal[7];

static HRESULT WINAPI p_QueryInterface(pal *p, const GUID *iid, void **out) { UNUSED(p); UNUSED(iid); *out = NULL; return E_NOINTERFACE; }
static ULONG WINAPI p_AddRef(pal *p) { return (ULONG)InterlockedIncrement(&p->ref); }
static ULONG WINAPI p_Release(pal *p)
{
    LONG n = InterlockedDecrement(&p->ref);
    if (!n) { if (g_dd && g_dd->dpal == p) g_dd->dpal = NULL; free(p); }
    return (ULONG)n;
}
static HRESULT WINAPI p_GetCaps(pal *p, DWORD *caps) { *caps = p->caps; return DD_OK; }
static HRESULT WINAPI p_GetEntries(pal *p, DWORD flags, DWORD base, DWORD n, PALETTEENTRY *e)
{
    UNUSED(flags);
    FIRST("Palette::GetEntries");
    if (ddt()) lg("dd Palette::GetEntries base %lu n %lu from %p", (unsigned long)base, (unsigned long)n, _ReturnAddress());
    if (base > 256 || n > 256 - base) return DDERR_INVALIDPARAMS;
    memcpy(e, p->e + base, n * sizeof *e);
    return DD_OK;
}
static HRESULT WINAPI p_SetEntries(pal *p, DWORD flags, DWORD base, DWORD n, const PALETTEENTRY *e)
{
    UNUSED(flags);
    FIRST("Palette::SetEntries");
    InterlockedIncrement(&g_cnt[CNT_PALETTE]);
    if (ddt()) {
        const PALETTEENTRY *q = e + (n > 60 ? 60 - 0 : 0);
        lg("dd Palette::SetEntries %s base %lu n %lu flags %#lx; [1] %d,%d,%d [60] %d,%d,%d [200] %d,%d,%d from %p", (g_dd && g_dd->dpal == p) ? "display" : "other",
           (unsigned long)base, (unsigned long)n, (unsigned long)flags, n > 1 ? e[1].peRed : -1, n > 1 ? e[1].peGreen : -1, n > 1 ? e[1].peBlue : -1,
           q->peRed, q->peGreen, q->peBlue, n > 200 ? e[200].peRed : -1, n > 200 ? e[200].peGreen : -1, n > 200 ? e[200].peBlue : -1, _ReturnAddress());
    }
    if (base > 256 || n > 256 - base) return DDERR_INVALIDPARAMS;
    EnterCriticalSection(&g_cs);
    memcpy(p->e + base, e, n * sizeof *e);
    pal_lock_ends(p);
    LeaveCriticalSection(&g_cs);
    if (g_dd && g_dd->dpal == p) InterlockedExchange(&g_dirty, 1);
    return DD_OK;
}

/* --- clippers (kept, not used for drawing: the window is ours) ---------------------------------------------- */

static void *vt_clip[9];

static HRESULT WINAPI c_QueryInterface(clip *c, const GUID *iid, void **out) { UNUSED(c); UNUSED(iid); *out = NULL; return E_NOINTERFACE; }
static ULONG WINAPI c_AddRef(clip *c) { return (ULONG)InterlockedIncrement(&c->ref); }
static ULONG WINAPI c_Release(clip *c) { LONG n = InterlockedDecrement(&c->ref); if (!n) free(c); return (ULONG)n; }
static HRESULT WINAPI c_GetHWnd(clip *c, HWND *w) { *w = c->hwnd; return DD_OK; }
static HRESULT WINAPI c_IsClipListChanged(clip *c, BOOL *b) { UNUSED(c); *b = FALSE; return DD_OK; }
static HRESULT WINAPI c_SetHWnd(clip *c, DWORD flags, HWND w) { UNUSED(flags); FIRST("Clipper::SetHWnd"); c->hwnd = w; return DD_OK; }

/* --- surfaces ------------------------------------------------------------------------------------------------ */

static void *vt_surf[36];

static const char *sname(const void *v)         /* "screen", "back1", "back2" or the pointer */
{
    static char buf[4][24]; static LONG k;
    const surf *s = v;
    if (!s) return "-";
    if (s->caps & DDSCAPS_PRIMARYSURFACE) return "screen";
    int i = 1;
    for (const surf *p = s->front ? s->front->back : NULL; p; p = p->back, i++)
        if (p == s) { char *b = buf[InterlockedIncrement(&k) & 3]; _snprintf(b, 24, "back%d", i); return b; }
    char *b = buf[InterlockedIncrement(&k) & 3]; _snprintf(b, 24, "%p", v); return b;
}

static surf *surf_new(int w, int h, DWORD caps)
{
    surf *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    info bi;
    s->vt = vt_surf; s->ref = 1; s->w = w; s->h = h; s->pitch = (w * (int)sizeof(pixel) + 3) & ~3; s->caps = caps;
    surface_info(&bi, s, g_dd ? g_dd->dpal : NULL);
    s->dib = CreateDIBSection(NULL, (BITMAPINFO *)&bi, DIB_RGB_COLORS, (void **)&s->bits, NULL, 0);
    if (!s->dib) { free(s); return NULL; }
    return s;
}

static void surf_free(surf *s)
{
    if (s->dc) { SelectObject(s->dc, s->dc_old); DeleteDC(s->dc); }
    DeleteObject(s->dib);
    if (s->pal) p_Release(s->pal);
    free(s);
}

static void fill_desc(const surf *s, DDSURFACEDESC *d)
{
    DWORD size = d->dwSize ? d->dwSize : sizeof *d;
    memset(d, 0, size < sizeof *d ? size : sizeof *d);
    d->dwSize = size;
    d->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
    d->dwWidth = (DWORD)s->w; d->dwHeight = (DWORD)s->h; d->lPitch = s->pitch;
    d->ddsCaps.dwCaps = s->caps;
    pixel_format(&d->ddpfPixelFormat);
    if (s->nback) { d->dwFlags |= DDSD_BACKBUFFERCOUNT; d->dwBackBufferCount = (DWORD)s->nback; }
    if (s->has_ckey) { d->dwFlags |= DDSD_CKSRCBLT; d->ddckCKSrcBlt.dwColorSpaceLowValue = d->ddckCKSrcBlt.dwColorSpaceHighValue = s->ckey; }
}

static HRESULT WINAPI s_QueryInterface(surf *s, const GUID *iid, void **out) { UNUSED(s); UNUSED(iid); *out = NULL; FIRST("Surface::QueryInterface"); return E_NOINTERFACE; }
static ULONG WINAPI s_AddRef(surf *s) { return (ULONG)InterlockedIncrement(&s->ref); }
/* Small Soldiers creates the back buffer separately, then attaches it.
 * Keep one reference until the primary is released, like the implicit chain. */
static HRESULT WINAPI s_AddAttachedSurface(surf *s, surf *b)
{
    FIRST("Surface::AddAttachedSurface");
    if (!b || b == s || s->back || s->front || b->back || b->front ||
        !(s->caps & DDSCAPS_PRIMARYSURFACE) || b->w != s->w || b->h != s->h)
        return DDERR_CANNOTATTACHSURFACE;
    s_AddRef(b);
    s->back = b;
    s->nback = 1;
    b->front = s;
    b->caps |= DDSCAPS_BACKBUFFER | DDSCAPS_FLIP;
    s->caps |= DDSCAPS_FRONTBUFFER | DDSCAPS_FLIP;
    return DD_OK;
}

static ULONG WINAPI s_Release(surf *s)
{
    LONG n = InterlockedDecrement(&s->ref);
    if (n) return (ULONG)n;
    if (s->front) {                                 /* a back buffer let go before its primary: unlink it */
        for (surf *p = s->front; p; p = p->back) if (p->back == s) { p->back = s->back; break; }
        s->front->nback--;
    } else {                                        /* a primary: the chain's buffers go with it */
        for (surf *b = s->back, *nx; b; b = nx) {
            nx = b->back; b->front = NULL; b->back = NULL;
            if (!InterlockedDecrement(&b->ref)) surf_free(b);
        }
    }
    if (g_dd && g_dd->primary == s) { EnterCriticalSection(&g_cs); g_dd->primary = NULL; LeaveCriticalSection(&g_cs); }
    surf_free(s);
    return 0;
}

/* clip a w x h copy from (sx, sy) to (dx, dy) to both surfaces */
static int clip_copy(const surf *d, const surf *s, LONG *dx, LONG *dy, LONG *sx, LONG *sy, LONG *w, LONG *h)
{
    if (*sx < 0) { *dx -= *sx; *w += *sx; *sx = 0; }
    if (*sy < 0) { *dy -= *sy; *h += *sy; *sy = 0; }
    if (*dx < 0) { *sx -= *dx; *w += *dx; *dx = 0; }
    if (*dy < 0) { *sy -= *dy; *h += *dy; *dy = 0; }
    if (*sx + *w > s->w) *w = s->w - *sx;
    if (*sy + *h > s->h) *h = s->h - *sy;
    if (*dx + *w > d->w) *w = d->w - *dx;
    if (*dy + *h > d->h) *h = d->h - *dy;
    return *w > 0 && *h > 0;
}

static void copy_rect(surf *d, const surf *s, LONG dx, LONG dy, LONG sx, LONG sy, LONG w, LONG h, int key, DWORD k)
{
    if (!clip_copy(d, s, &dx, &dy, &sx, &sy, &w, &h)) return;
    for (LONG y = 0; y < h; y++) {
        pixel *o = pixels(d, dy + y) + dx;
        const pixel *i = pixels(s, sy + y) + sx;
        if (!key) { memmove(o, i, (size_t)w * sizeof *o); continue; }
        for (LONG x = 0; x < w; x++) if (i[x] != (pixel)k) o[x] = i[x];
    }
}

static HRESULT WINAPI s_Blt(surf *d, RECT *dr, surf *s, RECT *sr, DWORD flags, DDBLTFX *fx)
{
    FIRST("Surface::Blt");
    InterlockedIncrement(&g_cnt[(d->caps & DDSCAPS_PRIMARYSURFACE) ? CNT_BLT_PRIMARY : CNT_BLT]);
    if (ddt()) lg("dd Blt %s <- %s flags %#lx dr %ld,%ld,%ld,%ld sr %ld,%ld,%ld,%ld", sname(d), sname(s), (unsigned long)flags, dr ? dr->left : -1, dr ? dr->top : -1, dr ? dr->right : -1, dr ? dr->bottom : -1, sr ? sr->left : -1, sr ? sr->top : -1, sr ? sr->right : -1, sr ? sr->bottom : -1);
    RECT D = dr ? *dr : (RECT){0, 0, d->w, d->h};
    GdiFlush();
    if (flags & DDBLT_COLORFILL) {
        pixel c = fx ? (pixel)fx->dwFillColor : 0;
        LONG l = max(D.left, 0), t = max(D.top, 0), r = min(D.right, d->w), b = min(D.bottom, d->h);
        for (LONG y = t; y < b; y++) if (r > l) {
            pixel *row = pixels(d, y);
            for (LONG x = l; x < r; x++) row[x] = c;
        }
        dirty(d);
        return DD_OK;
    }
    if (!s) { lg("ddraw Surface::Blt: flags %#lx without a source: unimplemented", (unsigned long)flags); return DD_OK; }
    RECT S = sr ? *sr : (RECT){0, 0, s->w, s->h};
    int key = 0;
    DWORD k = 0;
    if (flags & DDBLT_KEYSRCOVERRIDE) { key = 1; k = fx ? fx->ddckSrcColorkey.dwColorSpaceLowValue : 0; }
    else if ((flags & DDBLT_KEYSRC) && s->has_ckey) { key = 1; k = s->ckey; }
    if (flags & ~(DDBLT_WAIT | DDBLT_KEYSRC | DDBLT_KEYSRCOVERRIDE | DDBLT_ASYNC)) {
        static int said;
        if (!said) { said = 1; lg("ddraw Surface::Blt: flags %#lx partly unimplemented", (unsigned long)flags); }
    }
    LONG dw = D.right - D.left, dh = D.bottom - D.top, sw = S.right - S.left, sh = S.bottom - S.top;
    if (dw == sw && dh == sh) {
        copy_rect(d, s, D.left, D.top, S.left, S.top, dw, dh, key, k);
    } else if (dw > 0 && dh > 0 && sw > 0 && sh > 0) {          /* stretch, nearest pixel */
        for (LONG y = max(D.top, 0); y < min(D.bottom, d->h); y++) {
            LONG yy = S.top + (y - D.top) * sh / dh;
            if (yy < 0 || yy >= s->h) continue;
            for (LONG x = max(D.left, 0); x < min(D.right, d->w); x++) {
                LONG xx = S.left + (x - D.left) * sw / dw;
                if (xx < 0 || xx >= s->w) continue;
                pixel c = pixels(s, yy)[xx];
                if (!key || c != (pixel)k) pixels(d, y)[x] = c;
            }
        }
    }
    dirty(d);
    return DD_OK;
}

static HRESULT WINAPI s_BltFast(surf *d, DWORD x, DWORD y, surf *s, RECT *sr, DWORD trans)
{
    FIRST("Surface::BltFast");
    InterlockedIncrement(&g_cnt[(d->caps & DDSCAPS_PRIMARYSURFACE) ? CNT_BLTFAST_PRIMARY : CNT_BLTFAST]);
    if (ddt()) lg("dd BltFast %s <- %s at %lu,%lu sr %ld,%ld,%ld,%ld trans %#lx", sname(d), sname(s), (unsigned long)x, (unsigned long)y, sr ? sr->left : -1, sr ? sr->top : -1, sr ? sr->right : -1, sr ? sr->bottom : -1, (unsigned long)trans);
    if (!s) return DDERR_INVALIDPARAMS;
    RECT S = sr ? *sr : (RECT){0, 0, s->w, s->h};
    GdiFlush();
    int key = (trans & DDBLTFAST_SRCCOLORKEY) && s->has_ckey;
    if (trans & DDBLTFAST_DESTCOLORKEY) { static int said; if (!said) { said = 1; lg("ddraw Surface::BltFast: dest colour key unimplemented"); } }
    copy_rect(d, s, (LONG)x, (LONG)y, S.left, S.top, S.right - S.left, S.bottom - S.top, key, s->ckey);
    dirty(d);
    return DD_OK;
}

/* The display's refresh, as DirectDraw's flip sees it: 60 Hz (the game's 640 x 480 mode).  A flip is shown at
 * a refresh, one flip per refresh; a Flip call waits while an earlier flip is still waiting for its refresh
 * (with 2 back buffers the game draws the next frame meanwhile).  So the game runs at most 60 frames a second,
 * as on the real thing. */
static double g_qpf, g_shown;               /* ticks per second; the refresh number the last flip is shown at */

static double now_refresh(void)
{
    LARGE_INTEGER c;
    if (g_qpf == 0) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); g_qpf = (double)f.QuadPart; }
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 60.0 / g_qpf;
}

static void wait_refresh(double until)
{
    for (;;) {
        double left = (until - now_refresh()) * 1000.0 / 60.0;     /* ms */
        if (left <= 0) return;
        if (left > 2) Sleep((DWORD)(left - 1.5));
        else SwitchToThread();
    }
}

static HRESULT WINAPI s_Flip(surf *s, surf *target, DWORD flags)
{
    UNUSED(target);
    FIRST("Surface::Flip");
    InterlockedIncrement(&g_cnt[CNT_FLIP]);
    if (ddt()) lg("dd Flip %s flags %#lx", sname(s), (unsigned long)flags);
    if (!s->back) return DDERR_NOTFLIPPABLE;
    double t = now_refresh();
    if (g_shown > t) {                                  /* the last flip still waits for its refresh */
        if (!(flags & DDFLIP_WAIT)) return DDERR_WASSTILLDRAWING;
        wait_refresh(g_shown);
        t = now_refresh();
    }
    double next = ceil(t);
    g_shown = next > g_shown + 1 ? next : g_shown + 1;
    {   /* the log: the flip rate, every 10 s while the game flips */
        static double t0; static int n;
        if (!n) t0 = t;
        if (++n > 1 && t - t0 >= 600) { lg("ddraw: %.1f flips a second", (n - 1) * 60.0 / (t - t0)); n = 0; }
    }
    GdiFlush();
    /* rotate the memory round the chain, as DirectDraw does: the primary shows what the back buffer held, each
       back buffer takes the next one's, and the last gets the old front picture */
    EnterCriticalSection(&g_cs);
    BYTE *bits = s->bits; HBITMAP dib = s->dib;
    surf *p = s;
    for (; p->back; p = p->back) { p->bits = p->back->bits; p->dib = p->back->dib; }
    p->bits = bits; p->dib = dib;
    LeaveCriticalSection(&g_cs);
    dirty(s);
    return DD_OK;
}

static HRESULT WINAPI s_GetAttachedSurface(surf *s, DDSCAPS *caps, surf **out)
{
    FIRST("Surface::GetAttachedSurface");
    if ((caps->dwCaps & (DDSCAPS_BACKBUFFER | DDSCAPS_FLIP)) && s->back) { s_AddRef(s->back); *out = s->back; return DD_OK; }
    lg("ddraw Surface::GetAttachedSurface(caps %#lx): none", (unsigned long)caps->dwCaps);
    *out = NULL;
    return DDERR_NOTFOUND;
}

static HRESULT WINAPI s_GetBltStatus(surf *s, DWORD f) { UNUSED(s); UNUSED(f); return DD_OK; }
static HRESULT WINAPI s_GetFlipStatus(surf *s, DWORD f) { UNUSED(s); UNUSED(f); return DD_OK; }
static HRESULT WINAPI s_GetCaps(surf *s, DDSCAPS *c) { c->dwCaps = s->caps; return DD_OK; }
static HRESULT WINAPI s_GetClipper(surf *s, void **c) { UNUSED(s); *c = NULL; return DDERR_NOCLIPPERATTACHED; }
static HRESULT WINAPI s_SetClipper(surf *s, void *c) { UNUSED(s); UNUSED(c); FIRST("Surface::SetClipper"); return DD_OK; }

static HRESULT WINAPI s_GetColorKey(surf *s, DWORD flags, DDCOLORKEY *k)
{
    if (!(flags & DDCKEY_SRCBLT) || !s->has_ckey) return DDERR_NOCOLORKEY;
    k->dwColorSpaceLowValue = k->dwColorSpaceHighValue = s->ckey;
    return DD_OK;
}

static HRESULT WINAPI s_SetColorKey(surf *s, DWORD flags, DDCOLORKEY *k)
{
    FIRST("Surface::SetColorKey");
    if (flags & DDCKEY_SRCBLT) {
        s->has_ckey = k != NULL;
        if (k) s->ckey = k->dwColorSpaceLowValue;
        return DD_OK;
    }
    lg("ddraw Surface::SetColorKey(flags %#lx): only source blit keys are done", (unsigned long)flags);
    return DD_OK;
}

static HRESULT WINAPI s_GetDC(surf *s, HDC *out)
{
    FIRST("Surface::GetDC");
    InterlockedIncrement(&g_cnt[(s->caps & DDSCAPS_PRIMARYSURFACE) ? CNT_GETDC_PRIMARY : CNT_GETDC]);
    if (s->dc) return DDERR_DCALREADYCREATED;
    s->dc = CreateCompatibleDC(NULL);
    s->dc_old = SelectObject(s->dc, s->dib);
#ifndef CB_SOLDIERS
    RGBQUAD q[256];
    fill_quads(q, s->pal ? s->pal : g_dd ? g_dd->dpal : NULL);
    SetDIBColorTable(s->dc, 0, 256, q);
#endif
    *out = s->dc;
    return DD_OK;
}

static HRESULT WINAPI s_ReleaseDC(surf *s, HDC dc)
{
    UNUSED(dc);
    if (!s->dc) return DDERR_NODC;
    GdiFlush();
    SelectObject(s->dc, s->dc_old);
    DeleteDC(s->dc);
    s->dc = NULL;
    dirty(s);
    return DD_OK;
}

static HRESULT WINAPI s_GetPalette(surf *s, pal **out)
{
    if (!s->pal) { *out = NULL; return DDERR_NOPALETTEATTACHED; }
    p_AddRef(s->pal);
    *out = s->pal;
    return DD_OK;
}

static HRESULT WINAPI s_SetPalette(surf *s, pal *p)
{
    FIRST("Surface::SetPalette");
    if (p) p_AddRef(p);
    if (s->pal) p_Release(s->pal);
    s->pal = p;
    if ((s->caps & DDSCAPS_PRIMARYSURFACE) && g_dd) {
        EnterCriticalSection(&g_cs);
        g_dd->dpal = p;
        LeaveCriticalSection(&g_cs);
        InterlockedExchange(&g_dirty, 1);
    }
    return DD_OK;
}

static HRESULT WINAPI s_GetPixelFormat(surf *s, DDPIXELFORMAT *pf)
{
    UNUSED(s);
    pixel_format(pf);
    return DD_OK;
}

static HRESULT WINAPI s_GetSurfaceDesc(surf *s, DDSURFACEDESC *d) { fill_desc(s, d); return DD_OK; }
static HRESULT WINAPI s_IsLost(surf *s) { UNUSED(s); return DD_OK; }
static HRESULT WINAPI s_Restore(surf *s) { UNUSED(s); return DD_OK; }

static HRESULT WINAPI s_Lock(surf *s, RECT *r, DDSURFACEDESC *d, DWORD flags, HANDLE ev)
{
    UNUSED(flags); UNUSED(ev);
    FIRST("Surface::Lock");
    InterlockedIncrement(&g_cnt[(s->caps & DDSCAPS_PRIMARYSURFACE) ? CNT_LOCK_PRIMARY : CNT_LOCK]);
    if (ddt()) lg("dd Lock %s r %ld,%ld,%ld,%ld flags %#lx", sname(s), r ? r->left : -1, r ? r->top : -1, r ? r->right : -1, r ? r->bottom : -1, (unsigned long)flags);
    GdiFlush();
    fill_desc(s, d);
    d->dwFlags |= DDSD_LPSURFACE;
    d->lpSurface = r ? pixels(s, r->top) + r->left : pixels(s, 0);
    return DD_OK;
}

static HRESULT WINAPI s_Unlock(surf *s, void *p) { UNUSED(p); dirty(s); return DD_OK; }

/* --- the DirectDraw object ------------------------------------------------------------------------------------ */

static void *vt_dd1[23], *vt_dd2[24];

static dd *DD(face *f) { return f->dd; }

static HRESULT WINAPI dd_QueryInterface(face *f, const GUID *iid, void **out)
{
    dd *d = DD(f);
    if (!memcmp(iid, &IID_DD2, sizeof *iid)) { *out = &d->f2; InterlockedIncrement(&d->ref); lg("ddraw QueryInterface(IDirectDraw2)"); return DD_OK; }
    if (!memcmp(iid, &IID_DD1, sizeof *iid) || !memcmp(iid, &IID_UNK, sizeof *iid)) { *out = &d->f1; InterlockedIncrement(&d->ref); return DD_OK; }
    lg("ddraw QueryInterface({%08lX-...}): no", (unsigned long)iid->Data1);
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG WINAPI dd_AddRef(face *f) { return (ULONG)InterlockedIncrement(&DD(f)->ref); }
static ULONG WINAPI dd_Release(face *f) { LONG n = InterlockedDecrement(&DD(f)->ref); if (!n) lg("ddraw released"); return (ULONG)n; }

static HRESULT WINAPI dd_CreateClipper(face *f, DWORD flags, clip **out, void *outer)
{
    UNUSED(f); UNUSED(flags); UNUSED(outer);
    FIRST("CreateClipper");
    clip *c = calloc(1, sizeof *c);
    if (!c) return DDERR_OUTOFMEMORY;
    c->vt = vt_clip; c->ref = 1;
    *out = c;
    return DD_OK;
}

static HRESULT WINAPI dd_CreatePalette(face *f, DWORD flags, const PALETTEENTRY *e, pal **out, void *outer)
{
    UNUSED(f); UNUSED(outer);
    lg("ddraw CreatePalette(flags %#lx)", (unsigned long)flags);
    pal *p = calloc(1, sizeof *p);
    if (!p) return DDERR_OUTOFMEMORY;
    p->vt = vt_pal; p->ref = 1; p->caps = flags | DDPCAPS_8BIT;
    if (e) memcpy(p->e, e, sizeof p->e);
    pal_lock_ends(p);
    *out = p;
    return DD_OK;
}

static HRESULT WINAPI dd_CreateSurface(face *f, DDSURFACEDESC *desc, surf **out, void *outer)
{
    UNUSED(outer);
    dd *d = DD(f);
    DWORD caps = (desc->dwFlags & DDSD_CAPS) ? desc->ddsCaps.dwCaps : 0;
    int w, h;
    if (caps & DDSCAPS_PRIMARYSURFACE) { w = CI_W; h = CI_H; }
    else {
        w = (desc->dwFlags & DDSD_WIDTH) ? (int)desc->dwWidth : 0;
        h = (desc->dwFlags & DDSD_HEIGHT) ? (int)desc->dwHeight : 0;
    }
    if ((desc->dwFlags & DDSD_PIXELFORMAT) && desc->ddpfPixelFormat.dwRGBBitCount != BPP)
        lg("ddraw CreateSurface: a %lu-bit pixel format asked for; ours are %d-bit", (unsigned long)desc->ddpfPixelFormat.dwRGBBitCount, BPP);
    if (w <= 0 || h <= 0) { lg("ddraw CreateSurface: no size (flags %#lx caps %#lx)", (unsigned long)desc->dwFlags, (unsigned long)caps); return DDERR_INVALIDPARAMS; }
    surf *s = surf_new(w, h, caps | ((caps & DDSCAPS_PRIMARYSURFACE) ? DDSCAPS_VISIBLE | DDSCAPS_FRONTBUFFER : 0));
    if (!s) return DDERR_OUTOFMEMORY;
    if (desc->dwFlags & DDSD_CKSRCBLT) { s->has_ckey = 1; s->ckey = desc->ddckCKSrcBlt.dwColorSpaceLowValue; }
    if ((caps & DDSCAPS_PRIMARYSURFACE) && (desc->dwFlags & DDSD_BACKBUFFERCOUNT) && desc->dwBackBufferCount) {
        surf *last = s;
        DWORD bcaps = (caps & ~(DDSCAPS_PRIMARYSURFACE | DDSCAPS_FRONTBUFFER | DDSCAPS_VISIBLE)) | DDSCAPS_FLIP;
        for (DWORD i = 0; i < desc->dwBackBufferCount && i < 3; i++) {
            surf *b = surf_new(w, h, bcaps | (i == 0 ? DDSCAPS_BACKBUFFER : 0));
            if (!b) break;
            b->front = s; last->back = b; last = b; s->nback++;
        }
        s->caps |= DDSCAPS_FLIP;
        lg("ddraw CreateSurface: %d back buffer%s", s->nback, s->nback == 1 ? "" : "s");
    }
    if (caps & DDSCAPS_PRIMARYSURFACE) { EnterCriticalSection(&g_cs); d->primary = s; LeaveCriticalSection(&g_cs); }
    lg("ddraw CreateSurface(%d x %d, caps %#lx%s%s) = %p", w, h, (unsigned long)caps, s->back ? ", back buffer" : "",
       s->has_ckey ? ", colour key" : "", (void *)s);
    *out = s;
    return DD_OK;
}

static void mode_desc(DDSURFACEDESC *d)
{
    DWORD size = d->dwSize ? d->dwSize : sizeof *d;
    memset(d, 0, size < sizeof *d ? size : sizeof *d);
    d->dwSize = size;
    d->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
    d->dwWidth = CI_W; d->dwHeight = CI_H; d->lPitch = CI_W * sizeof(pixel); d->dwRefreshRate = 60;
    pixel_format(&d->ddpfPixelFormat);
}

static HRESULT WINAPI dd_EnumDisplayModes(face *f, DWORD flags, DDSURFACEDESC *want, void *ctx,
                                          HRESULT (WINAPI *cb)(DDSURFACEDESC *, void *))
{
    UNUSED(f); UNUSED(flags); UNUSED(want);
    FIRST("EnumDisplayModes");
    DDSURFACEDESC d;
    d.dwSize = sizeof d;
    mode_desc(&d);
    cb(&d, ctx);
    return DD_OK;
}

static HRESULT WINAPI dd_FlipToGDISurface(face *f) { UNUSED(f); FIRST("FlipToGDISurface"); return DD_OK; }

static HRESULT WINAPI dd_GetCaps(face *f, DDCAPS *drv, DDCAPS *hel)
{
    UNUSED(f);
    FIRST("GetCaps");
    DDCAPS *c[2] = {drv, hel};
    for (int i = 0; i < 2; i++) {
        if (!c[i]) continue;
        /* IDirectDraw2 callers pass the older, shorter structure (364 bytes
         * in Small Soldiers). The current SDK's ddsCaps is past its end.
         * Use the original field in the common prefix and copy only what fits. */
        DDCAPS_DX5 caps = {0};
        caps.dwSize = c[i]->dwSize ? c[i]->dwSize : sizeof caps;
        caps.dwCaps = DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_BLTSTRETCH | DDCAPS_COLORKEY | DDCAPS_PALETTE;
        caps.dwCKeyCaps = DDCKEYCAPS_SRCBLT;
        caps.dwPalCaps = DDPCAPS_8BIT | DDPCAPS_ALLOW256;
        caps.dwVidMemTotal = caps.dwVidMemFree = 64u << 20;
        caps.ddsCaps.dwCaps = DDSCAPS_BACKBUFFER | DDSCAPS_FLIP | DDSCAPS_FRONTBUFFER | DDSCAPS_OFFSCREENPLAIN |
                              DDSCAPS_PALETTE | DDSCAPS_PRIMARYSURFACE | DDSCAPS_SYSTEMMEMORY | DDSCAPS_VIDEOMEMORY;
        memcpy(c[i], &caps, min(caps.dwSize, sizeof caps));
    }
    return DD_OK;
}

static HRESULT WINAPI dd_GetDisplayMode(face *f, DDSURFACEDESC *d) { UNUSED(f); FIRST("GetDisplayMode"); mode_desc(d); return DD_OK; }
static HRESULT WINAPI dd_GetMonitorFrequency(face *f, DWORD *hz) { UNUSED(f); *hz = 60; return DD_OK; }
/* in the vertical blank: the last 8 % of each 60 Hz refresh (the same clock as Flip).  Attack of the Mutant waits
 * for it before every video frame (0x495A34); the old test, (GetTickCount() % 17) < 2, with GetTickCount's
 * 15.6 ms steps, came true only about every 187 ms and held its videos to a stutter (17 December 2026) */
/* ci_vblank_sleep (set by muhost, 18 December 2026): Mutant only ever asks in a tight loop, so rather than
 * answering "not yet" millions of times (a whole CPU core), the call sleeps until the blank starts and says yes:
 * the same moment the loop would have left. */
int ci_vblank_sleep;
static HRESULT WINAPI dd_GetVerticalBlankStatus(face *f, BOOL *b)
{
    UNUSED(f);
    double t = now_refresh();
    *b = t - floor(t) >= 0.92;
    if (!*b && ci_vblank_sleep) {
        wait_refresh(floor(t) + 0.92);
        *b = TRUE;
    }
    return DD_OK;
}
static HRESULT WINAPI dd_RestoreDisplayMode(face *f) { UNUSED(f); FIRST("RestoreDisplayMode"); return DD_OK; }

static HRESULT WINAPI dd_SetCooperativeLevel(face *f, HWND w, DWORD flags)
{
    dd *d = DD(f);
    lg("ddraw SetCooperativeLevel(%p, %#lx)", (void *)w, (unsigned long)flags);
    if (w && w != d->hwnd) {
        d->hwnd = w;
        make_window(w);
        layout(w);
        g_hwnd = w;
    }
    return DD_OK;
}

static HRESULT WINAPI dd_SetDisplayMode1(face *f, DWORD w, DWORD h, DWORD bpp)
{
    UNUSED(f);
    lg("ddraw SetDisplayMode(%lu x %lu x %lu): kept as a scaled window", (unsigned long)w, (unsigned long)h, (unsigned long)bpp);
    return (w == CI_W && h == CI_H && bpp == BPP) ? DD_OK : DDERR_UNSUPPORTEDMODE;
}

static HRESULT WINAPI dd_SetDisplayMode2(face *f, DWORD w, DWORD h, DWORD bpp, DWORD hz, DWORD flags)
{
    UNUSED(hz); UNUSED(flags);
    return dd_SetDisplayMode1(f, w, h, bpp);
}

static HRESULT WINAPI dd_WaitForVerticalBlank(face *f, DWORD flags, HANDLE ev)
{
    UNUSED(f); UNUSED(flags); UNUSED(ev);
    FIRST("WaitForVerticalBlank");
    wait_refresh(floor(now_refresh()) + 1);           /* the next 60 Hz refresh, on Flip's clock */
    return DD_OK;
}

static HRESULT WINAPI dd_GetAvailableVidMem(face *f, DDSCAPS *caps, DWORD *total, DWORD *freem)
{
    UNUSED(f); UNUSED(caps);
    if (total) *total = 64u << 20;
    if (freem) *freem = 64u << 20;
    return DD_OK;
}

/* --- setting up ------------------------------------------------------------------------------------------------ */

#define SLOT(vt, i, fn) ((vt)[i] = (void *)(fn))

static void init_vtables(void)
{
    void *dd_fns[23] = {dd_QueryInterface, dd_AddRef, dd_Release, dd_Compact, dd_CreateClipper, dd_CreatePalette,
                        dd_CreateSurface, dd_DuplicateSurface, dd_EnumDisplayModes, dd_EnumSurfaces,
                        dd_FlipToGDISurface, dd_GetCaps, dd_GetDisplayMode, dd_GetFourCCCodes, dd_GetGDISurface,
                        dd_GetMonitorFrequency, dd_GetScanLine, dd_GetVerticalBlankStatus, dd_Initialize,
                        dd_RestoreDisplayMode, dd_SetCooperativeLevel, dd_SetDisplayMode1, dd_WaitForVerticalBlank};
    memcpy(vt_dd1, dd_fns, sizeof dd_fns);
    memcpy(vt_dd2, dd_fns, sizeof dd_fns);
    SLOT(vt_dd2, 21, dd_SetDisplayMode2);
    SLOT(vt_dd2, 23, dd_GetAvailableVidMem);
    void *s_fns[36] = {s_QueryInterface, s_AddRef, s_Release, s_AddAttachedSurface, s_AddOverlayDirtyRect, s_Blt,
                       s_BltBatch, s_BltFast, s_DeleteAttachedSurface, s_EnumAttachedSurfaces, s_EnumOverlayZOrders,
                       s_Flip, s_GetAttachedSurface, s_GetBltStatus, s_GetCaps, s_GetClipper, s_GetColorKey,
                       s_GetDC, s_GetFlipStatus, s_GetOverlayPosition, s_GetPalette, s_GetPixelFormat,
                       s_GetSurfaceDesc, s_Initialize, s_IsLost, s_Lock, s_ReleaseDC, s_Restore, s_SetClipper,
                       s_SetColorKey, s_SetOverlayPosition, s_SetPalette, s_Unlock, s_UpdateOverlay,
                       s_UpdateOverlayDisplay, s_UpdateOverlayZOrder};
    memcpy(vt_surf, s_fns, sizeof s_fns);
    void *p_fns[7] = {p_QueryInterface, p_AddRef, p_Release, p_GetCaps, p_GetEntries, p_Initialize, p_SetEntries};
    memcpy(vt_pal, p_fns, sizeof p_fns);
    void *c_fns[9] = {c_QueryInterface, c_AddRef, c_Release, c_GetClipList, c_GetHWnd, c_Initialize,
                      c_IsClipListChanged, c_SetClipList, c_SetHWnd};
    memcpy(vt_clip, c_fns, sizeof c_fns);
}

HRESULT WINAPI ci_DirectDrawCreate(GUID *guid, void **out, void *outer)
{
    UNUSED(outer);
    lg("DirectDrawCreate(%p): ours", (void *)guid);
    if (!g_dd) {
        init_vtables();
        cs_init();
        g_dd = calloc(1, sizeof *g_dd);
        if (!g_dd) return DDERR_OUTOFMEMORY;
        g_dd->f1.vt = vt_dd1; g_dd->f1.dd = g_dd;
        g_dd->f2.vt = vt_dd2; g_dd->f2.dd = g_dd;
        CloseHandle(CreateThread(NULL, 0, presenter, NULL, 0, NULL));
    }
    InterlockedIncrement(&g_dd->ref);
    *out = &g_dd->f1;
    return DD_OK;
}
