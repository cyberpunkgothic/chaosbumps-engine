/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The launcher: a Windows 95 window with a Plus! style theme for each game (doc/frontend.md).
 *
 * Everything is drawn here, in the mock-up's units (a 640 x 536 window) times g.s, into one bitmap: the theme colours,
 * the edges, the menus, and the boxes, which are part of the same picture.  Drawing also lists what can be clicked
 * (g.hit), so what's on top is all that answers.
 *
 *   ChaosBumpsEngine [--play NAME] [--games DIR] [--settings DIR] [--script FILE]
 * --play (the desktop icons) starts a game at once, NAME being its folder's (HorrorLand, ChaosIsland, or Mutant); the
 * launcher stays out of sight and ends with it.
 * --script (tests) runs without showing a window; each line is one of: click X Y, key VK, alt VK, drop PATH, wait MS,
 * idle (until no copying is left), shot FILE.bmp, scale S, quit.  X and Y are the window's units.
 * Its desktop icons go in the settings folder's Desktop, not the user's. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <dbt.h>
#include <shellapi.h>
#include <shlobj.h>

#include <locale.h>
#include <math.h>
#include <process.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cb_art.h"
#include "cb_import.h"

#define TITLE L"ChaosBumps Engine"
#define CLASS L"ChaosBumpsLauncher"
#define MAIN_W 640
#define MAIN_H 536

/* --- themes and texts ---------------------------------------------------------------------------------------- */

typedef struct theme { unsigned face, lt, hi, sh, dk, t1, t2, win, sel, dis; } theme;

static const theme THEME[CB_NGAMES + 1] = {
    {0x9c93b5, 0xbdb5d1, 0xe6e0f3, 0x5d5476, 0x1b1428, 0x12330a, 0x4fae2b, 0xeef4df, 0x2b6e19, 0x5d5476},
    {0xc4a878, 0xdac59c, 0xf7eacb, 0x7d6238, 0x2a1a08, 0x5c1606, 0xe8851c, 0xfdf5de, 0x97320b, 0x7d6238},
    {0x9a9ccb, 0xbbbde0, 0xe8e9fb, 0x55578a, 0x12103a, 0x25085e, 0xc41a78, 0xf1eeff, 0x5b1b9c, 0x55578a},
    {0xc0c0c0, 0xdfdfdf, 0xffffff, 0x808080, 0x000000, 0x000080, 0x1084d0, 0xffffff, 0x000080, 0x808080},
};

static const struct { const wchar_t *name, *year; } GAME[CB_NGAMES] = {
    {L"Escape from HorrorLand", L"1996"}, {L"Chaos Island", L"1997"}, {L"Attack of the Mutant", L"1997"}};
static const int ORDER[CB_NGAMES] = {CB_MU, CB_CI, CB_HL};      /* by name, as Windows would list them */

/* settings.ini: ticked writes `on`; every game starts as DEF says */
static const struct option { int game, tab; const wchar_t *text; const char *key; int on, def; } OPTION[] = {
    {CB_HL, 0, L"Full screen (F11)", "fullscreen", 1, 1},
    {CB_HL, 0, L"Full-colour videos (F9)", "fullcolour", 1, 1},
    {CB_HL, 0, L"Smooth actor videos", "smoothactors", 1, 1},
    {CB_HL, 1, L"Keep the pointer inside the game (F10)", "mouselock", 1, 1},
    {CB_HL, 1, L"Walk with W, A, S, and D as well as the arrow keys", "wasd", 1, 1},
    {CB_CI, 0, L"Full screen (F11)", "fullscreen", 1, 1},
    {CB_CI, 0, L"Deinterlace videos (F9)", "interlaced", 0, 1},
    {CB_CI, 0, L"Low end graphics mode", "lowend", 1, 0},
    {CB_CI, 1, L"Keep the pointer inside the game (F10)", "mouselock", 1, 1},
    {CB_CI, 1, L"Scroll the map with the arrow keys or W, A, S, and D", "keyscroll", 1, 1},
    {CB_CI, 2, L"Enhanced AI", "enhancedai", 1, 1},
    {CB_MU, 0, L"Full screen (F11)", "fullscreen", 1, 1},
    {CB_MU, 1, L"Keep the pointer inside the game (F10)", "mouselock", 1, 1},
    {CB_MU, 1, L"Walk with W, A, S, and D as well as the arrow keys", "wasd", 1, 1},
};
#define NOPTION ((int)(sizeof OPTION / sizeof OPTION[0]))

/* the About box: '*' = bold, '-' = a line across */
static const wchar_t *const ABOUT[] = {
    L"*Licence",
    L"ChaosBumps Engine is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License, version 2 or (at your option) any later version. It comes with no warranty. See the Licences folder.",
    L"Video decoding by FFmpeg (GNU Lesser General Public License, version 2.1 or later). Display, sound, and input for HorrorLand by SDL 3 (zlib licence).",
    L"This is an unofficial fan project. It is not affiliated with or endorsed by the companies below. The games are not included.",
    L"-",
    L"*Goosebumps\x2122: Escape from Horrorland",
    L"(C) 1996 DreamWorks Interactive LLC. All rights reserved.",
    L"\"Escape from Horrorland\" is a trademark of Parachute Press. Scholastic, Scholastic Productions, and associated logos are trademarks and/or registered trademarks of Scholastic Inc.",
    L"(C) 1996 Scholastic. All rights reserved.",
    L"Goosebumps and associated logos are trademarks and/or registered trademarks of Parachute Press, Inc.",
    L"(C) 1994, 1996 Parachute Press Inc. All rights reserved.",
    L"-",
    L"*The Lost World: Jurassic Park - Chaos Island",
    L"\x00A9 1997 DreamWorks Interactive L.L.C. All rights reserved. DreamWorks Interactive is a trademark of DreamWorks L.L.C.",
    L"The Lost World: Jurassic Park \x2122 & \x00A9 1997 Universal City Studios, Inc. and Amblin Entertainment, Inc. All rights reserved. Licensed by Universal Studios Licensing, Inc.",
    L"Chaos Island is a trademark of Universal City Studios, Inc. and Amblin Entertainment, Inc.",
    L"-",
    L"*Goosebumps: Attack of the Mutant\x2122",
    L"\x00A9 1997 DreamWorks Interactive L.L.C. All rights reserved. DreamWorks Interactive is a trademark of DreamWorks L.L.C.",
    L"GOOSEBUMPS, PARACHUTE PRESS, ATTACK OF THE MUTANT and associated logos are trademarks of Parachute Press, Inc. Based on the Goosebumps book series by R. L. Stine (\x00A9 Parachute Press, Inc.) published by Scholastic in the U.S. and other countries. All rights reserved. Scholastic and associated logos are trademarks of Scholastic, Inc.",
};
#define NABOUT ((int)(sizeof ABOUT / sizeof ABOUT[0]))

/* --- state --------------------------------------------------------------------------------------------------- */

enum { D_NONE, D_WIZ, D_OPT, D_ABOUT, D_MSG };
enum { P_WHERE, P_LOOKING, P_FOUND, P_COPYING, P_DISC, P_DONE };            /* the wizard's pages */
enum { SRC_ISO, SRC_FOLDER, SRC_DISC };
enum {
    ID_NONE, ID_MIN, ID_CLOSE, ID_MENU, ID_ITEM, ID_GAME, ID_PLAY, ID_OPTIONS, ID_ADD, ID_ADD2, ID_REMOVE, ID_EXIT,
    ID_MATCH, ID_STD, ID_DESK, ID_WIZDESK, ID_MANUAL, ID_ABOUT, ID_COMBO, ID_COMBOITEM, ID_OK, ID_CANCEL, ID_TAB, ID_CHECK, ID_SRC, ID_BROWSE,
    ID_BACK, ID_NEXT, ID_PICK, ID_YESREMOVE, ID_UP, ID_DOWN, ID_PGUP, ID_PGDN, ID_THUMB
};

typedef struct hit { RECT r; int id, arg, focus; wchar_t key; } hit;        /* key = its underlined letter */

static struct {
    HWND w;
    HDC dc;
    HBITMAP bmp;
    unsigned *bits;
    int cw, ch;                             /* the picture's size */
    double s;
    int hidden, playing, once;              /* once: started by a desktop icon */
    HFONT font[6];
    hit hit[64];
    int nhit;
    POINT mouse;
    int down, down_arg, focus, focus_arg, show_focus;
    int menu, menu_hot, combo;              /* menu: 0 none, else 1-3 */
    int dialog, cur, match, have[CB_NGAMES];
    int tab, ticked[NOPTION];
    int linked, want_link;                  /* the chosen game has a desktop icon; the one being added is to get one */
    int about_y, about_h, about_view, drag_y, drag_from;
    wchar_t msg_title[64], msg[900];
    int msg_remove;
    /* the wizard */
    int page, src, adding, found[CB_NGAMES], disc, disc_again, disc_scan;
    wchar_t path[3][CB_PATH], problem[512];
    cb_source *source;
    volatile LONG busy, cancel;
    volatile LONG percent;
    HANDLE answer;
    cb_source *given;
    cb_report report;
    int result;
    /* pictures: the game's own, and as scaled for g.s */
    cb_image *cover[CB_NGAMES], *icon[CB_NGAMES];
    cb_image *scover[CB_NGAMES], *sicon[CB_NGAMES], *banner, *own[2];       /* own: the launcher's icon, small and large */
    int banner_theme;
    wchar_t games[CB_PATH], settings[CB_PATH], exe[CB_PATH];
    FILE *script;
    ULONGLONG wait_until;
} g = {.cur = -1, .match = 1, .want_link = 1, .s = 1};

enum { WM_SCANNED = WM_APP, WM_COPIED, WM_NEEDDISC, WM_GAMEOVER, WM_PLAYNOW };
enum { F_TEXT, F_BOLD, F_BOLD12, F_BOLD13, F_BOLD15, F_ITALIC };

static void act(int id, int arg);
static void redraw(void);

static void put(wchar_t *out, size_t n, const wchar_t *fmt, ...)
{
    va_list va;
    va_start(va, fmt);
    _vsnwprintf(out, n, fmt, va);
    va_end(va);
    out[n - 1] = 0;
}

/* --- settings.ini and launcher.ini --------------------------------------------------------------------------- */

static void ini_path(const wchar_t *dir, const wchar_t *file, wchar_t *p)
{
    CreateDirectoryW(g.settings, NULL);
    put(p, CB_PATH, L"%ls\\%ls", g.settings, dir);
    if (dir[0]) CreateDirectoryW(p, NULL);
    put(p, CB_PATH, L"%ls\\%ls%ls%ls", g.settings, dir, dir[0] ? L"\\" : L"", file);
}

static int ini_get(const wchar_t *p, const char *key, int def)
{
    char line[256];
    size_t n = strlen(key);
    FILE *f = _wfopen(p, L"r");
    if (!f) return def;
    while (fgets(line, sizeof line, f)) if (!_strnicmp(line, key, n) && line[n] == '=') def = atoi(line + n + 1);
    fclose(f);
    return def;
}

static int ini_set(const wchar_t *p, const char *key, int v)        /* the other lines are kept */
{
    char line[256], keep[8192] = "";
    size_t n = strlen(key), k = 0;
    FILE *f = _wfopen(p, L"r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            size_t l = strlen(line);
            if ((!_strnicmp(line, key, n) && line[n] == '=') || k + l + 2 > sizeof keep) continue;
            memcpy(keep + k, line, l + 1);
            k += l;
        }
        fclose(f);
    }
    if (k && keep[k - 1] != '\n') strcat(keep, "\n");
    f = _wfopen(p, L"w");
    if (!f) return -1;
    fprintf(f, "%s%s=%d\n", keep, key, v);
    return fclose(f);
}

