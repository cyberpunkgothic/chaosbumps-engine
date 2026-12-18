/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE. */
/* The hidden tank game on vv321's cash machine (type 0x0D).  Read from gb.exe 0x412790-0x419CA0 with Ghidra;
 * every step, field and constant is in doc/tank.md.  tools/hltank.py does the same sums in the same order (so
 * the two interpreters' logs match); keep them in step.
 *
 * One change from the original (the developer's decision, 12 December 2026): gb.exe reads tank.3d's 'S' (a building)
 * with the enemy reader, but the file has no direction or speed for it, so the building became an enemy moving
 * 4700 a tick and the loader stopped there (7 later copies never loaded).  We read 'S' as still scenery, like
 * 'M', so the file loads to its end. */
#include "cb_tank.h"
#include "cb_view.h"
#include "cb_vm.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct tv { double x, y, z; s32 w; } tv;
/* The frame (+0x78): origin, axes u (up, +0x98), b (+0xB8), c (forward, +0xD8), the screen centre (+0xF8,
 * +0xFC) and "rotated" (+0x100). */
typedef struct tframe { tv o, u, b, c; s32 cx, cy, rot; } tframe;

enum { K_MODEL = 0, K_SHELL = 1, K_ENEMY = 2, K_PLAYER = 3 };   /* vfunc +0x10 */

typedef struct tobj tobj;
struct tobj {
    int kind;
    tv *pts;                    /* +0x08 */
    int n;                      /* +0x0C */
    tv pos;                     /* +0x10 */
    tv ctr;                     /* +0x30 */
    double hx, hy, hz;          /* +0x50 */
    s32 touched;                /* +0x70 */
    tframe f;                   /* +0x78 */
    u32 colour;                 /* +0x108 */
    s32 onscreen;               /* +0x10C */
    /* player */
    s32 killed, left, right, fwd, back, strafe, speed, score;     /* +0x110..+0x12C */
    /* shell: velocity +0x110, spin axis +0x130, age +0x150, owner +0x154; enemy: velocity +0x110, state
     * +0x130, count +0x134, speed +0x138, timer +0x13C */
    tv vel, axis;
    s32 age;
    tobj *owner;
    s32 state, count, espeed, timer;
};

struct cb_tank {
    tobj **v;                   /* +0x2C list */
    int n, cap;
    tobj *player;               /* +0x54 */
    s32 over;                   /* +0x48 */
    double w, h;                /* +0x38, +0x40 */
    s32 keys_own;               /* +0x60 */
    s32 mx, my;                 /* +0x4C, +0x50 */
};

static u32 H_FIRE, H_COLLIDE, H_GAMEOVER, H_KEYSPACE;

static void hashes(void)
{
    if (H_FIRE) return;
    H_FIRE = cb_hash("FIRE"); H_COLLIDE = cb_hash("COLLIDE"); H_GAMEOVER = cb_hash("GAMEOVER");
    H_KEYSPACE = cb_hash("KEY_SPACE");
}

/* --- vectors ------------------------------------------------------------------------------------------------ */

static tv V(double x, double y, double z) { tv r = {x, y, z, 0}; return r; }
static tv vadd(tv a, tv b) { return V(a.x + b.x, a.y + b.y, a.z + b.z); }
static tv vsub(tv a, tv b) { return V(a.x - b.x, a.y - b.y, a.z - b.z); }
static tv vmul(tv a, double k) { return V(a.x * k, a.y * k, a.z * k); }
static double dot(tv a, tv p) { return a.x * p.x + a.y * p.y + a.z * p.z; }          /* 0x414660 */
static tv cross(tv a, tv b)                                                          /* 0x418B00 */
{
    return V(a.y * b.z - b.y * a.z, -(a.x * b.z - b.x * a.z), a.x * b.y - b.x * a.y);
}
static tv norm(tv a)                                                                 /* 0x415480 */
{
    double l = sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    if (l != 0.0) { a.x /= l; a.y /= l; a.z /= l; }
    return a;
}

/* __ftol (0x436790): fistp to 64 bits; out of range = 0x8000000000000000 */
static s64 ftol(double v)
{
    if (!(v > -9.2e18 && v < 9.2e18)) return INT64_MIN;
    return (s64)v;
}
static s32 ftol32(double v) { return (s32)(u32)(u64)ftol(v); }

