/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* user32: the game's one real window, its messages, the keyboard, and the mouse, on SDL.  SDL's calls run on the first
 * thread (on_main); what happens to the window comes back as messages, which the program fetches when it looks. */
#include "emu.h"

#include <SDL3/SDL.h>
#include <pthread.h>

#include "../compat/ico.h"

enum {
    M_CREATE = 1, M_DESTROY = 2, M_MOVE = 3, M_SIZE = 5, M_ACTIVATE = 6, M_SETFOCUS = 7, M_KILLFOCUS = 8, M_SETTEXT = 0xC, M_PAINT = 0xF,
    M_CLOSE = 0x10, M_QUIT = 0x12, M_ERASE = 0x14, M_SHOW = 0x18, M_ACTIVATEAPP = 0x1C, M_SETCURSOR = 0x20, M_SETICON = 0x80, M_NCCREATE = 0x81,
    M_NCDESTROY = 0x82, M_KEYDOWN = 0x100, M_KEYUP = 0x101, M_CHAR = 0x102, M_SYSKEYDOWN = 0x104, M_SYSKEYUP = 0x105, M_SYSCHAR = 0x106,
    M_COMMAND = 0x111, M_SYSCOMMAND = 0x112, M_TIMER = 0x113, M_MOUSEMOVE = 0x200, M_LDOWN = 0x201, M_LUP = 0x202, M_WHEEL = 0x20A
};
#define S_VISIBLE 0x10000000u
#define S_CAPTION 0x00C00000u
#define EDGE 4                                          /* the frame Windows would draw round it: only sums with it are made */
#define TOP 36

typedef struct { char name[64]; u32 proc, style, cursor, inst, atom; int extra; } cls;
typedef struct { int used; cls *k; u32 proc, style, ex, inst, id, user, data[8], parent; int x, y, w, h; char title[256]; } win;   /* x..h: as Windows has it, frame and all */
static cls g_cls[32];
static win g_win[16];
#define HWND(n) (0x10010u + 4 * (u32)(n))
static win *win_of(u32 h) { u32 n = (h - 0x10010) / 4; return h >= 0x10010 && n < 16 && g_win[n].used ? &g_win[n] : NULL; }

/* the real one.  g_uq guards what both sides touch */
static pthread_mutex_t g_uq = PTHREAD_MUTEX_INITIALIZER;
static u32 g_main;                                      /* the window that is SDL's */
static SDL_Window *g_sdl;
static SDL_Renderer *g_ren;
static SDL_Texture *g_tex;
static int g_cx, g_cy, g_cw = 640, g_ch = 480;          /* its inside: place on the desktop and size */
static int g_active, g_full, g_closing;
static SDL_Rect g_disp = {0, 0, 1280, 800}, g_work = {0, 0, 1280, 760};

static void frame_of(u32 style, int *l, int *t) { int f = (style & S_CAPTION) == S_CAPTION; *l = f ? EDGE : 0; *t = f ? TOP : 0; }

/* --- messages ------------------------------------------------------------------------------------------------------------- */

typedef struct { u32 hwnd, msg, wp, lp, time; int sent; } note;
static note g_q[512];
static int g_qn;
static int g_moved, g_mx, g_my, g_quit = -1;
static u32 g_mk;                                        /* mouse buttons held, as MK_ */

static u32 now(void) { return (u32)(now_ns() / 1000000); }
static void push(u32 hwnd, u32 msg, u32 wp, u32 lp, int sent)     /* g_uq held */
{
    if (g_qn == 512) return;
    g_q[g_qn++] = (note){hwnd, msg, wp, lp, now(), sent};
}
static void queue(u32 hwnd, u32 msg, u32 wp, u32 lp, int sent) { pthread_mutex_lock(&g_uq); push(hwnd, msg, wp, lp, sent); pthread_mutex_unlock(&g_uq); sync_bump(); }

static u32 send(CPU *c, u32 hwnd, u32 msg, u32 wp, u32 lp)
{
    win *w = win_of(hwnd);
    u32 v[4] = {hwnd, msg, wp, lp};
    return w && w->proc ? guest_call(c, w->proc, 4, v) : 0;
}

static struct { u32 hwnd, id, ms, proc; i64 due; } g_timer[16];

static int fetch(CPU *c, u32 out, u32 hwnd, u32 lo, u32 hi, int remove)
{
    u32 *m = GP(out);
    for (;;) {
        pthread_mutex_lock(&g_uq);
        int i = 0;
        for (; i < g_qn; i++) if (g_q[i].sent) break;
        if (i < g_qn) {                                 /* what Windows sends straight to the window comes first */
            note n = g_q[i];
            memmove(g_q + i, g_q + i + 1, (size_t)(--g_qn - i) * sizeof *g_q);
            pthread_mutex_unlock(&g_uq);
            send(c, n.hwnd, n.msg, n.wp, n.lp);
            continue;
        }
        for (i = 0; i < g_qn; i++) if ((!hwnd || g_q[i].hwnd == hwnd) && ((!lo && !hi) || (g_q[i].msg >= lo && g_q[i].msg <= hi))) break;
        note n = {0};
        int got = i < g_qn;
        if (got) {
            n = g_q[i];
            if (remove) memmove(g_q + i, g_q + i + 1, (size_t)(--g_qn - i) * sizeof *g_q);
        } else if (g_quit >= 0) { n.msg = M_QUIT; n.wp = (u32)g_quit; got = 1; if (remove) g_quit = -1; }
        else if (g_moved && g_main && ((!lo && !hi) || (lo <= M_MOUSEMOVE && hi >= M_MOUSEMOVE))) {    /* only ever the latest place */
            n = (note){g_main, M_MOUSEMOVE, g_mk, ((u32)g_mx & 0xFFFF) | (u32)g_my << 16, now(), 0};
            got = 1;
            if (remove) g_moved = 0;
        }
        pthread_mutex_unlock(&g_uq);
        if (!got && ((!lo && !hi) || (lo <= M_TIMER && hi >= M_TIMER)))
            for (int k = 0; k < 16; k++)
                if (g_timer[k].ms && now_ns() >= g_timer[k].due) {
                    n = (note){g_timer[k].hwnd, M_TIMER, g_timer[k].id, g_timer[k].proc, now(), 0};
                    got = 1;
                    if (remove) g_timer[k].due = now_ns() + (i64)g_timer[k].ms * 1000000;
                    break;
                }
        if (!got) return 0;
        m[0] = n.hwnd; m[1] = n.msg; m[2] = n.wp; m[3] = n.lp; m[4] = n.time; m[5] = (u32)(g_mx + g_cx); m[6] = (u32)(g_my + g_cy);
        return 1;
    }
}

