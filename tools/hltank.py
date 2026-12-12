#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
"""The hidden tank game on vv321's cash machine (type 0x0D; gb.exe 0x412790-0x419CA0, doc/tank.md), for hlvm.py.
The same sums in the same order as src/core/cb_tank.c, so that both interpreters print the same log; keep them
in step.  No drawing here (the player draws).  Our change, as in the C: tank.3d's 'S' is read as still scenery
(the original read it as a 4700-a-tick enemy and stopped loading)."""
import math

from gbhash import gbhash

H_FIRE, H_COLLIDE, H_GAMEOVER, H_KEYSPACE = (gbhash(s) for s in ('FIRE', 'COLLIDE', 'GAMEOVER', 'KEY_SPACE'))
LEFT, RIGHT, UP, DOWN, SHIFT = 1, 2, 4, 8, 16
MODEL, SHELL, ENEMY, PLAYER = 0, 1, 2, 3
STILL, MOVED, GONE = 0, 1, 2


# --- vectors: [x, y, z, w] -----------------------------------------------------------------------------------
def V(x, y, z, w=0): return [x, y, z, w]
def vadd(a, b): return V(a[0] + b[0], a[1] + b[1], a[2] + b[2])
def vsub(a, b): return V(a[0] - b[0], a[1] - b[1], a[2] - b[2])
def vmul(a, k): return V(a[0] * k, a[1] * k, a[2] * k)
def dot(a, p): return a[0] * p[0] + a[1] * p[1] + a[2] * p[2]


def cross(a, b):
    return V(a[1] * b[2] - b[1] * a[2], -(a[0] * b[2] - b[0] * a[2]), a[0] * b[1] - b[0] * a[1])


def norm(a):
    l = math.sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2])
    if l != 0.0:
        return V(a[0] / l, a[1] / l, a[2] / l, a[3])
    return list(a)


def ftol32(v):
    """__ftol (0x436790), low 32 bits, signed; out of range -> 0x8000000000000000 -> 0."""
    if not (-9.2e18 < v < 9.2e18):
        return 0
    i = int(v) & 0xFFFFFFFF
    return i - (1 << 32) if i & 0x80000000 else i


class Frame:
    __slots__ = ('o', 'u', 'b', 'c', 'cx', 'cy', 'rot')

    def __init__(self):
        self.o = V(0.0, 0.0, 0.0); self.u = V(0.0, 1.0, 0.0); self.b = V(1.0, 0.0, 0.0); self.c = V(0.0, 0.0, 1.0)
        self.cx, self.cy, self.rot = 170, 60, 0

    def copy(self):
        f = Frame()
        f.o, f.u, f.b, f.c = list(self.o), list(self.u), list(self.b), list(self.c)
        f.cx, f.cy, f.rot = self.cx, self.cy, self.rot
        return f


def rot(f, p):
    return V(-dot(f.b, p), dot(f.u, p), dot(f.c, p), p[3])


def fmove(f, base, i, j, k):
    r = list(base)
    if i: r = vadd(r, vmul(f.b, float(i)))
    if j: r = vadd(r, vmul(f.u, float(j)))
    if k: r = vadd(r, vmul(f.c, float(k)))
    r[3] = base[3]
    return r


def turn(f, n):
    k = float(-n if n < 0 else n)
    d = vsub(f.c, f.b)
    b = vmul(f.b, k)
    f.b = norm(vsub(b, d) if n > 0 else vadd(b, d))
    b, u = f.b, f.u
    f.c = V(b[1] * u[2] - u[1] * b[2], -(b[0] * u[2] - b[2] * u[0]), u[1] * b[0] - b[1] * u[0])
    f.rot = 1


def face(f, d):
    if d[0] != 0.0 or d[2] != 0.0:
        f.c = norm(V(d[0], f.c[1], d[2]))
        c, u = f.c, f.u
        f.b = V(u[1] * c[2] - c[1] * u[2], -(c[2] * u[0] - c[0] * u[2]), c[1] * u[0] - u[1] * c[0])
    if d[1] != 0.0 or d[2] != 0.0:
        f.c = norm(V(f.c[0], d[1], d[2]))
        c, b = f.c, f.b
        f.u = V(c[1] * b[2] - b[1] * c[2], -(c[0] * b[2] - c[2] * b[0]), b[1] * c[0] - c[1] * b[0])
    f.rot = 1


def project(cam, p):
    d = vsub(p, cam.o)
    z = dot(cam.c, d)
    if z == 0.0:
        z = 1.0
    y = dot(cam.u, d) * 300.0 / z + float(cam.cy)
    x = dot(cam.b, d) * 200.0 / z + float(cam.cx)
    return V(x, y, z)