static void frame_init(tframe *f)                                                    /* 0x413670 */
{
    memset(f, 0, sizeof *f);
    f->u = V(0, 1, 0); f->b = V(1, 0, 0); f->c = V(0, 0, 1);
    f->cx = 170; f->cy = 60;
}

/* model point -> world direction (0x4158C0) */
static tv rot(const tframe *f, tv p)
{
    tv r = V(-dot(f->b, p), dot(f->u, p), dot(f->c, p));
    r.w = p.w;
    return r;
}

/* base + b i + u j + c k (0x412B00) */
static tv fmove(const tframe *f, tv base, int i, int j, int k)
{
    tv r = base;
    if (i) r = vadd(r, vmul(f->b, (double)i));
    if (j) r = vadd(r, vmul(f->u, (double)j));
    if (k) r = vadd(r, vmul(f->c, (double)k));
    r.w = base.w;
    return r;
}

/* yaw: 0x413E10 (+) b = (n+1) b - c, 0x414050 (-) b = (n-1) b + c; then c = b x u */
static void turn(tframe *f, int n)
{
    double k = (double)(n < 0 ? -n : n);
    tv d = vsub(f->c, f->b);
    tv b = vmul(f->b, k);
    f->b = norm(n > 0 ? vsub(b, d) : vadd(b, d));
    f->c = V(f->b.y * f->u.z - f->u.y * f->b.z, -(f->b.x * f->u.z - f->b.z * f->u.x),
             f->u.y * f->b.x - f->b.y * f->u.x);
    f->rot = 1;
}

/* 0x416E30: a frame facing dir */
static void face(tframe *f, tv d)
{
    if (d.x != 0.0 || d.z != 0.0) {
        f->c = norm(V(d.x, f->c.y, d.z));
        f->b = V(f->u.y * f->c.z - f->c.y * f->u.z, -(f->c.z * f->u.x - f->c.x * f->u.z),
                 f->c.y * f->u.x - f->u.y * f->c.x);
    }
    if (d.y != 0.0 || d.z != 0.0) {
        f->c = norm(V(f->c.x, d.y, d.z));
        f->u = V(f->c.y * f->b.z - f->b.y * f->c.z, -(f->c.x * f->b.z - f->c.z * f->b.x),
                 f->b.y * f->c.x - f->c.y * f->b.x);
    }
    f->rot = 1;
}

/* camera projection (0x414F90): screen x, y and depth */
static tv project(const tframe *cam, tv p)
{
    tv d = vsub(p, cam->o);
    double z = dot(cam->c, d);
    if (z == 0.0) z = 1.0;
    double y = dot(cam->u, d) * 300.0 / z + (double)cam->cy;
    double x = dot(cam->b, d) * 200.0 / z + (double)cam->cx;
    return V(x, y, z);
}

/* --- objects -------------------------------------------------------------------------------------------- */

static tobj *obj_new(int kind)
{
    tobj *o = calloc(1, sizeof *o);
    if (!o) abort();
    o->kind = kind;
    frame_init(&o->f);
    o->pos.w = 1; o->ctr.w = 1;
    return o;
}

static void obj_free(tobj *o) { if (o) { free(o->pts); free(o); } }

static tobj *obj_clone(const tobj *s)       /* vfunc +4 (0x413310 / 0x417CF0): no frame, count or timer */
{
    tobj *o = obj_new(s->kind);
    o->n = s->n;
    o->pts = malloc((size_t)(s->n ? s->n : 1) * sizeof *o->pts);
    if (!o->pts) abort();
    if (s->n) memcpy(o->pts, s->pts, (size_t)s->n * sizeof *o->pts);
    o->pos = s->pos; o->ctr = s->ctr; o->hx = s->hx; o->hy = s->hy; o->hz = s->hz;
    o->colour = s->colour; o->onscreen = s->onscreen;
    if (s->kind == K_ENEMY) { o->vel = s->vel; o->state = s->state; o->espeed = s->espeed; }
    return o;
}