static void wait_any(void)
{
    u32 seq = sync_now();
    i64 until = now_ns() + 1000000000;
    pthread_mutex_lock(&g_uq);
    int have = g_qn || g_moved || g_quit >= 0;
    pthread_mutex_unlock(&g_uq);
    if (have) return;
    for (int k = 0; k < 16; k++) if (g_timer[k].ms && g_timer[k].due < until) until = g_timer[k].due;
    gil_unlock();
    sync_wait(seq, until);
    gil_lock();
}

API(user32, PeekMessageA, 5) { return (u32)fetch(c, a[0], a[1], a[2], a[3], a[4] & 1); }
API(user32, GetMessageA, 4) { while (!fetch(c, a[0], a[1], a[2], a[3], 1)) wait_any(); return G32(a[0] + 4) != M_QUIT; }
API(user32, WaitMessage, 0) { wait_any(); return 1; }
API(user32, GetQueueStatus, 1)
{
    u32 f = 0;
    pthread_mutex_lock(&g_uq);
    for (int i = 0; i < g_qn; i++) { u32 m = g_q[i].msg; f |= g_q[i].sent ? 0x40 : m >= M_KEYDOWN && m < 0x109 ? 1 : m > M_MOUSEMOVE && m < 0x20E ? 4 : 8; }
    if (g_moved) f |= 2;
    if (g_quit >= 0) f |= 8;
    pthread_mutex_unlock(&g_uq);
    f &= a[0];
    return f << 16 | f;
}
API(user32, PostMessageA, 4) { queue(a[0], a[1], a[2], a[3], 0); return 1; }
API(user32, PostQuitMessage, 1) { g_quit = (int)(a[0] & 0x7FFFFFFF); sync_bump(); return 0; }
API(user32, SendMessageA, 4) { return send(c, a[0], a[1], a[2], a[3]); }
API(user32, CallWindowProcA, 5) { return a[0] ? guest_call(c, a[0], 4, a + 1) : 0; }
API(user32, DispatchMessageA, 1)
{
    u32 m[7];
    memcpy(m, GP(a[0]), 28);
    if (m[1] == M_TIMER && m[3]) { u32 v[4] = {m[0], m[1], m[2], now()}; return guest_call(c, m[3], 4, v); }
    return send(c, m[0], m[1], m[2], m[3]);
}
API(user32, RegisterWindowMessageA, 1)
{
    static char names[32][64];
    const char *s = GP(a[0]);
    for (u32 k = 0; k < 32; k++) { if (!names[k][0]) snprintf(names[k], 64, "%s", s); if (!strncmp(names[k], s, 63)) return 0xC000 + k; }
    return 0xC0FF;
}
API(user32, SetTimer, 4)
{
    int k = -1;
    for (int i = 0; i < 16; i++) if (g_timer[i].ms && g_timer[i].hwnd == a[0] && g_timer[i].id == a[1]) k = i;
    for (int i = 0; i < 16 && k < 0; i++) if (!g_timer[i].ms) k = i;
    if (k < 0) return 0;
    g_timer[k].hwnd = a[0]; g_timer[k].id = a[1] ? a[1] : 0x100 + (u32)k; g_timer[k].ms = a[2] < 10 ? 10 : a[2]; g_timer[k].proc = a[3];
    g_timer[k].due = now_ns() + (i64)g_timer[k].ms * 1000000;
    return g_timer[k].id;
}
API(user32, KillTimer, 2) { for (int i = 0; i < 16; i++) if (g_timer[i].ms && g_timer[i].hwnd == a[0] && g_timer[i].id == a[1]) { g_timer[i].ms = 0; return 1; } return 0; }

/* --- keys ------------------------------------------------------------------------------------------------------------------------ */

