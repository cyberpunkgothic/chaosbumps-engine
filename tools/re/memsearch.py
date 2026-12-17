#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Find variables in host memory dumps (muhost/cihost --dump MS:FILE) by the values they had at each dump.

    memsearch.py [--size 2|4] DUMP1=V1 DUMP2=V2 ...      addresses holding V1 in DUMP1, V2 in DUMP2, ...
    memsearch.py [--size 2|4] --near ADDR:RANGE DUMP=V ...   only within RANGE bytes of ADDR (hex)

Values are signed decimal (or 0x hex); ~N (after the first dump) means "N more than in the previous dump"
(V1 may then be '*': any value). --size is the variable's width in bytes (default 2, little-endian, aligned
to the size). A dump is a list of [base DWORD, size DWORD, bytes] regions (write_dump in the hosts).
Example: pointer x after moves to 100 then 300:  memsearch.py a.bin=100 b.bin=300"""
import struct, sys


def regions(path):
    d = open(path, 'rb').read()
    o, out = 0, {}
    while o + 8 <= len(d):
        base, size = struct.unpack_from('<II', d, o)
        out[base] = d[o + 8:o + 8 + size]
        o += 8 + size
    return out


def main(a):
    size, near = 2, None
    while a and a[0].startswith('--'):
        if a[0] == '--size': size = int(a[1]); a = a[2:]
        elif a[0] == '--near': p, r = a[1].split(':'); near = (int(p, 16), int(r)); a = a[2:]
        else: sys.exit(__doc__)
    if not a: sys.exit(__doc__)
    want = [(p, v) for p, v in (x.rsplit('=', 1) for x in a)]
    fmt = '<h' if size == 2 else '<i'
    dumps = [(regions(p), v) for p, v in want]
    first, v0 = dumps[0]
    v0 = None if v0 == '*' else int(v0, 0)
    hits = 0
    for base, data in first.items():
        for off in range(0, len(data) - size + 1, size):
            prev = struct.unpack_from(fmt, data, off)[0]
            if v0 is not None and prev != v0: continue
            addr = base + off
            if near and abs(addr - near[0]) > near[1]: continue
            ok = True
            for regs, v in dumps[1:]:
                d = regs.get(base)
                if d is None or off + size > len(d): ok = False; break
                cur = struct.unpack_from(fmt, d, off)[0]
                if cur != (prev + int(v[1:], 0) if v.startswith('~') else int(v, 0)): ok = False; break
                prev = cur
            if ok:
                print('%08X' % addr); hits += 1
                if hits >= 200: print('... (200 shown)'); return
    print('%d found' % hits, file=sys.stderr)


if __name__ == '__main__':
    main(sys.argv[1:])
