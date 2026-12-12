/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
 *
 * The 3D mazes.  File formats, rules and gb.exe addresses: doc/maze.md.  Movement and collision are
 * gb.exe's integer and 16.16 maths line for line (quirks included); the renderer is our own. */
#include "cb_maze.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const cb_maze_sound_names[CB_MS_COUNT] = {
    "", "mazebeep.pcm", "MAZEDOOR.PCM", "mazehowl1.pcm", "mazehowl2.pcm", "mazehowl3.pcm", "mazehowl4.pcm",
    "mazeswitch.pcm", "MAZEWIN.PCM"
};

#define PI 3.14159265358979323846
#define MAXSFX 8
#define TRAIL 1000
/* Shade step = distance^2 / SHADE_DIV (ours, fitted 11 December 2026 to a DOSBox-X capture of maze 3's start:
   near walls almost unshaded, falling off with distance; floor, walls and the door frame compared).
   CB_MAZE_SHADE overrides it in tests: 0 = no shading. */
#define SHADE_DIV 90000.0

static double shade_div = SHADE_DIV;

/* --- reading ---------------------------------------------------------------------------------------------- */

typedef struct { const u8 *d; size_t n, p; int bad; } rd;

static const u8 *take(rd *r, size_t k)
{
    if (r->bad || r->n - r->p < k) { r->bad = 1; return NULL; }
    const u8 *q = r->d + r->p;
    r->p += k;
    return q;
}
static unsigned r8(rd *r) { const u8 *q = take(r, 1); return q ? q[0] : 0; }
static unsigned r16(rd *r) { const u8 *q = take(r, 2); return q ? cb_u16(q) : 0; }
static int rs16(rd *r) { return (s16)r16(r); }
static u32 r32(rd *r) { const u8 *q = take(r, 4); return q ? cb_u32(q) : 0; }
static u32 rcount(rd *r) { u32 n = r16(r); return n == 0xFFFF ? r32(r) : n; }
static void rstr(rd *r, char *out, size_t outn)            /* MFC CString */
{
    unsigned n = r8(r);
    if (n == 0xFF) n = r16(r);
    const u8 *q = take(r, n);
    size_t k = q ? (n < outn - 1 ? n : outn - 1) : 0;
    if (k) memcpy(out, q, k);
    out[k] = 0;
}
static void rskip16(rd *r) { int m = rs16(r); if (m > 0) take(r, (size_t)m); }
static void rname(rd *r, char *out, size_t outn)            /* 0x42D500 */
{
    rstr(r, out, outn);
    int n = rs16(r);
    for (int i = 0; i < n && !r->bad; i++) r16(r);
}

/* --- the world ---------------------------------------------------------------------------------------------- */

typedef struct {
    char name[24];
    int w, h;                       /* columns, rows */
    int sprite;                     /* flags & 1: only its opaque runs are stored */
    u8 *pix, *opq;                  /* column-major: [x * h + y] */
} mtex;

typedef struct {                    /* a line (0x42CFD0) */
    int x1, y1, x2, y2, flags, dx, dy, len2, angle;
} mline;

typedef struct {
    char name[32];
    mline l;
    int tex[6];                     /* ceiling A/B, wall A/B, floor A/B (-1: none) */
    int lo, hi;                     /* floor and ceiling heights (0, 256) */
    int trans[2], solid;
    int kind;                       /* W_* (0x407FD0: by the name's start) */
    const char *key;                /* after the name's first '_': pairs a switch with its door */
    int on;                         /* a switch: showing SWITCH_1 */
    int open;                       /* a door that has opened: sunk below the floor, not solid */
} mwall;

enum { W_PLAIN, W_SWITCH, W_DOOR, W_ENDDOOR, W_EXIT };

typedef struct {
    char name[32];
    int x, y, angle, height;
} mloc;

typedef struct {                    /* a dynamic object (CMerlinDynamic, 0x424960): a point, not a wall */
    char name[32];
    int x, y, radius, solid, tex;
} mdyn;

/* A_BEAST covers the mummy too (its class derives from the beast's; mum = 1).  A_EXIT: a dynamic named EXIT*
   (maze 10's exits; 0x407E70 wraps each in an actor) */
enum { A_TOKEN, A_BEAST, A_EXIT };
#define MAXFRAMES 32
typedef struct {
    int kind, alive, solid;
    char name[32];
    int x, y, z, radius;
    int angle;
    int tex0, nframes, frame;       /* the beast's walk (tex0 = E_S0_1); tokens and the mummy: frames[] */
    int frames[MAXFRAMES];          /* by name: TOKEN_00-14 (0x40EB80), the mummy's <prefix>_1-n (0x421DE0) */
    int mirror;                     /* a token past half a turn (0x40EC50; never happens with 15 frames) */
    int wander, count, trail_i, speed, turnstep, howl;     /* the beast (0x40CDF0) */
    int reload;                     /* +0x78: the search countdown's restart (beast 50, mummy 1) */
    int mum, freeze;                /* the mummy (0x40E520): +0xB8 frames left standing after a catch */
    /* the wall follower (0x40DE10): its state +0x5C, the state after a turn +0x60, the wall +0x68 (and the
       one before, +0x6C), a turn still to make or an angle +0x70, the walls the last move slid on (+0x40,
       +0x44, +0x48), the corner it rounds (+0x84) at angle +0x94, the point it heads for (+0x98) */
    int state, next, wall, prev_wall, turn_left, t74, hit, nhit, hits[4];
    int cx, cy, arc, tx, ty;
    int lx, ly, still;              /* ours: frames the wanderer has not moved (see beast_wander) */
    int away;                       /* ours: frames left walking away from a beast it bumped */
} mactor;

struct cb_maze {
    u8 pal[768];
    u8 shade[64][256];
    mtex *tex;
    int ntex;
    mwall *walls;
    int nwalls;
    mloc *locs;
    int nlocs;
    mdyn *dyns;
    int ndyns;
    mactor *actors;
    int nactors;
    s32 sinfx[512];                 /* 16.16 */
    /* the player (0x43F780) */
    int px, py, angle, eye, eye0, bob, steps, latch, back;
    double speed;
    int done, exitno, picked, left, all_done, mummy;
    int start_turn;                 /* engine +0x40F0: the mummy maze opens with the player turning round */
    int recentre;
    cb_maze_sfx sfx[MAXSFX];
    int nsfx;
    float zbuf[CB_MAZE_ROWS][CB_MAZE_W];   /* each view pixel's wall distance (sprites hide behind bars too) */
    int trail[TRAIL][2], trail_head;
    u32 seed;
    int shake, shake_step, red;     /* caught: 0x422580 / 0x4225D0 */
    /* ours: the maze's inside, 64-unit cells reachable from its start points without crossing a solid wall
       (doors count as open); beasts never move outside it (see in_bounds) */
    u8 *inb;
    int gx0, gy0, gw, gh;
    /* the "fizbin" cheat (0x422150; doc/maze.md): letters typed so far (6 = on), then its switches */
    int cheat;
    int safe;                       /* I: engine +0x4034, a catch does not end the maze (white square) */
    int solid_beasts;               /* C: player +0x18, the beasts are solid (0x4211B0) */
    int no_shade;                   /* ours L (gb.exe D, our "turn right"): engine +0x4030, distance shading */
    int block;                      /* 1, 2, 4: engine +0x4028, the renderer's pixel size (ours starts at 1) */
};

#define CELL 64

static int find_tex(const cb_maze *m, const char *name)
{
    if (!name[0]) return -1;
    for (int i = 0; i < m->ntex; i++)
        if (!strcmp(m->tex[i].name, name)) return i;
    return -1;
}

static int load_tex(cb_maze *m, const u8 *d, size_t n, char *err, size_t errn)
{
    if (n < 1024) { snprintf(err, errn, "texture file too short"); return -1; }
    for (int i = 0; i < 256; i++) memcpy(m->pal + 3 * i, d + 4 * i, 3);
    rd r = { d, n, 1024, 0 };
    u32 cnt = rcount(&r);
    m->tex = calloc(cnt ? cnt : 1, sizeof *m->tex);
    if (!m->tex) abort();
    for (u32 i = 0; i < cnt && !r.bad; i++) {
        mtex *t = &m->tex[m->ntex++];
        if (r16(&r) == 0xFFFF) { r16(&r); unsigned k = r16(&r); take(&r, k); }
        rname(&r, t->name, sizeof t->name);
        t->sprite = r16(&r) & 1;
        unsigned levels = r16(&r);
        for (unsigned lv = 0; lv < levels && !r.bad; lv++) {
            int a = rs16(&r); rs16(&r);
            int c = rs16(&r); rs16(&r); rs16(&r);
            u32 size = r32(&r);
            const u8 *px = take(&r, size);
            r32(&r);
            int w = a > 0 ? a : 0, h = c > 0 ? c : w;
            u8 *pix = NULL, *opq = NULL;
            if (lv == 0) {
                pix = calloc((size_t)w * h + 1, 1); opq = calloc((size_t)w * h + 1, 1);
                if (!pix || !opq) abort();
            }
            u32 p = 0;
            for (int x = 0; x < w && !r.bad; x++) {
                int k = rs16(&r);
                for (int s = 0; s < k && !r.bad; s++) {
                    int y0 = rs16(&r), y1 = rs16(&r);
                    for (int y = y0; y <= y1; y++, p++)
                        if (pix && y >= 0 && y < h && px && p < size) {
                            pix[x * h + y] = px[p]; opq[x * h + y] = 1;
                        }
                }
            }
            if (lv == 0) { t->w = w; t->h = h; t->pix = pix; t->opq = opq; }
        }
        rskip16(&r);
    }
    if (r.bad) { snprintf(err, errn, "texture file: short read"); return -1; }
    return 0;
}