/* the box (0x4138B0): min / max of the points and the model's origin */
static void bbox(tobj *o)
{
    double ax = 0, ay = 0, az = 0, ix = 0, iy = 0, iz = 0;
    for (int i = 0; i < o->n; i++) {
        tv p = o->pts[i];
        if (ax < p.x) ax = p.x;
        if (ay < p.y) ay = p.y;
        if (az < p.z) az = p.z;
        if (p.x < ix) ix = p.x;
        if (p.y < iy) iy = p.y;
        if (p.z < iz) iz = p.z;
    }
    tv s = vadd(V(ax, ay, az), V(ix, iy, iz));
    o->ctr = V(s.x * 0.5, s.y * 0.5, s.z * 0.5);
    o->ctr.w = 0;
    o->hx = (ax - ix) * 0.5; o->hy = (ay - iy) * 0.5; o->hz = (az - iz) * 0.5;
}

static tv world_ctr(const tobj *o) { return vadd(o->pos, o->f.rot ? rot(&o->f, o->ctr) : o->ctr); }

/* touching (0x4142B0): box overlap; marks both */
static int touch(tobj *a, tobj *b)
{
    if (a == b) return 0;
    tv p = world_ctr(a), q = world_ctr(b);
    if (!(q.x - b->hx < a->hx + p.x && p.x - a->hx < b->hx + q.x)) return 0;
    if (!(q.y - b->hy < a->hy + p.y && p.y - a->hy < b->hy + q.y)) return 0;
    if (!(q.z - b->hz < a->hz + p.z && p.z - a->hz < b->hz + q.z)) return 0;
    a->touched = 1; b->touched = 1;
    return 1;
}

static tobj *first_touch(cb_tank *t, tobj *a)
{
    for (int i = 0; i < t->n; i++)
        if (touch(a, t->v[i])) return t->v[i];
    return NULL;
}

/* on screen (0x414C70): either box corner projects inside the box */
static int inside(const cb_tank *t, tv s) { return 0.0 < s.x && s.x < t->w && 0.0 < s.y && s.y < t->h && 0.0 < s.z; }

static void visible(cb_tank *t, tobj *o)
{
    const tframe *cam = &t->player->f;
    tv c = world_ctr(o), hv = V(o->hx, o->hy, o->hz);
    o->onscreen = 0;
    if (inside(t, project(cam, vadd(c, hv))) || inside(t, project(cam, vsub(c, hv)))) o->onscreen = 1;
}

static void push(cb_tank *t, tobj *o)
{
    if (t->n == t->cap) {
        t->cap += 5;
        t->v = realloc(t->v, (size_t)t->cap * sizeof *t->v);
        if (!t->v) abort();
    }
    t->v[t->n++] = o;
}

static void drop(cb_tank *t, tobj *o)
{
    for (int i = 0; i < t->n; i++)
        if (t->v[i] == o) { memmove(t->v + i, t->v + i + 1, (size_t)(t->n - i - 1) * sizeof *t->v); t->n--; return; }
}

static void clear(cb_tank *t)
{
    for (int i = 0; i < t->n; i++) obj_free(t->v[i]);
    t->n = 0;
    t->player = NULL;
}

/* --- tank.3d (0x4169C0) ------------------------------------------------------------------------------------- */

typedef struct rd { const u8 *p; size_t n, i; int eof; } rd;

static int rbyte(rd *r, u8 *c)
{
    if (!r->p || r->i >= r->n) return 0;
    *c = r->p[r->i++];
    return 1;
}

static u8 rchar(rd *r)                      /* 0x417090: skip spaces, CR, LF */
{
    u8 c = 0;
    int ok = 0;
    if (!r->p) return 0;
    do { ok = rbyte(r, &c); if (!ok) break; } while (c == ' ' || c == '\r' || c == '\n');
    if (!ok) r->eof = 1;
    return c;
}

static int rd_int(rd *r)                      /* 0x417100: the char after the digits is eaten */
{
    if (!r->p) return 0;
    u8 c = rchar(r);
    int neg = c == '-', v = 0, ok = 1;
    if (neg) c = '0';
    while (ok && c > '/' && c < ':') { v = (c - '0') + v * 10; ok = rbyte(r, &c); }
    if (neg) v = -v;
    if (!ok) r->eof = 1;
    return v;
}

static tv rvec(rd *r)                       /* x y z and a flag char: F / f = 0 */
{
    int x = rd_int(r), y = rd_int(r), z = rd_int(r);
    u8 c = rchar(r);
    tv v = V(x, y, z);
    v.w = !(c == 'f' || c == 'F');
    return v;
}