# --- objects ---------------------------------------------------------------------------------------------------
class Obj:
    def __init__(self, kind):
        self.kind = kind
        self.pts = []
        self.pos = V(0.0, 0.0, 0.0, 1); self.ctr = V(0.0, 0.0, 0.0, 1)
        self.hx = self.hy = self.hz = 0.0
        self.touched = 0
        self.f = Frame()
        self.colour = 0; self.onscreen = 0
        self.killed = self.left = self.right = self.fwd = self.back = self.strafe = self.speed = self.score = 0
        self.vel = V(0.0, 0.0, 0.0); self.axis = V(0.0, 0.0, 0.0)
        self.age = 0; self.owner = None
        self.state = self.count = self.espeed = self.timer = 0

    def clone(self):
        o = Obj(self.kind)
        o.pts = [list(p) for p in self.pts]
        o.pos, o.ctr = list(self.pos), list(self.ctr)
        o.hx, o.hy, o.hz = self.hx, self.hy, self.hz
        o.colour, o.onscreen = self.colour, self.onscreen
        if self.kind == ENEMY:
            o.vel, o.state, o.espeed = list(self.vel), self.state, self.espeed
        return o


def bbox(o):
    ax = ay = az = ix = iy = iz = 0.0
    for p in o.pts:
        if ax < p[0]: ax = p[0]
        if ay < p[1]: ay = p[1]
        if az < p[2]: az = p[2]
        if p[0] < ix: ix = p[0]
        if p[1] < iy: iy = p[1]
        if p[2] < iz: iz = p[2]
    s = vadd(V(ax, ay, az), V(ix, iy, iz))
    o.ctr = V(s[0] * 0.5, s[1] * 0.5, s[2] * 0.5, 0)
    o.hx = (ax - ix) * 0.5; o.hy = (ay - iy) * 0.5; o.hz = (az - iz) * 0.5


def world_ctr(o):
    return vadd(o.pos, rot(o.f, o.ctr) if o.f.rot else o.ctr)


def touch(a, b):
    if a is b:
        return False
    p, q = world_ctr(a), world_ctr(b)
    if not (q[0] - b.hx < a.hx + p[0] and p[0] - a.hx < b.hx + q[0]): return False
    if not (q[1] - b.hy < a.hy + p[1] and p[1] - a.hy < b.hy + q[1]): return False
    if not (q[2] - b.hz < a.hz + p[2] and p[2] - a.hz < b.hz + q[2]): return False
    a.touched = 1; b.touched = 1
    return True


# --- tank.3d ---------------------------------------------------------------------------------------------------
class Reader:
    def __init__(self, data):
        self.p, self.i = data, 0
        self.eof = data is None

    def byte(self):
        if self.p is None or self.i >= len(self.p):
            return None
        c = self.p[self.i]; self.i += 1
        return c

    def char(self):                     # 0x417090
        if self.p is None:
            return 0
        c, ok = 0, False
        while True:
            b = self.byte()
            ok = b is not None
            if not ok:
                break
            c = b
            if c not in (0x20, 0x0D, 0x0A):
                break
        if not ok:
            self.eof = True
        return c

    def int(self):                      # 0x417100
        if self.p is None:
            return 0
        c = self.char()
        neg = c == 0x2D
        v, ok = 0, True
        if neg:
            c = 0x30
        while ok and 0x2F < c < 0x3A:
            v = (c - 0x30) + v * 10
            b = self.byte()
            ok = b is not None
            if ok:
                c = b
        if neg:
            v = -v
        if not ok:
            self.eof = True
        return v

    def vec(self):
        x, y, z = self.int(), self.int(), self.int()
        c = self.char()
        return V(float(x), float(y), float(z), 0 if c in (0x66, 0x46) else 1)


def read_model(r, kind):
    o = Obj(kind)
    o.pos = r.vec()
    n = max(r.int(), 0)
    if n:
        o.pts = [r.vec() for _ in range(n)]
        cr, cg, cb = r.int() & 255, r.int() & 255, r.int() & 255
        o.colour = cb << 16 | cg << 8 | cr
        bbox(o)
    return o


def bake(o, d):
    f = Frame()
    face(f, d)
    o.pts = [rot(f, p) for p in o.pts]
    bbox(o)


def read_enemy(r):
    o = read_model(r, ENEMY)
    bake(o, norm(r.vec()))
    o.espeed = r.int()
    o.vel = V(0.0, 0.0, float(o.espeed))
    o.state = 0
    return o


def shell_new(start, target, owner, speed):
    o = Obj(SHELL)
    o.vel = vmul(norm(vsub(target, start)), float(speed))
    o.pts = [V(0.0, -50.0, 0.0, 1), V(0.0, -50.0, 50.0, 1), V(0.0, 0.0, 50.0, 1), V(0.0, 0.0, 0.0, 1),
             V(100.0, -25.0, 25.0, 1), V(0.0, -50.0, 50.0, 1)]
    o.pos = list(start)
    o.axis = V(1.0, 0.0, 0.0)
    o.colour = 0x80
    o.owner = owner
    bbox(o)
    return o


