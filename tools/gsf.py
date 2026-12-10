#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""HorrorLand .gsf scene files: section walker and script disassembler.

    gsf.py sections FILE.gsf ...    list the sections
    gsf.py dis FILE.gsf             disassemble the script section(s)
    gsf.py check FILE.gsf ...       parse every script; report problems only

Script bytecode (gb.exe: statement decoder 0x409EE0, expression evaluator 0x401000, signature table built
at 0x409820):
  statement  = u32 op [ if op & 0x80000000: condition expression ] args...
  args       = per SIG[op]: 1/2 = expression, 3 = raw u32; -1 = u32 count, then count-1 expressions
  expression = RPN bytes ending with 08:
               00 u32 variable | 01 u32 constant | 22 "string\\0" | ops + - * d(div) = /(!=) < > G(>=) L(<=)
               & | ! U(neg) [ (array) _ (name join)
"""
import struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

SIG = {0x00: '', 0x01: '', 0x02: '22', 0x03: '22', 0x04: '', 0x05: '2', 0x06: '2', 0x07: '22', 0x08: '2',
       0x09: '2', 0x0a: '2', 0x0b: '2', 0x0c: '211', 0x0d: '12', 0x0e: '2', 0x0f: '222', 0x10: '22', 0x11: '2',
       0x12: '22', 0x13: '2', 0x14: '2', 0x15: '222', 0x16: '2', 0x17: '', 0x18: '2', 0x19: '2', 0x1a: '',
       0x1b: '2', 0x1c: '22', 0x1d: '22', 0x1e: None, 0x1f: '', 0x20: '2', 0x21: '2222', 0x22: '2', 0x23: '22',
       0x24: '122', 0x25: None, 0x26: '3', 0x27: None, 0x28: '22', 0x29: '22', 0x2a: '22222', 0x2b: '21111',
       0x2c: '22'}
# working names from the executor (gb.exe 0x40FE..0x4107A5, case = op - 1); "obj" = scene object named by arg 0
MNEM = {0x01: 'obj_v34', 0x02: 'obj_v34', 0x03: 'obj_set24', 0x04: 'nop04', 0x05: 'hide', 0x06: 'show',
        0x07: 'obj_v38', 0x08: 'obj_v44', 0x09: 'list_405350', 0x0a: 'list_4053b0', 0x0b: 'event',
        0x0c: 'getpos', 0x0d: 'set', 0x0e: 'list_4049b0', 0x0f: 'moveto', 0x10: 'video_41dff0', 0x11: 'sleep',
        0x12: 'obj_v4c', 0x13: 'op13_411b50', 0x14: 'list_404cc0', 0x15: 'obj4_4095c0', 0x16: 'gosub',
        0x17: 'end', 0x18: 'grab', 0x19: 'release', 0x1a: 'nop1a', 0x1b: 'post', 0x1c: 'swappos',
        0x1d: 'invsel', 0x1e: 'scene', 0x1f: 'stop', 0x20: 'remove', 0x21: 'op21_411c50', 0x22: 'set58',
        0x23: 'flag2000', 0x24: 'random', 0x25: 'nop25', 0x26: 'jump', 0x27: 'sprintf', 0x28: 'setflags',
        0x29: 'clrflags', 0x2a: 'setrect', 0x2b: 'getrect', 0x2c: 'play'}
BINOPS = {0x26: '&&', 0x2a: '*', 0x2b: '+', 0x2d: '-', 0x2f: '!=', 0x3c: '<', 0x3d: '==', 0x3e: '>',
          0x47: '>=', 0x4c: '<=', 0x5b: '[]', 0x5f: '_', 0x64: '/', 0x7c: '||'}
UNOPS = {0x21: '!', 0x55: 'neg'}

NAMES = {}


def name(h):
    return NAMES.get(h, '#%08X' % h)


class Bad(Exception):
    pass


def expr(d, p, end):
    """Parse one RPN expression at p; return (text, new p)."""
    st = []
    while True:
        if p >= end:
            raise Bad('expression runs off the end')
        b = d[p]; p += 1
        if b == 0x08:
            break
        if b == 0x00:
            st.append('$' + name(struct.unpack_from('<I', d, p)[0])); p += 4
        elif b == 0x01:
            v = struct.unpack_from('<I', d, p)[0]; p += 4
            st.append(name(v) if v in NAMES else (str(v) if v < 0x10000 else '0x%X' % v))
        elif b == 0x22:
            e = d.index(b'\0', p); st.append('"%s"' % d[p:e].decode('latin-1')); p = e + 1
        elif b in BINOPS:
            if len(st) < 2:
                raise Bad('stack underflow at op %02X' % b)
            r = st.pop(); l = st.pop(); st.append('(%s %s %s)' % (l, BINOPS[b], r))
        elif b in UNOPS:
            if not st:
                raise Bad('stack underflow at op %02X' % b)
            st.append('%s%s' % (UNOPS[b], st.pop()))
        else:
            raise Bad('unknown expression byte %02X at 0x%X' % (b, p - 1))
    return (st[0] if len(st) == 1 else '{%s}' % ', '.join(st)), p


def statement(d, p, end):
    op = struct.unpack_from('<I', d, p)[0]; p += 4
    cond = None
    if op & 0x80000000:
        op &= 0x7FFFFFFF
        cond, p = expr(d, p, end)
    if op not in SIG:
        raise Bad('unknown statement op 0x%X' % op)
    args = []
    sig = SIG[op]
    if sig is None:
        n = struct.unpack_from('<I', d, p)[0]; p += 4
        if n > 64:
            raise Bad('variadic count %d' % n)
        for _ in range(n - 1):
            a, p = expr(d, p, end); args.append(a)
    else:
        for t in sig:
            if t == '3':
                args.append('0x%X' % struct.unpack_from('<I', d, p)[0]); p += 4
            else:
                a, p = expr(d, p, end); args.append(a)
    return op, cond, args, p


def script(d, o):
    """Script section at o: u32 0x15, u32 0x401, u32 1, u32 count, u32 0, u32 0, (count-1) x (hash, offset),
    u32 code length, code.  Offsets are relative to the code start."""
    cnt = struct.unpack_from('<I', d, o + 12)[0]
    ents = [struct.unpack_from('<II', d, o + 24 + 8 * i) for i in range(cnt - 1)]
    clen = struct.unpack_from('<I', d, o + 24 + 8 * (cnt - 1))[0]
    cstart = o + 28 + 8 * (cnt - 1)
    return ents, cstart, clen


def disasm(d, o, out=print):
    ents, cs, cl = script(d, o)
    labels = {off: name(h) for h, off in ents}
    out('; script at 0x%X: %d entry points, code 0x%X..0x%X' % (o, len(ents), cs, cs + cl))
    p = cs
    while p < cs + cl:
        if p - cs in labels:
            out('%s:' % labels[p - cs])
        q = p
        op, cond, args, p = statement(d, p, cs + cl)
        if op == 0x26:      # jump: condition is inverted, target relative to the code start
            out('  %04X  %sjump %s' % (q - cs, ('unless %s: ' % cond) if cond else '', args[0]))
        else:
            out('  %04X  %s%-9s %s' % (q - cs, ('if %s: ' % cond) if cond else '', MNEM.get(op, 'op%02X' % op),
                                       ', '.join(args)))
    if p != cs + cl:
        raise Bad('code overruns its length by %d' % (p - cs - cl))
    return cs + cl


def sections(d):
    """Walk the file as a sequence of sections: u32 type, u32 0x401, u32 1 ... (layout per type)."""
    out = []
    o = 0
    while o + 16 <= len(d):
        typ, ver, one = struct.unpack_from('<III', d, o)
        if ver != 0x401 or one != 1:
            out.append((o, None, 'unparsed rest, %d bytes' % (len(d) - o)))
            break
        if typ == 0x15:
            ents, cs, cl = script(d, o)
            out.append((o, typ, 'script, %d entries, %d code bytes' % (len(ents), cl)))
            o = cs + cl
        else:
            out.append((o, typ, 'type 0x%X (layout unknown), %d bytes left' % (typ, len(d) - o)))
            break
    return out


def lzss(src, dstlen):
    """gb.exe 0x402FE0: flag byte (LSB first); 1 = u16 w: copy (w >> 12) + 3 bytes from (w & 0xFFF) + 1 back;
    0 = literal byte."""
    out = bytearray(); i = 0; bit = 0; flags = 0
    while i < len(src) and len(out) < dstlen:
        if bit == 0:
            flags = src[i]; i += 1; bit = 1
            if i >= len(src):
                break
        if flags & bit:
            w = src[i] | src[i + 1] << 8; i += 2
            off = (w & 0xFFF) + 1
            for _ in range((w >> 12) + 3):
                out.append(out[-off] if off <= len(out) else 0)
        else:
            out.append(src[i]); i += 1
        bit = (bit << 1) & 0xFF
    return bytes(out[:dstlen]), i


def picture8(d, o):
    """Type 8 section (scene/background, load = gb.exe 0x4055A0) at o.  Returns dict with w, h, pixels,
    palette (256 RGB triples), end offset (child objects follow)."""
    typ, ver, one, n = struct.unpack_from('<4I', d, o)
    p = o + 16
    shade = d[p:p + n] if n == 26 else None
    p += n if n == 26 else n          # n != 26: skipped, default shade table built instead
    w, h = struct.unpack_from('<II', d, p); p += 8
    bits, f58, f54 = struct.unpack_from('<3I', d, p); p += 12
    f34 = 0
    if ver >= 0x3F2:
        f34 = struct.unpack_from('<I', d, p)[0]; p += 4
    csize = w * h
    if ver >= 0x401:
        csize = struct.unpack_from('<I', d, p)[0]; p += 4
    data = d[p:p + csize]; p += csize
    if csize == 0:
        pix = b''               # no stored picture (maze/video-backed scenes draw it some other way)
    elif csize != w * h:
        pix, used = lzss(data, w * h)
        if used != csize or len(pix) != w * h:
            raise Bad('picture: lzss used %d of %d bytes, made %d of %d pixels' % (used, csize, len(pix), w * h))
    else:
        pix = data
    if f54:
        # panorama (scrolling scene): stored as vertical strips 8 pixels wide, each strip top to bottom
        if w % 8:
            raise Bad('panorama width %d not a multiple of 8' % w)
        out = bytearray(w * h); i = 0
        for xb in range(0, w, 8):
            for y in range(h):
                out[y * w + xb:y * w + xb + 8] = pix[i:i + 8]; i += 8
        pix = bytes(out)
    pal = d[p:p + 0x404]; p += 0x404
    if pal[:4] != bytes((0, 3, 0, 1)):
        raise Bad('picture: palette header %s' % pal[:4].hex())
    rgb = bytes(b for k in range(256) for b in pal[4 + 4 * k:7 + 4 * k])
    return dict(w=w, h=h, ver=ver, bits=bits, f58=f58, f54=f54, f34=f34, shade=shade, pixels=pix, palette=rgb,
                end=p)


class R:
    """Little-endian reader over the file bytes."""
    def __init__(self, d, p):
        self.d, self.p = d, p

    def u8(self):
        self.p += 1
        return self.d[self.p - 1]

    def u16(self):
        self.p += 2
        return struct.unpack_from('<H', self.d, self.p - 2)[0]

    def u32(self):
        self.p += 4
        return struct.unpack_from('<I', self.d, self.p - 4)[0]

    def raw(self, n):
        if n < 0 or self.p + n > len(self.d):
            raise Bad('read of %d bytes at 0x%X runs past the end' % (n, self.p))
        self.p += n
        return self.d[self.p - n:self.p]


def sprite(data, w, h):
    """Sprite pixels (flag 0x10 clear): per row, (u8 skip, u8 count, count pixels) pairs until the row is exactly
    full; skips over 255 chain as ff 00.  Returns (pixels, mask) as w*h byte strings; mask 1 = opaque."""
    pix = bytearray(w * h); mask = bytearray(w * h); p = 0
    for y in range(h):
        x = 0
        while x < w:
            if p + 2 > len(data):
                raise Bad('sprite data ends in row %d' % y)
            skip, n = data[p], data[p + 1]; p += 2
            x += skip
            if x + n > w:
                raise Bad('sprite row %d runs past width %d' % (y, w))
            pix[y * w + x:y * w + x + n] = data[p:p + n]; mask[y * w + x:y * w + x + n] = b'\1' * n
            p += n; x += n
        if x != w:
            raise Bad('sprite row %d is %d wide, not %d' % (y, x, w))
    while p + 2 <= len(data) and data[p + 1] == 0:      # a few sprites end with a spare (skip, 0) pair
        p += 2
    if p != len(data):
        raise Bad('sprite: %d of %d bytes used' % (p, len(data)))
    return bytes(pix), bytes(mask)


def shadow_sprite(data, w, h):
    """Sprite pixels with flag 0x10 (gb.exe 0x420BD0 remaps them): codes < 5 are two bytes (00 n = skip n,
    01 n = n shadow pixels); codes >= 5 are (code, count, count pixels).  Rows run until full.
    Returns (pixels, mask); mask 1 = opaque, 2 = shadow (darken what is underneath)."""
    pix = bytearray(w * h); mask = bytearray(w * h); p = 0
    for y in range(h):
        x = 0
        while x < w:
            if p + 2 > len(data):
                raise Bad('shadow sprite data ends in row %d' % y)
            c, n = data[p], data[p + 1]; p += 2
            if x + n > w:
                raise Bad('shadow sprite row %d runs past width %d' % (y, w))
            if c == 1:
                mask[y * w + x:y * w + x + n] = b'\2' * n
            elif c >= 5:
                pix[y * w + x:y * w + x + n] = data[p:p + n]; mask[y * w + x:y * w + x + n] = b'\1' * n; p += n
            elif c != 0:
                raise Bad('shadow sprite code %d' % c)
            x += n
    if p != len(data):
        raise Bad('shadow sprite: %d of %d bytes used' % (p, len(data)))
    return bytes(pix), bytes(mask)


def decode_sprite(data, w, h, flags):
    return (shadow_sprite if flags & 0x10 else sprite)(data, w, h)


def _base(r, o):
    """Common display-object part (gb.exe 0x41A4B0; types 0x0D/0x0E are just this)."""
    o['f24'] = r.u32(); o['f0c'] = r.u32(); o['f10'] = r.u32()
    o['rect'] = struct.unpack('<4h', r.raw(8))          # left, top, right, bottom
    o['flags'] = r.u16()
    o['extra'] = r.raw(r.u32())


def _packed(r, ver, raw):
    """u32 packed size (version >= 0x401, else = raw) + data; LZSS when packed size != raw size."""
    csize = r.u32() if ver >= 0x401 else raw
    data = r.raw(csize)
    if csize != raw:
        data, used = lzss(data, raw)
        if used != csize or len(data) != raw:
            raise Bad('lzss used %d of %d bytes, made %d of %d' % (used, csize, len(data), raw))
    return data


def _image(r, o, ver):
    """Type 1 (gb.exe 0x401A00): base + one picture."""
    _base(r, o)
    o['f48'] = r.u32()
    if not o['flags'] & 4:
        raw = r.u32(); o['f34'] = r.u32()
        o['data'] = _packed(r, ver, raw)


def _frames(r, o, ver):
    """Type 5 (gb.exe 0x41A930): type 1 + frame list (rect + picture each)."""
    _image(r, o, ver)
    n = r.u32()
    o['frames'] = []
    if not o['flags'] & 4:
        for _ in range(n):
            rect = struct.unpack('<4h', r.raw(8)); raw = r.u32()
            o['frames'].append((rect, _packed(r, ver, raw)))


def _wave(r, o, ver):
    o['wfx'] = struct.unpack('<HHIIHH', r.raw(16))     # tag, channels, rate, bytes/s, align, bits


def read_object(d, p, ver_only=False):
    """Generic object reader (gb.exe 0x40B980): u32 type (0 or -1 = end of list), u32 version (0x401), u32 1,
    then the class's load.  Returns (object dict or None at end of list, new offset)."""
    r = R(d, p)
    typ = r.u32()
    if typ in (0, 0xFFFFFFFF):
        return None, r.p
    ver = r.u32()
    if ver != 0x401:
        raise Bad('object type 0x%X at 0x%X has version 0x%X' % (typ, p, ver))
    o = {'type': typ, 'at': p, 'one': r.u32()}
    if typ == 0x15:
        ents, cs, cl = script(d, p)
        o['entries'] = ents; o['code'] = (cs, cl); r.p = cs + cl
        o['source'] = r.raw(r.u32())        # skipped by gb.exe 0x409E20; spray.gsf keeps its script source here
    elif typ == 8:
        pic = picture8(d, p); o.update(pic); r.p = pic['end']
        o['children'] = []
        while True:
            c, r.p = read_object(d, r.p)
            if c is None:
                break
            o['children'].append(c)
    elif typ in (0x0D, 0x0E):
        _base(r, o)
    elif typ == 1:
        _image(r, o, ver)
    elif typ in (3, 5):
        _frames(r, o, ver)
    elif typ == 2:                              # gb.exe 0x41AD90: animated sprite with a path?
        _frames(r, o, ver)
        o['f68'] = r.u32(); o['f70'] = r.u32(); o['f50'] = r.u32()
        na = r.u32(); nb = r.u32(); skip = r.u32()
        o['a'] = [struct.unpack('<7H', r.raw(14)) for _ in range(na)]
        o['b'] = [struct.unpack('<3H', r.raw(6)) for _ in range(nb)]
        o['extra2'] = r.raw(skip)
    elif typ == 4:                              # gb.exe 0x409750: picture + video (type 9) child
        _image(r, o, ver)
        o['f4c'] = r.u8() & 4
        c, r.p = read_object(d, r.p)
        if c is not None and c['type'] != 9:
            o['dropped'] = c
            c, r.p = read_object(d, r.p)
        o['video'] = c
    elif typ == 6:                              # gb.exe 0x40B8F0
        _base(r, o)
        o['f2e'] = r.u8()
        if o['f2e'] & 0x20:
            o['f2c'] = r.u16()
    elif typ == 9:                              # gb.exe 0x41E130: file name
        o['file'] = r.raw(r.u32()).split(b'\0')[0].decode('latin-1')
    elif typ == 0x0B:                           # gb.exe 0x41F100
        o['pairs'] = [struct.unpack('<II', r.raw(8)) for _ in range(r.u32())]
    elif typ == 0x0C:                           # gb.exe 0x41EAE0: text
        _image(r, o, ver)
        o['text'] = r.raw(r.u32()).decode('latin-1')
        o['f154'] = r.u32(); o['f15c'] = r.u32()
        if not o['flags'] & 4:
            t = r.raw(255)
            if t[0] == 0xFF:
                o['table'] = t
            else:
                r.p -= 255
            o['font'], r.p = read_object(d, r.p)
    elif typ == 0x11:                           # gb.exe 0x4033E0
        _base(r, o)
        o['f_a'] = r.u32()
        o['list'] = [r.u32() for _ in range(r.u32())]
    elif typ == 0x16:                           # gb.exe 0x40BE60
        o['bits'] = r.u16(); o['skip1'] = r.raw(r.u32())
        o['count'] = r.u16(); o['skip2'] = r.raw(r.u32())
    elif typ == 0x18:                           # gb.exe 0x405DE0: sound in memory
        _base(r, o)
        o['f30'] = r.u8() & 0x7F
        o['f38'] = r.u32()
        if not o['flags'] & 4:
            _wave(r, o, ver)
            raw = r.u32()
            o['data'] = _packed(r, ver, raw)
    elif typ == 0x19:                           # gb.exe 0x41C070: streamed sound
        _base(r, o)
        o['f30'] = r.u8() & 0x73
        _wave(r, o, ver)
        o['f38'] = r.u32()
        o['ref'] = r.raw(r.u32())
    else:
        raise Bad('object type 0x%X at 0x%X: no loader' % (typ, p))
    return o, r.p


def link(objs, find):
    """Apply the type 0x0B link tables in `objs` (gb.exe 0x41E420): for each pair (a, b), in order, so chains
    work, a->vfunc[0x10](b) makes a show b's data and sets a's flag 4.  Every pair in the game joins two objects
    of the same type.  `find(hash)` returns the live object.
      types 1 / 4 / 0C (0x401B90): b's picture, rect (+0x14) and picture size (+0x34); 0C (0x41EC00) also b's
        font child and 255-byte character table (+0x50).  Position, box size and flags stay a's own.
      types 2 / 3 / 5 (0x41AB50): b's frame list, and b's current frame (+0x50; 0 if out of range), whose rect
        becomes a's (0x41A890).  a keeps its own sequence tables, so it animates b's frames its own way.
      type 18 (0x405C10): a duplicate of b's sound buffer; a keeps its own volume."""
    for lk in (o for o in objs if o and o['type'] == 0x0B):
        for a, b in lk['pairs']:
            A, B = find(a), find(b)
            if not A or not B or A['type'] != B['type']:
                continue
            t = A['type']
            if t in (1, 4, 0x0C):
                A['data'] = B.get('data'); A['rect'] = B['rect']; A['f34'] = B.get('f34')
                if t == 0x0C:
                    A['font'] = B.get('font'); A['table'] = B.get('table')
            elif t in (2, 3, 5):
                A['frames'] = B['frames']
                cur = B.get('cur', B.get('f50', 0) if t == 2 else 0)
                cur = s32(cur) if isinstance(cur, int) and cur > 0x7FFFFFFF else cur
                A['cur'] = cur if cur < len(A['frames']) else 0
                if 0 <= A['cur'] < len(A['frames']):
                    A['rect'] = A['frames'][A['cur']][0]
            elif t == 0x18:
                if B.get('data') is None:
                    continue
                A['data'] = B['data']; A['wfx'] = B.get('wfx')
            A['flags'] |= 4


def finder(sc):
    """find(hash) over a scene's children, for link()."""
    m = {c['f24']: c for c in sc['children'] if 'f24' in c}
    return m.get


def s32(v):
    return v - (1 << 32) if v & 0x80000000 else v


def walk(d):
    """The whole file: a list of top-level objects until the end of the file."""
    objs, p = [], 0
    while p < len(d):
        o, p = read_object(d, p)
        if o is None:
            objs.append(None)
            continue
        objs.append(o)
    return objs


def tree(o, out, ind=0):
    if o is None:
        out('  ' * ind + '(end)'); return
    t = o['type']
    s = '0x%06X type %02X' % (o['at'], t)
    if 'rect' in o:
        s += ' rect %s flags %04X' % (o['rect'], o['flags'])
    if 'data' in o:
        s += ' data %d' % len(o['data'])
    if o.get('frames'):
        s += ' frames %d' % len(o['frames'])
    if 'file' in o:
        s += ' file %r' % o['file']
    if 'text' in o:
        s += ' text %r' % o['text'][:40]
    if 'wfx' in o:
        s += ' wave %s' % (o['wfx'],)
    if t == 8:
        s += ' scene %dx%d' % (o['w'], o['h'])
    if t == 0x15:
        s += ' script %d entries' % len(o['entries'])
    out('  ' * ind + s)
    for c in o.get('children', []):
        tree(c, out, ind + 1)
    for k in ('video', 'font', 'dropped'):
        if o.get(k):
            out('  ' * (ind + 1) + k + ':'); tree(o[k], out, ind + 2)


def pos(o):
    """Object position (s16 x, s16 y at object +0x0C) and box size (+0x10), from the base fields."""
    x, y = struct.unpack('<hh', struct.pack('<I', o['f0c']))
    w, h = struct.unpack('<hh', struct.pack('<I', o['f10']))
    return x, y, w, h


def current_picture(o):
    """(rect, data) of what the object shows now, or None.  Type 2 starts on frame f50 (-1 = no frame until an
    animation starts); types 3/5 on frame 0.  A running game keeps the current frame in o['cur'].  (Type 3
    picks its frame from its screen position while drawing, see view().)"""
    if o['type'] in (2, 3, 5) and o.get('frames'):
        k = o.get('cur', o.get('f50', 0) if o['type'] == 2 else 0)
        if 0 <= k < len(o['frames']):
            return o['frames'][k]
        return None
    if o['type'] in (1, 4, 0x0C) and o.get('data'):
        return o['rect'], o['data']
    return None


def compose(scene, hidden=()):
    """Flat scene picture (no curve, no parallax) with its sprite children drawn in list order.  Returns (w, h,
    pixels, list of (object, screen rect, drawn))."""
    w, h = scene['w'], scene['h']
    out = bytearray(scene['pixels'] or bytes(w * h)); drawn = []
    for c in scene['children']:
        pic = current_picture(c)
        if pic is None:
            continue
        hide = bool(c['flags'] & 2) or c['f24'] in hidden
        (l, t, r, b), data = pic
        x, y, _, _ = pos(c)
        y -= (SCREEN_H - h) // 2        # positions are screen coordinates; the scene sits mid-screen
        sw, sh = r - l, b - t
        drawn.append((c, (x + l, y + t, x + r, y + b), not hide))
        if hide or sw <= 0 or sh <= 0:
            continue
        pix, mask = decode_sprite(data, sw, sh, c['flags'])
        for yy in range(sh):
            sy = y + t + yy
            if not 0 <= sy < h:
                continue
            for xx in range(sw):
                m = mask[yy * sw + xx]
                sx = x + l + xx
                if m and 0 <= sx < w:
                    if m == 1:
                        out[sy * w + sx] = pix[yy * sw + xx]
                    # m == 2 (shadow) needs the palette's shade table; left as is for now
    return w, h, bytes(out), drawn


SCREEN_W, SCREEN_H = 640, 480


def cdiv(a, b):
    """C integer division (truncates toward zero), as idiv / sar after cdq;sub."""
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


def curve_table(sc):
    """Scene curve (scene +0x88, 26 bytes, copied to gb.exe 0x444D18): how many rows each of the outer 26
    8-pixel strips is pulled in at top and bottom.  Missing table: 0x40B230 builds c*(26-i)^2/1170 (c = 1)."""
    if sc.get('shade'):
        return list(sc['shade'])
    return [min(255, (26 - i) * (26 - i) // 0x492) for i in range(26)]


def strip_curve(tab, c):
    return tab[c] if c < 26 else tab[79 - c] if c > 53 else 0


def view(sc, scroll, hidden=()):
    """What the player sees of scene sc at horizontal scroll `scroll`: 640 x h, palette indices.
    Background: panorama strips 8 pixels wide, outer 26 strips each side zoomed vertically (source rows k..h-k
    stretched over h; gb.exe 0x41B3xx); a flat picture (panorama flag +0x54 = 0) is not bent.  Sprites: position in screen coordinates (scene drawn at y
    (480 - h) / 2), + frame rect, - scroll unless flag 1; +0x48 != 0 = parallax (0x4014F0: shift by
    ((l + r - 640) / 2) / f48); flag 0x20 = follows the curve (y zoom about screen row 240)."""
    w, h, src = sc['w'], sc['h'], sc['pixels']
    tab = curve_table(sc)
    out = bytearray(SCREEN_W * h)
    if src:
        for c in range(SCREEN_W // 8):
            # a flat (non-panorama, +0x54 = 0) picture is copied straight (0x41B6F0): no curve (entry's card)
            k = strip_curve(tab, c) if sc['f54'] else 0; dd = h - 2 * k
            for j in range(h):
                # 0x41B403 steps Bresenham-style: one source row on when the sum turns non-negative, so with
                # k > h / 2 (credits_misc's odd table) it never moves on
                sy = min(k + (j * dd // h if dd >= 0 else 0), h - 1)
                for i in range(8):
                    out[j * SCREEN_W + c * 8 + i] = src[sy * w + (scroll + c * 8 + i) % w]
    top = (SCREEN_H - h) // 2

    def blit(rect, data, x, y, flags):
        (rl, rt, rr, rb) = rect
        sw, sh = rr - rl, rb - rt
        if sw <= 0 or sh <= 0:
            return
        p, m = decode_sprite(data, sw, sh, flags)
        for yy in range(sh):
            sy = y + rt + yy - top
            if not 0 <= sy < h:
                continue
            for xx in range(sw):
                sx = x + rl + xx
                if m[yy * sw + xx] == 1 and 0 <= sx < SCREEN_W:
                    out[sy * SCREEN_W + sx] = p[yy * sw + xx]

    for o in sc['children']:
        if o['flags'] & 2 or o['f24'] in hidden:
            continue
        if o['type'] == 0x0C:
            # text (0x41ECC0): from the box's left/top, each character draws font frame table[c] with that
            # frame's left/top at the pen, which then moves to the frame's right; a space moves it 20; table
            # 0xFF = skipped; a frame past the last is frame 0; the font takes the text's flags 1 and 0x1000
            f = o.get('font')
            if not o.get('text') or not f or not f.get('frames'):
                continue
            x, y, _, _ = pos(o)
            x += o['rect'][0]; y += o['rect'][1]
            if not o['flags'] & 1:
                x -= scroll
            for ch in o['text'].encode('latin-1'):
                if ch == 0:
                    break
                if ch == 0x20:
                    x += 20; continue
                if o.get('table'):
                    k = o['table'][ch] if ch < 255 else 0xFF
                else:               # 0x41EB75: the default table
                    k = (ch - 65 if 65 <= ch <= 90 else ch - 97 if 97 <= ch <= 122 else
                         26 + ch - 48 if 48 <= ch <= 57 else 0xFF)
                if k == 0xFF:
                    continue
                if k >= len(f['frames']):
                    k = 0
                rect, data = f['frames'][k]
                blit(rect, data, x - rect[0], y - rect[1], (f['flags'] & ~0x1001) | (o['flags'] & 0x1001))
                x += rect[2] - rect[0]
            continue
        pic = current_picture(o)
        if pic is None:
            continue
        (rl, rt, rr, rb), data = pic
        x, y, _, _ = pos(o)
        if not o['flags'] & 1:
            # 0x41A410: off the left edge, on by the wrap width (width - 640 if the picture wraps, +0x2A)
            ww = w - SCREEN_W if sc['f58'] and w > SCREEN_W else 0
            x -= scroll
            if ww and x + rr < 0 and x + rl + ww < SCREEN_W:
                x += ww
        l, t, r, b = x + rl, y + rt, x + rr, y + rb
        if l <= SCREEN_W and r >= 0:
            if o.get('f48'):
                x += cdiv(cdiv(r - SCREEN_W + l, 2), o['f48'])
            if o['type'] == 3 and o.get('frames'):
                # gb.exe 0x40AD80: frame from where the box is on screen, (x + w/2) / (640 / frames)
                n = len(o['frames']); bw = pos(o)[2]
                k = cdiv((bw >> 1) + x, cdiv(SCREEN_W, n))
                k = min(max(k, 0), n - 1)
                (rl, rt, rr, rb), data = o['frames'][k]
                l, t, r, b = x + rl, y + rt, x + rr, y + rb
            if o['flags'] & 0x20:
                col = min(79, max(0, cdiv(r - l, 2) + l) >> 3)
                k = strip_curve(tab, col)
                e = b if b > SCREEN_H // 2 else t
                y += cdiv((e - k) * 3 * 5 * 32, 2 * (SCREEN_H // 2 - k)) - e
        sw, sh = rr - rl, rb - rt
        if sw <= 0 or sh <= 0:
            continue
        p, m = decode_sprite(data, sw, sh, o['flags'])
        for yy in range(sh):
            sy = y + rt + yy - top
            if not 0 <= sy < h:
                continue
            for xx in range(sw):
                sx = x + rl + xx
                if m[yy * sw + xx] == 1 and 0 <= sx < SCREEN_W:
                    out[sy * SCREEN_W + sx] = p[yy * sw + xx]
    return bytes(out)


def entry_hidden(d, objs):
    """Names hidden or removed by the script's start-up code (offset 0, falling through labels, to the first
    end).  A rough static pass until the interpreter exists: every hide/remove counts, conditions are ignored,
    jumps are not followed."""
    hid = set()
    for o in objs:
        if not o or o['type'] != 0x15:
            continue
        cs, cl = o['code']; p = cs
        while p < cs + cl:
            op, cond, args, p = statement(d, p, cs + cl)
            if MNEM.get(op) == 'end':
                break
            m = MNEM.get(op)
            if m in ('hide', 'show', 'remove') and args and args[0].startswith('0x'):
                h = int(args[0], 16)
                (hid.discard if m == 'show' else hid.add)(h)
    return hid


def find_sections(d, typ):
    import re
    pat = struct.pack('<III', typ, 0x401, 1)
    return [m.start() for m in re.finditer(re.escape(pat), d)]


def main():
    if len(sys.argv) < 3:
        print(__doc__); return
    cmd = sys.argv[1]
    if cmd == 'sections':
        for f in sys.argv[2:]:
            d = open(f, 'rb').read()
            print(f)
            for o, t, s in sections(d):
                print('  0x%06X %s' % (o, s))
    elif cmd == 'tree':
        for f in sys.argv[2:]:
            d = open(f, 'rb').read()
            print(f)
            for o in walk(d):
                tree(o, print, 1)
    elif cmd == 'walk':        # gsf.py walk FILE.gsf ...: parse every object; report problems only
        ok = bad = 0
        for f in sys.argv[2:]:
            d = open(f, 'rb').read()
            try:
                walk(d); ok += 1
            except (Bad, struct.error, IndexError, UnicodeDecodeError) as e:
                print(os.path.basename(f), 'ERROR', e); bad += 1
        print('%d files walked to the end, %d problems' % (ok, bad))
    elif cmd == 'compose':     # gsf.py compose OUTDIR FILE.gsf ...: scene + sprites as first shown -> PNG
        from PIL import Image
        outdir = sys.argv[2]; os.makedirs(outdir, exist_ok=True)
        n = 0
        for f in sys.argv[3:]:
            d = open(f, 'rb').read()
            objs = walk(d)
            hid = entry_hidden(d, objs)
            for k, sc in enumerate(o for o in objs if o and o['type'] == 8):
                link(objs, finder(sc))
                if not sc['pixels']:
                    continue
                w, h, pix, drawn = compose(sc, hid)
                im = Image.frombytes('P', (w, h), pix); im.putpalette(sc['palette'])
                base = os.path.basename(f) + ('' if k == 0 else '_%d' % k)
                im.save(os.path.join(outdir, base + '.png')); n += 1
                for c, r, vis in drawn:
                    print('%s %02X %s %s %s' % (base, c['type'], name(c['f24']), r, 'shown' if vis else 'hidden'))
        print('%d scenes composed' % n)
    elif cmd == 'view':        # gsf.py view FILE.gsf SCROLL OUT.png: the 640-wide screen view at that scroll
        from PIL import Image
        d = open(sys.argv[2], 'rb').read()
        objs = walk(d)
        sc = [o for o in objs if o and o['type'] == 8][0]
        link(objs, finder(sc))
        pix = view(sc, int(sys.argv[3]), entry_hidden(d, objs))
        im = Image.frombytes('P', (SCREEN_W, sc['h']), pix); im.putpalette(sc['palette']); im.save(sys.argv[4])
    elif cmd == 'dis':
        d = open(sys.argv[2], 'rb').read()
        disasm(d, 0)
    elif cmd == 'bg':          # gsf.py bg OUTDIR FILE.gsf ...: decode every type-8 picture to PNG
        from PIL import Image
        outdir = sys.argv[2]; os.makedirs(outdir, exist_ok=True)
        ok = 0
        for f in sys.argv[3:]:
            d = open(f, 'rb').read()
            try:
                scenes = [o for o in walk(d) if o and o['type'] == 8]
            except (Bad, struct.error) as e:
                print(os.path.basename(f), 'ERROR', e); continue
            for k, pic in enumerate(scenes):
                if not pic['pixels']:
                    print(os.path.basename(f), 'no stored picture (%dx%d)' % (pic['w'], pic['h'])); continue
                im = Image.frombytes('P', (pic['w'], pic['h']), pic['pixels']); im.putpalette(pic['palette'])
                im.save(os.path.join(outdir, os.path.basename(f) + ('' if k == 0 else '_%d' % k) + '.png'))
                ok += 1
        print('%d pictures written' % ok)
    elif cmd == 'check':
        ok = bad = 0
        for f in sys.argv[2:]:
            d = open(f, 'rb').read()
            try:
                if struct.unpack_from('<I', d, 0)[0] != 0x15:
                    print(os.path.basename(f), 'does not start with a script'); bad += 1; continue
                disasm(d, 0, out=lambda s: None); ok += 1
            except (Bad, struct.error, ValueError) as e:
                print(os.path.basename(f), 'ERROR', e); bad += 1
        print('%d scripts parsed, %d problems' % (ok, bad))


if __name__ == '__main__':
    main()