static tobj *read_model(rd *r, int kind)    /* 0x417530 */
{
    tobj *o = obj_new(kind);
    o->pos = rvec(r);
    o->n = rd_int(r);
    if (o->n < 0) o->n = 0;
    o->pts = malloc((size_t)(o->n ? o->n : 1) * sizeof *o->pts);
    if (!o->pts) abort();
    if (o->n) {
        for (int i = 0; i < o->n; i++) o->pts[i] = rvec(r);
        u32 cr = (u32)rd_int(r) & 255, cg = (u32)rd_int(r) & 255, cb = (u32)rd_int(r) & 255;
        o->colour = cb << 16 | cg << 8 | cr;
        bbox(o);
    }
    return o;
}

static void bake(tobj *o, tv dir)           /* the points turned to face dir, box redone */
{
    tframe f;
    frame_init(&f);
    face(&f, dir);
    for (int i = 0; i < o->n; i++) o->pts[i] = rot(&f, o->pts[i]);
    bbox(o);
}

static tobj *read_enemy(rd *r)              /* 0x4178C0 */
{
    tobj *o = read_model(r, K_ENEMY);
    bake(o, norm(rvec(r)));
    o->espeed = rd_int(r);
    o->vel = V(0, 0, (double)o->espeed);
    o->state = 0;
    return o;
}

static void load(cb_tank *t, const u8 *data, size_t n)
{
    rd r = {data, n, 0, data == NULL};
    while (!r.eof) {
        u8 c = rchar(&r);
        if (!c) break;
        tobj *o = NULL;
        if (c == 'N') {
            u8 k = rchar(&r);
            if (!k) break;
            o = k == 'T' ? read_enemy(&r) : read_model(&r, K_MODEL);    /* 'S' as scenery: our fix */
        } else if (c == 'C') {
            int k = rd_int(&r);
            if (k < t->n && k >= 0) {
                o = obj_clone(t->v[k]);
                tv p = rvec(&r);
                o->pos = p;
                bake(o, rvec(&r));
            }
        } else {
            break;
        }
        if (o && o->n > 0) push(t, o);
        else obj_free(o);
    }
}

static void add_player(cb_tank *t)          /* in 0x412790 / 0x414820: a copy of object 1, 40 up */
{
    if (t->n < 2) return;
    const tobj *s = t->v[1];
    tobj *p = obj_new(K_PLAYER);
    p->n = s->n;
    p->pts = malloc((size_t)(s->n ? s->n : 1) * sizeof *p->pts);
    if (!p->pts) abort();
    memcpy(p->pts, s->pts, (size_t)s->n * sizeof *p->pts);
    p->pos = s->pos; p->ctr = s->ctr; p->hx = s->hx; p->hy = s->hy; p->hz = s->hz;
    p->colour = s->colour; p->onscreen = s->onscreen;
    p->f.o = fmove(&p->f, p->f.o, 0, -40, 0);
    p->f.rot = 1;
    p->pos = vadd(p->f.o, V(50, 40, -150));
    p->speed = 10;
    bbox(p);
    t->player = p;
    push(t, p);
}

cb_tank *cb_tank_new(const u8 *data, size_t n)
{
    hashes();
    cb_tank *t = calloc(1, sizeof *t);
    if (!t) abort();
    load(t, data, n);
    add_player(t);
    return t;
}

void cb_tank_free(cb_tank *t)
{
    if (!t) return;
    clear(t);
    free(t->v);
    free(t);
}

int cb_tank_over(const cb_tank *t) { return t->over; }

/* --- the shell (0x4150C0 / 0x415620) ------------------------------------------------------------------------- */

static tobj *shell_new(tv start, tv target, tobj *owner, int speed)
{
    static const double P[6][3] = {{0, -50, 0}, {0, -50, 50}, {0, 0, 50}, {0, 0, 0}, {100, -25, 25}, {0, -50, 50}};
    tobj *o = obj_new(K_SHELL);
    o->vel = vmul(norm(vsub(target, start)), (double)speed);
    o->n = 6;
    o->pts = malloc(6 * sizeof *o->pts);
    if (!o->pts) abort();
    for (int i = 0; i < 6; i++) { o->pts[i] = V(P[i][0], P[i][1], P[i][2]); o->pts[i].w = 1; }
    o->pos = start;
    o->axis = V(1, 0, 0);
    o->colour = 0x80;
    o->owner = owner;
    bbox(o);
    return o;
}