static void save_own(void)
{
    wchar_t p[CB_PATH];
    if (g.hidden && !g.script) return;
    ini_path(L"", L"launcher.ini", p);
    ini_set(p, "matchgame", g.match);
    if (g.cur >= 0) ini_set(p, "game", g.cur);
}

/* --- pictures ------------------------------------------------------------------------------------------------ */

static void drop(cb_image **i) { cb_image_free(*i); *i = NULL; }

static void drop_scaled(void)
{
    for (int k = 0; k < CB_NGAMES; k++) { drop(&g.scover[k]); drop(&g.sicon[k]); }
    drop(&g.own[0]);
    drop(&g.own[1]);
    drop(&g.banner);
}

/* the launcher's own icon (make_icon.py), N device pixels across */
static cb_image *own_icon(int n)
{
    HICON h = LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, n, n, 0);
    ICONINFO f;
    cb_image *i = NULL;
    if (h && GetIconInfo(h, &f)) {
        BITMAPINFO b = {{sizeof(BITMAPINFOHEADER), n, -n, 1, 32, BI_RGB}};
        HDC dc = GetDC(NULL);
        i = cb_image_new(n, n);
        if (i) GetDIBits(dc, f.hbmColor, 0, n, i->px, &b, DIB_RGB_COLORS);
        ReleaseDC(NULL, dc);
        DeleteObject(f.hbmColor);
        DeleteObject(f.hbmMask);
    }
    if (h) DestroyIcon(h);
    return i;
}

/* what's imported now, with its pictures */
static void refresh(void)
{
    wchar_t dir[CB_PATH];
    for (int k = 0; k < CB_NGAMES; k++) {
        int had = g.have[k];
        g.have[k] = cb_import_have(k, g.games);
        if (g.have[k] && !had) {
            cb_import_path(k, g.games, dir, CB_PATH);
            g.cover[k] = cb_art_cover(k, dir);
            g.icon[k] = cb_art_icon(k, dir, 1);
            cb_art_icon_file(k, dir);
        } else if (!g.have[k] && had) {
            drop(&g.cover[k]); drop(&g.icon[k]);
            drop(&g.scover[k]); drop(&g.sicon[k]);
        }
    }
    if (g.cur < 0 || !g.have[g.cur]) {
        g.cur = -1;
        for (int k = CB_NGAMES - 1; k >= 0; k--) if (g.have[ORDER[k]]) g.cur = ORDER[k];
    }
}

/* I over the picture at device X, Y, cut to the picture */
static void blit(const cb_image *i, int x, int y)
{
    if (!i) return;
    GdiFlush();
    for (int v = max(0, -y); v < i->h && y + v < g.ch; v++)
        for (int u = max(0, -x); u < i->w && x + u < g.cw; u++) {
            unsigned p = i->px[(size_t)v * i->w + u], a = p >> 24, *d = &g.bits[(size_t)(y + v) * g.cw + x + u], q = *d;
            if (a == 255) { *d = p & 0xFFFFFF; continue; }
            if (!a) continue;
            unsigned c = 0;
            for (int b = 0; b < 24; b += 8) c |= (((p >> b & 255) * a + (q >> b & 255) * (255 - a) + 127) / 255) << b;
            *d = c;
        }
}

/* --- drawing ------------------------------------------------------------------------------------------------- */

static theme T;         /* the theme being drawn */

static int X(double x) { return (int)floor(x * g.s + .5); }
static int Y(double y) { return (int)floor(y * g.s + .5); }
static int L(double v) { int k = (int)floor(v * g.s + .5); return k < 1 ? 1 : k; }
static COLORREF cr(unsigned c) { return RGB(c >> 16 & 255, c >> 8 & 255, c & 255); }
static RECT R(double x, double y, double w, double h) { RECT r = {X(x), Y(y), X(x + w), Y(y + h)}; return r; }

static void fill_dev(RECT r, unsigned c) { SetDCBrushColor(g.dc, cr(c)); FillRect(g.dc, &r, GetStockObject(DC_BRUSH)); }
static void fill(double x, double y, double w, double h, unsigned c) { fill_dev(R(x, y, w, h), c); }

/* a one-unit ring just inside R, which shrinks: top and left in A, bottom and right in B */
static void ring(RECT *r, unsigned a, unsigned b)
{
    int t = L(1);
    fill_dev((RECT){r->left, r->top, r->right, r->top + t}, a);
    fill_dev((RECT){r->left, r->top, r->left + t, r->bottom}, a);
    fill_dev((RECT){r->left, r->bottom - t, r->right, r->bottom}, b);
    fill_dev((RECT){r->right - t, r->top, r->right, r->bottom}, b);
    InflateRect(r, -t, -t);
}

static void sunk(double x, double y, double w, double h, unsigned c)
{
    RECT r = R(x, y, w, h);
    fill_dev(r, c);
    ring(&r, T.sh, T.hi);
    ring(&r, T.dk, T.lt);
}

static void frame(double x, double y, double w, double h)           /* a window or a menu */
{
    RECT r = R(x, y, w, h);
    fill_dev(r, T.face);
    ring(&r, T.lt, T.dk);
    ring(&r, T.hi, T.sh);
}

static void text(double x, double y, double w, double h, const wchar_t *s, int font, unsigned c, UINT how)
{
    RECT r = R(x, y, w, h);
    SelectObject(g.dc, g.font[font]);
    SetTextColor(g.dc, cr(c));
    DrawTextW(g.dc, s, -1, &r, how);
}

#define LINE (DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX)
#define PARA (DT_WORDBREAK | DT_NOPREFIX)

/* lines of text breaking at W; returns the height in units */
static double para(double x, double y, double w, const wchar_t *s, int font, unsigned c)
{
    RECT r = R(x, y, w, 1);
    text(x, y, w, 2000, s, font, c, PARA);
    SelectObject(g.dc, g.font[font]);
    DrawTextW(g.dc, s, -1, &r, PARA | DT_CALCRECT);
    return (r.bottom - r.top) / g.s;
}

static wchar_t letter(const wchar_t *s) { const wchar_t *a = wcschr(s, L'&'); return a ? (wchar_t)towupper(a[1]) : 0; }

static void add_hit(double x, double y, double w, double h, int id, int arg, int focus, wchar_t key)
{
    if (g.nhit < 64) g.hit[g.nhit++] = (hit){R(x, y, w, h), id, arg, focus, key};
}

static int is_down(int id, int arg)                     /* held, with the pointer still on it */
{
    if (g.down != id || g.down_arg != arg) return 0;
    for (int i = g.nhit - 1; i >= 0; i--) if (PtInRect(&g.hit[i].r, g.mouse)) return g.hit[i].id == id && g.hit[i].arg == arg;
    return 0;
}

static int has_focus(int id, int arg) { return g.show_focus && g.focus == id && g.focus_arg == arg; }

static void dotted(double x, double y, double w, double h, unsigned c)
{
    RECT r = R(x, y, w, h);
    int t = L(1);
    GdiFlush();
    for (int v = r.top; v < r.bottom; v++)
        for (int u = r.left; u < r.right; u++)
            if ((u < r.left + t || u >= r.right - t || v < r.top + t || v >= r.bottom - t) &&
                !((u - r.left) / t + (v - r.top) / t & 1) && u >= 0 && v >= 0 && u < g.cw && v < g.ch) g.bits[(size_t)v * g.cw + u] = c;
}

static void disabled_text(double x, double y, double w, double h, const wchar_t *s, int font, UINT how)
{
    text(x + 1, y + 1, w, h, s, font, T.hi, how);
    text(x, y, w, h, s, font, T.dis, how);
}

#define B_DEF 1
#define B_OFF 2
#define B_BIG 4
static void button(double x, double y, double w, double h, const wchar_t *s, int id, int flags)
{
    RECT r = R(x, y, w, h);
    int font = flags & B_BIG ? F_BOLD13 : F_TEXT;
    UINT how = DT_SINGLELINE | DT_VCENTER | DT_CENTER;
    if (!(flags & B_OFF)) add_hit(x, y, w, h, id, 0, 1, letter(s));
    int d = is_down(id, 0);
    fill_dev(r, T.face);
    if (flags & B_DEF) ring(&r, 0, 0);
    if (d) ring(&r, T.sh, T.sh);
    else { ring(&r, T.hi, T.dk); ring(&r, T.lt, T.sh); }
    if (flags & B_OFF) disabled_text(x, y, w, h, s, font, how);
    else text(x + d, y + d, w, h, s, font, 0, how);
    if (has_focus(id, 0)) dotted(x + 4, y + 4, w - 8, h - 8, 0);
}

static void title_bar(double x, double y, double w, const wchar_t *s, const cb_image *icon)
{
    RECT r = R(x, y, w, 18);
    for (int u = r.left, n = max(1, r.right - r.left - 1); u < r.right; u++) {
        unsigned c = 0;
        for (int b = 0; b < 24; b += 8) c |= ((T.t1 >> b & 255) * (n - (u - r.left)) + (T.t2 >> b & 255) * (u - r.left)) / n << b;
        fill_dev((RECT){u, r.top, u + 1, r.bottom}, c);
    }
    if (icon) blit(icon, X(x + 3), Y(y + 1));
    text(x + (icon ? 23 : 3), y, w - 80, 18, s, F_BOLD, 0xFFFFFF, LINE);
}

static void caption_button(double x, double y, int id)
{
    RECT r = R(x, y, 16, 14);
    int d, t = L(1);
    add_hit(x, y, 16, 14, id, 0, 0, 0);
    d = is_down(id, 0) ? t : 0;
    fill_dev(r, T.face);
    if (d) { ring(&r, T.dk, T.hi); ring(&r, T.sh, T.lt); } else { ring(&r, T.hi, T.dk); ring(&r, T.lt, T.sh); }
    int a = X(x) + d, b = Y(y) + d;
#define BOX(u, v, w, h) fill_dev((RECT){a + L(u), b + L(v), a + L(u) + L(w), b + L(v) + L(h)}, 0)
    if (id == ID_MIN) BOX(4, 9, 6, 2);
    if (id == ID_CLOSE) for (int k = 0; k < 7; k++) { BOX(4 + k, 3 + k, 2, 1); BOX(4 + k, 9 - k, 2, 1); }
#undef BOX
}

static void group(double x, double y, double w, double h, const wchar_t *s)
{
    RECT r = R(x, y, w, h), o = r, t = {0, 0, 0, 0};
    int k = L(1);
    OffsetRect(&o, k, k);
    ring(&o, T.hi, T.hi);
    ring(&r, T.sh, T.sh);
    SelectObject(g.dc, g.font[F_TEXT]);
    DrawTextW(g.dc, s, -1, &t, LINE | DT_CALCRECT);
    double tw = t.right / g.s;
    fill(x + 8, y - 2, tw + 6, 5, T.face);
    text(x + 11, y - 7, tw + 4, 14, s, F_TEXT, 0, LINE);
}