static void line_setup(mline *l)                            /* 0x42CFD0 */
{
    l->flags = 0;
    if (l->x2 != l->x1) l->flags |= 2;
    if (l->y2 != l->y1) l->flags |= 4;
    if (!(l->flags & 6)) l->flags |= 1;
    l->dx = l->x2 - l->x1; l->dy = l->y2 - l->y1;
    l->len2 = l->dx * l->dx + l->dy * l->dy;
    double a = atan2((double)l->dy, (double)l->dx) * 256.0 / PI;
    l->angle = ((int)floor(a + 0.5)) & 511;
}

static void rline(rd *r, char *name, size_t nn, mline *l)    /* 0x42CED0 */
{
    rname(r, name, nn);
    l->x1 = r16(r); l->y1 = r16(r); l->x2 = r16(r); l->y2 = r16(r);
    rskip16(r);
    line_setup(l);
}

static int load_maz(cb_maze *m, const u8 *d, size_t n, char *err, size_t errn)
{
    rd r = { d, n, 0, 0 };
    const u8 *magic = take(&r, 4);
    if (!magic || memcmp(magic, "DMAZ", 4)) { snprintf(err, errn, "not a DMAZ file"); return -1; }
    u32 ver = r32(&r);
    if (ver != 1) { snprintf(err, errn, "DMAZ version %u not handled", (unsigned)ver); return -1; }
    for (int i = 0; i < 4; i++) r16(&r);
    u32 ns = rcount(&r);
    m->walls = calloc(ns ? ns : 1, sizeof *m->walls);
    if (!m->walls) abort();
    for (u32 i = 0; i < ns && !r.bad; i++) {                /* static walls, 0x427A40 */
        mwall *w = &m->walls[m->nwalls++];
        rline(&r, w->name, sizeof w->name, &w->l);
        for (int k = 0; k < 6; k++) {
            char t[32];
            rstr(&r, t, sizeof t);
            w->tex[k] = find_tex(m, t);
        }
        w->lo = r16(&r); w->hi = r16(&r); r16(&r); r16(&r);
        w->trans[0] = r8(&r); w->trans[1] = r8(&r); w->solid = r8(&r);
        int k = rs16(&r);
        if (k >= 5) { r8(&r); r16(&r); r16(&r); k -= 5; }
        if (k > 0) take(&r, (size_t)k);
        if (w->hi <= w->lo) w->hi = w->lo + 256;
    }
    /* Dynamic objects (0x424960): point sprites, not walls.  Only the EXIT* ones do anything (maze 10's
     * exits); maze 2's only one is an unreachable leftover (no name, no texture, off the map).  doc/maze.md. */
    u32 nd = rcount(&r);
    m->dyns = calloc(nd ? nd : 1, sizeof *m->dyns);
    if (!m->dyns) abort();
    for (u32 i = 0; i < nd && !r.bad; i++) {
        mdyn *o = &m->dyns[m->ndyns++];
        char t[32];
        mline l;
        rline(&r, o->name, sizeof o->name, &l);
        rstr(&r, t, sizeof t);
        o->tex = find_tex(m, t);                            /* maze 10's "EXIT": not in mummy.tex, so unseen */
        r16(&r); r16(&r);                                   /* +0x48 bottom, +0x4A top */
        o->radius = rs16(&r);                               /* +0x4C */
        o->x = r16(&r); o->y = r16(&r);                     /* +0x4E, +0x50 */
        o->solid = r8(&r);                                  /* +0x54 */
        r32(&r);
    }
    u32 nl = rcount(&r);
    m->locs = calloc(nl ? nl : 1, sizeof *m->locs);
    if (!m->locs) abort();
    for (u32 i = 0; i < nl && !r.bad; i++) {                /* 0x427640 */
        mloc *o = &m->locs[m->nlocs++];
        rname(&r, o->name, sizeof o->name);
        o->x = r16(&r); o->y = r16(&r); o->angle = r16(&r) & 511; o->height = rs16(&r);
        rskip16(&r);
    }
    if (r.bad) { snprintf(err, errn, "maze file: short read"); return -1; }
    return 0;
}

/* --- maths (gb.exe's) ------------------------------------------------------------------------------------ */

static int ftol(double v) { return (int)v; }                /* _ftol truncates */
static double fx2d(s32 f) { return (double)(u16)f / 65536.0 + (s16)(f >> 16); }   /* 0x42C820 */
static double msin(const cb_maze *m, int a) { return fx2d(m->sinfx[a & 511]); }
static double mcos(const cb_maze *m, int a) { return fx2d(m->sinfx[(a + 128) & 511]); }
static int fxhi(s32 f) { return (s16)((u32)f >> 16); }      /* 0x42C850 */
static s32 fxmul(s32 f, int k)                              /* 0x42C8A0 */
{
    return (s32)((u32)f * (u32)(s32)(s16)k);
}

static int octo(int ax, int ay, int bx, int by)            /* 0x426950 */
{
    int dx = bx - ax, dy = by - ay;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int mn = dy < dx ? dy : dx;
    return dy - (mn >> 1) + dx;
}

static int line_dist(const mline *l, int px, int py)        /* 0x42D2D0 */
{
    if (l->flags & 1) return octo(l->x1, l->y1, px, py);
    int ex = px - l->x1, ey = py - l->y1;
    int t = ex * l->dx + ey * l->dy;
    int cross = ex * l->dy + (l->y1 - py) * l->dx;
    int d;
    if (t < 0) d = octo(0, 0, ex, ey);
    else if (t > l->len2) d = octo(l->x2, l->y2, px, py);
    else {
        int s = (int)sqrt((double)l->len2);
        return s ? (s16)(cross / s) : 0;
    }
    return cross < 0 ? -d : d;
}

static int side(const mline *l, int px, int py)             /* 1: on the cross >= 0 side */
{
    return (l->y1 - py) * l->dx + (px - l->x1) * l->dy >= 0;
}

/* 0x426980: the nearest solid wall to p.  The distance kept for a wall that isn't solid is the one before
 * it (the original's register reuse), starting at the wall count - 1. */
static int nearest(const cb_maze *m, int px, int py, int *idx, int *ang)
{
    int best = 0x4000, d = m->nwalls - 1;
    for (int i = 0; i < m->nwalls; i++) {
        const mwall *w = &m->walls[i];
        if (w->solid && !w->open) d = line_dist(&w->l, px, py);
        if (d < 0) d = -d;
        if (d < best) { best = d; *idx = i; *ang = w->l.angle; }
    }
    return best;
}

/* 0x426B10: push p (moving at angle ang, from o) out to r + 1 from line l */
static void slide(const cb_maze *m, const mline *l, int wang, int ang, const int *o, int *p, int *tries,
                  int back, int r)
{
    int diff = wang - ang, c = diff;
    if (diff > 255) c = diff - 255;
    else if (diff < -255) c = diff + 255;
    if ((c < 0 ? -c : c) > 127) {
        c = (c & 511) - 255;
        if (diff < 0) c = c < 0 ? -c : c;
        else c = (int)((u32)c | 0x80000000u);
    }
    ++*tries;
    int dir = ((c > 0 ? 128 : -128) + ang + c) & 511;
    if (back) dir = (dir + 255) & 511;
    int so = side(l, o[0], o[1]), sn = side(l, p[0], p[1]);
    if (so != sn) return;
    int d = line_dist(l, p[0], p[1]);
    if (d < 0) d = -d;
    int push = r - d + 1;
    s32 vy = fxmul(m->sinfx[dir & 511], push);
    s32 vx = fxmul(m->sinfx[(dir + 128) & 511], push);
    p[0] += fxhi(vx); p[1] += fxhi(vy);
    if (side(l, o[0], o[1]) != side(l, p[0], p[1])) {
        p[0] -= 2 * fxhi(vx); p[1] -= 2 * fxhi(vy);
    }
}

static void sfx(cb_maze *m, int s, int vol)
{
    if (m->nsfx < MAXSFX) { m->sfx[m->nsfx].sound = s; m->sfx[m->nsfx].volume = vol; m->nsfx++; }
}