static s32 hit(tobj *o)                      /* vfunc +0x18 */
{
    switch (o->kind) {
    case K_PLAYER: o->killed = 1; return 0;
    case K_SHELL: o->age = 100; return 0;
    case K_ENEMY: {
        s32 s = o->state != 3 ? ftol32(o->vel.z * 1000.0) : 0;
        o->state = 3; o->colour = 0x106363; o->count = 40;
        return s;
    }
    default: return 0;
    }
}

enum { U_STILL = 0, U_MOVED = 1, U_GONE = 2 };

static int shell_update(cb_tank *t, tobj *o)
{
    tv cr = cross(o->vel, o->axis);                 /* v x axis */
    double s = norm(cr).y;
    tframe f;
    frame_init(&f);
    int spun = 1;
    if (-0.2 < s) { if (s <= 0.3) spun = 0; else turn(&f, 10); }
    else turn(&f, -10);
    if (spun) {
        for (int i = 0; i < o->n; i++) o->pts[i] = rot(&f, o->pts[i]);
        o->axis = rot(&f, o->axis);
    }
    o->pos = vadd(o->pos, o->vel);
    tobj *h = first_touch(t, o);
    if (!h || h == o->owner) {
        if (++o->age < 101) return U_MOVED;
        drop(t, o);
        return U_GONE;
    }
    s32 sc = hit(h);
    if (o->owner && o->owner->kind == K_PLAYER) o->owner->score += sc;
    drop(t, o);
    return U_GONE;
}

/* --- the player (0x413AE0) ------------------------------------------------------------------------------- */

static int player_update(cb_tank *t, tobj *o)
{
    int side = 0, yaw = 0, fwd = 0;
    if (!o->strafe) {
        if (o->fwd) fwd = o->speed;
        if (o->back) fwd = -o->speed;
        if (o->right) yaw = 10;
        if (o->left) yaw = -10;
    } else {
        if (o->right) side = 40;
        if (o->left) side = -40;
    }
    if (!yaw && !side && !fwd) return U_STILL;
    tframe saved = o->f;
    tv spos = o->pos;
    if (yaw) turn(&o->f, yaw);
    o->f.o = fmove(&o->f, o->f.o, side, 0, fwd);
    o->f.rot = 1;
    tv p = o->pos;
    if (side) p = vadd(p, vmul(o->f.b, (double)side));
    if (fwd) p = vadd(p, vmul(o->f.c, (double)fwd));
    p.w = o->pos.w;
    o->pos = p;
    if (first_touch(t, o)) {
        o->f = saved; o->f.rot = 1;
        o->pos = spos;
        return U_STILL;
    }
    return U_MOVED;
}

/* --- enemies (0x418240) ----------------------------------------------------------------------------------- */

/* 0x419220: turn, move b i + u j + c k; touching -> undone, returns what it touched */
static tobj *enemy_move(cb_tank *t, tobj *o, int yaw, int i, int j, int k)
{
    tframe saved = o->f;
    tv spos = o->pos;
    if (yaw) turn(&o->f, yaw);
    o->f.o = fmove(&o->f, o->f.o, i, j, k);
    o->f.rot = 1;
    o->pos = fmove(&o->f, o->pos, i, j, k);
    tobj *h = first_touch(t, o);
    if (h) { o->f = saved; o->f.rot = 1; o->pos = spos; }
    return h;
}

static double steer(tobj *o, tv target)
{
    tv d = vsub(target, o->pos), h = rot(&o->f, o->vel);
    return norm(cross(d, h)).y;
}