/* a disc, or a filled round dot */
static void round_dot(double cx, double cy, double rad, unsigned c)
{
    int x0 = X(cx - rad) - 1, x1 = X(cx + rad) + 1, y0 = Y(cy - rad) - 1, y1 = Y(cy + rad) + 1;
    double px = cx * g.s, py = cy * g.s, pr = rad * g.s;
    GdiFlush();
    for (int v = max(0, y0); v <= y1 && v < g.ch; v++)
        for (int u = max(0, x0); u <= x1 && u < g.cw; u++) {
            double a = pr + .5 - hypot(u + .5 - px, v + .5 - py);
            if (a <= 0) continue;
            if (a > 1) a = 1;
            unsigned *d = &g.bits[(size_t)v * g.cw + u], o = 0;
            for (int b = 0; b < 24; b += 8) o |= (unsigned)((*d >> b & 255) * (1 - a) + (c >> b & 255) * a + .5) << b;
            *d = o;
        }
}

static void check(double x, double y, double w, const wchar_t *s, int on, int radio, int id, int arg)
{
    add_hit(x, y, w, 15, id, arg, 1, 0);
    if (radio) {
        round_dot(x + 7, y + 8, 7, T.hi);
        round_dot(x + 6.3, y + 7.3, 6.5, T.sh);
        round_dot(x + 7, y + 8, 5.6, T.dk);
        round_dot(x + 7.2, y + 8.2, 5, T.win);
        if (on) round_dot(x + 7, y + 8, 2.2, 0);
    } else {
        RECT r = R(x, y + 1, 13, 13);
        fill_dev(r, T.win);
        ring(&r, T.sh, T.hi);
        ring(&r, T.dk, T.lt);
        if (on) for (int k = 0; k < 7; k++) fill(x + 3 + k, y + 1 + (k < 3 ? 5 + k : 9 - k), 1, 3, 0);
    }
    text(x + 19, y, w - 19, 15, s, F_TEXT, 0, LINE);
    if (has_focus(id, arg)) dotted(x + 17, y, w - 17, 15, 0);
}

static void rule(double x, double y, double w)
{
    RECT r = R(x, y, w, 1);
    int t = L(1);
    r.bottom = r.top + t;
    fill_dev(r, T.sh);
    OffsetRect(&r, 0, t);
    fill_dev(r, T.hi);
}

/* --- the wizard's picture: a disc in a folder ---------------------------------------------------------------- */

static int in_poly(const double (*p)[2], int n, double x, double y)
{
    int in = 0;
    for (int i = 0, j = n - 1; i < n; j = i++)
        if ((p[i][1] > y) != (p[j][1] > y) && x < (p[j][0] - p[i][0]) * (y - p[i][1]) / (p[j][1] - p[i][1]) + p[i][0]) in = !in;
    return in;
}

static unsigned mix(unsigned a, unsigned b, double t)
{
    unsigned c = 0;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    for (int k = 0; k < 24; k += 8) c |= (unsigned)((a >> k & 255) * (1 - t) + (b >> k & 255) * t + .5) << k;
    return c;
}

static unsigned banner_at(double x, double y)
{
    static const double BACK[][2] = {{14, 62}, {52, 62}, {60, 71}, {126, 71}, {126, 84}, {14, 84}},
                        FRONT[][2] = {{14, 81}, {126, 81}, {118, 121}, {22, 121}};
    static const unsigned SHINE[] = {0xffffff, 0xb9c4d4, 0xf3d9f2, 0xbfe9e2, 0x8a93a3};
    static const double AT[] = {0, .3, .45, .6, 1};
    unsigned c = mix(T.t2, T.t1, (x * .34 + y * .94) / 280);
    if (hypot(x - 76, y - 152) < 54) c = mix(c, 0, .33);
    double r = hypot(x - 70, y - 145);
    if (r < 54) {
        double t = (x - 16 + y - 91) / 216;
        int k = 0;
        while (k < 3 && t > AT[k + 1]) k++;
        c = r > 53 ? 0x333333 : mix(SHINE[k], SHINE[k + 1], (t - AT[k]) / (AT[k + 1] - AT[k]));
        if (r < 17) c = r > 16 ? 0x555555 : 0xd8dde6;
        if (r < 8) c = r > 7 ? 0x333333 : T.t1;
    }
    if (in_poly(BACK, 6, x, y)) c = in_poly(BACK, 6, x - 1, y - 1) && in_poly(BACK, 6, x + 1, y + 1) ? 0xf5d565 : 0x5a4300;
    if (in_poly(FRONT, 4, x, y)) c = mix(c, in_poly(FRONT, 4, x - 1, y - 1) && in_poly(FRONT, 4, x + 1, y + 1) ? 0xffe89a : 0x5a4300, .95);
    return c;
}

static void banner(double x, double y, int theme_no)
{
    if (!g.banner || g.banner_theme != theme_no) {
        drop(&g.banner);
        g.banner = cb_image_new(L(140), L(250));
        g.banner_theme = theme_no;
        for (int v = 0; g.banner && v < g.banner->h; v++)
            for (int u = 0; u < g.banner->w; u++) {
                unsigned s[3] = {0};
                for (int k = 0; k < 9; k++) {
                    unsigned c = banner_at((u + (k % 3 + .5) / 3) / g.s, (v + (k / 3 + .5) / 3) / g.s);
                    s[0] += c >> 16 & 255; s[1] += c >> 8 & 255; s[2] += c & 255;
                }
                g.banner->px[v * g.banner->w + u] = 0xFF000000 | s[0] / 9 << 16 | s[1] / 9 << 8 | s[2] / 9;
            }
    }
    blit(g.banner, X(x), Y(y));
    RECT r = R(x, y, 140, 250);
    ring(&r, T.sh, T.hi);
    ring(&r, T.dk, T.lt);
}

/* --- the window ---------------------------------------------------------------------------------------------- */

static cb_image *scaled(cb_image **s, const cb_image *i)
{
    if (!*s && i) *s = cb_image_scale(i, L(i->w), L(i->h), 0);
    return *s;
}

static void icon_at(int k, double x, double y)          /* in a 48 x 48 space, at its own size */
{
    cb_image *i = scaled(&g.sicon[k], g.icon[k]);
    if (i) blit(i, X(x + 24) - i->w / 2, Y(y + 24) - i->h / 2);
}

#define NITEM 8
static const struct { const wchar_t *text; int id; } ITEM[3][NITEM] = {
    {{L"&Play", ID_PLAY}, {L"&Options...", ID_OPTIONS}, {L"Desktop &Icon", ID_DESK}, {L"-"}, {L"A&dd Game...", ID_ADD},
     {L"&Remove...", ID_REMOVE}, {L"-"}, {L"E&xit", ID_EXIT}},
    {{L"&Match the Game", ID_MATCH}, {L"&Windows Standard", ID_STD}},
    {{L"&Manual", ID_MANUAL}, {L"&About ChaosBumps Engine...", ID_ABOUT}}};
static const struct { const wchar_t *name; double x, w; } MENU[3] = {{L"&Game", 3, 40}, {L"&View", 43, 36}, {L"&Help", 79, 36}};

static int item_on(int id) { return (id != ID_PLAY && id != ID_OPTIONS && id != ID_DESK && id != ID_REMOVE) || g.cur >= 0; }

static void draw_menu(int m)
{
    double h = 6, y = 43;
    for (int i = 0; i < NITEM && ITEM[m][i].text; i++) h += ITEM[m][i].text[0] == L'-' ? 8 : 18;
    frame(MENU[m].x, 40, 178, h);
    for (int i = 0; i < NITEM && ITEM[m][i].text; i++) {
        if (ITEM[m][i].text[0] == L'-') { rule(MENU[m].x + 4, y + 3, 170); y += 8; continue; }
        int on = item_on(ITEM[m][i].id), hot = g.menu_hot == i;
        if (hot) fill(MENU[m].x + 3, y, 172, 18, T.sel);
        UINT how = DT_SINGLELINE | DT_VCENTER;
        if (!on) { if (hot) text(MENU[m].x + 21, y, 150, 18, ITEM[m][i].text, F_TEXT, T.dis, how); else disabled_text(MENU[m].x + 21, y, 150, 18, ITEM[m][i].text, F_TEXT, how); }
        else text(MENU[m].x + 21, y, 150, 18, ITEM[m][i].text, F_TEXT, hot ? 0xFFFFFF : 0, how);
        int tick = (ITEM[m][i].id == ID_MATCH && g.match) || (ITEM[m][i].id == ID_STD && !g.match) || (ITEM[m][i].id == ID_DESK && g.cur >= 0 && g.linked);
        if (tick) for (int k = 0; k < 7; k++) fill(MENU[m].x + 8 + k, y + 4 + (k < 3 ? 3 + k : 7 - k), 1, 2, hot ? 0xFFFFFF : 0);
        add_hit(MENU[m].x + 3, y, 172, 18, on ? ID_ITEM : ID_NONE, i, 0, letter(ITEM[m][i].text));
        y += 18;
    }
}