/* 0x4211B0: the player at p touches actor a */
static void touch(cb_maze *m, mactor *a, int *hit, const int *o, int *p)
{
    if (m->solid_beasts && (!strncmp(a->name, "BADGUY", 6) || !strncmp(a->name, "MUMMY", 5))) {
        /* player +0x18 (the cheat's C): slide round it as round a wall end, at its radius + 100.  Ours: the
           "wall" faces along the line from the beast to the player; gb.exe's exact angle choice not read */
        mline l = { a->x, a->y, p[0], p[1], 0, 0, 0, 0, 0 };
        line_setup(&l);
        mline pt = { a->x, a->y, a->x, a->y, 0, 0, 0, 0, 0 };
        line_setup(&pt);
        int unused = 0;                                     /* the caller counts the try */
        slide(m, &pt, (l.angle + 128) & 511, m->angle, o, p, &unused, m->back, a->radius + 100);
        *hit = 0;
        return;
    }
    if (!strncmp(a->name, "TOKEN", 5)) {
        a->alive = 0;
        sfx(m, CB_MS_BEEP, 0);
        m->left--; m->picked++;
    } else if (!strncmp(a->name, "EXIT", 4)) {
        const char *u = strchr(a->name, '_');
        if (u) { m->done = CB_MAZE_EXIT; m->exitno = atoi(u + 1); }
    }
    /* BADGUY / MUMMY are solid only with player +0x18 set (not yet seen set) */
}

/* --- the footstep trail (engine +0x4094: 1000 points in a ring, 0x407300 / 0x407390) --- */

static int trail_add(cb_maze *m, int x, int y)              /* 0x407390: the middle of the square, if new */
{
    int nh = (m->trail_head + 1) % TRAIL;
    int ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    int cx = x - (x < 0 ? -(ax & 0xFF) : (ax & 0xFF)) + 0x80, cy = y - (y < 0 ? -(ay & 0xFF) : (ay & 0xFF)) + 0x80;
    const int *h = m->trail[m->trail_head];
    if (octo(cx, cy, h[0], h[1]) <= 0xFF) return 0;
    m->trail[nh][0] = cx; m->trail[nh][1] = cy;
    m->trail_head = nh;
    return 1;
}

static int trail_lag(const cb_maze *m, int i)               /* 0x407470: how far point i is behind the head */
{
    return m->trail_head >= i ? m->trail_head - i : m->trail_head - i + TRAIL;
}

static unsigned mrand(cb_maze *m)                           /* the MSVC rand() */
{
    m->seed = m->seed * 214013u + 2531011u;
    return (m->seed >> 16) & 0x7FFF;
}

static int angle_to(int fx, int fy, int tx, int ty)         /* 0x40E1E0 */
{
    return ((int)floor(atan2((double)(ty - fy), (double)(tx - fx)) * 256.0 / PI + 0.5)) & 511;
}

static int angle_diff(int a, int b)                         /* 0x40CD60: a - b in -256 .. 256 */
{
    int d = a - b;
    if (d > 256) d -= 512;
    else if (d < -256) d += 512;
    return d;
}

/* does the segment a-b cross a solid wall? (0x40D5F0, 0x42D0B0) */
static int blocked(const cb_maze *m, int ax, int ay, int bx, int by)
{
    for (int i = 0; i < m->nwalls; i++) {
        const mwall *w = &m->walls[i];
        if (!w->solid || w->open) continue;
        const mline *l = &w->l;
        double rx = bx - ax, ry = by - ay, den = rx * l->dy - ry * l->dx;
        if (den == 0) continue;
        double qx = l->x1 - ax, qy = l->y1 - ay;
        double t = (qx * l->dy - qy * l->dx) / den, s = (qx * ry - qy * rx) / den;
        if (t > 0 && t < 1 && s >= 0 && s <= 1) return 1;
    }
    return 0;
}

static void wander_start(mactor *a)                          /* 0x40D5C0 */
{
    a->wander = 1; a->state = 1; a->turn_left = -1; a->count = a->reload;
}

/* ours: does segment a-b touch line l? (integer, ends included) */
static int seg_touch(long long ax, long long ay, long long bx, long long by, const mline *l)
{
    long long x1 = l->x1, y1 = l->y1, x2 = l->x2, y2 = l->y2;
    long long d1 = (x2 - x1) * (ay - y1) - (y2 - y1) * (ax - x1), d2 = (x2 - x1) * (by - y1) - (y2 - y1) * (bx - x1);
    long long d3 = (bx - ax) * (y1 - ay) - (by - ay) * (x1 - ax), d4 = (bx - ax) * (y2 - ay) - (by - ay) * (x2 - ax);
    return (d1 > 0 ? 1 : d1 < 0 ? -1 : 0) * (d2 > 0 ? 1 : d2 < 0 ? -1 : 0) <= 0 &&
           (d3 > 0 ? 1 : d3 < 0 ? -1 : 0) * (d4 > 0 ? 1 : d4 < 0 ? -1 : 0) <= 0;
}

/* ours: the maze's inside - 64-unit cells reachable from the start points (players, beasts, tokens) without
 * crossing a solid wall; doors and locked exit doors count as open.  Some mazes have gaps out into the
 * empty space round them (maze 4: x 5120, y 2048-2304), reached only by cutting corners. */
static void build_inside(cb_maze *m)
{
    int minx = 1 << 30, miny = 1 << 30, maxx = -(1 << 30), maxy = -(1 << 30);
    for (int i = 0; i < m->nwalls; i++) {
        const mline *l = &m->walls[i].l;
        int lo = l->x1 < l->x2 ? l->x1 : l->x2, hi = l->x1 < l->x2 ? l->x2 : l->x1;
        if (lo < minx) minx = lo;
        if (hi > maxx) maxx = hi;
        lo = l->y1 < l->y2 ? l->y1 : l->y2; hi = l->y1 < l->y2 ? l->y2 : l->y1;
        if (lo < miny) miny = lo;
        if (hi > maxy) maxy = hi;
    }
    if (minx > maxx) return;
    m->gx0 = minx / CELL - 2; m->gy0 = miny / CELL - 2;
    m->gw = maxx / CELL + 3 - m->gx0; m->gh = maxy / CELL + 3 - m->gy0;
    m->inb = calloc((size_t)m->gw * m->gh, 1);
    int *stack = malloc(sizeof *stack * (size_t)m->gw * m->gh);
    if (!m->inb || !stack) abort();
    int top = 0;
    for (int i = 0; i < m->nlocs; i++) {
        int cx = m->locs[i].x / CELL - m->gx0, cy = m->locs[i].y / CELL - m->gy0;
        if (cx < 0 || cy < 0 || cx >= m->gw || cy >= m->gh || m->inb[cy * m->gw + cx]) continue;
        m->inb[cy * m->gw + cx] = 1;
        stack[top++] = cy * m->gw + cx;
    }
    static const int step[4][2] = { {1, 0}, {-1, 0}, {0, 1}, {0, -1} };
    while (top) {
        int c = stack[--top], cx = c % m->gw, cy = c / m->gw;
        int ax = (cx + m->gx0) * CELL + CELL / 2, ay = (cy + m->gy0) * CELL + CELL / 2;
        for (int k = 0; k < 4; k++) {
            int nx = cx + step[k][0], ny = cy + step[k][1];
            if (nx < 0 || ny < 0 || nx >= m->gw || ny >= m->gh || m->inb[ny * m->gw + nx]) continue;
            int bx = ax + step[k][0] * CELL, by = ay + step[k][1] * CELL, wall = 0;
            for (int i = 0; i < m->nwalls && !wall; i++) {
                const mwall *w = &m->walls[i];
                if (w->solid && w->kind != W_DOOR && w->kind != W_ENDDOOR) wall = seg_touch(ax, ay, bx, by, &w->l);
            }
            if (wall) continue;
            m->inb[ny * m->gw + nx] = 1;
            stack[top++] = ny * m->gw + nx;
        }
    }
    free(stack);
}

static int in_bounds(const cb_maze *m, int x, int y)
{
    if (!m->inb) return 1;
    int cx = (x >= 0 ? x : x - CELL + 1) / CELL - m->gx0, cy = (y >= 0 ? y : y - CELL + 1) / CELL - m->gy0;
    return cx >= 0 && cy >= 0 && cx < m->gw && cy < m->gh && m->inb[cy * m->gw + cx];
}

/* 0x40D140: the beast moves v along its angle (v < 0: backwards); walls (126 from it) slide it as they do the
 * player, and are noted for the wall follower.  Bumping into another beast keeps it where it was and turns
 * it.  After a move: reaching its trail point (radius + 50) takes the next one, or at the trail's head starts
 * wandering again - while wandering too. */
