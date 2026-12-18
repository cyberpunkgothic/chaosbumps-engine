"""Mach-O tools for the macOS release (no Apple tools needed; tools/release/macos.sh).
    python3 macho.py info FILE...        load commands that matter: dylibs, rpaths, min OS, signature
    python3 macho.py fat OUT IN...       join thin Mach-O files into one universal binary (like lipo -create)
    python3 macho.py rename DYLIB NAME   change a dylib's own install name (like install_name_tool -id)
    python3 macho.py zip OUT.zip DIR     zip DIR keeping Unix permissions (so the app stays runnable)
"""
import os
import struct
import sys
import zipfile

LC = {0xC: "LOAD_DYLIB", 0xD: "ID_DYLIB", 0x8000001C: "RPATH", 0x1D: "CODE_SIGNATURE",
      0x32: "BUILD_VERSION", 0x80000018: "LOAD_WEAK_DYLIB", 0x80000028: "MAIN"}
CPU = {0x01000007: "x86_64", 0x0100000C: "arm64"}


def cstr(b, off):
    return b[off:b.index(b"\0", off)].decode()


def thin_info(b, base=0):
    magic, cpu, sub, ftype, ncmds, size, flags, _ = struct.unpack_from("<IiiIIIII", b, base)
    assert magic == 0xFEEDFACF, hex(magic)
    out = ["  cpu %s, type %d, %d commands" % (CPU.get(cpu, hex(cpu)), ftype, ncmds)]
    off = base + 32
    for _ in range(ncmds):
        cmd, csize = struct.unpack_from("<II", b, off)
        name = LC.get(cmd)
        if name in ("LOAD_DYLIB", "ID_DYLIB", "LOAD_WEAK_DYLIB"):
            out.append("  %s %s" % (name, cstr(b, off + struct.unpack_from("<I", b, off + 8)[0])))
        elif name == "RPATH":
            out.append("  RPATH %s" % cstr(b, off + struct.unpack_from("<I", b, off + 8)[0]))
        elif name == "BUILD_VERSION":
            plat, minos, sdk = struct.unpack_from("<III", b, off + 8)
            out.append("  BUILD_VERSION platform %d minos %d.%d sdk %d.%d" % (plat, minos >> 16, (minos >> 8) & 255, sdk >> 16, (sdk >> 8) & 255))
        elif name == "CODE_SIGNATURE":
            doff, dsize = struct.unpack_from("<II", b, off + 8)
            sb = b[base + doff: base + doff + dsize]
            m, ln, cnt = struct.unpack_from(">III", sb, 0)
            kinds = []
            for i in range(cnt):
                typ, o = struct.unpack_from(">II", sb, 12 + 8 * i)
                bm = struct.unpack_from(">I", sb, o)[0]
                if bm == 0xFADE0C02:   # CodeDirectory
                    flags_cd = struct.unpack_from(">I", sb, o + 12)[0]
                    ident = cstr(sb, o + struct.unpack_from(">I", sb, o + 20)[0])
                    kinds.append("CodeDirectory(flags %#x, id %s)" % (flags_cd, ident))
                else:
                    kinds.append(hex(bm))
            out.append("  CODE_SIGNATURE superblob %#x: %s" % (m, ", ".join(kinds)))
        off += csize
    return out


def info(path):
    b = open(path, "rb").read()
    print(path)
    if struct.unpack_from(">I", b, 0)[0] == 0xCAFEBABE:
        n = struct.unpack_from(">I", b, 4)[0]
        for i in range(n):
            cpu, sub, off, size, align = struct.unpack_from(">iiIII", b, 8 + 20 * i)
            print(" slice %s at %d (%d bytes)" % (CPU.get(cpu, hex(cpu)), off, size))
            print("\n".join(thin_info(b, off)))
    else:
        print("\n".join(thin_info(b)))


def fat(out, ins):
    slices = []
    for p in ins:
        b = open(p, "rb").read()
        cpu, sub = struct.unpack_from("<ii", b, 4)
        slices.append((cpu, sub, b))
    align = 14   # 16 KB, as lipo uses for arm64 and x86_64
    off = 4096
    hdr = struct.pack(">II", 0xCAFEBABE, len(slices))
    body = []
    for cpu, sub, b in slices:
        off = (off + (1 << align) - 1) & ~((1 << align) - 1)
        hdr += struct.pack(">iiIII", cpu, sub, off, len(b), align)
        body.append((off, b))
        off += len(b)
    data = bytearray(off)
    data[:len(hdr)] = hdr
    for o, b in body:
        data[o:o + len(b)] = b
    open(out, "wb").write(data)


def rename(path, new):
    """Change a dylib's own name (LC_ID_DYLIB) in every slice, in place (like install_name_tool -id).
    The new name must fit in the old command; the old signature is then stale, so sign it again."""
    b = bytearray(open(path, "rb").read())
    if struct.unpack_from(">I", b, 0)[0] == 0xCAFEBABE:
        bases = [struct.unpack_from(">iiIII", b, 8 + 20 * i)[2] for i in range(struct.unpack_from(">I", b, 4)[0])]
    else:
        bases = [0]
    for base in bases:
        ncmds = struct.unpack_from("<I", b, base + 16)[0]
        off = base + 32
        for _ in range(ncmds):
            cmd, csize = struct.unpack_from("<II", b, off)
            if cmd == 0xD:
                s = struct.unpack_from("<I", b, off + 8)[0]
                room = csize - s
                enc = new.encode() + b"\0"
                assert len(enc) <= room, "name too long"
                b[off + s: off + csize] = enc + bytes(room - len(enc))
            off += csize
    open(path, "wb").write(b)


def zipdir(out, d):
    d = d.rstrip("/")
    top = os.path.dirname(d)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for root, dirs, files in os.walk(d):
            dirs.sort()
            for name in [""] + sorted(files):
                p = os.path.join(root, name) if name else root
                arc = os.path.relpath(p, top) + ("" if name else "/")
                zi = zipfile.ZipInfo(arc, (2026, 12, 18, 0, 0, 0))
                zi.create_system = 3                                   # Unix: keep the modes
                mode = os.stat(p).st_mode & 0o777
                zi.external_attr = ((0o040000 if not name else 0o100000) | mode) << 16 | (0x10 if not name else 0)
                if name:
                    zi.compress_type = zipfile.ZIP_DEFLATED
                    z.writestr(zi, open(p, "rb").read())
                else:
                    z.writestr(zi, b"")


if __name__ == "__main__":
    if sys.argv[1] == "info":
        for p in sys.argv[2:]:
            info(p)
    elif sys.argv[1] == "fat":
        fat(sys.argv[2], sys.argv[3:])
    elif sys.argv[1] == "rename":
        rename(sys.argv[2], sys.argv[3])
    elif sys.argv[1] == "zip":
        zipdir(sys.argv[2], sys.argv[3])