static void draw_main(void)
{
    wchar_t s[300];
    frame(0, 0, MAIN_W, MAIN_H);
    if (!g.own[0]) g.own[0] = own_icon(L(16));
    title_bar(3, 3, MAIN_W - 6, TITLE, g.own[0]);
    caption_button(602, 5, ID_MIN);
    caption_button(620, 5, ID_CLOSE);
    for (int m = 0; m < 3; m++) {
        if (g.menu == m + 1) fill(MENU[m].x, 21, MENU[m].w, 19, T.sel);
        text(MENU[m].x, 21, MENU[m].w, 19, MENU[m].name, F_TEXT, g.menu == m + 1 ? 0xFFFFFF : 0, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        add_hit(MENU[m].x, 21, MENU[m].w, 19, ID_MENU, m, 0, letter(MENU[m].name));
    }

    sunk(10, 50, 196, 262, T.win);
    int n = 0;
    for (int o = 0; o < CB_NGAMES; o++) {
        int k = ORDER[o];
        if (!g.have[k]) continue;
        double y = 52 + 60 * n++;
        int sel = k == g.cur;
        if (sel) { fill(12, y, 192, 60, T.sel); dotted(12, y, 192, 60, 0xFFFFFF); }
        icon_at(k, 18, y + 6);
        text(74, y, 128, 60, GAME[k].name, F_TEXT, sel ? 0xFFFFFF : 0, LINE);
        add_hit(12, y, 192, 60, ID_GAME, k, sel, 0);
    }
    if (!n) para(26, 66, 170, L"No games yet.\nClick Add Game to import one.", F_TEXT, 0x444444);

    button(10, 320, 95, 23, L"A&dd Game...", ID_ADD, 0);
    button(111, 320, 95, 23, L"&Remove...", ID_REMOVE, g.cur < 0 ? B_OFF : 0);

    sunk(216, 50, 412, 368, g.cur >= 0 ? 0 : T.face);
    if (g.cur >= 0) {
        cb_image *c = scaled(&g.scover[g.cur], g.cover[g.cur]);
        if (c) blit(c, X(422) - c->w / 2, Y(234) - c->h / 2);
        else text(226, 60, 392, 348, GAME[g.cur].name, F_BOLD15, 0xFFFFFF, LINE | DT_CENTER);
    } else {
        text(226, 200, 392, 20, L"Your games appear here once you import them.", F_TEXT, 0, LINE | DT_CENTER);
        button(372, 230, 100, 23, L"Add Game...", ID_ADD2, 0);
    }

    group(10, 366, 196, 52, L"Theme");
    sunk(20, 380, 176, 23, T.win);
    text(26, 380, 140, 23, g.match ? L"Match the game" : L"Windows Standard", F_TEXT, 0, LINE);
    { RECT r = R(178, 382, 16, 19); fill_dev(r, T.face); ring(&r, T.hi, T.dk); ring(&r, T.lt, T.sh); }
    for (int k = 0; k < 4; k++) fill(182.5 + k, 390 + k, 7 - 2 * k, 1, 0);
    add_hit(20, 380, 176, 23, ID_COMBO, 0, 1, 0);
    if (has_focus(ID_COMBO, 0)) dotted(23, 383, 153, 17, 0);

    group(216, 430, 300, 62, L"Game");
    if (g.cur >= 0) {
        text(226, 444, 284, 16, CB_GAME_NAME[g.cur], F_BOLD12, 0, LINE);
        put(s, 300, L"DreamWorks Interactive, %ls", GAME[g.cur].year);
        text(226, 460, 284, 15, s, F_TEXT, 0, LINE);
    } else disabled_text(226, 444, 284, 16, L"No game selected", F_TEXT, LINE);
    button(526, 424, 102, 38, L"&Play", ID_PLAY, B_BIG | (g.cur < 0 ? B_OFF : B_DEF));
    button(526, 468, 102, 23, L"&Options...", ID_OPTIONS, g.cur < 0 ? B_OFF : 0);

    RECT r = R(4, 513, 430, 19);
    ring(&r, T.sh, T.hi);
    r = R(436, 513, 200, 19);
    ring(&r, T.sh, T.hi);
    put(s, 300, L"%d game%ls", n, n == 1 ? L"" : L"s");
    text(10, 513, 400, 19, s, F_TEXT, 0, LINE);
    text(442, 513, 190, 19, L"No disc needed to play", F_TEXT, 0, LINE);

    if (g.combo) {
        fill(20, 403, 176, 36, 0);
        fill(21, 404, 174, 34, T.win);
        for (int k = 0; k < 2; k++) {
            if (g.menu_hot == k) fill(21, 404 + 17 * k, 174, 17, T.sel);
            text(25, 404 + 17 * k, 168, 17, k ? L"Windows Standard" : L"Match the game", F_TEXT, g.menu_hot == k ? 0xFFFFFF : 0, LINE);
            add_hit(21, 404 + 17 * k, 174, 17, ID_COMBOITEM, k, 0, 0);
        }
    }
    if (g.menu) draw_menu(g.menu - 1);
}

/* --- the boxes ----------------------------------------------------------------------------------------------- */

static int cd_drives(wchar_t *list, int n)
{
    DWORD d = GetLogicalDrives();
    int k = 0;
    for (int i = 0; i < 26 && k < n; i++) {
        wchar_t root[4] = {(wchar_t)(L'A' + i), L':', L'\\', 0};
        if (d >> i & 1 && GetDriveTypeW(root) == DRIVE_CDROM) list[k++] = root[0];
    }
    return k;
}

static void draw_where(double x, double y)              /* ISO, folder, or disc, and which one */
{
    static const wchar_t *const K[] = {L"A disc image (ISO)", L"A folder of game files", L"The original disc"},
                         *const N[] = {L"Disc image:", L"Folder:", L"Drive:"};
    for (int k = 0; k < 3; k++) check(x, y + 21 * k, 200, K[k], g.src == k, 1, ID_SRC, k);
    text(x, y + 72, 200, 15, N[g.src], F_TEXT, 0, LINE);
    sunk(x, y + 89, 219, 21, T.win);
    const wchar_t *p = g.path[g.src];
    text(x + 4, y + 89, 211, 21, p[0] ? p : g.src == SRC_DISC ? L"No CD drive found" : L"", F_TEXT, 0, LINE | DT_PATH_ELLIPSIS);
    button(x + 225, y + 88, 75, 23, g.src == SRC_DISC ? L"Nex&t Drive" : L"B&rowse...", ID_BROWSE, g.src == SRC_DISC && !p[0] ? B_OFF : 0);
    if (g.problem[0]) para(x, y + 120, 300, g.problem, F_TEXT, 0);
}

static void draw_wizard(void)
{
    double x = 76, y = 88, px = x + 168, py = y + 34;
    wchar_t s[900];
    int back = 0, next = B_DEF, n = 0;
    const wchar_t *nt = L"&Next >";
    frame(x, y, 488, 340);
    title_bar(x + 3, y + 3, 482, L"Add Game Wizard", NULL);
    banner(x + 13, y + 32, g.match && g.cur >= 0 ? g.cur : CB_NGAMES);
#define HEAD(t) text(px, py, 300, 18, t, F_BOLD13, 0, LINE)
    switch (g.page) {
    case P_WHERE:
        HEAD(L"Where is the game?");
        draw_where(px, py + 27);
        back = B_OFF;
        if (!g.path[g.src][0]) next = B_OFF;
        break;
    case P_LOOKING:
        HEAD(L"Looking for games");
        para(px, py + 28, 300, L"Reading the files there...", F_TEXT, 0);
        back = next = B_OFF;
        break;
    case P_FOUND:
        for (int k = 0; k < CB_NGAMES; k++) n += g.found[k] != 0;
        HEAD(n > 1 ? L"Found some games" : L"Found a game");
        {
            double at = py + 26;
            for (int o = 0; o < CB_NGAMES; o++) {
                int k = ORDER[o];
                if (!g.found[k]) continue;
                if (n > 1) { check(px, at, 290, CB_GAME_NAME[k], g.adding == k, 1, ID_PICK, k); at += 21; }
                else { text(px, at, 300, 18, CB_GAME_NAME[k], F_BOLD, 0, LINE); at += 18; }
            }
            put(s, 900, L"The files the game needs will be copied into the Games folder. Your original is not changed, and you will not need it to play.%ls",
                g.adding >= 0 && g.found[g.adding] != cb_import_discs(g.adding) ? L"\n\nThis game came on two discs. You will be asked for the other one." : L"");
            para(px, at + 12, 300, s, F_TEXT, 0);
            check(px, y + 270, 290, L"Put an icon on the desktop", g.want_link, 0, ID_WIZDESK, 0);
        }
        nt = L"&Import";
        break;
    case P_COPYING:
        HEAD(L"Importing");
        put(s, 900, L"Copying %ls...", GAME[g.adding].name);
        text(px, py + 27, 300, 15, s, F_TEXT, 0, LINE);
        sunk(px, py + 52, 300, 20, T.win);
        for (int k = 0; k < g.percent * 296 / 100; k += 12) fill(px + 2 + k, py + 54, min(10, 296 - k), 16, T.sel);
        back = next = B_OFF;
        break;
    case P_DISC:
        put(s, 900, g.disc_again ? L"That isn't disc %d" : L"Disc %d, please", g.disc);
        HEAD(s);
        put(s, 900, L"%ls came on two discs. Where is disc %d?", GAME[g.adding].name, g.disc);
        py += 18;
        para(px, py + 6, 300, s, F_TEXT, 0);
        draw_where(px, py + 42);
        back = B_OFF;
        if (!g.path[g.src][0]) next = B_OFF;
        break;
    case P_DONE:
        HEAD(g.result ? L"The game was not added" : L"Ready to play");
        if (g.result) put(s, 900, L"%ls", g.report.error);
        else if (!g.report.ndiffer) put(s, 900, L"%ls has been added to your games.", CB_GAME_NAME[g.adding]);
        else put(s, 900, L"%ls has been added to your games.\n\n%d of its files differ from the release this program was made with. It may be another release, or a damaged copy. If the game misbehaves, try another copy.",
                 CB_GAME_NAME[g.adding], g.report.ndiffer);
        if (!g.result) icon_at(g.adding, px - 2, py + 22);
        para(px, py + (g.result ? 28 : 78), 300, s, F_TEXT, 0);
        back = B_OFF;
        nt = L"&Finish";
    }
#undef HEAD
    rule(x + 12, y + 296, 464);
    button(x + 241, y + 307, 75, 23, L"< &Back", ID_BACK, back);
    button(x + 316, y + 307, 75, 23, nt, ID_NEXT, next);
    button(x + 403, y + 307, 75, 23, L"Cancel", ID_CANCEL, g.page == P_DONE ? B_OFF : 0);
}

static void draw_options(void)
{
    static const wchar_t *const TABS[] = {L"Display", L"Controls", L"Game"};
    static const int TX[] = {0, 53, 110}, TW[] = {53, 57, 45};
    double x = 120, y = 98;
    wchar_t s[100];
    frame(x, y, 400, 320);
    put(s, 100, L"%ls Options", GAME[g.cur].name);
    title_bar(x + 3, y + 3, 394, s, NULL);
    RECT r = R(x + 10, y + 48, 380, 230);
    ring(&r, T.hi, T.dk);
    ring(&r, T.face, T.sh);
    for (int k = 0; k < 3; k++) {
        int any = 0, on = k == g.tab;
        for (int i = 0; i < NOPTION; i++) any |= OPTION[i].game == g.cur && OPTION[i].tab == k;
        if (!any) continue;
        double tx = x + 10 + TX[k], ty = y + (on ? 26 : 28), th = on ? 23 : 20;
        fill(tx, ty, TW[k], th, T.face);
        fill(tx + 1, ty, TW[k] - 2, 1, T.hi);
        fill(tx, ty + 1, 1, th - 1, T.hi);
        fill(tx + TW[k] - 1, ty + 1, 1, th - 2, T.dk);
        fill(tx + TW[k] - 2, ty + 1, 1, th - 2, T.sh);
        text(tx, ty, TW[k], 20, TABS[k], F_TEXT, 0, LINE | DT_CENTER);
        add_hit(tx, ty, TW[k], 20, ID_TAB, k, 1, 0);
        if (has_focus(ID_TAB, k)) dotted(tx + 4, ty + 3, TW[k] - 8, 14, 0);
    }
    double oy = y + 64;
    for (int i = 0; i < NOPTION; i++) {
        if (OPTION[i].game != g.cur || OPTION[i].tab != g.tab) continue;
        check(x + 24, oy, 350, OPTION[i].text, g.ticked[i], 0, ID_CHECK, i);
        oy += 21;
    }
    button(x + 234, y + 287, 75, 23, L"OK", ID_OK, B_DEF);
    button(x + 315, y + 287, 75, 23, L"Cancel", ID_CANCEL, 0);
}

static void draw_about(void)
{
    double x = 90, y = 56, tx = x + 16;
    int n = 0;
    frame(x, y, 460, 424);
    title_bar(x + 3, y + 3, 454, L"About ChaosBumps Engine", NULL);
    for (int o = 0; o < CB_NGAMES; o++) if (g.have[ORDER[o]]) icon_at(ORDER[o], tx + 52 * n++, y + 34);
    if (!g.own[1]) g.own[1] = own_icon(L(64));
    blit(g.own[1], X(x + 444 - 64), Y(y + 34));
    text(tx, y + 88, 360, 18, TITLE, F_BOLD15, 0, LINE);
    text(tx, y + 105, 400, 16, L"Version 1.0", F_TEXT, 0, LINE);
    text(tx, y + 121, 400, 16, L"Copyright \x00A9 2026 cyberpunkgothic", F_TEXT, 0, LINE);
    text(tx, y + 146, 420, 16, L"Made for my mum, who wanted to play these games again.", F_ITALIC, 0, LINE);

    double bx = x + 14, by = y + 176, bw = 432, bh = 204;
    sunk(bx, by, bw, bh, T.win);
    RECT c = R(bx + 2, by + 2, bw - 20, bh - 4);
    HRGN clip = CreateRectRgnIndirect(&c);
    SelectClipRgn(g.dc, clip);
    double top = by + 8 - g.about_y, at = top;
    for (int i = 0; i < NABOUT; i++) {
        if (ABOUT[i][0] == L'-') { rule(bx + 10, at + 4, bw - 38); at += 14; }
        else if (ABOUT[i][0] == L'*') at += para(bx + 10, at, bw - 38, ABOUT[i] + 1, F_BOLD, 0) + 4;
        else at += para(bx + 10, at, bw - 38, ABOUT[i], F_TEXT, 0) + 6;
    }
    SelectClipRgn(g.dc, NULL);
    DeleteObject(clip);
    g.about_h = (int)(at - top) + 14;
    g.about_view = (int)bh - 4;
    /* the scroll bar */
    double sx = bx + bw - 18, track = bh - 4 - 32, len = max(16, track * g.about_view / g.about_h),
           pos = (track - len) * g.about_y / max(1, g.about_h - g.about_view);
    fill(sx, by + 2, 16, bh - 4, mix(T.face, T.hi, .5));
    for (int k = 0; k < 3; k++) {
        double v = k == 0 ? by + 2 : k == 1 ? by + bh - 18 : by + 18 + pos;
        RECT r = R(sx, v, 16, k == 2 ? len : 16);
        fill_dev(r, T.face);
        ring(&r, T.hi, T.dk);
        ring(&r, T.lt, T.sh);
        for (int i = 0; k < 2 && i < 4; i++) fill(sx + 7.5 - i, v + (k ? 9 - i : 6 + i), 1 + 2 * i, 1, 0);
    }
    add_hit(sx, by + 18, 16, pos, ID_PGUP, 0, 0, 0);
    add_hit(sx, by + 18 + pos + len, 16, track - pos - len, ID_PGDN, 0, 0, 0);
    add_hit(sx, by + 2, 16, 16, ID_UP, 0, 0, 0);
    add_hit(sx, by + bh - 18, 16, 16, ID_DOWN, 0, 0, 0);
    add_hit(sx, by + 18 + pos, 16, len, ID_THUMB, 0, 0, 0);
    button(x + 375, y + 391, 75, 23, L"OK", ID_OK, B_DEF);
}

static void draw_message(void)
{
    double x = 160, w = 320, h;
    RECT r = R(0, 0, w - 28, 1);
    SelectObject(g.dc, g.font[F_TEXT]);
    DrawTextW(g.dc, g.msg, -1, &r, PARA | DT_CALCRECT);
    h = max(120, (r.bottom - r.top) / g.s + 86);
    double y = (MAIN_H - h) / 2 + 10;
    frame(x, y, w, h);
    title_bar(x + 3, y + 3, w - 6, g.msg_title, NULL);
    para(x + 14, y + 36, w - 28, g.msg, F_TEXT, 0);
    if (g.msg_remove) button(x + w - 166, y + h - 33, 75, 23, L"&Remove", ID_YESREMOVE, B_DEF);
    button(x + w - 85, y + h - 33, 75, 23, g.msg_remove ? L"Cancel" : L"OK", ID_CANCEL, g.msg_remove ? 0 : B_DEF);
}

static void draw(void)
{
    if (!g.bits) return;
    int look = g.match && g.cur >= 0 ? g.cur : CB_NGAMES;
    T = THEME[look];
    g.nhit = 0;
    draw_main();
    if (g.dialog) g.nhit = 0;                           /* only the box on top answers */
    if (g.dialog == D_WIZ) draw_wizard();
    if (g.dialog == D_OPT) draw_options();
    if (g.dialog == D_ABOUT) draw_about();
    if (g.dialog == D_MSG) draw_message();
    GdiFlush();
}

static void redraw(void) { if (g.w) InvalidateRect(g.w, NULL, FALSE); }

/* --- size ---------------------------------------------------------------------------------------------------- */

static void make_fonts(void)
{
    static const struct { int size, weight, italic; } F[6] = {{11, 400, 0}, {11, 700, 0}, {12, 700, 0}, {13, 700, 0}, {15, 700, 0}, {11, 400, 1}};
    for (int k = 0; k < 6; k++) {
        if (g.font[k]) DeleteObject(g.font[k]);
        /* 11 units of text in the mock-up's browser = the whole character height, less the space above */
        g.font[k] = CreateFontW(-(int)(F[k].size * g.s + .5), 0, 0, 0, F[k].weight, F[k].italic, 0, 0, DEFAULT_CHARSET, 0, 0,
                                g.s < 1.2 ? NONANTIALIASED_QUALITY : ANTIALIASED_QUALITY, 0, L"Microsoft Sans Serif");
    }
}

static void make_surface(double s)
{
    int w = (int)(MAIN_W * s), h = (int)(MAIN_H * s);
    BITMAPINFO b = {{sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB}};
    if (s != g.s || !g.font[0]) { g.s = s; make_fonts(); drop_scaled(); }
    if (!g.dc) { g.dc = CreateCompatibleDC(NULL); SetBkMode(g.dc, TRANSPARENT); }
    void *bits = NULL;
    HBITMAP n = CreateDIBSection(g.dc, &b, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!n) return;
    SelectObject(g.dc, n);
    if (g.bmp) DeleteObject(g.bmp);
    g.bmp = n; g.bits = bits; g.cw = w; g.ch = h;
}

/* the largest quarter step at which a W x H layout fits */
static double fit(double w, double h, double lw, double lh) { double k = floor(min(w / lw, h / lh) * 4) / 4; return k < 1 ? 1 : k; }

static void place(void)                                 /* in the middle of its screen */
{
    MONITORINFO m = {sizeof m};
    GetMonitorInfoW(MonitorFromWindow(g.w, MONITOR_DEFAULTTOPRIMARY), &m);
    if (g.hidden) m.rcWork = (RECT){0, 0, 1600, 1200};
    int ww = m.rcWork.right - m.rcWork.left, wh = m.rcWork.bottom - m.rcWork.top;
    make_surface(fit(ww, wh, 800, 640));
    SetWindowPos(g.w, NULL, m.rcWork.left + (ww - g.cw) / 2, m.rcWork.top + (wh - g.ch) / 2, g.cw, g.ch, SWP_NOZORDER | SWP_NOACTIVATE);
    redraw();
}

/* --- the wizard's work --------------------------------------------------------------------------------------- */

static void message(const wchar_t *title, const wchar_t *fmt, ...)
{
    va_list va;
    va_start(va, fmt);
    _vsnwprintf(g.msg, 900, fmt, va);
    va_end(va);
    g.msg[899] = 0;
    put(g.msg_title, 64, L"%ls", title);
    g.msg_remove = 0;
    g.dialog = D_MSG;
    g.focus = ID_CANCEL; g.focus_arg = 0;
}

struct scan { wchar_t path[CB_PATH], err[512]; cb_source *s; int found[CB_NGAMES], for_disc; };

static unsigned __stdcall scan_thread(void *arg)
{
    struct scan *c = arg;
    c->s = cb_source_open(c->path, c->err, 512);
    for (int k = 0; c->s && k < CB_NGAMES && !cb_scan_stop; k++) c->found[k] = cb_import_find(k, &c->s, 1);
    PostMessageW(g.w, WM_SCANNED, 0, (LPARAM)c);
    return 0;
}

static void start_scan(int for_disc)
{
    struct scan *c = calloc(1, sizeof *c);
    if (!c) return;
    put(c->path, CB_PATH, L"%ls", g.path[g.src]);
    c->for_disc = g.disc_scan = for_disc;
    g.problem[0] = 0;
    cb_scan_stop = 0;
    g.busy++;
    uintptr_t t = _beginthreadex(NULL, 0, scan_thread, c, 0, NULL);
    if (t) CloseHandle((HANDLE)t);
    else { g.busy--; free(c); }
}

static int progress(void *ctx, unsigned long long done, unsigned long long total, const char *file)
{
    LONG p = total ? (LONG)(done * 100 / total) : 0;
    (void)ctx; (void)file;
    if (p != g.percent) { g.percent = p; InvalidateRect(g.w, NULL, FALSE); }
    return g.cancel;
}

static cb_source *need_disc(void *ctx, int disc, int again)
{
    (void)ctx;
    PostMessageW(g.w, WM_NEEDDISC, disc, again);
    WaitForSingleObject(g.answer, INFINITE);
    cb_source *s = g.given;
    g.given = NULL;
    return s;
}

static unsigned __stdcall copy_thread(void *arg)
{
    (void)arg;
    g.result = cb_import_run(g.adding, &g.source, 1, g.games, progress, need_disc, NULL, &g.report);
    if (!g.result) cb_import_defaults(g.adding, g.settings);
    PostMessageW(g.w, WM_COPIED, 0, 0);
    return 0;
}

static void start_copy(void)
{
    g.page = P_COPYING;
    g.percent = 0; g.cancel = 0;
    g.busy++;
    uintptr_t t = _beginthreadex(NULL, 0, copy_thread, NULL, 0, NULL);
    if (t) CloseHandle((HANDLE)t);
    else { g.busy--; g.page = P_FOUND; }
}

static void close_source(void) { cb_source_close(g.source); g.source = NULL; }

static void first_drive(void)
{
    wchar_t d[26];
    int n = cd_drives(d, 26), k = 0;
    for (int i = 0; i < n; i++) if (g.path[SRC_DISC][0] == d[i]) k = i;
    if (n) put(g.path[SRC_DISC], CB_PATH, L"%lc:\\", d[k]);
    else g.path[SRC_DISC][0] = 0;
}

static void open_wizard(const wchar_t *path)            /* path: dropped on the window, or NULL */
{
    if (g.busy) return;                                 /* an abandoned search is still finishing */
    g.dialog = D_WIZ;
    g.page = P_WHERE;
    g.problem[0] = 0;
    g.focus = ID_SRC; g.focus_arg = g.src;
    first_drive();
    if (path) {
        DWORD a = GetFileAttributesW(path);
        g.src = a != INVALID_FILE_ATTRIBUTES && a & FILE_ATTRIBUTE_DIRECTORY ? SRC_FOLDER : SRC_ISO;
        put(g.path[g.src], CB_PATH, L"%ls", path);
        act(ID_NEXT, 0);
    }
}

static void scanned(struct scan *c)
{
    int any = 0, fresh = 0;
    g.busy--;
    g.disc_scan = 0;
    if (c->for_disc) {                                  /* the copy thread is waiting; it checks the disc */
        if (c->s && !g.cancel) { g.given = c->s; g.page = P_COPYING; SetEvent(g.answer); }
        else if (g.cancel) { cb_source_close(c->s); SetEvent(g.answer); }
        else { g.page = P_DISC; put(g.problem, 512, L"%ls", c->err); }
    } else if (g.dialog != D_WIZ || g.page != P_LOOKING) cb_source_close(c->s);     /* cancelled meanwhile */
    else {
        close_source();
        g.source = c->s;
        g.adding = -1;
        for (int o = 0; o < CB_NGAMES; o++) {
            int k = ORDER[o];
            any |= c->found[k];
            g.found[k] = g.have[k] ? 0 : c->found[k];
            if (g.found[k] && g.adding < 0) g.adding = k;
            fresh |= g.found[k];
        }
        g.page = fresh ? P_FOUND : P_WHERE;
        if (!c->s) put(g.problem, 512, L"%ls", c->err);
        else if (!any) put(g.problem, 512, g.src == SRC_FOLDER ? L"None of the three games is there. Choose the folder that has the game's DATA and SETUP folders in it." :
                                                                 L"None of the three games is there.");
        else if (!fresh) put(g.problem, 512, L"That game is already in your list.");
        g.focus = ID_NEXT; g.focus_arg = 0;
        if (!fresh) close_source();
    }
    free(c);
}

static void browse(void)
{
    if (g.hidden) return;
    if (g.src == SRC_DISC) {
        wchar_t d[26];
        int n = cd_drives(d, 26);
        for (int i = 0; i < n; i++) if (g.path[SRC_DISC][0] == d[i]) { g.path[SRC_DISC][0] = d[(i + 1) % n]; return; }
        first_drive();
    } else if (g.src == SRC_ISO) {
        wchar_t p[CB_PATH] = L"";
        OPENFILENAMEW o = {sizeof o};
        o.hwndOwner = g.w;
        o.lpstrFilter = L"Disc images (*.iso;*.cue;*.bin;*.img)\0*.iso;*.cue;*.bin;*.img\0All files (*.*)\0*.*\0";
        o.lpstrFile = p;
        o.nMaxFile = CB_PATH;
        o.lpstrTitle = L"Choose a disc image";
        o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&o)) put(g.path[SRC_ISO], CB_PATH, L"%ls", p);
    } else {
        IFileOpenDialog *d;
        if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&d))) return;
        IShellItem *it;
        wchar_t *p;
        d->lpVtbl->SetOptions(d, FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        d->lpVtbl->SetTitle(d, L"Choose the game's folder");
        if (SUCCEEDED(d->lpVtbl->Show(d, g.w)) && SUCCEEDED(d->lpVtbl->GetResult(d, &it))) {
            if (SUCCEEDED(it->lpVtbl->GetDisplayName(it, SIGDN_FILESYSPATH, &p))) { put(g.path[SRC_FOLDER], CB_PATH, L"%ls", p); CoTaskMemFree(p); }
            it->lpVtbl->Release(it);
        }
        d->lpVtbl->Release(d);
    }
    g.problem[0] = 0;
}

