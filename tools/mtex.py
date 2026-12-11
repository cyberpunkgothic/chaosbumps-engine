#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""HorrorLand maze textures (nomip.tex, mummy.tex): gb.exe's CMerlinTexture reader (0x4267E0, 0x425860).

    mtex.py list FILE.tex                 every texture: name, sizes, levels
    mtex.py png FILE.tex OUTDIR           each texture's first level as OUTDIR/NAME.png (needs Pillow)

File: 256 x RGBX palette; u16 count (ffff: u32 follows); then per texture a class tag (first: u32 + u16 len +
"CMerlinTexture"; later: u16) and the record: CString name (u8 len), u16 n + n x u16 (skipped), u16 flags
(+0x14), u16 levels; per level: s16 a (+8), s16 b (+0), s16 c (+0xC), s16 d (+4), s16 e (+0x10), u32 size, size bytes of
pixels; then u32 extra and, per row (a rows), s16 k + k x (s16 start, s16 end) spans; after the levels u16 m
+ m bytes."""
import struct, sys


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
    def cstring(self):                                  # MFC CString (0x4271B0)
        n = self.u8()
        if n == 0xFF:
            n = self.u16()
        return self.take(n).decode('latin-1')


def count(r):                                           # 0x4270C0
    n = r.u16()
    return r.u32() if n == 0xFFFF else n


def read(d):
    pal = [tuple(d[4 * i:4 * i + 3]) for i in range(256)]
    r = R(d, 1024)
    n = count(r)
    texs = []
    for i in range(n):
        at = r.p
        tag = r.u16()
        if tag == 0xFFFF:                               # new class: schema, name
            r.u16(); cls = r.take(r.u16()).decode()
        t = {'at': at, 'name': r.cstring()}
        for _ in range(r.u16()):
            r.u16()
        t['flags'] = r.u16()
        nl = r.u16()
        t['levels'] = []
        for lv in range(nl):
            L = {}
            L['a'], L['b'], L['c'], L['d'], L['e'] = r.s16(), r.s16(), r.s16(), r.s16(), r.s16()
            size = r.u32()
            L['pix'] = r.take(size) if size else b''
            extra = r.u32()
            rows = []
            for _ in range(max(L['a'], 0)):
                k = r.s16()
                rows.append([(r.s16(), r.s16()) for _ in range(max(k, 0))])
            L['extra'], L['rows'] = extra, rows
            t['levels'].append(L)
        t['tail'] = r.take(r.u16())
        texs.append(t)
    return pal, texs, r.p


def main(argv):
    if len(argv) < 3:
        sys.exit(__doc__)
    d = open(argv[2], 'rb').read()
    pal, texs, end = read(d)
    if argv[1] == 'list':
        for t in texs:
            ls = ' '.join('[a%d b%d c%d d%d e%d px%d extra%d spans%d]' % (L['a'], L['b'], L['c'], L['d'], L['e'], len(L['pix']),
                          L['extra'], sum(len(x) for x in L['rows'])) for L in t['levels'])
            print('0x%06X %-22s flags %04X tail %d %s' % (t['at'], t['name'], t['flags'], len(t['tail']), ls))
        print('%d textures, end at 0x%X of 0x%X' % (len(texs), end, len(d)))


if __name__ == '__main__':
    main(sys.argv)


def image(t, pal, level=0):
    """The level's pixels as (w, h, rgba bytes).  The a lists are **columns** (x), each listing spans (start,
    end) of rows, inclusive, whose pixels follow one another in the data; nothing else is drawn (transparent).
    The palette is R, G, B, 0."""
    L = t['levels'][level]
    n = L['a']
    size = L['c'] if L['c'] > 0 else n
    out = bytearray(4 * n * size)
    p = 0
    for x, spans in enumerate(L['rows']):
        for s, e in spans:
            for k in range(s, e + 1):
                if 0 <= k < size and p < len(L['pix']):
                    c = pal[L['pix'][p]]
                    i = 4 * (k * n + x)
                    out[i:i + 4] = bytes((c[0], c[1], c[2], 255))
                p += 1
    return n, size, bytes(out)


def save_pngs(path, outdir):
    import os
    from PIL import Image
    pal, texs, _ = read(open(path, 'rb').read())
    os.makedirs(outdir, exist_ok=True)
    for t in texs:
        w, h, px = image(t, pal)
        Image.frombytes('RGBA', (w, h), px).save(os.path.join(outdir, t['name'] + '.png'))
    print(len(texs), 'written to', outdir)


if __name__ == '__main__' and len(sys.argv) > 3 and sys.argv[1] == 'png':
    save_pngs(sys.argv[2], sys.argv[3])