#define X 0x100                                         /* an "extended" key */
static const struct { u16 sc, vk, scan; } KEYS[] = {
    {SDL_SCANCODE_ESCAPE, 0x1B, 1}, {SDL_SCANCODE_1, '1', 2}, {SDL_SCANCODE_2, '2', 3}, {SDL_SCANCODE_3, '3', 4}, {SDL_SCANCODE_4, '4', 5},
    {SDL_SCANCODE_5, '5', 6}, {SDL_SCANCODE_6, '6', 7}, {SDL_SCANCODE_7, '7', 8}, {SDL_SCANCODE_8, '8', 9}, {SDL_SCANCODE_9, '9', 10}, {SDL_SCANCODE_0, '0', 11},
    {SDL_SCANCODE_MINUS, 0xBD, 12}, {SDL_SCANCODE_EQUALS, 0xBB, 13}, {SDL_SCANCODE_BACKSPACE, 8, 14}, {SDL_SCANCODE_TAB, 9, 15},
    {SDL_SCANCODE_Q, 'Q', 16}, {SDL_SCANCODE_W, 'W', 17}, {SDL_SCANCODE_E, 'E', 18}, {SDL_SCANCODE_R, 'R', 19}, {SDL_SCANCODE_T, 'T', 20},
    {SDL_SCANCODE_Y, 'Y', 21}, {SDL_SCANCODE_U, 'U', 22}, {SDL_SCANCODE_I, 'I', 23}, {SDL_SCANCODE_O, 'O', 24}, {SDL_SCANCODE_P, 'P', 25},
    {SDL_SCANCODE_LEFTBRACKET, 0xDB, 26}, {SDL_SCANCODE_RIGHTBRACKET, 0xDD, 27}, {SDL_SCANCODE_RETURN, 13, 28}, {SDL_SCANCODE_LCTRL, 0xA2, 29},
    {SDL_SCANCODE_A, 'A', 30}, {SDL_SCANCODE_S, 'S', 31}, {SDL_SCANCODE_D, 'D', 32}, {SDL_SCANCODE_F, 'F', 33}, {SDL_SCANCODE_G, 'G', 34},
    {SDL_SCANCODE_H, 'H', 35}, {SDL_SCANCODE_J, 'J', 36}, {SDL_SCANCODE_K, 'K', 37}, {SDL_SCANCODE_L, 'L', 38}, {SDL_SCANCODE_SEMICOLON, 0xBA, 39},
    {SDL_SCANCODE_APOSTROPHE, 0xDE, 40}, {SDL_SCANCODE_GRAVE, 0xC0, 41}, {SDL_SCANCODE_LSHIFT, 0xA0, 42}, {SDL_SCANCODE_BACKSLASH, 0xDC, 43},
    {SDL_SCANCODE_Z, 'Z', 44}, {SDL_SCANCODE_X, 'X', 45}, {SDL_SCANCODE_C, 'C', 46}, {SDL_SCANCODE_V, 'V', 47}, {SDL_SCANCODE_B, 'B', 48},
    {SDL_SCANCODE_N, 'N', 49}, {SDL_SCANCODE_M, 'M', 50}, {SDL_SCANCODE_COMMA, 0xBC, 51}, {SDL_SCANCODE_PERIOD, 0xBE, 52}, {SDL_SCANCODE_SLASH, 0xBF, 53},
    {SDL_SCANCODE_RSHIFT, 0xA1, 54}, {SDL_SCANCODE_KP_MULTIPLY, 0x6A, 55}, {SDL_SCANCODE_LALT, 0xA4, 56}, {SDL_SCANCODE_SPACE, 32, 57}, {SDL_SCANCODE_CAPSLOCK, 0x14, 58},
    {SDL_SCANCODE_F1, 0x70, 59}, {SDL_SCANCODE_F2, 0x71, 60}, {SDL_SCANCODE_F3, 0x72, 61}, {SDL_SCANCODE_F4, 0x73, 62}, {SDL_SCANCODE_F5, 0x74, 63},
    {SDL_SCANCODE_F6, 0x75, 64}, {SDL_SCANCODE_F7, 0x76, 65}, {SDL_SCANCODE_F8, 0x77, 66}, {SDL_SCANCODE_F9, 0x78, 67}, {SDL_SCANCODE_F10, 0x79, 68},
    {SDL_SCANCODE_NUMLOCKCLEAR, 0x90, 69 | X}, {SDL_SCANCODE_SCROLLLOCK, 0x91, 70}, {SDL_SCANCODE_KP_7, 0x67, 71}, {SDL_SCANCODE_KP_8, 0x68, 72},
    {SDL_SCANCODE_KP_9, 0x69, 73}, {SDL_SCANCODE_KP_MINUS, 0x6D, 74}, {SDL_SCANCODE_KP_4, 0x64, 75}, {SDL_SCANCODE_KP_5, 0x65, 76}, {SDL_SCANCODE_KP_6, 0x66, 77},
    {SDL_SCANCODE_KP_PLUS, 0x6B, 78}, {SDL_SCANCODE_KP_1, 0x61, 79}, {SDL_SCANCODE_KP_2, 0x62, 80}, {SDL_SCANCODE_KP_3, 0x63, 81}, {SDL_SCANCODE_KP_0, 0x60, 82},
    {SDL_SCANCODE_KP_PERIOD, 0x6E, 83}, {SDL_SCANCODE_NONUSBACKSLASH, 0xE2, 86}, {SDL_SCANCODE_F11, 0x7A, 87}, {SDL_SCANCODE_F12, 0x7B, 88},
    {SDL_SCANCODE_KP_ENTER, 13, 28 | X}, {SDL_SCANCODE_RCTRL, 0xA3, 29 | X}, {SDL_SCANCODE_KP_DIVIDE, 0x6F, 53 | X}, {SDL_SCANCODE_PRINTSCREEN, 0x2C, 55 | X},
    {SDL_SCANCODE_RALT, 0xA5, 56 | X}, {SDL_SCANCODE_HOME, 0x24, 71 | X}, {SDL_SCANCODE_UP, 0x26, 72 | X}, {SDL_SCANCODE_PAGEUP, 0x21, 73 | X},
    {SDL_SCANCODE_LEFT, 0x25, 75 | X}, {SDL_SCANCODE_RIGHT, 0x27, 77 | X}, {SDL_SCANCODE_END, 0x23, 79 | X}, {SDL_SCANCODE_DOWN, 0x28, 80 | X},
    {SDL_SCANCODE_PAGEDOWN, 0x22, 81 | X}, {SDL_SCANCODE_INSERT, 0x2D, 82 | X}, {SDL_SCANCODE_DELETE, 0x2E, 83 | X}, {SDL_SCANCODE_PAUSE, 0x13, 69},
};
#undef X
static volatile u8 g_down[256], g_hit[256], g_toggle[256];
static u16 g_char[256];                                 /* what each key last typed, by its Windows code */