/* --- playing ------------------------------------------------------------------------------------------------- */

struct run { HANDLE p; int game; ULONGLONG t0; };

static unsigned __stdcall run_thread(void *arg)
{
    struct run *r = arg;
    DWORD code = 0;
    WaitForSingleObject(r->p, INFINITE);
    GetExitCodeProcess(r->p, &code);
    CloseHandle(r->p);
    PostMessageW(g.w, WM_GAMEOVER, code, r->game);
    free(r);
    return 0;
}

/* the player for the game: in bin beside the launcher, or where the builds put it */
static int find_player(int k, wchar_t *out)
{
    static const wchar_t *const EXE[] = {L"chaosbumps.exe", L"cihost.exe", L"muhost.exe"}, *const WHERE[] = {L"bin\\", L"", L"x86\\"};
    for (int i = 0; i < 3; i++) {
        put(out, CB_PATH, L"%ls%ls%ls", g.exe, WHERE[i], EXE[k]);
        if (GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES) return 1;
    }
    return 0;
}

/* the old games' hosts take paths in the system code page: a folder it can't spell goes by its short name */
static void plain_path(wchar_t *p)
{
    BOOL lost = FALSE;
    WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, p, -1, NULL, 0, NULL, &lost);
    wchar_t s[CB_PATH];
    if (lost && GetShortPathNameW(p, s, CB_PATH)) wcscpy(p, s);
}