static void beast_move(cb_maze *m, mactor *a, int v)
{
    int o[2] = { a->x, a->y };
    int p[2] = { a->x + ftol(mcos(m, a->angle) * v), a->y + ftol(msin(m, a->angle) * v) };
    int tries = 0, last = -1, ok = 0;
    a->nhit = 0;
    while (!ok && tries < 3) {
        int idx = -1, wang = 0;
        int d = nearest(m, p[0], p[1], &idx, &wang);
        if (d < 126 && idx != last) {
            last = idx;
            if (a->nhit < 4) a->hits[a->nhit++] = idx;
            slide(m, &m->walls[idx].l, wang, a->angle, o, p, &tries, 0, 126);
        } else ok = 1;
    }
    if (ok && !in_bounds(m, p[0], p[1])) {                  /* ours: never out of the maze */
        ok = 0;
        if (a->wander) { a->state = 0; a->turn_left = 256; a->next = 1; }   /* turn round, wander on */
    }
    if (ok)
        for (int i = m->nactors; i-- > 0;) {                /* 0x40D29C: the other beasts (type 3) */
            const mactor *b = &m->actors[i];
            if (b == a || !b->alive || b->kind != A_BEAST) continue;
            int d = octo(p[0], p[1], b->x, b->y), d0 = octo(o[0], o[1], b->x, b->y);
            if (d < 0) d = -d;
            if (d0 < 0) d0 = -d0;
            /* gb.exe stops any move that ends this close; ours lets beasts that already overlap move apart
               (else they stay parked for good, and may block your way) */
            if (d < a->radius + b->radius && d <= d0) {
                p[0] = o[0]; p[1] = o[1];
                a->state = 0; a->turn_left = (a->angle + 128) & 511;   /* a turn of that many units */
                if (!a->turn_left) a->turn_left = 256;      /* ours: facing 384 gave no turn at all */
                a->count = 50; a->wander = 1; a->next = 1;
                a->away = 30;                               /* ours: walk away first (state 1) */
            }
        }
    a->hit = a->nhit != 0;
    if (!ok) return;
    a->x = p[0]; a->y = p[1];
    const int *t = m->trail[a->trail_i];
    int d = octo(a->x, a->y, t[0], t[1]);
    if ((d < 0 ? -d : d) <= a->radius + 50) {
        if (trail_lag(m, a->trail_i)) a->trail_i = (a->trail_i + 1) % TRAIL;
        else wander_start(a);
    }
}

static int beast_turn(mactor *a, int diff)                  /* 0x40D4D0: at most 7 a frame; returns the turn */
{
    int s = diff < 0 ? -a->turnstep : a->turnstep;
    if ((s < 0 ? -s : s) > (diff < 0 ? -diff : diff)) s = diff;
    a->angle = (a->angle + s) & 511;
    return s;
}

/* 0x40CD90: b turned to the nearer direction of a line at angle a (the original's 255s: a or about a + 257) */
static int line_turn(int a, int b)
{
    int d = a - b, c = d;
    if (d > 255) c = d - 255;
    else if (d < -255) c = d + 255;
    if ((c < 0 ? -c : c) <= 128) return c;
    c = (c & 511) - 255;
    if (d >= 0) return (int)((u32)c | 0x80000000u);
    return c < 0 ? -c : c;
}

static int wrap(int a) { return a & 511; }

static int in_list(int w, const int *list, int n)          /* 0x40DDE0 */
{
    for (int i = 0; i < n; i++) if (list[i] == w) return 1;
    return 0;
}

/* 0x40D7A0: head for the end of the beast's wall nearer to p + the wall's length along angle a: the point
 * 126 off it at a + or - 127 (towards b), kept on p's side of the wall; +0x70 = that angle */
static void aim_past_end(cb_maze *m, mactor *a, int ang, int b, const int *p)
{
    const mline *l = &m->walls[a->wall].l;
    int len = octo(l->x1, l->y1, l->x2, l->y2);
    int qx = p[0] + ftol(mcos(m, ang) * len), qy = p[1] + ftol(msin(m, ang) * len);
    int diff = angle_diff(ang, b);
    int c = wrap((diff > 0 ? 127 : -127) + b + diff), opp = wrap(c + 256);
    int ex, ey;
    if (octo(qx, qy, l->x1, l->y1) < octo(qx, qy, l->x2, l->y2)) { ex = l->x1; ey = l->y1; }
    else { ex = l->x2; ey = l->y2; }
    a->tx = ex + ftol(mcos(m, c) * 126.0); a->ty = ey + ftol(msin(m, c) * 126.0);
    a->turn_left = c;
    int st = (l->y1 - a->ty) * l->dx + (a->tx - l->x1) * l->dy >= 0;
    int sp = (l->y1 - p[1]) * l->dx + (p[0] - l->x1) * l->dy >= 0;
    if (st != sp) {
        a->tx = ex + ftol(mcos(m, opp) * 126.0); a->ty = ey + ftol(msin(m, opp) * 126.0);
        a->turn_left = opp;
    }
}

/* 0x40D9F0: take wall w, if within 189: run along it towards angle b */
static void take_wall(cb_maze *m, mactor *a, int w, int b, const int *p)
{
    a->wall = w;
    int d = line_dist(&m->walls[w].l, p[0], p[1]);
    if ((d < 0 ? -d : d) > 189) return;
    int ang = wrap(line_turn(m->walls[w].l.angle, b) + b);
    aim_past_end(m, a, ang, b, p);
    a->state = a->next = 2;
}

/* 0x40DD80: after hitting walls: the first one that isn't the current wall */
static void new_wall(cb_maze *m, mactor *a)
{
    int b = wrap(a->angle + 10), w = a->hits[0];
    for (int i = 0; i < a->nhit; i++)
        if (a->hits[i] != a->wall) { w = a->hits[i]; break; }
    a->wall = w;
    int p[2] = { a->x, a->y };
    if (w >= 0 && w < m->nwalls) take_wall(m, a, w, b, p);
}

/* 0x40DA80: the walls nearer than 126 to p, nearest last found first (out[0]); not the current wall */
static int walls_near(const cb_maze *m, const mactor *a, const int *p, int *out, int max)
{
    int best = 0x4000, d = 0x4000, n = 0;
    for (int i = 0; i < m->nwalls; i++) {
        const mwall *w = &m->walls[i];
        if (w->solid && !w->open) d = line_dist(&w->l, p[0], p[1]);
        if (d < 0) d = -d;
        if (d >= best) continue;
        best = d;
        if (d < 126 && a->wall != i) {
            if (n < max) n++;
            for (int k = n - 1; k > 0; k--) out[k] = out[k - 1];
            out[0] = i;
        }
    }
    return n;
}

/* 0x40DB40: take wall w, met k eighths of a turn round */
static void next_wall(cb_maze *m, mactor *a, int w, int k, const int *p)
{
    a->wall = w;
    int b = wrap(a->angle - k * 64);
    int ang = wrap(b + line_turn(m->walls[w].l.angle, b));
    aim_past_end(m, a, ang, b, p);
}

/* 0x40DBC0: at the end of a wall: look round the corner, an eighth of a turn at a time, for the next wall
 * (state 4: go round on an arc of 131), or wander straight on (state 1) */
static void round_corner(cb_maze *m, mactor *a)
{
    const mline *l = &m->walls[a->wall].l;
    int dl = line_dist(l, a->x, a->y);
    if (dl < 0) dl = -dl;
    int ang = wrap(a->angle + line_turn(l->angle, a->angle) + 128);
    a->arc = ang;
    int ex, ey;
    if (octo(a->x, a->y, l->x1, l->y1) < octo(a->x, a->y, l->x2, l->y2)) { ex = l->x1; ey = l->y1; }
    else { ex = l->x2; ey = l->y2; }
    for (int k = 0; k < 8; k++) {
        ang = wrap(ang - 64);
        int probe[2] = { ex + ftol(mcos(m, ang) * dl), ey + ftol(msin(m, ang) * dl) }, out[3];
        if (walls_near(m, a, probe, out, 3) > 0) {
            next_wall(m, a, out[0], k, probe);
            a->cx = ex; a->cy = ey;
            a->state = 4;
            return;
        }
    }
    a->state = 1;
}

/* 0x40D770: state 0, a turn of turn_left units, then state +0x60 */
static void turn_queue(mactor *a)
{
    int left = a->turn_left;
    left -= beast_turn(a, left);
    a->turn_left = left;
    if (!left && a->next != -1) a->state = a->next;
}

/* 0x40DE10: one frame of wandering: follow the walls round corners */
static void wall_follow(cb_maze *m, mactor *a)
{
    switch (a->state) {
    case 0:
        turn_queue(a);
        break;
    case 1: {                                               /* straight on until a wall */
        int ox = a->x, oy = a->y;
        beast_move(m, a, a->speed);
        /* ours: in a corridor one beast wide every step touches a wall, and the wall it then follows may
           lead straight back into the beast it bumped (two beasts can lock each other in a dead end like
           that).  So after a bump it keeps sliding along the walls while it can. */
        if (a->hit && !(a->away > 0 && (a->x != ox || a->y != oy))) new_wall(m, a);
        break;
    }
    case 2: {                                               /* along the wall to the point past its end */
        a->hit = 0;
        int diff = angle_diff(angle_to(a->x, a->y, a->tx, a->ty), a->angle);
        int d = octo(a->tx, a->ty, a->x, a->y), v = a->speed;
        if (v > (d < 0 ? -d : d)) v = d < 0 ? -d : d;
        if (diff) beast_turn(a, diff);
        else beast_move(m, a, v);
        if (a->hit) {
            int in = in_list(a->wall, a->hits, a->nhit);
            if (!in || a->nhit > 1) { a->prev_wall = a->wall; new_wall(m, a); }
        }
        if (octo(a->tx, a->ty, a->x, a->y) <= 10) round_corner(m, a);
        break;
    }
    case 3: {                                               /* creep up to 10 towards the point, then 2 */
        int diff = angle_diff(angle_to(a->x, a->y, a->tx, a->ty), a->angle);
        int d = octo(a->tx, a->ty, a->x, a->y);
        if (d < 0) d = -d;
        beast_move(m, a, d < 10 ? d : 10);
        if (diff) beast_turn(a, diff);
        else a->state = 2;
        break;
    }
    case 4: {                                               /* round the corner on an arc */
        int diff = angle_diff(a->turn_left, a->arc);
        if ((diff < 0 ? -diff : diff) < 5) { a->state = 2; break; }
        int arc = wrap(a->arc - 5);
        int nx = a->cx + ftol(mcos(m, arc) * 131.0), ny = a->cy + ftol(msin(m, arc) * 131.0);
        /* ours: gb.exe places the beast on the arc with no wall test, so where another wall joins the corner
           it swings through it (and can end up out of the maze); we stop the arc there and go straight on */
        int widx = -1, wang = 0;
        if (blocked(m, a->x, a->y, nx, ny) || !in_bounds(m, nx, ny) || nearest(m, nx, ny, &widx, &wang) < 120) {
            a->state = 1;                                   /* the arc would run into a wall */
            break;
        }
        /* the arc only runs one way round, so with the wall on the beast's right its start is on the far
           side of the corner and the first step jumps round it: walk to the next point instead (ours) */
        int jump = octo(a->x, a->y, nx, ny);
        if ((jump < 0 ? -jump : jump) > 40) { a->state = 2; break; }
        a->angle = wrap(a->angle - 5);
        a->arc = arc;
        a->x = nx; a->y = ny;
        break;
    }
    case 6: {                                               /* (nothing sets it) */
        int k = a->t74 - (a->turn_left < 0 ? -a->turn_left : a->turn_left);
        beast_move(m, a, k < 28 ? a->speed : k < 64 ? a->speed / 2 : 1);
        turn_queue(a);
        break;
    }
    default:
        break;
    }
}