static u32 both(u32 vk) { return vk >= 0xA0 && vk <= 0xA5 ? 0x10 + (vk - 0xA0) / 2 : vk; }       /* either Shift, Ctrl, or Alt */
static void set_key(u32 vk, int down)
{
    if (down && !g_down[vk]) { g_toggle[vk] ^= 1; g_hit[vk] = 1; }
    g_down[vk] = (u8)down;
    u32 v = both(vk);
    if (v != vk) { int d = g_down[0xA0 + (v - 0x10) * 2] | g_down[0xA1 + (v - 0x10) * 2]; if (d && !g_down[v]) g_hit[v] = 1; g_down[v] = (u8)d; }
}
API(user32, GetAsyncKeyState, 1) { u32 k = a[0] & 255, r = (g_down[k] ? 0x8000u : 0) | g_hit[k]; g_hit[k] = 0; return r & 0x8000 ? r | 0xFFFF0000 : r; }
API(user32, GetKeyState, 1) { u32 k = a[0] & 255; return (g_down[k] ? 0xFFFF8000u : 0) | g_toggle[k]; }
API(user32, MapVirtualKeyA, 2)
{
    for (size_t k = 0; k < sizeof KEYS / sizeof *KEYS; k++) {
        if ((a[1] == 0 && (KEYS[k].vk == a[0] || both(KEYS[k].vk) == a[0])) ) return KEYS[k].scan & 0xFF;
        if ((a[1] == 1 || a[1] == 3) && KEYS[k].scan == a[0]) return a[1] == 1 ? both(KEYS[k].vk) : KEYS[k].vk;
    }
    return a[1] == 2 && a[0] < 128 ? a[0] : 0;
}
API(user32, TranslateMessage, 1)
{
    u32 *m = GP(a[0]), vk = m[2] & 255, ch;
    if (m[1] != M_KEYDOWN && m[1] != M_SYSKEYDOWN) return 0;
    ch = g_char[vk];
    if (!ch) ch = vk >= 'A' && vk <= 'Z' ? vk + (g_down[0x10] ? 0 : 32) : (vk >= '0' && vk <= '9') || vk == 32 || vk == 13 || vk == 8 || vk == 9 || vk == 27 ? vk : 0;
    if (!ch) return 0;
    if (g_down[0x11] && vk >= 'A' && vk <= 'Z') ch = vk - 64;
    /* in front of whatever else waits, as Windows does */
    pthread_mutex_lock(&g_uq);
    if (g_qn < 512) { memmove(g_q + 1, g_q, (size_t)g_qn++ * sizeof *g_q); g_q[0] = (note){m[0], m[1] == M_KEYDOWN ? M_CHAR : M_SYSCHAR, ch, m[3], m[4], 0}; }
    pthread_mutex_unlock(&g_uq);
    return 1;
}
API(user32, LoadAcceleratorsA, 2) { u32 r = find_resource(a[0] ? a[0] : g_base, 9, a[1]); return r ? (a[0] ? a[0] : g_base) + G32(r) : 0; }
API(user32, TranslateAcceleratorA, 3)
{
    u32 *m = GP(a[2]);
    if (!a[1] || (m[1] != M_KEYDOWN && m[1] != M_SYSKEYDOWN && m[1] != M_CHAR)) return 0;
    for (const u16_u *e = GP(a[1]);; e += 4) {
        int f = e[0], want = (f & 4 ? 1 : 0) | (f & 8 ? 2 : 0) | (f & 16 ? 4 : 0), have = (g_down[0x10] ? 1 : 0) | (g_down[0x11] ? 2 : 0) | (g_down[0x12] ? 4 : 0);
        if (f & 1 ? m[1] != M_CHAR && m[2] == e[1] && want == have : m[1] == M_CHAR && m[2] == e[1] && (have & 4) == (want & 4)) { send(c, a[0], M_COMMAND, 0x10000u | e[2], 0); return 1; }
        if (f & 0x80) return 0;
    }
}

/* --- the mouse ------------------------------------------------------------------------------------------------------------------------
 * A game that keeps putting the pointer back (Mutant) wants movements, not a place.  Moving the real pointer isn't allowed
 * everywhere (Wayland), so SetCursorPos turns on SDL's relative mode and only moves a pointer of our own.  ClipCursor(NULL),
 * which the hosts call when they let the mouse go, turns it off. */

static int g_rel;
static int g_show = 1;
static u32 g_cursor = 1;
static struct { int set, rel, warp, x, y; SDL_Rect r; } g_mouse;    /* asked of the main thread */

static void do_mouse(void *arg)
{
    (void)arg;
    if (!g_sdl) return;
    if (SDL_GetWindowRelativeMouseMode(g_sdl) != (g_mouse.rel != 0)) {
        SDL_SetWindowRelativeMouseMode(g_sdl, g_mouse.rel != 0);
        if (!g_mouse.rel) SDL_WarpMouseInWindow(g_sdl, (float)g_cw / 2, (float)g_ch / 2);
    }
    SDL_SetWindowMouseRect(g_sdl, g_mouse.set ? &g_mouse.r : NULL);
    if (g_show > 0 && g_cursor) SDL_ShowCursor(); else SDL_HideCursor();
}
API(user32, GetCursorPos, 1) { G32(a[0]) = (u32)(g_mx + g_cx); G32(a[0] + 4) = (u32)(g_my + g_cy); return 1; }
API(user32, SetCursorPos, 2)
{
    pthread_mutex_lock(&g_uq);
    int x = (int)a[0] - g_cx, y = (int)a[1] - g_cy;
    if (x != g_mx || y != g_my) { g_mx = x; g_my = y; g_moved = 1; }
    int turn = !g_rel;
    g_rel = 1;
    pthread_mutex_unlock(&g_uq);
    if (turn) { g_mouse.rel = 1; on_main(do_mouse, NULL); }
    return 1;
}
API(user32, ClipCursor, 1)
{
    SDL_Rect r = {0};
    int set = a[0] != 0;
    if (set) { i32 *p = GP(a[0]); r = (SDL_Rect){p[0] - g_cx, p[1] - g_cy, p[2] - p[0], p[3] - p[1]}; }
    if (set == g_mouse.set && !memcmp(&r, &g_mouse.r, sizeof r) && (set || !g_rel)) return 1;
    g_mouse.set = set; g_mouse.r = r;
    if (!set) g_rel = g_mouse.rel = 0;
    on_main(do_mouse, NULL);
    return 1;
}
static void cursor_changed(int was) { if (was != (g_show > 0 && g_cursor) && g_sdl) on_main(do_mouse, NULL); }
API(user32, ShowCursor, 1) { int was = g_show > 0 && g_cursor; g_show += a[0] ? 1 : -1; cursor_changed(was); return (u32)(g_show - 1); }
API(user32, SetCursor, 1) { int was = g_show > 0 && g_cursor; u32 old = g_cursor; g_cursor = a[0]; cursor_changed(was); return old; }
API(user32, SetCapture, 1) { return 0; }
NOTHING(user32, ReleaseCapture, 0, 1)
NOTHING(user32, GetDoubleClickTime, 0, 500)

/* --- what SDL says has happened (the first thread) ------------------------------------------------------------------------------------ */

static u32 here(void) { return ((u32)g_mx & 0xFFFF) | (u32)g_my << 16; }
static void size_now(void)                              /* g_uq held */
{
    int x, y, cw, ch;
    SDL_GetWindowPosition(g_sdl, &x, &y);
    SDL_GetWindowSize(g_sdl, &cw, &ch);
    int resized = cw != g_cw || ch != g_ch, moved = x != g_cx || y != g_cy;
    g_cx = x; g_cy = y; g_cw = cw; g_ch = ch;
    win *w = win_of(g_main);
    if (w && !g_full) { int l, t; frame_of(w->style, &l, &t); w->x = x - l; w->y = y - t; w->w = cw + 2 * l; w->h = ch + t + l; }
    if (resized) push(g_main, M_SIZE, 0, (u32)cw | (u32)ch << 16, 1);
    if (moved) push(g_main, M_MOVE, 0, ((u32)x & 0xFFFF) | (u32)y << 16, 1);
}