static void play(void)
{
    wchar_t exe[CB_PATH], dir[CB_PATH], set[CB_PATH], cmd[4 * CB_PATH];
    if (g.cur < 0 || g.playing) return;
    int k = g.cur;
    if (!cb_import_have(k, g.games)) {
        refresh();
        message(TITLE, L"Some of the files of %ls are missing from the Games folder. Add the game again.", CB_GAME_NAME[k]);
        return;
    }
    if (!find_player(k, exe)) { message(TITLE, L"%ls can't be started: part of ChaosBumps Engine is missing.", CB_GAME_NAME[k]); return; }
    cb_import_path(k, g.games, dir, CB_PATH);
    ini_path(CB_GAME_DIR[k], L"", set);
    set[wcslen(set) - 1] = 0;                           /* no '\' before the closing quote */
    plain_path(dir);
    plain_path(set);
    if (k == CB_HL) put(cmd, 4 * CB_PATH, L"\"%ls\" \"%ls\\data\" --icon \"%ls\\" CB_ICON_FILE L"\" --saves \"%ls\"", exe, dir, dir, set);
    else put(cmd, 4 * CB_PATH, L"\"%ls\" --icon \"%ls\\" CB_ICON_FILE L"\" --logs \"%ls\" --settings \"%ls\" \"%ls\"", exe, dir, set, set, dir);
    if (g.hidden) { message(L"Test", L"%ls", cmd); return; }
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        message(TITLE, L"%ls can't be started (error %lu).", CB_GAME_NAME[k], GetLastError());
        return;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    struct run *r = calloc(1, sizeof *r);
    uintptr_t t = 0;
    if (r) { r->p = pi.hProcess; r->game = k; t = _beginthreadex(NULL, 0, run_thread, r, 0, NULL); }
    if (!t) { CloseHandle(pi.hProcess); free(r); return; }
    CloseHandle((HANDLE)t);
    g.playing = 1;
    ShowWindow(g.w, SW_HIDE);
}

/* --- icons on the desktop ------------------------------------------------------------------------------------ */

static int link_new(IShellLinkW **s, IPersistFile **f)
{
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)s))) return 0;
    if (SUCCEEDED((*s)->lpVtbl->QueryInterface(*s, &IID_IPersistFile, (void **)f))) return 1;
    (*s)->lpVtbl->Release(*s);
    return 0;
}

/* The icon of game K: a shortcut that runs us with --play.  Found by those arguments, so another program's shortcut of
 * the same name (the original game's, say) is never taken for ours.  OP: 'f' is there one, 'm' make it, 'd' delete it;
 * 1 = there was / it worked. */
static int desk_icon(int k, int op)
{
    static const wchar_t *const FORM[] = {L"%ls\\%ls.lnk", L"%ls\\%ls (ChaosBumps).lnk"};
    wchar_t desk[CB_PATH], p[2][CB_PATH], args[CB_PATH], had[CB_PATH], t[CB_PATH];
    int ours = -1, spare = -1, ok = 0;
    if (g.hidden) { put(desk, CB_PATH, L"%ls\\Desktop", g.settings); CreateDirectoryW(desk, NULL); }
    else {
        wchar_t *d = NULL;
        if (FAILED(SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &d))) return 0;
        put(desk, CB_PATH, L"%ls", d);
        CoTaskMemFree(d);
    }
    put(args, CB_PATH, L"--play %ls", CB_GAME_DIR[k]);
    IShellLinkW *s;
    IPersistFile *f;
    for (int i = 1; i >= 0; i--) {
        put(p[i], CB_PATH, FORM[i], desk, GAME[k].name);
        if (GetFileAttributesW(p[i]) == INVALID_FILE_ATTRIBUTES) { spare = i; continue; }
        if (!link_new(&s, &f)) return 0;
        if (SUCCEEDED(f->lpVtbl->Load(f, p[i], STGM_READ)) && SUCCEEDED(s->lpVtbl->GetArguments(s, had, CB_PATH)) && !_wcsicmp(had, args)) ours = i;
        f->lpVtbl->Release(f);
        s->lpVtbl->Release(s);
    }
    if (op == 'f') ok = ours >= 0;
    else if (op == 'd') ok = ours >= 0 && DeleteFileW(p[ours]);
    else if ((ours >= 0 || spare >= 0) && link_new(&s, &f)) {       /* one of ours is written anew: the program may have moved */
        GetModuleFileNameW(NULL, t, CB_PATH);
        s->lpVtbl->SetPath(s, t);
        s->lpVtbl->SetArguments(s, args);
        s->lpVtbl->SetWorkingDirectory(s, g.exe);
        s->lpVtbl->SetDescription(s, CB_GAME_NAME[k]);
        cb_import_path(k, g.games, t, CB_PATH);
        wcsncat(t, L"\\" CB_ICON_FILE, CB_PATH - wcslen(t) - 1);
        s->lpVtbl->SetIconLocation(s, t, 0);
        ok = SUCCEEDED(f->lpVtbl->Save(f, p[ours >= 0 ? ours : spare], TRUE));
        f->lpVtbl->Release(f);
        s->lpVtbl->Release(s);
    }
    return ok;
}

/* --- what the buttons do ------------------------------------------------------------------------------------- */

static void set_focus(int id, int arg) { g.focus = id; g.focus_arg = arg; }

static void close_dialog(void)
{
    g.dialog = D_NONE;
    set_focus(g.cur >= 0 ? ID_GAME : ID_ADD, g.cur >= 0 ? g.cur : 0);
}

static void cancel_wizard(void)
{
    if (g.page == P_COPYING) { g.cancel = 1; return; }  /* the copy stops, tidies up, and reports back */
    if (g.page == P_DISC) { g.cancel = 1; g.page = P_COPYING; SetEvent(g.answer); return; }
    if (g.disc_scan) { g.cancel = cb_scan_stop = 1; g.page = P_COPYING; return; }     /* scanned() answers the copy */
    cb_scan_stop = 1;
    if (g.page != P_LOOKING) close_source();
    close_dialog();
}