/* 0x40D530 / 0x40D400: face trail point t, then walk to it (faster the further behind it is) */
static void beast_follow(cb_maze *m, mactor *a, const int *t)
{
    int diff = angle_diff(angle_to(a->x, a->y, t[0], t[1]), a->angle);
    if ((diff < 0 ? -diff : diff) > 10) { beast_turn(a, diff); return; }
    int v = a->speed, lag = trail_lag(m, a->trail_i);
    if (lag > 30) v = lag / 30 * a->speed;
    int dt = octo(t[0], t[1], a->x, a->y) - a->radius, dp = octo(m->px, m->py, a->x, a->y) - a->radius - 107;
    if (v > dp) v = dp;
    if (v > dt) v = dt;
    a->angle = (a->angle + diff) & 511;
    beast_move(m, a, v);                                    /* always, even v <= 0 (0x40D4BD) */
}

/* 0x40D6D0: the 10 newest trail points, newest first: the first one in sight is followed */
static int find_trail(cb_maze *m, mactor *a)
{
    int i = m->trail_head;
    for (int k = 0; k < 10; k++) {
        const int *t = m->trail[i];
        if (!blocked(m, a->x, a->y, t[0], t[1])) { a->trail_i = i; a->wander = 0; return 1; }
        i = i > 0 ? (i - 1) % TRAIL : TRAIL - 1;
    }
    return 0;
}

/* 0x40E210's wandering half: every 50 frames, if the trail has moved on, look for it (found: follow it at
 * once), else follow the walls.  The count: 0x40CDF0 calls 0x40D5C0 before it sets +0x78 = 50, so a new
 * beast's count comes from memory never set (it may never look for the trail until it has once followed
 * it); ours starts it at 50. */
static void beast_wander(cb_maze *m, mactor *a)
{
    if (--a->count == 0) {
        if (trail_lag(m, a->trail_i)) {
            a->count = 50;
            if (find_trail(m, a)) { beast_follow(m, a, m->trail[a->trail_i]); return; }
            wall_follow(m, a);
            return;
        }
    }
    if (a->count == 0) a->count = a->reload;                /* +0x78 (0x40E274) */
    wall_follow(m, a);
    if (a->away > 0 && a->state != 0) a->away--;
    /* ours: where two walls meet at a sharp angle the follower can swap between them for ever, turning on
       the spot, and a beast parked in a corridor blocks the player's way.  After 2 s without moving (the
       turn of state 0 aside) it turns round and walks on. */
    if (a->x == a->lx && a->y == a->ly && a->state != 0) {
        if (++a->still >= 60) { a->state = 0; a->turn_left = 256; a->next = 1; a->wall = -1; a->still = 0; }
    } else a->still = 0;
    a->lx = a->x; a->ly = a->y;
}

/* 0x40E210: wander, or follow the trail (and now and then give up on it) */
static void beast_think(cb_maze *m, mactor *a)
{
    if (a->wander) beast_wander(m, a);
    else {
        int lag = trail_lag(m, a->trail_i) - 20;            /* 0x40E190: the further behind, the likelier */
        if (lag > 40) lag = 40;
        if (lag >= (int)(mrand(m) % 100)) { wander_start(a); a->wall = -1; }   /* 0x40E295 */
        else beast_follow(m, a, m->trail[a->trail_i]);
    }
}

/* 0x40E8B0: one frame of the mummy.  It moves as the beast does (at its own speed and turn), but not while the
 * player turns round at the start, nor for 30 frames after a catch.  A catch costs 3 tokens (not below 0) and
 * plays mazehowl4; the maze goes on (the step's 3 means nothing to the engine, 0x408948).  The howl dice are
 * thrown as the beast's are, but no howl is played. */
static void mummy_step(cb_maze *m, mactor *a)
{
    if (a->freeze > 0) a->freeze--;
    else if (!m->start_turn) beast_think(m, a);
    int d = octo(m->px, m->py, a->x, a->y);
    if (d < 0) d = -d;
    a->howl++;
    if ((int)(mrand(m) % (unsigned)(10000 / (d >= 1280 ? 1 : 10))) < a->howl) { mrand(m); a->howl = 0; }
    if (a->nframes) a->frame = (a->frame + 1) % a->nframes; /* 0x421EC0: one picture a frame */
    if (d < a->radius + 115 && !blocked(m, a->x, a->y, m->px, m->py) && !a->freeze) {
        m->picked -= 3;
        if (m->picked < 0) m->picked = 0;
        sfx(m, CB_MS_HOWL4, 0);
        a->freeze = 30;
    }
}

/* 0x40EC50: a token turns 32 units a frame; its picture is how far round it is from the player's side */
static void token_step(cb_maze *m, mactor *a)
{
    a->angle = (a->angle + 32) & 511;
    int k = ((a->angle - angle_to(a->x, a->y, m->px, m->py)) & 511) * 15 / 512;
    a->mirror = k >= 15;
    a->frame = k >= 15 ? 29 - k : k;
}

/* 0x40E2D0: one frame of the beast.  Returns 1 when it has caught the player. */
static int beast_step(cb_maze *m, mactor *a)
{
    beast_think(m, a);
    int d = octo(m->px, m->py, a->x, a->y);
    if (d < 0) d = -d;
    a->howl++;                                              /* the howls: likelier the nearer */
    if ((int)(mrand(m) % (unsigned)(10000 / (d >= 1280 ? 1 : 10))) < a->howl) {
        int vol = d >= 1280 ? -(d / 2) : 0;
        if (vol < -1000) vol = -1000;
        sfx(m, CB_MS_HOWL1 + (int)(mrand(m) % 3), vol);
        a->howl = 0;
    }
    a->frame = (a->frame + 1) % 7;
    if (d < a->radius + 115 && !blocked(m, a->x, a->y, m->px, m->py)) {
        if (!m->safe)       /* ours: gb.exe screams every frame while the cheat's I keeps you in the maze */
            sfx(m, CB_MS_HOWL2, 0);                         /* 0x40E4BC: the scream, 0x444A2C = mazehowl2 */
        return 1;
    }
    return 0;
}

static void player_move(cb_maze *m)                         /* 0x421550 */
{
    m->back = m->speed < 0;
    int o[2] = { m->px, m->py };
    int p[2] = { m->px + ftol(mcos(m, m->angle) * m->speed), m->py + ftol(msin(m, m->angle) * m->speed) };
    int hit = 0, tries = 0, last = -1;
    while (!hit && tries < 3) {
        int idx = -1, wang = 0;
        int d = nearest(m, p[0], p[1], &idx, &wang);
        if (d < 100 && idx != last) {
            last = idx;
            slide(m, &m->walls[idx].l, wang, m->angle, o, p, &tries, m->back, 100);
        } else {
            hit = 1;
            for (int i = m->nactors; i-- > 0;) {
                mactor *a = &m->actors[i];
                if (!a->alive || !a->solid) continue;          /* 0x426A00: +0x54 */
                if (a->radius + 100 >= octo(p[0], p[1], a->x, a->y)) {
                    touch(m, a, &hit, o, p);
                    if (!hit) tries++;
                }
            }
        }
    }
    if (!hit) return;
    if (m->bob < 3) m->eye += 4; else m->eye -= 4;
    m->bob = (m->bob + 1) % 6;
    m->px = p[0]; m->py = p[1];
    if (m->speed != 0) {                                    /* the footstep trail the beast follows */
        m->steps = (m->steps + 1) / 3;
        if (m->steps == 0 && !trail_add(m, m->px, m->py)) m->steps = 2;
    }
}

