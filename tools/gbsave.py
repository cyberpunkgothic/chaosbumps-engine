#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""HorrorLand save games (gb.exe 0x41F370 save, 0x41F6F0 load).

    gbsave.py show FILE                       print a save (.reg export, or a raw GAME%d blob)
    gbsave.py make GSFDIR SCENE -o OUT.reg [options]
        --slot N          0-5 (default 0)
        --label TEXT      the name shown in the slot (default: the scene name, upper case)
        --scroll N        the scene's scroll (default 0)
        --set VAR=VALUE   a variable (name or 0x... hash; flags 0x8..., numbers 0xC...); repeatable
        --item NAME       an inventory item (purse.gsf object) to own, shown at its purse.gsf place; repeatable
        --carry NAME=FLAGS  a keep.gsf object to carry in (e.g. the background sounds the game's own saves carry,
                          #3A9B00FC=0x2889 #32C4B825=0x2882); repeatable
        --held NAME       the object in hand when the game resumes (default: the hand)
        --mazes MASK      the won-mazes mask (game +0x10, default 0)

The game keeps saves in the registry, HKLM\\Software\\DreamWorks Interactive\\Horrorland: SAVEGAME<n> (string,
the slot's label) and GAME<n> (binary, the blob below). The output is a REGEDIT4 file for regedit.

Blob, little-endian:
    u32 mazes won (game +0x10, one bit per maze)
    u32 n, n bytes: the scene's file name with its NUL (n <= 0x40)
    u32 scene scroll (+0x48)
    u16 flag count (500 in the game's saves), count/8 + 1 bytes of flags (bit k = byte k>>3, 1 << (k & 7))
    u16 number count, count x s32 numbers
    u32 n, n x (u32 name, s16 x, s16 y, u16 flags): scene objects with flag 0x2000 (carry) and the held one
    u32 n, n x (u32 name, s16 x, s16 y, u16 flags): the purse's objects
    u32 held name (absent if nothing was held)
x, y are the object's top-left corner; loading places it there (0x41A340 with 5) and sets the flags as saved.
"""
import os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gbhash import gbhash  # noqa: E402

KEY = r'HKEY_LOCAL_MACHINE\Software\DreamWorks Interactive\Horrorland'
POINTER = 0x4EA4949B
NUMBERS = 400        # the number table's size at install (0x40F454)
FLAGS = 500          # the flag table's size in the game's own saves


def pack(s):
    o = bytearray()
    o += struct.pack('<I', s['mazes'] & 0xFFFFFFFF)
    nm = s['scene'].encode('latin-1') + b'\0'
    if len(nm) > 0x40:
        raise ValueError('scene name too long')
    o += struct.pack('<I', len(nm)) + nm
    o += struct.pack('<I', s['scroll'] & 0xFFFFFFFF)
    bits = s['bits']
    nb = max(s.get('nbits', FLAGS), max(bits) + 1 if bits else 0)
    o += struct.pack('<H', nb)
    if nb:
        raw = bytearray(nb // 8 + 1)
        for k in bits:
            raw[k >> 3] |= 1 << (k & 7)
        o += raw
    ints = s['ints']
    ni = max(s.get('nints', NUMBERS), max(ints) + 1 if ints else 0)
    o += struct.pack('<H', ni)
    for k in range(ni):
        o += struct.pack('<i', ints.get(k, 0))
    for lst in ('carried', 'purse'):
        o += struct.pack('<I', len(s[lst]))
        for n, x, y, f in s[lst]:
            o += struct.pack('<IhhH', n, x, y, f & 0xFFFF)
    if s.get('held') is not None:
        o += struct.pack('<I', s['held'])
    return bytes(o)


def unpack(b):
    p = 0

    def take(fmt):
        nonlocal p
        v = struct.unpack_from(fmt, b, p); p += struct.calcsize(fmt)
        return v if len(v) > 1 else v[0]
    s = {'mazes': take('<I')}
    n = take('<I')
    s['scene'] = b[p:p + n].rstrip(b'\0').decode('latin-1'); p += n
    s['scroll'] = take('<I')
    nb = s['nbits'] = take('<H')
    s['bits'] = set()
    if nb:
        raw = b[p:p + nb // 8 + 1]; p += nb // 8 + 1
        s['bits'] = {k for k in range(len(raw) * 8) if raw[k >> 3] >> (k & 7) & 1}
    ni = s['nints'] = take('<H')
    s['ints'] = {k: v for k, v in enumerate(struct.unpack_from('<%di' % ni, b, p)) if v}; p += 4 * ni
    for lst in ('carried', 'purse'):
        s[lst] = [take('<IhhH') for _ in range(take('<I'))]
    s['held'] = take('<I') if p + 4 <= len(b) else None
    return s


def reg(slot, label, blob):
    hx = ','.join('%02x' % c for c in blob)
    lines, cur = [], '"GAME%d"=hex:' % slot
    for part in hx.split(','):            # regedit wraps long hex values with "\" continuations
        if len(cur) + 3 > 77:
            lines.append(cur + ',\\'); cur = '  '
        elif not cur.endswith(':') and cur != '  ':
            cur += ','
        cur += part
    lines.append(cur)
    lab = label.replace('\\', '\\\\').replace('"', '\\"')
    return 'REGEDIT4\r\n\r\n[%s]\r\n"SAVEGAME%d"="%s"\r\n%s\r\n\r\n' % (KEY, slot, lab, '\r\n'.join(lines))


def read_reg(text):
    """Every GAME<n>/SAVEGAME<n> pair in a regedit export (REGEDIT4 or the UTF-16 version 5 format)."""
    out = {}; cur = None
    for raw in text.replace('\\\r\n', '').replace('\\\n', '').splitlines():
        line = raw.strip()
        if not line.startswith('"') or '=' not in line:
            continue
        k, v = line.split('=', 1); k = k.strip('"').upper()
        if k.startswith('SAVEGAME'):
            out.setdefault(int(k[8:]), {})['label'] = v.strip('"')
        elif k.startswith('GAME'):
            v = v.split(':', 1)[1]
            out.setdefault(int(k[4:]), {})['blob'] = bytes(int(h, 16) for h in v.replace(' ', '').split(',') if h)
    return out


def name(h):
    try:
        import gsf
        return gsf.name(h)
    except Exception:
        return '#%08X' % h


def show(s):
    print('scene     ', s['scene'], ' scroll', s['scroll'])
    print('mazes won  0x%X' % s['mazes'])
    print('flags set ', ' '.join('0x%08X' % (0x80000000 | k) for k in sorted(s['bits'])) or '-')
    print('numbers   ', ' '.join('0x%08X=%d' % (0xC0000000 | k, v) for k, v in sorted(s['ints'].items())) or '-')
    for lst in ('carried', 'purse'):
        print('%-10s' % lst, len(s[lst]))
        for n, x, y, f in s[lst]:
            print('    %-20s (%d, %d) flags 0x%04X' % (name(n), x, y, f))
    print('held      ', name(s['held']) if s['held'] is not None else '-')


def from_vm(vm):
    """The save gb.exe would write for an hlvm.VM's current state (0x41F370)."""
    sc = vm.scene
    s = {'mazes': getattr(vm, 'mazes', 0), 'scene': sc.name, 'scroll': sc.scroll, 'bits': set(vm.vars.bits),
         'ints': {k: v for k, v in vm.vars.ints.items() if isinstance(v, int) and v},
         'carried': [], 'purse': [], 'held': vm.held['f24'] if vm.held else None}
    for o in sc.objs:
        if o['flags'] & 0x2000 or o is vm.held:
            s['carried'].append((o['f24'], o['x'], o['y'], o['flags']))
    for o in (vm.purse.objs if vm.purse else []):
        s['purse'].append((o['f24'], o['x'], o['y'], o['flags']))
    return s


def write_vm(vm, out, slot=0, label=None):
    s = from_vm(vm)
    label = (label or os.path.splitext(s['scene'])[0].upper())[:0x13]
    with open(out, 'w', newline='') as f:
        f.write(reg(slot, label, pack(s)))
    return label


def var(t):
    k, v = t.split('=', 1)
    n = int(k, 16) if k.lower().startswith('0x') else gbhash(k)
    return n, int(v, 0)


def make(gsfdir, scene, a):
    import gsf, hlvm
    opt = {'--slot': '0', '--label': None, '--scroll': '0', '--held': None, '--mazes': '0', '-o': None}
    sets, items, carry = [], [], []
    i = 0
    while i < len(a):
        if a[i] == '--set':
            sets.append(var(a[i + 1]))
        elif a[i] == '--item':
            items.append(a[i + 1])
        elif a[i] == '--carry':
            carry.append(a[i + 1])
        else:
            opt[a[i]] = a[i + 1]
        i += 2
    if not opt['-o']:
        raise SystemExit('make: -o OUT.reg is needed')
    vm = hlvm.VM(gsfdir)
    vm.path(scene)                                  # the scene must exist
    vm.purse_load()
    s = {'mazes': int(opt['--mazes'], 0), 'scene': scene, 'scroll': int(opt['--scroll']), 'bits': set(),
         'ints': {}, 'carried': [], 'purse': [], 'held': None}
    for n, v in sets:
        top = n & 0xE0000000
        if top == 0x80000000:
            (s['bits'].add if v else s['bits'].discard)(n & 0x1FFFFFFF)
        elif top == 0xC0000000:
            s['ints'][n & 0x1FFFFFFF] = v
        else:
            raise SystemExit('not a variable: 0x%08X' % n)
    want = {gbhash(t) if not t.lower().startswith('0x') else int(t, 16) for t in items}
    for o in vm.purse.objs:                         # every purse object goes in; owned ones are shown
        f = o['flags'] & ~2 if o['f24'] in want else o['flags'] | 2
        s['purse'].append((o['f24'], o['x'], o['y'], f))
    missing = want - {o['f24'] for o in vm.purse.objs}
    if missing:
        raise SystemExit('not in purse.gsf: ' + ' '.join('#%08X' % m for m in missing))
    # carried objects come back from keep.gsf (0x41F6F0); the hand is one of them, and so is a held item
    keep = hlvm.Scene(vm.path('keep.gsf'))
    for c in carry:
        k, _, f = c.partition('=')
        h = int(k[1:], 16) if k.startswith('#') else int(k, 16) if k.lower().startswith('0x') else gbhash(k)
        o = keep.find(h)
        if o is None:
            raise SystemExit('not in keep.gsf: #%08X' % h)
        s['carried'].append((h, o['x'], o['y'], int(f, 0) if f else o['flags'] | 0x2000))
    s['carried'].append((POINTER, 300, 220, 0x3001))       # as in the game's own saves
    s['held'] = POINTER
    if opt['--held']:
        t = opt['--held']
        h = int(t, 16) if t.lower().startswith('0x') else gbhash(t)
        o = keep.find(h)
        if o is None:
            raise SystemExit('not in keep.gsf: #%08X' % h)
        if h != POINTER:
            s['carried'].append((h, 300, 220, o['flags']))
        s['held'] = h
    label = opt['--label'] or os.path.splitext(scene)[0].upper()
    blob = pack(s)
    back = unpack(blob); back.pop('nbits'); back.pop('nints')
    assert back == {**s, 'ints': {k: v for k, v in s['ints'].items() if v}}
    with open(opt['-o'], 'w', newline='') as f:
        f.write(reg(int(opt['--slot']), label[:0x13], blob))
    print('slot %s "%s" -> %s (%d bytes)' % (opt['--slot'], label[:0x13], opt['-o'], len(blob)))


def main():
    a = sys.argv[1:]
    if len(a) >= 2 and a[0] == 'show':
        raw = open(a[1], 'rb').read()
        if raw[:2] in (b'\xff\xfe', b'\xfe\xff'):
            text = raw.decode('utf-16')
        else:
            text = raw.decode('latin-1')
        if text.lstrip().startswith(('REGEDIT4', 'Windows Registry Editor')):
            for slot, v in sorted(read_reg(text).items()):
                print('== slot %d "%s"' % (slot, v.get('label', '')))
                if 'blob' in v:
                    show(unpack(v['blob']))
        else:
            show(unpack(raw))
    elif len(a) >= 3 and a[0] == 'make':
        make(a[1], a[2], a[3:])
    else:
        print(__doc__)


if __name__ == '__main__':
    main()