static void act(int id, int arg)
{
    wchar_t p[CB_PATH];
    int was = g.menu;
    if (id != ID_MENU) { g.menu = 0; if (id != ID_COMBO) g.combo = 0; }
    switch (id) {
    case ID_MIN: ShowWindow(g.w, SW_MINIMIZE); break;
    case ID_CLOSE: case ID_EXIT: SendMessageW(g.w, WM_CLOSE, 0, 0); return;
    case ID_DESK:
        if (g.cur < 0) break;
        if (!desk_icon(g.cur, desk_icon(g.cur, 'f') ? 'd' : 'm')) message(TITLE, L"The desktop icon can't be changed.");
        break;
    case ID_WIZDESK: g.want_link = !g.want_link; set_focus(ID_WIZDESK, 0); break;
    case ID_MENU: g.linked = g.cur >= 0 && desk_icon(g.cur, 'f'); g.menu = was == arg + 1 ? 0 : arg + 1; g.menu_hot = -1; g.combo = 0; break;
    case ID_ITEM: if (was) act(ITEM[was - 1][arg].id, 0); return;
    case ID_GAME: g.cur = arg; set_focus(ID_GAME, arg); save_own(); break;
    case ID_PLAY: play(); break;
    case ID_OPTIONS:
        if (g.cur < 0) break;
        ini_path(CB_GAME_DIR[g.cur], L"settings.ini", p);
        for (int i = 0; i < NOPTION; i++)
            if (OPTION[i].game == g.cur) g.ticked[i] = (ini_get(p, OPTION[i].key, OPTION[i].on == OPTION[i].def) != 0) == OPTION[i].on;
        g.tab = 0;
        g.dialog = D_OPT;
        set_focus(ID_OK, 0);
        break;
    case ID_ADD: case ID_ADD2: open_wizard(NULL); break;
    case ID_REMOVE:
        if (g.cur < 0) break;
        message(L"Remove Game", L"Remove %ls from your games?\n\nThe imported copy and its desktop icon are deleted. Your saves are kept.", GAME[g.cur].name);
        g.msg_remove = 1;
        break;
    case ID_YESREMOVE: {
        int k = g.cur;
        close_dialog();
        if (k < 0 || cb_import_remove(k, g.games, &g.report)) message(L"Remove Game", L"%ls", g.report.error);
        else {
            desk_icon(k, 'd');
            if (g.report.note[0]) message(L"Remove Game", L"%ls", g.report.note);
        }
        refresh();
        break;
    }
    case ID_MATCH: g.match = 1; save_own(); break;
    case ID_STD: g.match = 0; save_own(); break;
    case ID_COMBO: g.combo = !g.combo; g.menu_hot = !g.match; set_focus(ID_COMBO, 0); break;
    case ID_COMBOITEM: g.match = !arg; save_own(); break;
    case ID_MANUAL:
        put(p, CB_PATH, L"%lsManual.html", g.exe);
        if (GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES) message(TITLE, L"The manual (Manual.html) isn't beside the program.");
        else if (g.hidden) message(L"Test", L"%ls", p);
        else ShellExecuteW(g.w, NULL, p, NULL, g.exe, SW_SHOWNORMAL);
        break;
    case ID_ABOUT: g.dialog = D_ABOUT; g.about_y = 0; set_focus(ID_OK, 0); break;
    case ID_TAB: g.tab = arg; set_focus(ID_TAB, arg); break;
    case ID_CHECK: g.ticked[arg] = !g.ticked[arg]; set_focus(ID_CHECK, arg); break;
    case ID_OK:
        if (g.dialog == D_OPT) {
            int bad = 0;
            ini_path(CB_GAME_DIR[g.cur], L"settings.ini", p);
            for (int i = 0; i < NOPTION; i++)
                if (OPTION[i].game == g.cur) bad |= ini_set(p, OPTION[i].key, g.ticked[i] ? OPTION[i].on : !OPTION[i].on);
            close_dialog();
            if (bad) message(TITLE, L"The options can't be saved in %ls.", p);
        } else close_dialog();
        break;
    case ID_CANCEL: if (g.dialog == D_WIZ) cancel_wizard(); else close_dialog(); break;
    case ID_SRC: g.src = arg; g.problem[0] = 0; set_focus(ID_SRC, arg); break;
    case ID_PICK: g.adding = arg; set_focus(ID_PICK, arg); break;
    case ID_BROWSE: browse(); set_focus(g.path[g.src][0] ? ID_NEXT : ID_BROWSE, 0); break;
    case ID_BACK: g.page = P_WHERE; close_source(); break;
    case ID_NEXT:
        if (g.page == P_WHERE) { if (g.path[g.src][0]) { start_scan(0); g.page = P_LOOKING; } }
        else if (g.page == P_FOUND) start_copy();
        else if (g.page == P_DISC) { start_scan(1); g.page = P_LOOKING; }
        else if (g.page == P_DONE) close_dialog();
        break;
    case ID_UP: g.about_y -= 14; break;
    case ID_DOWN: g.about_y += 14; break;
    case ID_PGUP: g.about_y -= g.about_view - 14; break;
    case ID_PGDN: g.about_y += g.about_view - 14; break;
    }
    g.about_y = max(0, min(g.about_y, g.about_h - g.about_view));
    redraw();
}

/* --- input --------------------------------------------------------------------------------------------------- */

static const hit *hit_at(POINT p)
{
    for (int i = g.nhit - 1; i >= 0; i--) if (PtInRect(&g.hit[i].r, p)) return &g.hit[i];
    return NULL;
}

static void mouse_down(POINT p)
{
    g.mouse = p;
    g.show_focus = 0;
    const hit *h = hit_at(p);
    int id = h ? h->id : ID_NONE, arg = h ? h->arg : 0;
    if ((g.menu && id != ID_ITEM && id != ID_MENU) || (g.combo && id != ID_COMBOITEM && id != ID_COMBO)) { g.menu = g.combo = 0; redraw(); return; }
    g.down = id;
    g.down_arg = arg;
    if (id == ID_THUMB) { g.drag_y = p.y; g.drag_from = g.about_y; }
    if (id == ID_MENU || id == ID_GAME || id == ID_COMBO || id == ID_UP || id == ID_DOWN || id == ID_PGUP || id == ID_PGDN || id == ID_TAB) { act(id, arg); g.down = ID_NONE; }
    redraw();
}

static void mouse_up(POINT p)
{
    int id = g.down, arg = g.down_arg;
    const hit *h = hit_at(p);
    g.down = ID_NONE;
    g.mouse = p;
    if ((g.menu || g.combo) && h && (h->id == ID_ITEM || h->id == ID_COMBOITEM)) { act(h->id, h->arg); return; }
    if (id && id != ID_THUMB && h && h->id == id && h->arg == arg) act(id, arg);
    else redraw();
}

static void mouse_move(POINT p)
{
    int hot = g.menu_hot;
    g.mouse = p;
    const hit *h = hit_at(p);
    if (g.down == ID_THUMB) {
        double track = g.about_view - 32, len = max(16, track * g.about_view / g.about_h);
        g.about_y = g.drag_from + (int)((p.y - g.drag_y) / g.s * (g.about_h - g.about_view) / max(1, track - len));
        g.about_y = max(0, min(g.about_y, g.about_h - g.about_view));
        redraw();
        return;
    }
    if (g.menu && h && h->id == ID_MENU && h->arg != g.menu - 1) { g.menu = h->arg + 1; hot = -2; }
    if (g.menu || g.combo) g.menu_hot = h && (h->id == ID_ITEM || h->id == ID_COMBOITEM || (h->id == ID_NONE && g.menu)) ? h->arg : -1;
    if (hot != g.menu_hot || g.down) redraw();
}

static void next_focus(int step)
{
    int at = -1, n = g.nhit;
    if (!n) return;
    for (int i = 0; i < n; i++) if (g.hit[i].focus && g.hit[i].id == g.focus && g.hit[i].arg == g.focus_arg) at = i;
    if (at < 0) at = step > 0 ? n - 1 : 0;
    for (int i = 0; i < n; i++) {
        at = (at + step + n) % n;
        if (g.hit[at].focus) { set_focus(g.hit[at].id, g.hit[at].arg); break; }
    }
}

static int can_focus(int id, int arg)
{
    for (int i = 0; i < g.nhit; i++) if (g.hit[i].focus && g.hit[i].id == id && g.hit[i].arg == arg) return 1;
    return 0;
}

static void step_item(int step)                         /* the next menu line that isn't a rule */
{
    int m = g.menu - 1, i = g.menu_hot;
    for (int k = 0; k <= NITEM; k++) {
        i += step;
        if (i < 0) i = NITEM - 1;
        if (i >= NITEM) i = 0;
        if (ITEM[m][i].text && ITEM[m][i].text[0] != L'-') break;
    }
    g.menu_hot = i;
}

static int key_down(int vk, int alt)                    /* 1 = used */
{
    int up = vk == VK_UP, dn = vk == VK_DOWN;
    if (vk == VK_F1 && !g.dialog) { act(ID_MANUAL, 0); return 1; }
    if (alt && vk == VK_F4) { act(ID_CLOSE, 0); return 1; }
    if (g.menu) {
        if (vk == VK_ESCAPE || vk == VK_MENU || vk == VK_F10) g.menu = 0;
        else if (up || dn) step_item(dn ? 1 : -1);
        else if (vk == VK_LEFT || vk == VK_RIGHT) { g.menu = (g.menu - 1 + (vk == VK_LEFT ? 2 : 1)) % 3 + 1; g.menu_hot = -1; step_item(1); }
        else if (vk == VK_RETURN) { if (g.menu_hot >= 0 && item_on(ITEM[g.menu - 1][g.menu_hot].id)) act(ID_ITEM, g.menu_hot); }
        else for (int i = 0; i < NITEM && ITEM[g.menu - 1][i].text; i++)
            if (letter(ITEM[g.menu - 1][i].text) == vk && item_on(ITEM[g.menu - 1][i].id)) { act(ID_ITEM, i); break; }
        redraw();
        return 1;
    }
    if (g.combo) {
        if (up || dn) g.menu_hot = dn;
        else if (vk == VK_RETURN || vk == VK_SPACE) { act(ID_COMBOITEM, g.menu_hot); return 1; }
        else if (vk == VK_ESCAPE || vk == VK_TAB) g.combo = 0;
        redraw();
        return 1;
    }
    if (vk == VK_F10 && !g.dialog) { g.show_focus = 1; act(ID_MENU, 0); step_item(1); return 1; }
    if ((alt || (g.dialog && vk >= 'A')) && vk >= 'A' && vk <= 'Z')     /* underlined letters */
        for (int i = 0; i < g.nhit; i++) if (g.hit[i].key == vk) {
            g.show_focus = 1;
            act(g.hit[i].id, g.hit[i].arg);
            if (g.menu) step_item(1);
            redraw();
            return 1;
        }
    if (alt) return 0;
    if (!can_focus(g.focus, g.focus_arg)) next_focus(1);
    switch (vk) {
    case VK_TAB: g.show_focus = 1; next_focus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); break;
    case VK_ESCAPE: if (g.dialog && !(g.dialog == D_WIZ && g.page == P_DONE)) act(ID_CANCEL, 0); else if (g.dialog) act(ID_NEXT, 0); break;
    case VK_SPACE: g.show_focus = 1; act(g.focus == ID_GAME ? ID_PLAY : g.focus, g.focus_arg); break;
    case VK_RETURN:
        if (g.show_focus && (g.focus == ID_CANCEL || g.focus == ID_BROWSE || g.focus == ID_BACK || (!g.dialog && g.focus != ID_GAME && g.focus != ID_COMBO))) act(g.focus, g.focus_arg);
        else if (!g.dialog) act(g.cur >= 0 ? ID_PLAY : ID_ADD, 0);
        else if (g.dialog == D_WIZ) { if (can_focus(ID_NEXT, 0)) act(ID_NEXT, 0); }
        else if (g.dialog == D_MSG) act(g.msg_remove ? ID_YESREMOVE : ID_CANCEL, 0);
        else act(ID_OK, 0);
        break;
    case VK_PRIOR: if (g.dialog == D_ABOUT) act(ID_PGUP, 0); break;
    case VK_NEXT: if (g.dialog == D_ABOUT) act(ID_PGDN, 0); break;
    case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT:
        if (g.dialog == D_ABOUT) act(up ? ID_UP : ID_DOWN, 0);
        else if (!g.dialog && (up || dn)) {
            int at = -1, n = 0, list[CB_NGAMES];
            for (int o = 0; o < CB_NGAMES; o++) if (g.have[ORDER[o]]) { if (ORDER[o] == g.cur) at = n; list[n++] = ORDER[o]; }
            if (n && at + (dn ? 1 : -1) >= 0 && at + (dn ? 1 : -1) < n) act(ID_GAME, list[at + (dn ? 1 : -1)]);
        } else if (g.focus == ID_SRC || g.focus == ID_PICK || g.focus == ID_TAB) {      /* radio buttons and tabs */
            int id = g.focus, step = dn || vk == VK_RIGHT ? 1 : -1;
            g.show_focus = 1;
            for (int k = 0; k < g.nhit; k++) { next_focus(step); if (g.focus == id) break; }
            act(g.focus, g.focus_arg);
        } else { g.show_focus = 1; next_focus(dn || vk == VK_RIGHT ? 1 : -1); }
        break;
    case VK_DELETE: if (!g.dialog && g.cur >= 0) act(ID_REMOVE, 0); break;
    default: return 0;
    }
    redraw();
    return 1;
}

/* --- tests: --script ----------------------------------------------------------------------------------------- */