def hit(o):
    if o.kind == PLAYER:
        o.killed = 1; return 0
    if o.kind == SHELL:
        o.age = 100; return 0
    if o.kind == ENEMY:
        s = ftol32(o.vel[2] * 1000.0) if o.state != 3 else 0
        o.state = 3; o.colour = 0x106363; o.count = 40
        return s
    return 0


class Tank:
    def __init__(self, data):
        self.v = []; self.player = None; self.over = 0
        self.w = self.h = 0.0; self.keys_own = 0; self.mx = self.my = 0
        self.load(data)
        self.add_player()

    def load(self, data):
        r = Reader(data)
        while not r.eof:
            c = r.char()
            if not c:
                break
            o = None
            if c == 0x4E:                                   # 'N'
                k = r.char()
                if not k:
                    break
                o = read_enemy(r) if k == 0x54 else read_model(r, MODEL)     # 'S' as scenery: our fix
            elif c == 0x43:                                 # 'C'
                k = r.int()
                if 0 <= k < len(self.v):
                    o = self.v[k].clone()
                    o.pos = r.vec()
                    bake(o, r.vec())
            else:
                break
            if o and o.pts:
                self.v.append(o)

    def add_player(self):
        if len(self.v) < 2:
            return
        s = self.v[1]
        p = Obj(PLAYER)
        p.pts = [list(q) for q in s.pts]
        p.pos, p.ctr = list(s.pos), list(s.ctr)
        p.hx, p.hy, p.hz = s.hx, s.hy, s.hz
        p.colour, p.onscreen = s.colour, s.onscreen
        p.f.o = fmove(p.f, p.f.o, 0, -40, 0)
        p.f.rot = 1
        p.pos = vadd(p.f.o, V(50.0, 40.0, -150.0))
        p.speed = 10
        bbox(p)
        self.player = p
        self.v.append(p)

    def first_touch(self, a):
        for o in self.v:
            if touch(a, o):
                return o
        return None

    def inside(self, s):
        return 0.0 < s[0] < self.w and 0.0 < s[1] < self.h and 0.0 < s[2]

    def visible(self, o):
        cam = self.player.f
        c, hv = world_ctr(o), V(o.hx, o.hy, o.hz)
        o.onscreen = 1 if self.inside(project(cam, vadd(c, hv))) or self.inside(project(cam, vsub(c, hv))) else 0

    def drop(self, o):
        for i, x in enumerate(self.v):
            if x is o:
                del self.v[i]
                return

    # --- updates ---
    def shell_update(self, o):
        s = norm(cross(o.vel, o.axis))[1]
        f = Frame()
        spun = True
        if -0.2 < s:
            if s <= 0.3:
                spun = False
            else:
                turn(f, 10)
        else:
            turn(f, -10)
        if spun:
            o.pts = [rot(f, p) for p in o.pts]
            o.axis = rot(f, o.axis)
        o.pos = vadd(o.pos, o.vel)
        h = self.first_touch(o)
        if h is None or h is o.owner:
            o.age += 1
            if o.age < 101:
                return MOVED
            self.drop(o)
            return GONE
        sc = hit(h)
        if o.owner is not None and o.owner.kind == PLAYER:
            o.owner.score += sc
        self.drop(o)
        return GONE

    def player_update(self, o):
        side = yaw = fwd = 0
        if not o.strafe:
            if o.fwd: fwd = o.speed
            if o.back: fwd = -o.speed
            if o.right: yaw = 10
            if o.left: yaw = -10
        else:
            if o.right: side = 40
            if o.left: side = -40
        if not yaw and not side and not fwd:
            return STILL
        saved, spos = o.f.copy(), list(o.pos)
        if yaw:
            turn(o.f, yaw)
        o.f.o = fmove(o.f, o.f.o, side, 0, fwd)
        o.f.rot = 1
        p = list(o.pos)
        if side: p = vadd(p, vmul(o.f.b, float(side)))
        if fwd: p = vadd(p, vmul(o.f.c, float(fwd)))
        p[3] = o.pos[3]
        o.pos = p
        if self.first_touch(o):
            o.f = saved; o.f.rot = 1; o.pos = spos
            return STILL
        return MOVED

    def enemy_move(self, o, yaw, i, j, k):
        saved, spos = o.f.copy(), list(o.pos)
        if yaw:
            turn(o.f, yaw)
        o.f.o = fmove(o.f, o.f.o, i, j, k)
        o.f.rot = 1
        o.pos = fmove(o.f, o.pos, i, j, k)
        h = self.first_touch(o)
        if h is not None:
            o.f = saved; o.f.rot = 1; o.pos = spos
        return h

    SPOTS = ((-3000.0, -3000.0), (3000.0, -3000.0), (3000.0, 3000.0), (-3000.0, 3000.0), (3000.0, 0.0))

    def enemy_update(self, o, target, vm):
        h = None
        vx, vy, vz = ftol32(o.vel[0]), ftol32(o.vel[1]), ftol32(o.vel[2])
        o.timer -= 1
        if o.state in (0, 1):
            yaw = 0
            if o.f.rot:
                s = norm(cross(vsub(target, o.pos), rot(o.f, o.vel)))[1]
                if o.state == 0:
                    if -0.2 < s:
                        if 0.3 < s: yaw = -40
                    else:
                        yaw = 40
                else:
                    if -0.2 < s:
                        if 0.2 < s: yaw = 40
                    else:
                        yaw = -40
            h = self.enemy_move(o, yaw, vx, vy, vz)
            if o.state == 1:
                o.count -= 1
                if o.count < 1: o.state = 0
        elif o.state == 2:
            if self.enemy_move(o, -20, vx, vy, vz) is None:
                o.count -= 1
                if o.count < 1: o.state = 0
            elif self.enemy_move(o, 0, vx, vy, vz) is not None:
                o.state = 4
        elif o.state == 3:
            o.count -= 1
            if o.count < 0:
                k = vm.tank_spot; vm.tank_spot += 1
                if k > 3:
                    vm.tank_spot = 0; k = 4
                o.pos = V(self.SPOTS[k][0], 0.0, self.SPOTS[k][1])
                o.colour = 0x8000
                o.vel = V(o.vel[0] * 1.2, o.vel[1] * 1.2, o.vel[2] * 1.2)
                o.timer = 0; o.state = 0
            return STILL
        elif o.state == 4:
            saved, spos = o.f.copy(), list(o.pos)
            turn(o.f, 20)
            o.f.o = fmove(o.f, o.f.o, -vx, -vy, -vz)
            o.f.rot = 1
            o.pos = fmove(o.f, o.pos, -vx, -vy, -vz)
            if self.first_touch(o) is not None:
                o.f = saved; o.f.rot = 1; o.pos = spos
                if self.enemy_move(o, 0, -vx, -vy, -vz) is not None:
                    o.state = 2
            else:
                o.count -= 1
                if o.count < 1: o.state = 0
        if h is not None:
            o.state = 2; o.count = 5
            return STILL
        if o.timer < 0 and o.f.rot:
            o.timer = 150
            d = rot(o.f, o.vel)
            self.v.append(shell_new(vadd(o.pos, vmul(d, 100.0)), vadd(o.pos, vmul(d, 1000.0)), o, 50))
        return MOVED

    # --- the game ---
    def tick(self, bw, bh, keys, vm, post):
        if self.over or self.player is None:
            return
        self.w, self.h = float(bw), float(bh)
        pl = self.player
        if self.keys_own or keys & 15:
            pl.left, pl.right = int(bool(keys & LEFT)), int(bool(keys & RIGHT))
            pl.fwd, pl.back = int(bool(keys & UP)), int(bool(keys & DOWN))
            pl.strafe = int(bool(keys & SHIFT))
            self.keys_own = 1
        for o in self.v:
            o.touched = 0
        cam = list(pl.f.o)
        i = 0
        while i < len(self.v):
            o = self.v[i]
            r = (self.player_update(o) if o.kind == PLAYER else self.shell_update(o) if o.kind == SHELL
                 else self.enemy_update(o, cam, vm) if o.kind == ENEMY else STILL)
            i += 1
            if r != MOVED:
                continue
            if o is pl:
                for x in self.v:
                    self.visible(x)
            else:
                self.visible(o)
        if pl.touched:
            post(H_COLLIDE)
        if pl.killed:
            self.over = 1
            post(H_GAMEOVER)

    def mouse(self, rx, ry):
        if self.player is None:
            return
        if self.mx != rx or self.my != ry:
            p = self.player
            p.right, p.left = int(210 < rx), int(rx < 130)
            p.fwd, p.back = int(ry < 35), int(85 < ry)
            self.keys_own = 0
        self.mx, self.my = rx, ry

    def key(self, a1, data, post):
        if a1 and a1 != H_KEYSPACE:
            return
        if not self.over:
            p = self.player
            if p is None:
                return
            target, start = vadd(p.f.o, vmul(p.f.c, 1000.0)), vadd(p.f.o, vmul(p.f.c, 300.0))
            self.v.append(shell_new(start, target, p, 50))
            post(H_FIRE)
        elif self.player is not None:
            self.v = []; self.player = None
            self.load(data)
            self.add_player()
            if self.player is not None:
                for x in self.v:
                    self.visible(x)
            self.over = 0