static void activate(int on)                            /* g_uq held */
{
    if (on == g_active) return;
    g_active = on;
    if (on) { push(g_main, M_ACTIVATEAPP, 1, 0, 1); push(g_main, M_ACTIVATE, 1, 0, 1); push(g_main, M_SETFOCUS, 0, 0, 1); return; }
    for (u32 k = 1; k < 256; k++) if (g_down[k]) g_down[k] = 0;
    push(g_main, M_KILLFOCUS, 0, 0, 1); push(g_main, M_ACTIVATE, 0, 0, 1); push(g_main, M_ACTIVATEAPP, 0, 0, 1);
}

int user_event(const void *ev)
{
    const SDL_Event *e = ev;
    if (!g_main || !g_sdl) return 0;
    pthread_mutex_lock(&g_uq);
    switch (e->type) {
    case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        if (!g_closing) { int waiting = 0; for (int i = 0; i < g_qn; i++) waiting |= g_q[i].msg == M_CLOSE; if (!waiting) push(g_main, M_CLOSE, 0, 0, 0); }
        break;
    case SDL_EVENT_WINDOW_RESIZED: case SDL_EVENT_WINDOW_MOVED: case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: size_now(); break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED: activate(1); break;
    case SDL_EVENT_WINDOW_FOCUS_LOST: activate(0); break;
    case SDL_EVENT_MOUSE_MOTION:
        if (g_rel) {
            static float fx, fy;                        /* parts of a pixel carry over */
            fx += e->motion.xrel; fy += e->motion.yrel;
            int dx = (int)fx, dy = (int)fy;
            fx -= (float)dx; fy -= (float)dy;
            g_mx = SDL_clamp(g_mx + dx, -30000, 30000); g_my = SDL_clamp(g_my + dy, -30000, 30000);
        } else { g_mx = (int)SDL_floorf(e->motion.x); g_my = (int)SDL_floorf(e->motion.y); }
        g_moved = 1;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: {
        int b = e->button.button == SDL_BUTTON_LEFT ? 0 : e->button.button == SDL_BUTTON_RIGHT ? 1 : e->button.button == SDL_BUTTON_MIDDLE ? 2 : -1, down = e->button.down;
        static const u32 MK[3] = {1, 2, 16}, VK[3] = {1, 2, 4};
        if (b < 0) break;
        if (g_moved) { push(g_main, M_MOUSEMOVE, g_mk, here(), 0); g_moved = 0; }
        set_key(VK[b], down);
        if (down) g_mk |= MK[b]; else g_mk &= ~MK[b];
        win *w = win_of(g_main);
        int twice = down && !(e->button.clicks & 1) && w && w->k->style & 8;
        push(g_main, M_LDOWN + 3 * (u32)b + (down ? twice ? 2 : 0 : 1), g_mk, here(), 0);
        break;
    }
    case SDL_EVENT_MOUSE_WHEEL: push(g_main, M_WHEEL, (u32)(int)(e->wheel.y * 120) << 16 | g_mk, here(), 0); break;
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP:
        for (size_t k = 0; k < sizeof KEYS / sizeof *KEYS; k++) {
            if (KEYS[k].sc != e->key.scancode) continue;
            u32 vk = KEYS[k].vk, v = both(vk), down = e->key.down, was = g_down[vk];
            int alt = g_down[0x12] && !g_down[0x11];
            if (down) {
                SDL_Keycode t = SDL_GetKeyFromScancode(e->key.scancode, e->key.mod & (SDL_KMOD_SHIFT | SDL_KMOD_CAPS | SDL_KMOD_MODE), false);
                g_char[v] = t < 0x100 && t != 127 ? (u16)t : 0;
                if (KEYS[k].sc >= SDL_SCANCODE_KP_1 && KEYS[k].sc <= SDL_SCANCODE_KP_0) g_char[v] = (u16)('0' + (KEYS[k].sc - SDL_SCANCODE_KP_1 + 1) % 10);
            }
            set_key(vk, (int)down);
            alt |= v == 0x12 || vk == 0x79;             /* Alt and F10 are "system" keys */
            push(g_main, (alt ? M_SYSKEYDOWN : M_KEYDOWN) + !down, v, 1 | (u32)(KEYS[k].scan & 0xFF) << 16 | (u32)(KEYS[k].scan >> 8) << 24 |
                 (g_down[0x12] ? 1u << 29 : 0) | (was ? 1u << 30 : 0) | (down ? 0 : 1u << 31), 0);
            break;
        }
        break;
    default: pthread_mutex_unlock(&g_uq); return 0;
    }
    pthread_mutex_unlock(&g_uq);
    sync_bump();
    return 1;
}

/* --- the picture -------------------------------------------------------------------------------------------------------------------------- */

static pthread_mutex_t g_fm = PTHREAD_MUTEX_INITIALIZER;
static u32 *g_rgb;
static int g_fw, g_fh, g_new;
static SDL_FRect g_fto;
u32 g_frame_event;

void frame_put(u32 hwnd, const u32 *rgb, int w, int h, int x, int y, int dw, int dh)
{
    if (hwnd != g_main) return;
    pthread_mutex_lock(&g_fm);
    if (w != g_fw || h != g_fh) { free(g_rgb); g_rgb = malloc((size_t)(w * h) * 4); g_fw = w; g_fh = h; }
    memcpy(g_rgb, rgb, (size_t)(w * h) * 4);
    g_fto = (SDL_FRect){(float)x, (float)y, (float)dw, (float)dh};
    int tell = !g_new;
    g_new = 1;
    pthread_mutex_unlock(&g_fm);
    if (tell) { SDL_Event e = {.type = g_frame_event}; SDL_PushEvent(&e); }
}

void user_render(void)
{
    if (!g_ren) return;
    static int tw, th;
    SDL_FRect to;
    pthread_mutex_lock(&g_fm);
    if (g_new && g_rgb) {
        if (!g_tex || tw != g_fw || th != g_fh) {
            SDL_DestroyTexture(g_tex);
            g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, tw = g_fw, th = g_fh);
            SDL_SetTextureScaleMode(g_tex, SDL_SCALEMODE_NEAREST);
        }
        SDL_UpdateTexture(g_tex, NULL, g_rgb, g_fw * 4);
    }
    g_new = 0;
    to = g_fto;
    pthread_mutex_unlock(&g_fm);
    SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
    SDL_RenderClear(g_ren);
    float s = SDL_GetWindowPixelDensity(g_sdl);         /* the program works in the desktop's units; draw in the screen's */
    if (s <= 0) s = 1;
    to.x *= s; to.y *= s; to.w *= s; to.h *= s;
    if (g_tex) SDL_RenderTexture(g_ren, g_tex, NULL, &to);
    SDL_RenderPresent(g_ren);
}