static void save_shot(const char *path)
{
    BITMAPFILEHEADER f = {0x4D42, (DWORD)(54 + (size_t)g.cw * g.ch * 4), 0, 0, 54};
    BITMAPINFOHEADER b = {40, g.cw, -g.ch, 1, 32, BI_RGB};
    draw();
    FILE *o = fopen(path, "wb");
    if (!o) return;
    fwrite(&f, 14, 1, o);
    fwrite(&b, 40, 1, o);
    fwrite(g.bits, 4, (size_t)g.cw * g.ch, o);
    fclose(o);
}

static void script_step(void)
{
    char line[1200], arg[1100];
    int x, y;
    double s;
    if (GetTickCount64() < g.wait_until) return;
    if (!fgets(line, sizeof line, g.script)) { PostQuitMessage(0); return; }
    line[strcspn(line, "\r\n")] = 0;
    draw();
    if (sscanf(line, "click %d %d", &x, &y) == 2) {     /* real messages, so the window procedure is tested too */
        LPARAM at = MAKELPARAM(X(x), Y(y));
        SendMessageW(g.w, WM_MOUSEMOVE, 0, at);
        SendMessageW(g.w, WM_LBUTTONDOWN, MK_LBUTTON, at);
        draw();
        SendMessageW(g.w, WM_LBUTTONUP, 0, at);
    }
    else if (sscanf(line, "move %d %d", &x, &y) == 2) { POINT p = {X(x), Y(y)}; mouse_move(p); }
    else if (sscanf(line, "press %d %d", &x, &y) == 2) { POINT p = {X(x), Y(y)}; mouse_move(p); mouse_down(p); }
    else if (sscanf(line, "key %d", &x) == 1) { UINT up = x == VK_F10; SendMessageW(g.w, up ? WM_SYSKEYDOWN : WM_KEYDOWN, x, 0); SendMessageW(g.w, up ? WM_SYSKEYUP : WM_KEYUP, x, 0); }
    else if (sscanf(line, "alt %d", &x) == 1) { SendMessageW(g.w, WM_SYSKEYDOWN, x, 1 << 29); SendMessageW(g.w, WM_SYSKEYUP, x, 1 << 29); SendMessageW(g.w, WM_SYSKEYUP, VK_MENU, 0); }
    else if (sscanf(line, "wait %d", &x) == 1) g.wait_until = GetTickCount64() + x;
    else if (sscanf(line, "shot %1099[^\n]", arg) == 1) save_shot(arg);
    else if (sscanf(line, "scale %lf", &s) == 1) make_surface(s);
    else if (sscanf(line, "drop %1099[^\n]", arg) == 1) { wchar_t w[CB_PATH]; MultiByteToWideChar(CP_UTF8, 0, arg, -1, w, CB_PATH); if (g.dialog == D_WIZ && g.page == P_DISC) put(g.path[g.src], CB_PATH, L"%ls", w); else open_wizard(w); }
    else if (!strcmp(line, "idle") && g.busy && g.page != P_DISC) _fseeki64(g.script, -(long long)strlen(line) - 1, SEEK_CUR), g.wait_until = GetTickCount64() + 50;
    else if (!strcmp(line, "quit")) PostQuitMessage(0);
}

/* --- the window procedure ------------------------------------------------------------------------------------- */

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        draw();
        if (g.bits) BitBlt(dc, 0, 0, g.cw, g.ch, g.dc, 0, 0, SRCCOPY);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_NCHITTEST:                                  /* the title bar moves the window */
        if (g.dialog || g.menu) break;
        ScreenToClient(w, &p);
        if (p.y >= Y(3) && p.y < Y(21) && p.x < X(600)) return HTCAPTION;
        break;
    case WM_NCLBUTTONDBLCLK: if (wp == HTCAPTION) return 0; break;      /* there is no larger size */
    case WM_LBUTTONDOWN: SetCapture(w); mouse_down(p); return 0;
    case WM_LBUTTONUP: {
        int down = g.down;                              /* ReleaseCapture sends WM_CAPTURECHANGED, which forgets it */
        ReleaseCapture();
        g.down = down;
        mouse_up(p);
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        const hit *h = hit_at(p);
        if (h && h->id == ID_GAME) { act(ID_PLAY, 0); return 0; }
        SetCapture(w);
        mouse_down(p);
        return 0;
    }
    case WM_CAPTURECHANGED: if (g.down) { g.down = ID_NONE; redraw(); } return 0;
    case WM_MOUSEMOVE: mouse_move(p); return 0;
    case WM_MOUSEWHEEL: if (g.dialog == D_ABOUT) { g.about_y -= GET_WHEEL_DELTA_WPARAM(wp) * 42 / WHEEL_DELTA; act(ID_NONE, 0); } return 0;
    case WM_KEYDOWN: if (key_down((int)wp, 0)) return 0; break;
    case WM_SYSKEYDOWN: if (wp != VK_SPACE && key_down((int)wp, wp != VK_F10)) return 0; break;
    case WM_SYSKEYUP: if (wp == VK_MENU || wp == VK_F10) return 0; break;       /* else Windows opens its own menu mode */
    case WM_SYSCHAR: if (wp != VK_SPACE) return 0; break;       /* no beep */
    case WM_DROPFILES: {
        wchar_t f[CB_PATH];
        UINT got = DragQueryFileW((HDROP)wp, 0, f, CB_PATH);
        DragFinish((HDROP)wp);
        if (got && !g.dialog) { SetForegroundWindow(w); open_wizard(f); redraw(); }
        return 0;
    }
    case WM_DEVICECHANGE:
        if (g.dialog == D_WIZ && (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE)) { first_drive(); redraw(); }
        return TRUE;
    case WM_DISPLAYCHANGE: if (!g.hidden) place(); return 0;
    case WM_DPICHANGED: return 0;
    case WM_TIMER: script_step(); return 0;
    case WM_SCANNED: scanned((struct scan *)lp); redraw(); return 0;
    case WM_NEEDDISC:
        if (g.cancel) { SetEvent(g.answer); return 0; }
        g.page = P_DISC; g.disc = (int)wp; g.disc_again = (int)lp; g.problem[0] = 0;
        set_focus(ID_BROWSE, 0);
        if (g.src != SRC_DISC) g.path[g.src][0] = 0;
        redraw();
        return 0;
    case WM_COPIED:
        g.busy--;
        close_source();
        if (g.result == 1) close_dialog();
        else { g.page = P_DONE; set_focus(ID_NEXT, 0); }
        if (!g.result) {
            refresh();
            g.cur = g.adding;
            if (g.want_link) desk_icon(g.cur, 'm');
            save_own();
        }
        redraw();
        return 0;
    case WM_GAMEOVER:
        g.playing = 0;
        if (g.once && !wp) { DestroyWindow(w); return 0; }      /* the desktop icon's game is over */
        g.once = 0;
        ShowWindow(w, SW_SHOW);
        if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
        SetForegroundWindow(w);
        if (wp) message(TITLE, L"%ls stopped unexpectedly (code %08X).", CB_GAME_NAME[lp], (unsigned)wp);
        redraw();
        return 0;
    case WM_PLAYNOW:                                    /* a desktop icon, with the launcher already open */
        if (!g.playing && !g.dialog && wp < CB_NGAMES && g.have[wp]) { act(ID_GAME, (int)wp); act(ID_PLAY, 0); }
        return 0;
    case WM_CLOSE:
        if (g.busy && g.dialog == D_WIZ && (g.page == P_COPYING || g.page == P_DISC || g.disc_scan)) { act(ID_CANCEL, 0); return 0; }  /* stop the copy first */
        save_own();
        DestroyWindow(w);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

/* Games beside the program; if that can't be written (Program Files), in the user's local data */
static void find_games(void)
{
    wchar_t t[CB_PATH], local[CB_PATH];
    put(g.games, CB_PATH, L"%lsGames", g.exe);
    CreateDirectoryW(g.games, NULL);
    put(t, CB_PATH, L"%ls\\write.test", g.games);
    HANDLE h = CreateFileW(t, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); return; }
    for (int k = 0; k < CB_NGAMES; k++) if (cb_import_have(k, g.games)) return;
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, CB_PATH);
    if (n && n < CB_PATH - 40) put(g.games, CB_PATH, L"%ls\\ChaosBumps\\Games", local);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show)
{
    int argc;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc), p[CB_PATH];
    (void)prev; (void)cmd;
    setlocale(LC_ALL, ".UTF-8");                        /* so the core's fopen takes UTF-8 paths */
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    GetModuleFileNameW(NULL, g.exe, CB_PATH);
    wchar_t *e = wcsrchr(g.exe, L'\\');
    if (e) e[1] = 0;
    int now = -1;
    for (int i = 1; argv && i + 1 < argc; i += 2) {
        if (!wcscmp(argv[i], L"--play")) { for (int k = 0; k < CB_NGAMES; k++) if (!_wcsicmp(argv[i + 1], CB_GAME_DIR[k])) now = k; }
        else if (!wcscmp(argv[i], L"--games")) GetFullPathNameW(argv[i + 1], CB_PATH, g.games, NULL);
        else if (!wcscmp(argv[i], L"--settings")) GetFullPathNameW(argv[i + 1], CB_PATH, g.settings, NULL);
        else if (!wcscmp(argv[i], L"--script")) { g.script = _wfopen(argv[i + 1], L"rb"); g.hidden = 1; if (!g.script) return 2; }
    }
    HWND other = g.hidden ? NULL : FindWindowW(CLASS, NULL);
    if (other) {
        DWORD pid;
        GetWindowThreadProcessId(other, &pid);
        AllowSetForegroundWindow(pid);                  /* it passes this on to the game */
        if (now >= 0) PostMessageW(other, WM_PLAYNOW, now, 0);
        else { if (IsIconic(other)) ShowWindow(other, SW_RESTORE); SetForegroundWindow(other); }
        return 0;
    }
    if (!g.settings[0]) {
        if (GetEnvironmentVariableW(L"APPDATA", p, CB_PATH - 20) == 0) return 1;
        put(g.settings, CB_PATH, L"%ls\\ChaosBumps", p);
    }
    if (!g.games[0]) find_games();
    ini_path(L"", L"launcher.ini", p);
    g.match = ini_get(p, "matchgame", 1);
    g.cur = ini_get(p, "game", -1);
    if (g.cur < 0 || g.cur >= CB_NGAMES) g.cur = -1;
    g.answer = CreateEventW(NULL, FALSE, FALSE, NULL);

    WNDCLASSEXW c = {sizeof c};
    c.style = CS_DBLCLKS;
    c.lpfnWndProc = proc;
    c.hInstance = inst;
    c.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    c.hIcon = LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    c.hIconSm = LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    c.lpszClassName = g.hidden ? CLASS L"Test" : CLASS;         /* a test is never taken for the open launcher */
    RegisterClassExW(&c);
    g.w = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_ACCEPTFILES, c.lpszClassName, TITLE, WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX, 0, 0, 640, 536,
                          NULL, NULL, inst, NULL);
    if (!g.w) return 1;
    refresh();
    set_focus(g.cur >= 0 ? ID_GAME : ID_ADD, g.cur >= 0 ? g.cur : 0);
    place();
    if (now >= 0 && g.have[now]) {
        g.cur = now;
        play();
        g.once = g.playing;
    } else if (now >= 0) message(TITLE, L"%ls isn't in your games. Choose Add Game to import it.", CB_GAME_NAME[now]);
    if (g.script) SetTimer(g.w, 1, 15, NULL);
    else if (!g.once) { ShowWindow(g.w, show == SW_HIDE ? SW_SHOW : show); SetForegroundWindow(g.w); }
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}
