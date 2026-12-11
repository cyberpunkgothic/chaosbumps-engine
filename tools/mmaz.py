#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""HorrorLand 3D maze files (maze1-10.maz): gb.exe's reader (world 0x424240 and the list readers 0x423B80,
0x423D30, 0x423EE0, 0x424090).  Details in doc/maze.md.

    mmaz.py list FILE.maz            header, then every object of the four lists
    mmaz.py check MAZEDIR            parse every *.maz; report how far each got
    mmaz.py map FILE.maz OUT.png     a top view: static walls, dynamic objects (green rings), locations (needs Pillow)

Layout: "DMAZ", u32 version (1 here: no class tags in the lists), u16 x 4 (world +0x10, +0xC, +0x14, +0x18:
the bounds), then four lists, each a count (u16; ffff = u32) of records (with version 0 each would start
with an MFC class tag):
  Static (0x427A40):  line, 6 x CString (texture names, in pairs), u16 x 4, u8, u8, u8, u16 k [k >= 5: u8,
                      u16, u16, k -= 5], k bytes
  Dynamic (0x424960): line, CString texture, u16 x 5, u8, u32 (version 1; else u16 m + m bytes)
  Location (0x427640): name, u16 x 4, u16 m + m bytes
  BSP (0x42D680):     line, u16 x 4, u16, double, double, u16 m + m bytes