static int enemy_update(cb_tank *t, tobj *o, tv target, int *spot)
{
    tobj *h = NULL;
    int vx = ftol32(o->vel.x), vy = ftol32(o->vel.y), vz = ftol32(o->vel.z);
    o->timer--;
    switch (o->state) {
    case 0: case 1: {
        int yaw = 0;
        if (o->f.rot) {
            double s = steer(o, target);
            if (o->state == 0) { if (-0.2 < s) { if (0.3 < s) yaw = -40; } else yaw = 40; }
            else { if (-0.2 < s) { if (0.2 < s) yaw = 40; } else yaw = -40; }
        }
        h = enemy_move(t, o, yaw, vx, vy, vz);
        if (o->state == 1 && --o->count < 1) o->state = 0;
        break;
    }
    case 2:
        if (!enemy_move(t, o, -20, vx, vy, vz)) { if (--o->count < 1) o->state = 0; }
        else if (enemy_move(t, o, 0, vx, vy, vz)) o->state = 4;
        break;
    case 3:
        if (--o->count < 0) {
            static const double S[5][2] = {{-3000, -3000}, {3000, -3000}, {3000, 3000}, {-3000, 3000}, {3000, 0}};
            int k = (*spot)++;
            if (k > 3) { *spot = 0; k = 4; }
            o->pos = V(S[k][0], 0, S[k][1]);
            o->colour = 0x8000;
            o->vel = V(o->vel.x * 1.2, o->vel.y * 1.2, o->vel.z * 1.2);
            o->timer = 0;
            o->state = 0;
        }
        return U_STILL;
    case 4: {
        tframe saved = o->f;
        tv spos = o->pos;
        turn(&o->f, 20);
        o->f.o = fmove(&o->f, o->f.o, -vx, -vy, -vz);
        o->f.rot = 1;
        o->pos = fmove(&o->f, o->pos, -vx, -vy, -vz);
        if (first_touch(t, o)) {
            o->f = saved; o->f.rot = 1; o->pos = spos;
            if (enemy_move(t, o, 0, -vx, -vy, -vz)) o->state = 2;
        } else if (--o->count < 1) {
            o->state = 0;
        }
        break;
    }
    default: break;
    }
    if (h) { o->state = 2; o->count = 5; return U_STILL; }
    if (o->timer < 0 && o->f.rot) {
        o->timer = 150;
        tv d = rot(&o->f, o->vel);
        push(t, shell_new(vadd(o->pos, vmul(d, 100.0)), vadd(o->pos, vmul(d, 1000.0)), o, 50));
    }
    return U_MOVED;
}

/* --- the game (0x416480, 0x4159D0, 0x414820) ------------------------------------------------------------ */

void cb_tank_tick(cb_tank *t, int bw, int bh, u32 keys, int *spot, cb_tank_post_fn post, void *ctx)
{
    if (t->over || !t->player) return;
    t->w = (double)bw; t->h = (double)bh;
    tobj *pl = t->player;
    if (t->keys_own || (keys & 15)) {
        pl->left = !!(keys & CB_TANK_LEFT); pl->right = !!(keys & CB_TANK_RIGHT);
        pl->fwd = !!(keys & CB_TANK_UP); pl->back = !!(keys & CB_TANK_DOWN);
        pl->strafe = !!(keys & CB_TANK_SHIFT);
        t->keys_own = 1;
    }
    for (int i = 0; i < t->n; i++) t->v[i]->touched = 0;
    tv cam = pl->f.o;
    for (int i = 0; i < t->n; i++) {
        tobj *o = t->v[i];
        int r = o->kind == K_PLAYER ? player_update(t, o) : o->kind == K_SHELL ? shell_update(t, o)
              : o->kind == K_ENEMY ? enemy_update(t, o, cam, spot) : U_STILL;
        if (r == U_GONE) { obj_free(o); continue; }
        if (r != U_MOVED) continue;
        if (o == pl) { for (int k = 0; k < t->n; k++) visible(t, t->v[k]); }
        else visible(t, o);
    }
    if (pl->touched) post(ctx, H_COLLIDE);
    if (pl->killed) { t->over = 1; post(ctx, H_GAMEOVER); }
}

void cb_tank_mouse(cb_tank *t, int rx, int ry)
{
    if (!t->player) return;
    if (t->mx != rx || t->my != ry) {
        t->player->right = 210 < rx; t->player->left = rx < 130;
        t->player->fwd = ry < 35; t->player->back = 85 < ry;
        t->keys_own = 0;
    }
    t->mx = rx; t->my = ry;
}