/* --- windows ---------------------------------------------------------------------------------------------------------------------------------- */

static void measure(void *arg)
{
    (void)arg;
    SDL_DisplayID d = g_sdl ? SDL_GetDisplayForWindow(g_sdl) : SDL_GetPrimaryDisplay();
    SDL_Rect r;
    if (SDL_GetDisplayBounds(d, &r) && r.w > 0) g_disp = g_work = r;
    if (SDL_GetDisplayUsableBounds(d, &r) && r.w > 0) g_work = r;
}

static void apply(void *arg)                            /* make the real window as the program has set it */
{
    (void)arg;
    win *w = win_of(g_main);
    int l, t;
    if (!w) return;
    frame_of(w->style, &l, &t);
    int cw = w->w - 2 * l, ch = w->h - t - l, full = w->style & 0x80000000 && w->w >= g_disp.w && w->h >= g_disp.h;
    if (cw < 64) cw = 64;
    if (ch < 48) ch = 48;
    if (!g_sdl) {
        g_sdl = SDL_CreateWindow(w->title, full ? 640 : cw, full ? 480 : ch, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
        if (!g_sdl) { say("no window: %s", SDL_GetError()); emu_quit(1); }
        g_ren = SDL_CreateRenderer(g_sdl, NULL);
        if (!g_ren) { say("no drawing: %s", SDL_GetError()); emu_quit(1); }
        SDL_SetWindowMinimumSize(g_sdl, 320, 240);
        if (!full) SDL_SetWindowPosition(g_sdl, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
        SDL_ShowWindow(g_sdl);
        SDL_RaiseWindow(g_sdl);
        do_mouse(NULL);
    } else if (!full) {
        if (g_full) { SDL_SetWindowFullscreen(g_sdl, false); SDL_SyncWindow(g_sdl); }
        int ow, oh;
        SDL_GetWindowSize(g_sdl, &ow, &oh);
        if (ow != cw || oh != ch) SDL_SetWindowSize(g_sdl, cw, ch);
        if (!g_full && (w->x + l != g_cx || w->y + t != g_cy)) SDL_SetWindowPosition(g_sdl, w->x + l, w->y + t);
    }
    if (full && !g_full) SDL_SetWindowFullscreen(g_sdl, true);
    g_full = full;
    SDL_SyncWindow(g_sdl);
    SDL_GetWindowSize(g_sdl, &g_cw, &g_ch);
    SDL_GetWindowPosition(g_sdl, &g_cx, &g_cy);
    user_render();
}

static void do_title(void *arg) { if (g_sdl) SDL_SetWindowTitle(g_sdl, arg); }

API(user32, RegisterClassA, 1)
{
    u32 *w = GP(a[0]);
    for (u32 k = 0; k < 32; k++)
        if (!g_cls[k].atom) {
            cls *s = &g_cls[k];
            s->atom = 0xC100 + k; s->style = w[0]; s->proc = w[1]; s->extra = (int)w[3]; s->inst = w[4]; s->cursor = w[6];
            snprintf(s->name, sizeof s->name, "%s", w[9] >> 16 ? (char *)GP(w[9]) : "#");
            return s->atom;
        }
    return 0;
}

API(user32, CreateWindowExA, 12)
{
    cls *k = NULL;
    for (int i = 0; i < 32; i++) if (g_cls[i].atom && (a[1] >> 16 ? !SDL_strcasecmp(g_cls[i].name, GP(a[1])) : g_cls[i].atom == a[1])) k = &g_cls[i];
    int n = 0;
    while (n < 16 && g_win[n].used) n++;
    if (!k || n == 16) { if (g_trace) say("CreateWindowEx: no class"); LAST_ERROR(1407); return 0; }
    win *w = &g_win[n];
    *w = (win){.used = 1, .k = k, .proc = k->proc, .style = a[3], .ex = a[0], .parent = a[8], .id = a[9], .inst = a[10]};
    w->x = a[4] == 0x80000000 ? 0 : (int)a[4]; w->y = a[5] == 0x80000000 ? 0 : (int)a[5];
    w->w = a[6] == 0x80000000 ? 640 : (int)a[6]; w->h = a[7] == 0x80000000 ? 480 : (int)a[7];
    if (a[2]) snprintf(w->title, sizeof w->title, "%s", (char *)GP(a[2]));
    u32 h = HWND(n);
    int first = !g_main && !(a[3] & 0x40000000);        /* not a child: this is the game's window */
    if (first) {
        g_main = h;
        g_cursor = k->cursor;
        on_main(measure, NULL);
        g_cw = w->w; g_ch = w->h; g_mx = w->w / 2; g_my = w->h / 2;
    }
    u32 cs[12] = {a[11], a[10], a[9], a[8], (u32)w->h, (u32)w->w, (u32)w->y, (u32)w->x, a[3], a[2], a[1], a[0]}, at = heap_dup(cs, 48);
    if (!send(c, h, M_NCCREATE, 0, at) || (i32)send(c, h, M_CREATE, 0, at) == -1) { w->used = 0; if (first) g_main = 0; heap_free(at); return 0; }
    heap_free(at);
    if (a[3] & S_VISIBLE && first) {
        g_active = 1;
        send(c, h, M_SHOW, 1, 0); send(c, h, M_ACTIVATEAPP, 1, 0); send(c, h, M_ACTIVATE, 1, 0); send(c, h, M_SETFOCUS, 0, 0);
        send(c, h, M_SIZE, 0, (u32)w->w | (u32)w->h << 16); send(c, h, M_MOVE, 0, 0);
    }
    return h;
}

static void place(CPU *c, u32 h, int show)              /* after the program changed its window */
{
    win *w = win_of(h);
    if (!w || h != g_main) return;
    int cw = g_cw, ch = g_ch, was = g_active;
    if (show) w->style |= S_VISIBLE;
    if (!(w->style & S_VISIBLE)) return;
    on_main(measure, NULL);
    on_main(apply, NULL);
    if (!was && show) { g_active = 1; send(c, h, M_SHOW, 1, 0); send(c, h, M_ACTIVATEAPP, 1, 0); send(c, h, M_ACTIVATE, 1, 0); send(c, h, M_SETFOCUS, 0, 0); }
    if (cw != g_cw || ch != g_ch) send(c, h, M_SIZE, 0, (u32)g_cw | (u32)g_ch << 16);
}

API(user32, ShowWindow, 2) { win *w = win_of(a[0]); if (!w) return 0; u32 was = w->style & S_VISIBLE; if (a[1]) place(c, a[0], 1); else w->style &= ~S_VISIBLE; return was != 0; }
API(user32, SetWindowPos, 7)
{
    win *w = win_of(a[0]);
    if (!w) return 0;
    if (!(a[6] & 2)) { w->x = (int)a[2]; w->y = (int)a[3]; }
    if (!(a[6] & 1)) { w->w = (int)a[4]; w->h = (int)a[5]; }
    place(c, a[0], (a[6] & 0x40) != 0);
    return 1;
}
API(user32, GetWindowPlacement, 2)
{
    win *w = win_of(a[0]);
    if (!w) return 0;
    u32 *p = GP(a[1]);
    p[1] = 0; p[2] = 1; p[3] = p[4] = p[5] = p[6] = 0xFFFFFFFF;
    p[7] = (u32)w->x; p[8] = (u32)w->y; p[9] = (u32)(w->x + w->w); p[10] = (u32)(w->y + w->h);
    return 1;
}
API(user32, SetWindowPlacement, 2)
{
    win *w = win_of(a[0]);
    i32 *p = GP(a[1]);
    if (!w || p[9] <= p[7]) return 0;
    w->x = p[7]; w->y = p[8]; w->w = p[9] - p[7]; w->h = p[10] - p[8];
    return 1;
}
API(user32, DestroyWindow, 1)
{
    win *w = win_of(a[0]);
    if (!w) return 0;
    send(c, a[0], M_DESTROY, 0, 0);
    send(c, a[0], M_NCDESTROY, 0, 0);
    w->used = 0;                                        /* (the real one stays until the program ends, in a moment) */
    return 1;
}
API(user32, UpdateWindow, 1) { return 1; }
NOTHING(user32, ValidateRect, 2, 1)
NOTHING(user32, InvalidateRect, 3, 1)
API(user32, IsIconic, 1) { return 0; }
NOTHING(user32, EnumWindows, 2, 1)
API(user32, GetActiveWindow, 0) { return g_active ? g_main : 0; }
API(user32, GetForegroundWindow, 0) { return g_active ? g_main : 0; }
API(user32, GetAncestor, 2) { return a[0]; }
API(user32, SetWindowTextA, 2) { win *w = win_of(a[0]); if (!w) return 0; snprintf(w->title, sizeof w->title, "%s", (char *)GP(a[1])); if (a[0] == g_main) on_main(do_title, w->title); return 1; }

static u32 *slot(win *w, i32 k)
{
    switch (k) {
    case -4: return &w->proc; case -6: return &w->inst; case -12: return &w->id; case -16: return &w->style; case -20: return &w->ex; case -21: return &w->user;
    default: return k >= 0 && k < 32 ? &w->data[k / 4] : NULL;
    }
}
API(user32, GetWindowLongA, 2) { win *w = win_of(a[0]); u32 *s = w ? slot(w, (i32)a[1]) : NULL; return s ? *s : 0; }
API(user32, SetWindowLongA, 3) { win *w = win_of(a[0]); u32 *s = w ? slot(w, (i32)a[1]) : NULL, old; if (!s) return 0; old = *s; *s = a[2]; return old; }

API(user32, DefWindowProcA, 4)
{
    win *w = win_of(a[0]);
    switch (a[1]) {
    case M_NCCREATE: case M_ERASE: case 0x11: return 1;
    case M_CLOSE: { u32 v = a[0]; f_DestroyWindow(c, &v); return 0; }
    case M_SYSKEYDOWN: if (a[2] == 0x73 && a[3] & 1u << 29) queue(a[0], M_CLOSE, 0, 0, 0); return 0;       /* Alt+F4 */
    case M_SETICON: if (a[2] == 1 && a[3] && a[0] == g_main) { void set_icon(u32 h); set_icon(a[3]); } return 0;
    case M_SETTEXT: if (w) snprintf(w->title, sizeof w->title, "%s", (char *)GP(a[3])); return 1;
    default: return 0;
    }
}

API(user32, GetClientRect, 2)
{
    win *w = win_of(a[0]);
    if (!w) return 0;
    G32(a[1]) = G32(a[1] + 4) = 0;
    G32(a[1] + 8) = (u32)(a[0] == g_main ? g_cw : w->w); G32(a[1] + 12) = (u32)(a[0] == g_main ? g_ch : w->h);
    return 1;
}
API(user32, GetWindowRect, 2)
{
    win *w = win_of(a[0]);
    if (!w) return 0;
    i32 *r = GP(a[1]);
    if (g_full && a[0] == g_main) { r[0] = g_disp.x; r[1] = g_disp.y; r[2] = g_disp.x + g_disp.w; r[3] = g_disp.y + g_disp.h; }
    else { r[0] = w->x; r[1] = w->y; r[2] = w->x + w->w; r[3] = w->y + w->h; }
    return 1;
}
API(user32, ClientToScreen, 2) { G32(a[1]) += (u32)g_cx; G32(a[1] + 4) += (u32)g_cy; return 1; }
API(user32, ScreenToClient, 2) { G32(a[1]) -= (u32)g_cx; G32(a[1] + 4) -= (u32)g_cy; return 1; }
API(user32, AdjustWindowRectEx, 4) { int l, t; frame_of(a[1], &l, &t); i32 *r = GP(a[0]); r[0] -= l; r[1] -= t; r[2] += l; r[3] += l; return 1; }
NOTHING(user32, MonitorFromWindow, 2, 1)
static void put_rect(u32 at, SDL_Rect r) { i32 *p = GP(at); p[0] = r.x; p[1] = r.y; p[2] = r.x + r.w; p[3] = r.y + r.h; }
API(user32, GetMonitorInfoA, 2) { on_main(measure, NULL); put_rect(a[1] + 4, g_disp); put_rect(a[1] + 20, g_work); G32(a[1] + 36) = 1; return 1; }
API(user32, SystemParametersInfoA, 4) { if (a[0] != 0x30) return 0; on_main(measure, NULL); put_rect(a[2], g_work); return 1; }
API(user32, GetSystemMetrics, 1) { switch (a[0]) { case 0: return (u32)g_disp.w; case 1: return (u32)g_disp.h; case 11: case 12: case 13: case 14: return 32; case 49: case 50: return 16; case 43: return 3; default: return 0; } }
NOTHING(user32, GetSystemMenu, 2, 0x20001)
NOTHING(user32, EnableMenuItem, 3, 0)
NOTHING(user32, GetMenuState, 3, 0)

/* --- pictures for the window, and other resources ------------------------------------------------------------------------------------------------ */

static char *g_icon[8];                                 /* icon handle 0x30001 + n: a file */
API(user32, LoadImageA, 6)
{
    char p[2048];
    if (a[2] != 1 || !(a[5] & 0x10)) return 0x30100;
    to_host(GP(a[1]), p, sizeof p);
    FILE *f = fopen(p, "rb");
    if (!f) { LAST_ERROR(2); return 0; }
    fclose(f);
    for (u32 k = 0; k < 8; k++) { if (!g_icon[k]) g_icon[k] = strdup(p); if (!strcmp(g_icon[k], p)) return 0x30001 + k; }
    return 0x30100;
}
static void do_icon(void *arg) { if (g_sdl) ico_window(g_sdl, arg); }
void set_icon(u32 h) { if (h > 0x30000 && h <= 0x30008 && g_icon[h - 0x30001]) on_main(do_icon, g_icon[h - 0x30001]); }
NOTHING(user32, LoadIconA, 2, 0x30100)
NOTHING(user32, LoadCursorA, 2, 0x30200)
NOTHING(user32, LookupIconIdFromDirectoryEx, 5, 1)
NOTHING(user32, CreateIconFromResourceEx, 7, 0x30100)

API(user32, LoadStringA, 4)
{
    u32 mod = a[0] ? a[0] : g_base, r = find_resource(mod, 6, (a[1] >> 4) + 1);
    if (!r || !a[3]) return 0;
    const u16_u *s = GP(mod + G32(r));
    for (u32 k = a[1] & 15; k; k--) s += 1 + s[0];
    char b[4100];
    int n = utf16_to8((const u16 *)(const void *)(s + 1), s[0], b, 4096);
    if (n < 0) n = 0;
    b[n] = 0;
    snprintf(GP(a[2]), a[3], "%s", b);
    return (u32)strlen(GP(a[2]));
}

typedef struct { const char *text, *title; u32 type; int answer; } ask;
static void do_ask(void *arg)
{
    ask *q = arg;
    static const struct { int n; const char *text[3]; int id[3]; } SET[6] = {
        {1, {"OK"}, {1}}, {2, {"OK", "Cancel"}, {1, 2}}, {3, {"Abort", "Retry", "Ignore"}, {3, 4, 5}},
        {3, {"Yes", "No", "Cancel"}, {6, 7, 2}}, {2, {"Yes", "No"}, {6, 7}}, {2, {"Retry", "Cancel"}, {4, 2}}};
    int s = (int)(q->type & 15) < 6 ? (int)(q->type & 15) : 0, def = (int)(q->type >> 8 & 15);
    SDL_MessageBoxButtonData b[3];
    for (int k = 0; k < SET[s].n; k++)
        b[k] = (SDL_MessageBoxButtonData){(k == def ? SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT : 0) | (k == SET[s].n - 1 ? SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT : 0), SET[s].id[k], SET[s].text[k]};
    SDL_MessageBoxData d = {(q->type & 0xF0) == 0x10 ? SDL_MESSAGEBOX_ERROR : (q->type & 0xF0) == 0x30 ? SDL_MESSAGEBOX_WARNING : SDL_MESSAGEBOX_INFORMATION,
                            g_sdl, q->title, q->text, SET[s].n, b, NULL};
    q->answer = -1;
    if (!SDL_ShowMessageBox(&d, &q->answer) || q->answer < 0) q->answer = SET[s].id[SET[s].n - 1];
}
API(user32, MessageBoxA, 4)
{
    ask q = {a[1] ? GP(a[1]) : "", a[2] ? GP(a[2]) : "", a[3], 0};
    say("%s: %s", q.title, q.text);
    g_closing = 1;
    on_main(do_ask, &q);
    g_closing = 0;
    return (u32)q.answer;
}

/* --- rectangles and the clipboard --------------------------------------------------------------------------------------------------------------------- */

API(user32, SetRect, 5) { memcpy(GP(a[0]), a + 1, 16); return 1; }
API(user32, OffsetRect, 3) { u32 *r = GP(a[0]); r[0] += a[1]; r[2] += a[1]; r[1] += a[2]; r[3] += a[2]; return 1; }
API(user32, PtInRect, 3) { i32 *r = GP(a[0]), x = (i32)a[1], y = (i32)a[2]; return x >= r[0] && x < r[2] && y >= r[1] && y < r[3]; }
static int empty(const i32 *r) { return r[2] <= r[0] || r[3] <= r[1]; }
API(user32, IntersectRect, 3)
{
    i32 p[4], q[4], *o = GP(a[0]);
    memcpy(p, GP(a[1]), 16); memcpy(q, GP(a[2]), 16);
    for (int k = 0; k < 2; k++) { o[k] = p[k] > q[k] ? p[k] : q[k]; o[k + 2] = p[k + 2] < q[k + 2] ? p[k + 2] : q[k + 2]; }
    if (empty(p) || empty(q) || empty(o)) { memset(o, 0, 16); return 0; }
    return 1;
}
API(user32, UnionRect, 3)
{
    i32 p[4], q[4], *o = GP(a[0]);
    memcpy(p, GP(a[1]), 16); memcpy(q, GP(a[2]), 16);
    if (empty(p) && empty(q)) { memset(o, 0, 16); return 0; }
    if (empty(p)) memcpy(p, q, 16);
    if (empty(q)) memcpy(q, p, 16);
    for (int k = 0; k < 2; k++) { o[k] = p[k] < q[k] ? p[k] : q[k]; o[k + 2] = p[k + 2] > q[k + 2] ? p[k + 2] : q[k + 2]; }
    return 1;
}
static void do_clip(void *arg) { SDL_SetClipboardText(arg); }
NOTHING(user32, OpenClipboard, 1, 1)
NOTHING(user32, CloseClipboard, 0, 1)
NOTHING(user32, EmptyClipboard, 0, 1)
API(user32, SetClipboardData, 2) { if (a[0] == 1 && a[1]) on_main(do_clip, GP(a[1])); return a[1]; }
