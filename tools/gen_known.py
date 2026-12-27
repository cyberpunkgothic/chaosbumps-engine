#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
"""Write src/frontend/cb_known.h: the files the importer copies, with their sizes and CRC-32s.

    gen_known.py HORRORLAND.iso CHAOSISLAND.iso MUTANT.iso SSOLDIERS.iso > src/frontend/cb_known.h

Reads the ISOs itself (primary volume descriptor), apart from the importer's own reader, so each checks the other.
"""
import struct
import sys
import zlib

SEC = 2048


def walk(f, lba, size, pre=""):
    f.seek(lba * SEC)
    d = f.read(size)
    o = 0
    while o < len(d):
        n = d[o]
        if not n:
            o = (o // SEC + 1) * SEC
            continue
        r = d[o:o + n]
        o += n
        ext, = struct.unpack_from("<I", r, 2)
        ln, = struct.unpack_from("<I", r, 10)
        name = r[33:33 + r[32]]
        if name in (b"\0", b"\1"):
            continue
        name = name.decode("ascii").split(";")[0].rstrip(".")
        if r[25] & 2:
            yield from walk(f, ext, ln, pre + name + "/")
        else:
            yield pre + name, ext, ln


# what each game needs: path (None = everything under the folder), where it goes, required?, disc
WANT = {
    "CB_HL": [("data/disk1.cfs", 1, 1), ("data/disk2.cfs", 1, 2), ("setup95.exe", 0, 1), ("setup/hland.ico", 0, 1),
              ("readme.txt", 0, 1)],
    "CB_CI": [("setup/CIsland.exe", 1, 1), ("data/disk1.cfs", 1, 1), ("data/disk2.cfs", 1, 1), ("setup/set.bin", 0, 1),
              ("setup95.exe", 0, 1), ("setup/lwk.ico", 0, 1), ("Readme.txt", 0, 1)],
    "CB_MU": [("SETUP/goose2.exe", 1, 1), ("SETUP/All.scr", 1, 1), ("SETUP/GOOSE2.INI", 0, 1),
              ("SETUP/GOOSE2.ICO", 0, 1), ("setup95.exe", 0, 1), ("readme.txt", 0, 1), ("DATA/", 1, 1)],
    "CB_SS": [("setup/ssoldier.exe", 1, 1), ("data/HD.CFS", 1, 1), ("data/CD.CFS", 1, 1),
              ("data/CANIMS.CFS", 1, 1), ("data/LEVELS.CFS", 1, 1), ("data/INDEX.MDI", 1, 1),
              ("setup/SET.BIN", 0, 1), ("setup/SETUP95.EXE", 0, 1), ("setup/README.TXT", 0, 1)],
}


def main():
    if len(sys.argv) != len(WANT) + 1:
        sys.exit(__doc__)
    print("/* Made by tools/gen_known.py from the games' discs; names, sizes, and checksums only.  Don't edit. */")
    for game, iso in zip(WANT, sys.argv[1:]):
        with open(iso, "rb") as f:
            f.seek(16 * SEC)
            pvd = f.read(SEC)
            lba, = struct.unpack_from("<I", pvd, 156 + 2)
            size, = struct.unpack_from("<I", pvd, 156 + 10)
            files = {n.lower(): (n, e, s) for n, e, s in walk(f, lba, size)}
            for want, req, disc in WANT[game]:
                names = sorted(k for k in files if k.startswith("data/")) if want == "DATA/" else [want.lower()]
                for k in names:
                    n, ext, ln = files[k]
                    f.seek(ext * SEC)
                    crc = 0
                    left = ln
                    while left:
                        b = f.read(min(left, 1 << 20))
                        if not b:
                            sys.exit(f"Short read in {n}")
                        crc = zlib.crc32(b, crc)
                        left -= len(b)
                    print('{%s, %d, %d, "%s", %du, 0x%08Xu},' % (game, disc, req, n if want == "DATA/" else want, ln, crc))


if __name__ == "__main__":
    main()