void cb_tank_key(cb_tank *t, u32 a1, const u8 *data, size_t n, cb_tank_post_fn post, void *ctx)
{
    hashes();
    if (a1 && a1 != H_KEYSPACE) return;
    if (!t->over) {
        tobj *p = t->player;
        if (!p) return;
        tv target = vadd(p->f.o, vmul(p->f.c, 1000.0)), start = vadd(p->f.o, vmul(p->f.c, 300.0));
        push(t, shell_new(start, target, p, 50));
        post(ctx, H_FIRE);
    } else if (t->player) {
        clear(t);
        load(t, data, n);
        add_player(t);
        if (t->player) for (int k = 0; k < t->n; k++) visible(t, t->v[k]);
        t->over = 0;
    }
}

/* --- drawing (0x415AA0, 0x4160D0): GDI pens on the 8-bit surface ------------------------------------------- */

typedef struct pen { u32 *out; u32 c; int l, t, r, b, ox, oy; } pen;

static u32 nearest(const u32 *pal, u32 rgb)     /* COLORREF -> the nearest palette colour */
{
    int R = rgb & 255, G = rgb >> 8 & 255, B = rgb >> 16 & 255, best = -1;
    u32 c = 0;
    for (int k = 0; k < 256; k++) {
        int r = (int)(pal[k] >> 16 & 255) - R, g = (int)(pal[k] >> 8 & 255) - G, b = (int)(pal[k] & 255) - B;
        int d = r * r + g * g + b * b;
        if (best < 0 || d < best) { best = d; c = pal[k]; }
    }
    return c;
}

static void dot_at(pen *P, s64 x, s64 y)
{
    x += P->ox; y += P->oy;
    if (x >= P->l && x < P->r && y >= P->t && y < P->b) P->out[(size_t)y * CB_SCREEN_W + (size_t)x] = P->c;
}

/* LineTo: from (x0, y0) up to, not including, (x1, y1); clipped to a box round the screen first (Liang-Barsky)
 * so that huge coordinates from near-zero depths cost nothing */
static void line(pen *P, s64 x0, s64 y0, s64 x1, s64 y1)
{
    double ax = (double)x0, ay = (double)y0, bx = (double)x1, by = (double)y1;
    double lo = 0, hi = 1, dx = bx - ax, dy = by - ay;
    double L = P->l - P->ox - 2, R = P->r - P->ox + 2, T = P->t - P->oy - 2, B = P->b - P->oy + 2;
    double pp[4] = {-dx, dx, -dy, dy}, qq[4] = {ax - L, R - ax, ay - T, B - ay};
    for (int i = 0; i < 4; i++) {
        if (pp[i] == 0) { if (qq[i] < 0) return; continue; }
        double r = qq[i] / pp[i];
        if (pp[i] < 0) { if (r > hi) return; if (r > lo) lo = r; }
        else { if (r < lo) return; if (r < hi) hi = r; }
    }
    int clipped_end = hi < 1;
    s64 sx0 = (s64)floor(ax + lo * dx + 0.5), sy0 = (s64)floor(ay + lo * dy + 0.5);
    s64 sx1 = (s64)floor(ax + hi * dx + 0.5), sy1 = (s64)floor(ay + hi * dy + 0.5);
    s64 ddx = sx1 > sx0 ? sx1 - sx0 : sx0 - sx1, ddy = -(sy1 > sy0 ? sy1 - sy0 : sy0 - sy1);
    int stx = sx0 < sx1 ? 1 : -1, sty = sy0 < sy1 ? 1 : -1;
    s64 e = ddx + ddy;
    for (;;) {
        if (sx0 == sx1 && sy0 == sy1) { if (clipped_end) dot_at(P, sx0, sy0); break; }
        dot_at(P, sx0, sy0);
        s64 e2 = 2 * e;
        if (e2 >= ddy) { e += ddy; sx0 += stx; }
        if (e2 <= ddx) { e += ddx; sy0 += sty; }
    }
}

static void polyline(pen *P, const int *xy, int n)
{
    for (int i = 1; i < n; i++) line(P, xy[2 * i - 2], xy[2 * i - 1], xy[2 * i], xy[2 * i + 1]);
}

static void circle(pen *P, int l, int t, int r, int b)     /* Arc round the whole box */
{
    double cx = (l + r - 1) * 0.5, cy = (t + b - 1) * 0.5, rx = (r - l - 1) * 0.5, ry = (b - t - 1) * 0.5;
    int steps = 96;
    s64 px = 0, py = 0;
    for (int i = 0; i <= steps; i++) {
        double a = 6.283185307179586 * i / steps;
        s64 x = (s64)floor(cx + rx * cos(a) + 0.5), y = (s64)floor(cy + ry * sin(a) + 0.5);
        if (i) line(P, px, py, x, y);
        px = x; py = y;
    }
}