/* 0x406F60: a door (DOOR*, ENDEXITDOOR*) opens or shuts: open, it drops its own height below the floor */
static void door_toggle(cb_maze *m, mwall *d)
{
    sfx(m, CB_MS_DOOR, 0);
    d->open = !d->open;
}

/* 0x406A10: the door a switch works (the last one registered with its key) */
static mwall *door_for(cb_maze *m, const char *key)
{
    mwall *found = NULL;
    for (int k = 0; k < m->nwalls; k++) {
        mwall *d = &m->walls[k];
        if ((d->kind == W_DOOR || d->kind == W_ENDDOOR) && d->key && key && !strcmp(d->key, key)) found = d;
    }
    return found;
}

/* 0x421790: the action button.  Every wall with an object (switch, door, exit) whose midpoint is within 40 of
 * the point 100 ahead: its vfunc +4(1).  A switch (0x406BF0) toggles itself and its door; a door ignores it;
 * an exit (0x407230) ends the maze. */
static void action(cb_maze *m)
{
    int ax = ftol(mcos(m, m->angle) * 100.0) + m->px, ay = ftol(msin(m, m->angle) * 100.0) + m->py;
    for (int i = 0; i < m->nwalls; i++) {
        mwall *w = &m->walls[i];
        if (w->kind == W_PLAIN) continue;
        const mline *l = &w->l;
        int mx = l->x2 > l->x1 ? l->x1 + (l->x2 - l->x1) / 2 : l->x2 + (l->x1 - l->x2) / 2;
        int my = l->y2 > l->y1 ? l->y1 + (l->y2 - l->y1) / 2 : l->y2 + (l->y1 - l->y2) / 2;
        if (octo(mx, my, ax, ay) >= 40) continue;
        if (w->kind == W_EXIT) {
            m->done = CB_MAZE_EXIT;
            m->exitno = w->key ? atoi(w->key) : 0;
        } else if (w->kind == W_SWITCH) {
            sfx(m, CB_MS_SWITCH, 0);
            mwall *d = door_for(m, w->key);
            if (d) {
                door_toggle(m, d);
                w->on = !w->on;
                int t = find_tex(m, w->on ? "SWITCH_1" : "SWITCH_0");
                w->tex[2] = w->tex[3] = t;
            }
        }
    }
}

/* 0x408730: every token taken (or the maze won before): the locked exit doors that are shut open */
static void all_tokens(cb_maze *m)
{
    m->all_done = 1;
    for (int i = 0; i < m->nwalls; i++)
        if (m->walls[i].kind == W_ENDDOOR && !m->walls[i].open) door_toggle(m, &m->walls[i]);
}

/* 0x422150, once a frame: "fizbin" typed a letter at a time turns the cheat on for this maze; then
   T takes every token (counted as picked up), I = safe from catches, C = solid beasts, 1/2/4 = pixel size,
   and gb.exe's D (shading) is our L, as D is our turn right.  gb.exe wants exactly one key down at a time;
   ours takes key presses in order. */
static void cheat_keys(cb_maze *m, const char *typed)
{
    static const char word[] = "fizbin";
    for (const char *c = typed; *c; c++) {
        if (m->cheat < 6) {
            m->cheat = *c == word[m->cheat] ? m->cheat + 1 : *c == word[0];
            continue;
        }
        switch (*c) {
        case 't':
            for (int i = 0; i < m->nactors; i++) {
                mactor *a = &m->actors[i];
                if (a->alive && a->kind == A_TOKEN) a->alive = 0;
            }
            m->picked += m->left; m->left = 0;              /* +0x40A8 += +0x40A4 */
            break;
        case 'i': m->safe = !m->safe; break;
        case 'c': m->solid_beasts = !m->solid_beasts; break;
        case 'l': m->no_shade = !m->no_shade; break;
        case '1': m->block = 1; break;
        case '2': m->block = 2; break;
        case '4': m->block = 4; break;
        }
    }
}

int cb_maze_cheat(const cb_maze *m) { return m->cheat >= 6; }

int cb_maze_step(cb_maze *m, const cb_maze_input *in, cb_maze_sfx *out, int *nout)
{
    m->nsfx = 0;
    m->recentre = 0;
    cheat_keys(m, in->typed);
    if (m->shake > 0) {                                     /* caught: 0x4225D0, the view shakes, then out */
        if (m->shake_step < 0) m->shake_step += m->shake;
        else m->shake_step -= m->shake;
        m->eye += m->shake_step;
        if (--m->shake == 0) { m->eye += 8; m->done = CB_MAZE_CAUGHT; }
    } else if (!m->done) {
        if (in->keys & CB_MK_QUIT) m->done = CB_MAZE_QUIT;
        else if (m->start_turn) {                           /* 0x408823: no control, 8 a frame to face 384 */
            m->angle = (m->angle - 8) & 511;
            if (m->angle >= 0x17C && m->angle <= 0x184) m->start_turn = 0;
        } else {
            int turn = 0;
            double speed = 0;
            if (in->keys & CB_MK_MOUSE) {                       /* 0x421910 */
                int dx = in->mx - 320, dy = 240 - in->my;
                if ((dx < 0 ? -dx : dx) >= 30) turn = dx * dx / 9800 * (dx < 0 ? -1 : 1);
                int ady = dy < 0 ? -dy : dy;
                if (ady >= 30) speed = ady > 200 ? 75.0 : (double)(dy * dy / 533);
                if (dy < 0) speed = -speed;
            }
            if (in->keys & CB_MK_LEFT) { turn = -13; m->recentre = 1; }
            if (in->keys & CB_MK_RIGHT) { turn = 13; m->recentre = 1; }
            if (in->keys & CB_MK_UP) { speed = 75.0; m->recentre = 1; }
            if (in->keys & CB_MK_DOWN) { speed = -75.0; m->recentre = 1; }
            if (in->keys & CB_MK_ACTION) {
                if (!m->latch) { action(m); m->latch = 1; }
            } else m->latch = 0;
            if (turn || speed != 0) {
                m->speed = speed;
                m->angle = (m->angle + turn) & 511;
                player_move(m);
            }
            if (m->eye < -1024 || m->eye > 1000) m->eye = m->eye0;
        }
        if (!m->left && !m->all_done) {                     /* 0x4087E0: the last token */
            sfx(m, CB_MS_WIN, 0);
            all_tokens(m);
        }
        for (int i = m->nactors; i-- > 0 && !m->done && !m->shake;) {     /* the actors, last first */
            mactor *a = &m->actors[i];
            if (!a->alive || a->kind != A_BEAST) continue;
            if (a->mum) mummy_step(m, a);
            else if (beast_step(m, a) && !m->safe) {        /* 0x4087E0: a 2 counts unless +0x4034 */
                sfx(m, CB_MS_MUSIC_STOP, 0);                /* 0x422670: the music stops, red, shake */
                m->red = 1; m->shake = 8; m->shake_step = 8;
            }
        }
        for (int i = 0; i < m->nactors; i++) {
            mactor *a = &m->actors[i];
            if (a->alive && a->kind == A_TOKEN) token_step(m, a);
        }
    }
    int n = m->nsfx < MAXSFX ? m->nsfx : MAXSFX;
    if (out) memcpy(out, m->sfx, n * sizeof *out);
    if (nout) *nout = n;
    return m->done;
}

/* --- set-up ------------------------------------------------------------------------------------------------ */

static void add_actor(cb_maze *m, const mloc *o, int kind)
{
    mactor *a = &m->actors[m->nactors++];
    memset(a, 0, sizeof *a);
    a->kind = kind; a->alive = 1; a->solid = 1;
    snprintf(a->name, sizeof a->name, "%s", o->name);
    a->x = o->x; a->y = o->y; a->z = o->height; a->angle = o->angle;
    if (kind == A_TOKEN) {                                  /* 0x40EB80: the 15 pictures by name (mummy.tex keeps */
        a->nframes = 15;                                    /* them out of order) */
        for (int k = 0; k < 15; k++) {
            char want[16];
            snprintf(want, sizeof want, "TOKEN_%02d", k);
            a->frames[k] = find_tex(m, want);
        }
        a->tex0 = a->frames[0];
        a->radius = a->tex0 >= 0 ? m->tex[a->tex0].h / 2 : 32;
    } else {
        a->tex0 = find_tex(m, "E_S0_1");
        a->radius = a->tex0 >= 0 ? m->tex[a->tex0].h / 2 : 128;
        a->reload = 50;
        a->wander = 1; a->state = 1; a->turn_left = -1; a->count = 50;   /* 0x40CDF0, 0x40D5C0 (count: see */
        a->speed = 30; a->turnstep = 7; a->wall = -1;                      /* beast_wander) */
        if (!strncmp(o->name, "MUMMY_", 6)) {
            /* 0x40E520 / 0x40E610: the name is NAME!PREFIX!FRAMES!SPEED!TURN! (MUMMY_01!MUM!30!60!14!); the
               pictures PREFIX_1 .. PREFIX_FRAMES; the search count starts at 2 and restarts at 1 (every frame) */
            char f[5][32] = { "", "MUM", "30", "60", "14" };
            const char *s = o->name;
            for (int k = 0; k < 5 && *s; k++) {
                const char *e = strchr(s, '!');
                size_t n = e ? (size_t)(e - s) : strlen(s);
                snprintf(f[k], sizeof f[k], "%.*s", (int)(n < 31 ? n : 31), s);
                s = e ? e + 1 : s + n;
            }
            snprintf(a->name, sizeof a->name, "%s", f[0]);
            a->mum = 1;
            a->nframes = 0;
            int nf = atoi(f[2]);
            for (int k = 1; k <= nf && a->nframes < MAXFRAMES; k++) {
                char want[40];
                snprintf(want, sizeof want, "%s_%d", f[1], k);
                int t = find_tex(m, want);
                if (t < 0) break;                           /* gb.exe: the mummy isn't made at all */
                a->frames[a->nframes++] = t;
            }
            a->speed = atoi(f[3]); a->turnstep = atoi(f[4]);
            a->count = 2; a->reload = 1;
            if (a->nframes) a->radius = m->tex[a->frames[0]].h / 2;
            if (!a->nframes) a->alive = 0;
        }
    }
}

