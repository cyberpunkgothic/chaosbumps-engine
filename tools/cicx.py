"""Extract a Clickteam Install Creator package (as used by the Collection Chamber packs) without running it.

Usage: cicx.py INSTALLER.exe OUTDIR [--list]
  INSTALLER.exe   the installer; split packs keep going in INSTALLER.D01, .D02, ... beside it.
  OUTDIR          where the files go (made if missing; paths as in the package). Nothing else is touched:
                  no registry, no shortcuts, no uninstaller.
  --list          only list the files.

Format (worked out on Install-GB2.exe, 18 December 2026):
  - The exe's overlay (after its PE image) starts with "wwgT)H". Then blocks: u16 type 0x0114 ... each a zlib
    stream; block 5 (the one holding the file names) is the file table.
  - File table: u32 record count, then records: u16 size, u16 type (0 = file, 2 = shortcut), u32 0, u32 offset,
    u32 compressed size, u32 0, u32 size, u32 check value (not a plain CRC-32), ..., three FILETIMEs, then the
    name (NUL-ended) at byte 68.
  - File data: offset counts from the uninstaller's data (just after the file table's block), in the exe's
    overlay followed by .D01, .D02 ... as one stream; each .Dnn begins with a 4-byte header that isn't data
    (found by splicing bzip2 blocks across the join: only a 4-byte skip decodes). Each file is one zlib or bzip2
    stream plus a 1-byte marker.
Each file must decompress to a complete stream of its listed size (zlib and bzip2 check their own data);
anything else is reported BAD and the run fails.
"""
import bz2
import os
import struct
import sys
import zlib

TABLE_MARK = b'Uninstall'                # the file table is the block whose text starts with the uninstaller


class Stream:
    """The exe's overlay and its .Dnn volumes as one read-only stream."""

    def __init__(self, exe, start):
        base = os.path.splitext(exe)[0]
        self.parts = [(exe, start, os.path.getsize(exe) - start)]
        k = 1
        while os.path.exists(f'{base}.D{k:02d}'):
            p = f'{base}.D{k:02d}'
            self.parts.append((p, 4, os.path.getsize(p) - 4))    # each .Dnn starts with a 4-byte header
            k += 1

    def read(self, pos, n):
        out = bytearray()
        for path, skip, size in self.parts:
            if pos >= size:
                pos -= size
                continue
            with open(path, 'rb') as f:
                f.seek(skip + pos)
                chunk = f.read(min(n - len(out), size - pos))
            out += chunk
            pos = 0
            if len(out) >= n:
                break
        return bytes(out)


def overlay_start(exe):
    with open(exe, 'rb') as f:
        head = f.read(0x1000)
    pe = struct.unpack_from('<I', head, 0x3C)[0]
    nsec = struct.unpack_from('<H', head, pe + 6)[0]
    opt = struct.unpack_from('<H', head, pe + 20)[0]
    end = 0
    for i in range(nsec):
        s = pe + 24 + opt + 40 * i
        raw, ptr = struct.unpack_from('<II', head, s + 16)
        end = max(end, raw + ptr)
    return end


def blocks(st):
    """(position, decompressed, compressed length) of each zlib block in the header part."""
    head = st.read(0, 8 * 1024 * 1024)
    if not head.startswith(b'wwgT)H'):
        sys.exit('not a Clickteam Install Creator package (no wwgT)H mark)')
    pos = 0
    while True:
        j = head.find(b'x\xda', pos)
        if j < 0:
            return
        try:
            z = zlib.decompressobj()
            out = z.decompress(head[j:])
        except zlib.error:
            pos = j + 2
            continue
        used = len(head) - j - len(z.unused_data)
        yield j, out, used
        pos = j + used


def table(st):
    found = None
    for j, out, used in blocks(st):
        if found:
            return found[0], j          # the uninstaller's data, right after the table: where offsets count from
        if TABLE_MARK in out[:0x100] and b'.lnk' in out[:0x200]:
            found = (out,)
    sys.exit('file table not found')


def records(tab):
    pos = 4                             # u32 record count, then the records (type 2 = shortcut, 0 = file, ...)
    while pos + 4 < len(tab):
        size, typ = struct.unpack_from('<HH', tab, pos)
        if size < 20 or pos + size > len(tab):
            break
        e = tab[pos:pos + size]
        if typ == 0 and size > 69:
            off, comp, _, unc, crc = struct.unpack_from('<IIIII', e, 6)
            name = e[68:].split(b'\0')[0].decode('latin1')
            if name and off + comp > 0:
                yield name, off, comp, unc, crc
        pos += size


def extract(st, base, name, off, comp, unc, crc, outdir):
    """Each file's span is one compressed stream (zlib "x\\xda" or bzip2 "BZh") and a one-byte marker after it.
    Both formats check their own data (Adler-32, CRC), so a clean end of stream at the right size is the check.
    The table's own 32-bit value isn't a plain CRC-32 and isn't checked."""
    path = os.path.join(outdir, *name.split('\\'))
    os.makedirs(os.path.dirname(path) or '.', exist_ok=True)
    pos, left, got = base + off, comp, 0
    first = st.read(pos, 3)
    if first[:3] == b'BZh':
        z = bz2.BZ2Decompressor()
    elif first[:1] == b'x':
        z = zlib.decompressobj()
    elif unc == 0:
        open(path, 'wb').close()
        return True, 0, 'empty'
    else:
        return False, 0, f'unknown method {first.hex()}'
    with open(path, 'wb') as f:
        while left and not z.eof:
            chunk = st.read(pos, min(left, 8 << 20))
            pos += len(chunk)
            left -= len(chunk)
            data = z.decompress(chunk)
            f.write(data)
            got += len(data)
    ok = z.eof and got == unc
    return ok, got, 'bzip2' if isinstance(z, bz2.BZ2Decompressor) else 'zlib'


def main(a):
    if len(a) < 2 or a[0] in ('-h', '--help'):
        sys.exit(__doc__)
    exe, outdir, only_list = a[0], a[1], '--list' in a
    st = Stream(exe, overlay_start(exe))
    tab, base = table(st)
    files = list(records(tab))
    bad = 0
    for name, off, comp, unc, crc in files:
        if only_list:
            print(f'{unc:12d}  {name}')
            continue
        ok, got, how = extract(st, base, name, off, comp, unc, crc, outdir)
        print(f'{"ok " if ok else "BAD"} {unc:12d}  {name}  ({how}' + (')' if ok else f', got {got} bytes)'), flush=True)
        bad += not ok
    total = f'{len(files)} files, {sum(f[3] for f in files) / 1e6:.1f} MB'
    print(total if only_list else total + (f', {bad} BAD' if bad else ', every stream complete at its size'))
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main(sys.argv[1:])