static void rectangle(pen *P, u32 fill, int l, int t, int r, int b)   /* pen outline, white brush inside */
{
    u32 c = P->c;
    P->c = fill;
    for (int y = t + 1; y < b - 1; y++)
        for (int x = l + 1; x < r - 1; x++) dot_at(P, x, y);
    P->c = c;
    for (int x = l; x < r; x++) { dot_at(P, x, t); dot_at(P, x, b - 1); }
    for (int y = t; y < b; y++) { dot_at(P, l, y); dot_at(P, r - 1, y); }
}

static void wire(pen *P, const u32 *pal, const tobj *o, const tframe *cam)
{
    if (!o->onscreen) return;
    P->c = nearest(pal, o->touched ? 0xFFFFFF : o->colour);
    tv prev = project(cam, o->pos);
    for (int i = 0; i < o->n; i++) {
        tv p = o->f.rot ? rot(&o->f, o->pts[i]) : o->pts[i];
        tv cur = project(cam, vadd(p, o->pos));
        if (o->pts[i].w && 0.0 < prev.z && 0.0 < cur.z)
            line(P, ftol32(prev.x), ftol32(prev.y), ftol32(cur.x), ftol32(cur.y));
        prev = cur;
    }
}

void cb_tank_draw(const cb_tank *t, u32 *out, const u32 *pal, int x, int y, int bw, int bh)
{
    pen P = {out, 0, x < 0 ? 0 : x, y < 0 ? 0 : y, x + bw, y + bh, x, y};
    if (P.r > CB_SCREEN_W) P.r = CB_SCREEN_W;
    if (P.b > CB_SCREEN_H) P.b = CB_SCREEN_H;
    u32 green = nearest(pal, 0x8000), white = nearest(pal, 0xFFFFFF), red = nearest(pal, 0x80);
    if (t->over || !t->player) {
        /* the "cracked screen" (green): MoveTo then LineTos */
        static const int C[][9] = {
            {4, 50, 0, 100, 90, 110, 150, 90, 150}, {4, 100, 90, 260, 110, 400, 50, 380, 20},
            {2, 400, 50, 450, 10}, {2, 400, 50, 420, 75}, {3, 260, 110, 380, 200, 410, 180},
            {2, 260, 110, 110, 190}, {2, 260, 110, 150, 170}, {2, 260, 110, 200, 160}, {2, 260, 110, 300, 210}};
        P.c = green;
        for (size_t i = 0; i < sizeof C / sizeof C[0]; i++) polyline(&P, C[i] + 1, C[i][0]);
        return;
    }
    const tframe *cam = &t->player->f;
    for (int i = 0; i < t->n; i++)
        if (t->v[i] != t->player) wire(&P, pal, t->v[i], cam);
    P.c = green;
    circle(&P, 163, 53, 177, 67);
    static const int S[4][6] = {{150, 50, 150, 40, 160, 40}, {180, 40, 190, 40, 190, 50},
                                {160, 80, 150, 80, 150, 70}, {180, 80, 190, 80, 190, 70}};
    for (int i = 0; i < 4; i++) polyline(&P, S[i], 3);
    circle(&P, 0, 0, 60, 60);
    static const int R[6] = {8, 8, 30, 30, 52, 8};
    polyline(&P, R, 3);
    for (int i = 0; i < t->n; i++) {
        const tobj *o = t->v[i];
        if (o->kind != K_ENEMY && o->kind != K_SHELL) continue;
        tv d = vsub(o->pos, cam->o);
        s32 bx = (s32)((u32)ftol32(dot(cam->b, d)) * 60u) / 15000;
        s32 by = (s32)((u32)ftol32(dot(cam->c, d)) * 60u) / 15000 + 30;
        if (o->kind == K_ENEMY) { P.c = o->onscreen ? green : white; rectangle(&P, white, bx + 30, 60 - by, bx + 35, 65 - by); }
        else { P.c = red; rectangle(&P, white, bx + 30, 60 - by, bx + 32, 62 - by); }
    }
}