/* 0x407E70: every dynamic named EXIT* becomes an exit the player walks into (radius + 100, 0x426A00) */
static void add_exit(cb_maze *m, const mdyn *o)
{
    mactor *a = &m->actors[m->nactors++];
    memset(a, 0, sizeof *a);
    a->kind = A_EXIT; a->alive = 1; a->solid = o->solid;
    snprintf(a->name, sizeof a->name, "%s", o->name);
    a->x = o->x; a->y = o->y; a->radius = o->radius; a->tex0 = o->tex;
}

static int nearest_colour(const u8 *pal, int r, int g, int b)
{
    int best = 0, bd = 1 << 30;
    for (int i = 0; i < 256; i++) {
        int dr = pal[3 * i] - r, dg = pal[3 * i + 1] - g, db = pal[3 * i + 2] - b;
        int d = dr * dr + dg * dg + db * db;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

cb_maze *cb_maze_new(const u8 *tex, size_t texn, const u8 *maz, size_t mazn, int drop, int mummy, int won,
                     char *err, size_t errn)
{
    cb_maze *m = calloc(1, sizeof *m);
    if (!m) abort();
    m->mummy = mummy;
    if (load_tex(m, tex, texn, err, errn) || load_maz(m, maz, mazn, err, errn)) { cb_maze_free(m); return NULL; }
    for (int i = 0; i < m->nwalls; i++) {                   /* 0x407FD0: the walls' objects */
        mwall *w = &m->walls[i];
        const char *n = w->name;
        w->kind = !strncmp(n, "SWITCH", 6) ? W_SWITCH : !strncmp(n, "DOOR", 4) ? W_DOOR
                : !strncmp(n, "EXIT", 4) ? W_EXIT : !strncmp(n, "ENDEXITDOOR", 11) ? W_ENDDOOR : W_PLAIN;
        const char *u = strchr(n, '_');
        w->key = u ? u + 1 : NULL;
    }
    for (int a = 0; a < 512; a++) m->sinfx[a] = (s32)floor(sin(a * PI / 256.0) * 65536.0 + 0.5);
    double f = 1.0;                                         /* 0x42C680(0.9, 1.0): 64 shades */
    for (int k = 0; k < 64; k++) {
        f *= 0.9;
        for (int c = 0; c < 256; c++)
            m->shade[k][c] = (u8)nearest_colour(m->pal, (int)(m->pal[3 * c] * f), (int)(m->pal[3 * c + 1] * f),
                                                (int)(m->pal[3 * c + 2] * f));
    }
    if (getenv("CB_MAZE_SHADE")) shade_div = atof(getenv("CB_MAZE_SHADE"));    /* tests: calibration */
    build_inside(m);
    m->actors = calloc((size_t)m->nlocs + m->ndyns + 1, sizeof *m->actors);
    if (!m->actors) abort();
    char want[32];
    snprintf(want, sizeof want, "PLAYER_%d", drop);
    const mloc *start = NULL;
    for (int i = 0; i < m->nlocs; i++) {
        const mloc *o = &m->locs[i];
        if (!strcmp(o->name, want)) start = o;
        else if (!strncmp(o->name, "TOKEN", 5)) {           /* 0x407AD0: only in a maze not yet won */
            if (!won) { add_actor(m, o, A_TOKEN); m->left++; }
        }
        else if (!strncmp(o->name, "BADGUY_", 7) || !strncmp(o->name, "MUMMY_", 6)) add_actor(m, o, A_BEAST);
    }
    for (int i = 0; i < m->ndyns; i++)
        if (!strncmp(m->dyns[i].name, "EXIT", 4)) add_exit(m, &m->dyns[i]);
    if (!start)
        for (int i = 0; i < m->nlocs && !start; i++)
            if (!strncmp(m->locs[i].name, "PLAYER_", 7)) start = &m->locs[i];
    if (!start) { snprintf(err, errn, "no %s in the maze", want); cb_maze_free(m); return NULL; }
    m->px = start->x; m->py = start->y; m->angle = start->angle & 511;
    m->eye = m->eye0 = start->height;
    m->start_turn = mummy;                                  /* 0x422083 */
    for (int i = 0; i < TRAIL; i++) { m->trail[i][0] = m->px; m->trail[i][1] = m->py; }   /* 0x407300 */
    m->trail_head = 0;
    m->seed = 1;                                            /* the host seeds it from the clock (cb_maze_seed) */
    m->block = 1;                                           /* gb.exe 2 (0x408E40(2)); ours sharp */
    if (won) all_tokens(m);
    m->nsfx = 0;
    return m;
}

void cb_maze_free(cb_maze *m)
{
    if (!m) return;
    for (int i = 0; i < m->ntex; i++) { free(m->tex[i].pix); free(m->tex[i].opq); }
    free(m->tex); free(m->walls); free(m->locs); free(m->dyns); free(m->actors); free(m->inb);
    free(m);
}

int cb_maze_tokens(const cb_maze *m) { return m->picked; }
int cb_maze_exit(const cb_maze *m) { return m->exitno; }
int cb_maze_won(const cb_maze *m)                           /* 0x422730's end */
{
    if (m->mummy) return m->done == CB_MAZE_EXIT;
    return m->left == 0;
}
int cb_maze_recentre(const cb_maze *m) { return m->recentre; }
void cb_maze_place(cb_maze *m, int x, int y, int angle) { m->px = x; m->py = y; m->angle = angle & 511; }
void cb_maze_where(const cb_maze *m, int *x, int *y, int *angle) { *x = m->px; *y = m->py; *angle = m->angle; }

/* --- the renderer (ours) ---------------------------------------------------------------------------------- */

/* Columns are spread by equal angles over the 60 degree view, as gb.exe's 0x42A580 steps them (85.33 angle
   units over the width), not by tangent. The vertical scale and the horizon are ours, measured 11 December 2026
   against a DOSBox-X capture of maze 3's start (its door frame: edges within 3 pixels). */
#define COLS_PER_RAD (CB_MAZE_W / (PI / 3.0))
#define FOCAL_Y 470.0
#define HORIZON 236
static int shade_of(const cb_maze *m, double dist)
{
    if (shade_div <= 0 || m->no_shade) return 0;
    int k = (int)(dist * dist / shade_div);
    return k < 0 ? 0 : k > 63 ? 63 : k;
}

typedef struct { double dist, u; int wall, back; } hit;

static void flat(cb_maze *m, u8 *pix, int c, int y0, int y1, double ca, double sa, double rel, int ceiling,
                 int texi)
{
    if (texi < 0) return;
    const mtex *t = &m->tex[texi];
    if (!t->w || !t->h) return;
    double h = ceiling ? 256.0 - m->eye : (double)m->eye;
    for (int y = y0; y <= y1; y++) {
        double dy = ceiling ? HORIZON - y - 0.5 : y + 0.5 - HORIZON;
        if (dy <= 0) continue;
        double perp = h * FOCAL_Y / dy, d = perp / rel;
        double wx = m->px + ca * d, wy = m->py + sa * d;
        int u = ((int)floor(wx)) & 255, v = ((int)floor(wy)) & 255;
        u = u * t->w / 256; v = v * t->h / 256;
        pix[y * CB_MAZE_W + c] = m->shade[shade_of(m, perp)][t->pix[u * t->h + v]];
    }
}

static void wall_column(cb_maze *m, u8 *pix, int c, const hit *h, int transparent)
{
    const mwall *w = &m->walls[h->wall];
    int ti = w->tex[2 + h->back];
    if (ti < 0) return;
    const mtex *t = &m->tex[ti];
    if (!t->w || !t->h) return;
    double top = HORIZON - (w->hi - m->eye) * FOCAL_Y / h->dist, bot = HORIZON + (m->eye - w->lo) * FOCAL_Y / h->dist;
    int y0 = (int)ceil(top - 0.5), y1 = (int)ceil(bot - 0.5) - 1;
    int vy0 = y0 < CB_MAZE_TOP ? CB_MAZE_TOP : y0, vy1 = y1 >= CB_MAZE_TOP + CB_MAZE_ROWS ? CB_MAZE_TOP + CB_MAZE_ROWS - 1 : y1;
    int u = ((int)floor(h->u)) & 255;
    if (h->back) u = 255 - u;
    u = u * t->w / 256;
    const u8 *sh = m->shade[shade_of(m, h->dist)];
    for (int y = vy0; y <= vy1; y++) {
        int v = (int)((y + 0.5 - top) * t->h / (bot - top));
        if (v < 0) v = 0;
        if (v >= t->h) v = t->h - 1;
        int k = u * t->h + v;
        if (transparent && !t->opq[k]) continue;
        pix[y * CB_MAZE_W + c] = sh[t->pix[k]];
        m->zbuf[y - CB_MAZE_TOP][c] = (float)h->dist;
    }
}

static int hit_cmp(const void *a, const void *b)
{
    double x = ((const hit *)a)->dist, y = ((const hit *)b)->dist;
    return x < y ? 1 : x > y ? -1 : 0;                      /* far first */
}

void cb_maze_render(cb_maze *m, u8 *pix, u8 pal[768])
{
    if (pal) {
        memcpy(pal, m->pal, 768);
        if (m->red)                                         /* caught: the red palette (ours: gb.exe's table, +0x12, not yet read) */
            for (int i = 0; i < 255; i++) { pal[3 * i + 1] /= 4; pal[3 * i + 2] /= 4; }
    }
    double a0 = m->angle * PI / 256.0, ca0 = cos(a0), sa0 = sin(a0);
    hit *hits = malloc(sizeof *hits * (m->nwalls + 1));
    if (!hits) abort();
    for (int c = 0; c < CB_MAZE_W; c++) {
        double off = (c + 0.5 - CB_MAZE_W / 2) / COLS_PER_RAD, rel = cos(off);
        double ca = cos(a0 + off), sa = sin(a0 + off);      /* the ray's unit direction */
        int n = 0;
        for (int i = 0; i < m->nwalls; i++) {
            const mwall *w = &m->walls[i];
            if (w->open) continue;
            const mline *l = &w->l;
            double ex = l->dx, ey = l->dy, den = ca * ey - sa * ex;
            if (fabs(den) < 1e-9) continue;
            double qx = l->x1 - m->px, qy = l->y1 - m->py;
            double t = (qx * ey - qy * ex) / den, s = (qx * sa - qy * ca) / den;
            if (t <= 1.0 || s < 0 || s > 1) continue;
            hit *h = &hits[n++];
            h->dist = t * rel;                              /* perpendicular distance */
            h->u = s * sqrt((double)l->len2);
            h->wall = i;
            h->back = side(l, m->px, m->py);       /* the cross >= 0 side: textures 1, 3, 5, mirrored */
        }
        qsort(hits, n, sizeof *hits, hit_cmp);
        int near = -1;                                      /* the nearest opaque one */
        for (int i = n; i-- > 0;)
            if (!m->walls[hits[i].wall].trans[hits[i].back]) { near = i; break; }
        int ctex = -1, ftex = -1, top = CB_MAZE_TOP + CB_MAZE_ROWS / 2, bot = top;
        double zd = 1e9;
        if (near >= 0) {
            const hit *h = &hits[near];
            const mwall *w = &m->walls[h->wall];
            ctex = w->tex[0 + h->back]; ftex = w->tex[4 + h->back];
            top = (int)ceil(HORIZON - (w->hi - m->eye) * FOCAL_Y / h->dist - 0.5);
            bot = (int)ceil(HORIZON + (m->eye - w->lo) * FOCAL_Y / h->dist - 0.5);
            zd = h->dist;
        }
        if (ctex < 0) ctex = find_tex(m, "CEILING");
        if (ftex < 0) ftex = find_tex(m, "FLOOR");
        int last = CB_MAZE_TOP + CB_MAZE_ROWS - 1;
        for (int y = 0; y < CB_MAZE_ROWS; y++) m->zbuf[y][c] = (float)zd;   /* floors and ceilings hide nothing */
        flat(m, pix, c, CB_MAZE_TOP, top - 1 > last ? last : top - 1, ca, sa, rel, 1, ctex);
        flat(m, pix, c, bot < CB_MAZE_TOP ? CB_MAZE_TOP : bot, last, ca, sa, rel, 0, ftex);
        if (near >= 0) wall_column(m, pix, c, &hits[near], 0);
        for (int i = near + 1; i < n; i++) wall_column(m, pix, c, &hits[i], 1);
    }
    free(hits);
    /* the actors, far to near */
    int order[256], no = 0;
    double depth[256];
    for (int i = 0; i < m->nactors && no < 256; i++) {
        mactor *a = &m->actors[i];
        if (!a->alive) continue;
        double rx = a->x - m->px, ry = a->y - m->py, d = rx * ca0 + ry * sa0;
        if (d < 16) continue;
        int k = no++;
        while (k > 0 && depth[k - 1] < d) { depth[k] = depth[k - 1]; order[k] = order[k - 1]; k--; }
        depth[k] = d; order[k] = i;
    }
    for (int j = 0; j < no; j++) {
        mactor *a = &m->actors[order[j]];
        double rx = a->x - m->px, ry = a->y - m->py, d = depth[j], lat = -rx * sa0 + ry * ca0;
        int ti = a->tex0, mirror = 0;
        if (a->kind == A_TOKEN || a->mum) { ti = a->frames[a->frame]; mirror = a->mirror; }
        else if (a->kind == A_BEAST && ti >= 0) {           /* the beast: 16 views from 8 pictures */
            double to = atan2(-ry, -rx) * 256.0 / PI;
            int dir = ((a->angle - (int)floor(to + 0.5)) & 0x1E0) >> 5;
            if (dir >= 8) { mirror = 1; dir = 15 - dir; }
            char nm[16];
            snprintf(nm, sizeof nm, "E_S%d_%d", dir, a->frame + 1);
            int f = find_tex(m, nm);
            if (f >= 0) ti = f;
        }
        if (ti < 0) continue;                               /* maze 10's exits: no picture (as gb.exe) */
        const mtex *t = &m->tex[ti];
        if (!t->w || !t->h) continue;
        double sx = CB_MAZE_W / 2 + atan2(lat, d) * COLS_PER_RAD, sw = t->w * COLS_PER_RAD / sqrt(lat * lat + d * d);
        double ztop = a->z + t->h, top = HORIZON - (ztop - m->eye) * FOCAL_Y / d, sh = t->h * FOCAL_Y / d;
        int x0 = (int)ceil(sx - sw / 2 - 0.5), x1 = (int)ceil(sx + sw / 2 - 0.5) - 1;
        int y0 = (int)ceil(top - 0.5), y1 = (int)ceil(top + sh - 0.5) - 1;
        const u8 *shd = m->shade[shade_of(m, d)];
        for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < CB_MAZE_W; x++) {
            int u = (int)((x + 0.5 - (sx - sw / 2)) * t->w / sw);
            if (u < 0) u = 0;
            if (u >= t->w) u = t->w - 1;
            if (mirror) u = t->w - 1 - u;
            for (int y = y0 < CB_MAZE_TOP ? CB_MAZE_TOP : y0; y <= y1 && y < CB_MAZE_TOP + CB_MAZE_ROWS; y++) {
                int v = (int)((y + 0.5 - top) * t->h / sh);
                if (v < 0) v = 0;
                if (v >= t->h) v = t->h - 1;
                int k = u * t->h + v;
                if (t->opq[k] && m->zbuf[y - CB_MAZE_TOP][x] >= d) pix[y * CB_MAZE_W + x] = shd[t->pix[k]];
            }
        }
    }
    if (m->block > 1) {                                     /* the cheat's 2 / 4: gb.exe's pixel size (ours: */
        int b = m->block;                                   /* drawn sharp, then each b x b block takes its */
        for (int y = 0; y < CB_MAZE_ROWS; y += b)           /* top left pixel) */
            for (int x = 0; x < CB_MAZE_W; x += b) {
                u8 c = pix[(CB_MAZE_TOP + y) * CB_MAZE_W + x];
                for (int yy = y; yy < y + b && yy < CB_MAZE_ROWS; yy++)
                    memset(pix + (CB_MAZE_TOP + yy) * CB_MAZE_W + x, c, (size_t)(x + b <= CB_MAZE_W ? b : CB_MAZE_W - x));
            }
    }
    if (m->cheat >= 6)                                      /* 0x4089E0: a 10 x 10 square at (10, 10), white */
        for (int y = 10; y < 20; y++)                       /* (0xFF) with I on, else black */
            memset(pix + y * CB_MAZE_W + 10, m->safe ? 0xFF : 0, 10);
}

void cb_maze_debug(const cb_maze *m, char *out, size_t n)  /* tests: where the beasts are */
{
    size_t k = 0;
    out[0] = 0;
    for (int i = 0; i < m->nactors && k + 1 < n; i++) {
        const mactor *a = &m->actors[i];
        if (a->kind != A_BEAST) continue;
        int w = snprintf(out + k, n - k, "%s %d,%d a%d %s lag %d s%d w%d t%d,%d; ", a->name, a->x, a->y,
                         a->angle, a->wander ? "wander" : "follow", trail_lag(m, a->trail_i), a->state, a->wall,
                         a->tx, a->ty);
        if (w < 0) break;
        k += (size_t)w;
    }
}

void cb_maze_seed(cb_maze *m, u32 seed) { m->seed = seed; }   /* gb.exe: srand(time()) (0x407490) */
