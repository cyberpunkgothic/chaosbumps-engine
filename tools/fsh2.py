#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# FSH2 (.cfs) archive lister/extractor for DreamWorks Interactive games
# (Goosebumps: Escape from HorrorLand, The Lost World: Chaos Island).
#
#   fsh2.py list    ARCHIVE.cfs
#   fsh2.py check   ARCHIVE.cfs          (cross-checks directory against file headers)
#   fsh2.py extract ARCHIVE.cfs OUTDIR [NAME ...]
#
# Layout (see doc/formats.md):
#   0x00 "FSH2"  0x04 u32 0x1D  0x08 u32 entry count  0x0C..0x17 zero  0x18 u32 1
#   0x1C "Root\0" u32 (unknown)  then `count` directory records:
#        u32 reclen (= 8 + name length incl. NUL), u32 type (2 = file), u32 header offset, name\0
#   File header at `header offset`:
#        u32 hdrlen, u32 data start, u32 data end, u64 FILETIME, u32 0, u32 type, name\0, padding
import struct, sys, os, datetime

def u32(b, o): return struct.unpack_from('<I', b, o)[0]

def read_dir(f):
    head = f.read(0x10000)
    if head[:4] != b'FSH2':
        raise SystemExit('not an FSH2 archive')
    count = u32(head, 8)
    o = 0x1C
    end = head.index(b'\0', o)
    root = head[o:end].decode('latin-1')
    root_val = u32(head, end + 1)
    o = end + 5
    ents = []
    while len(ents) < count:
        while o + 12 > len(head) or b'\0' not in head[o + 12:o + 300]:
            head += f.read(0x10000)
        reclen, typ, off = struct.unpack_from('<III', head, o)
        ne = head.index(b'\0', o + 12)
        name = head[o + 12:ne].decode('latin-1')
        if reclen != 8 + len(name) + 1:
            raise SystemExit('record %d (%s): reclen %d unexpected' % (len(ents), name, reclen))
        ents.append(dict(name=name, type=typ, hdr=off))
        o = ne + 1
    return dict(root=root, root_val=root_val, count=count, dir_end=o), ents

def read_hdr(f, e):
    f.seek(e['hdr'])
    b = f.read(0x200)
    hdrlen, start, end, ft = struct.unpack_from('<IIIQ', b, 0)
    z, typ = struct.unpack_from('<II', b, 20)
    ne = b.index(b'\0', 28)
    name = b[28:ne].decode('latin-1')
    t = datetime.datetime(1601, 1, 1) + datetime.timedelta(microseconds=ft // 10)
    return dict(hdrlen=hdrlen, start=start, end=end, time=t, z=z, type=typ, name=name)

def main():
    if len(sys.argv) < 3:
        print(__doc__ or 'see source'); return
    cmd, path = sys.argv[1], sys.argv[2]
    with open(path, 'rb') as f:
        info, ents = read_dir(f)
        size = os.fstat(f.fileno()).st_size
        if cmd == 'list':
            print('# %s: %d entries, root %r val 0x%08X, directory ends 0x%X' %
                  (path, info['count'], info['root'], info['root_val'], info['dir_end']))
            for e in ents:
                h = read_hdr(f, e)
                print('%-28s %10d  %s  t%d' % (e['name'], h['end'] - h['start'],
                      h['time'].strftime('%Y-%m-%d %H:%M:%S'), e['type']))
        elif cmd == 'check':
            bad = 0; prev_end = None
            types = {}
            for i, e in enumerate(ents):
                h = read_hdr(f, e)
                types[e['type']] = types.get(e['type'], 0) + 1
                probs = []
                if h['name'] != e['name']: probs.append('name %r' % h['name'])
                if h['type'] != e['type']: probs.append('type %d' % h['type'])
                if h['start'] != e['hdr'] + 4 + h['hdrlen'] and h['start'] < e['hdr']:
                    probs.append('start 0x%X' % h['start'])
                if h['end'] > size or h['end'] < h['start']: probs.append('end 0x%X' % h['end'])
                if h['z']: probs.append('z %d' % h['z'])
                if probs:
                    bad += 1; print(e['name'], ', '.join(probs))
            print('%d entries, %d with problems, types %s, archive %d bytes, last end 0x%X' %
                  (len(ents), bad, types, size, max(read_hdr(f, e)['end'] for e in ents)))
        elif cmd == 'extract':
            out = sys.argv[3]; want = set(n.lower() for n in sys.argv[4:])
            os.makedirs(out, exist_ok=True)
            for e in ents:
                if want and e['name'].lower() not in want: continue
                h = read_hdr(f, e)
                f.seek(h['start'])
                with open(os.path.join(out, e['name']), 'wb') as o:
                    o.write(f.read(h['end'] - h['start']))
        else:
            raise SystemExit('unknown command ' + cmd)

if __name__ == '__main__':
    main()