where name (0x42D500) = CString + u16 n + n x u16, and line (0x42CED0) = name, u16 x1, y1, x2, y2, u16 m + m
bytes.  A CString is a u8 length (ff: u16 follows) and the bytes.  256 units = one grid square."""
import struct, sys, os, glob


class R:
    def __init__(self, d, p=0):
        self.d, self.p = d, p
    def take(self, n):
        b = self.d[self.p:self.p + n]
        if len(b) < n:
            raise EOFError('short read at 0x%X' % self.p)
        self.p += n
        return b
    def u8(self): return self.take(1)[0]
    def u16(self): return struct.unpack('<H', self.take(2))[0]
    def s16(self): return struct.unpack('<h', self.take(2))[0]
    def u32(self): return struct.unpack('<I', self.take(4))[0]
    def f64(self): return struct.unpack('<d', self.take(8))[0]
    def cstring(self):
        n = self.u8()
        if n == 0xFF:
            n = self.u16()
        return self.take(n).decode('latin-1')
    def skip16(self):                       # u16 m + m bytes (signed count)
        m = self.s16()
        if m > 0:
            self.take(m)


def name(r):
    s = r.cstring()
    extra = [r.u16() for _ in range(max(r.s16(), 0))]
    return s, extra


def line(r):
    s, extra = name(r)
    o = {'name': s, 'x1': r.u16(), 'y1': r.u16(), 'x2': r.u16(), 'y2': r.u16()}
    if extra:
        o['nameextra'] = extra
    r.skip16()
    return o


def static(r):
    o = line(r)
    o['tex'] = [r.cstring() for _ in range(6)]
    o['v'] = [r.u16() for _ in range(4)]
    o['b'] = [r.u8(), r.u8(), r.u8()]
    k = r.s16()
    if k >= 5:
        o['more'] = (r.u8(), r.u16(), r.u16())
        k -= 5
    if k > 0:
        r.take(k)
    return o


def dynamic(r, ver):
    o = line(r)
    o['tex'] = r.cstring()
    o['v'] = [r.u16() for _ in range(5)]
    o['b'] = r.u8()
    if ver:
        o['u32'] = r.u32()
    else:
        r.skip16()
    return o


def location(r):
    s, extra = name(r)
    o = {'name': s, 'x': r.u16(), 'y': r.u16(), 'v': [r.u16(), r.u16()]}
    r.skip16()
    return o


def bsp(r):
    o = line(r)
    o['v'] = [r.u16() for _ in range(4)]
    o['v58'] = r.u16()
    o['d'] = [r.f64(), r.f64()]
    r.skip16()
    return o


def count(r):
    n = r.u16()
    return r.u32() if n == 0xFFFF else n


def read(d):
    r = R(d)
    if r.take(4) != b'DMAZ':
        raise ValueError('not a DMAZ file')
    m = {'version': r.u32()}
    m['bounds'] = [r.u16() for _ in range(4)]
    if not m['version']:
        raise ValueError('version 0 (class tags) not handled')
    m['static'] = [static(r) for _ in range(count(r))]
    m['dynamic'] = [dynamic(r, m['version']) for _ in range(count(r))]
    m['location'] = [location(r) for _ in range(count(r))]
    m['bsp'] = [bsp(r) for _ in range(count(r))]
    m['end'] = r.p
    return m


def main(argv):
    if len(argv) < 3:
        sys.exit(__doc__)
    if argv[1] == 'check':
        for f in sorted(glob.glob(os.path.join(argv[2], '*.maz')), key=lambda f: int(''.join(c for c in os.path.basename(f) if c.isdigit()) or 0)):
            d = open(f, 'rb').read()
            try:
                m = read(d)
                print('%-11s %6d bytes: static %4d dynamic %3d location %3d bsp %4d, end 0x%X %s' % (
                    os.path.basename(f), len(d), len(m['static']), len(m['dynamic']), len(m['location']),
                    len(m['bsp']), m['end'], 'OK' if m['end'] == len(d) else '(%d left)' % (len(d) - m['end'])))
            except Exception as e:
                print('%-11s FAILED: %s' % (os.path.basename(f), e))
        return
    m = read(open(argv[2], 'rb').read())
    if argv[1] == 'list':
        print('version', m['version'], 'bounds', m['bounds'])
        for k in ('static', 'dynamic', 'location', 'bsp'):
            print('--', k, len(m[k]))
            for o in m[k]:
                print('  ', o)
    elif argv[1] == 'map':
        from PIL import Image, ImageDraw
        # dynamics are points (their lines are all zero), so the bounds come from the walls and locations
        allx = [o[k] for o in m['static'] for k in ('x1', 'x2')] + [o['x'] for o in m['location']]
        ally = [o[k] for o in m['static'] for k in ('y1', 'y2')] + [o['y'] for o in m['location']]
        x0, y0, x1, y1 = min(allx) - 256, min(ally) - 256, max(allx) + 256, max(ally) + 256
        s = 32 / 256
        W, H = int((x1 - x0) * s) + 1, int((y1 - y0) * s) + 1
        im = Image.new('RGB', (W, H), (20, 20, 24))
        dr = ImageDraw.Draw(im)
        P = lambda x, y: ((x - x0) * s, (y - y0) * s)
        for gx in range(x0 - x0 % 256, x1, 256):
            dr.line([P(gx, y0), P(gx, y1)], fill=(40, 40, 48))
        for gy in range(y0 - y0 % 256, y1, 256):
            dr.line([P(x0, gy), P(x1, gy)], fill=(40, 40, 48))
        for o in m['static']:
            dr.line([P(o['x1'], o['y1']), P(o['x2'], o['y2'])], fill=(200, 200, 200), width=2)
        for o in m['dynamic']:      # a point at v[3], v[4] with radius v[2] (+0x4E, +0x50, +0x4C); green
            dx, dy, rad = o['v'][3], o['v'][4], o['v'][2]
            if not (x0 <= dx <= x1 and y0 <= dy <= y1):
                print('dynamic %r at %d,%d: off the map, not drawn' % (o['name'], dx, dy))
                continue
            (ax, ay), (bx, by) = P(dx - rad, dy - rad), P(dx + rad, dy + rad)
            dr.ellipse([ax, ay, bx, by], outline=(60, 220, 90), width=2)
            x, y = P(dx, dy)
            dr.text((x + 5, y + 2), o['name'].split('_')[-1] or '?', fill=(60, 220, 90))
        for o in m['location']:
            x, y = P(o['x'], o['y'])
            c = (80, 160, 255) if o['name'].startswith('PLAYER') else (255, 215, 0) if o['name'].startswith('TOKEN') else (255, 60, 60)
            dr.ellipse([x - 4, y - 4, x + 4, y + 4], fill=c)
            if not o['name'].startswith('TOKEN'):
                dr.text((x + 5, y - 6), o['name'], fill=c)
        im.save(argv[3])
        print('map', W, 'x', H, '->', argv[3])


if __name__ == '__main__':
    main(sys.argv)
