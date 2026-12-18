#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
"""Draw the launcher's own icon (a disc in a folder, as in its Add Game wizard): make_icon.py OUT.ico  (needs Pillow)"""
import io
import math
import struct
import sys

from PIL import Image, ImageDraw


def draw(n):
    k = 8 if n < 64 else 4
    s = n * k / 128
    im = Image.new("RGBA", (n * k, n * k), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    line = max(1, round(max(s * 3, k * .9)))

    def disc(cx, cy, r, fill, outline=None):
        d.ellipse([(cx - r) * s, (cy - r) * s, (cx + r) * s, (cy + r) * s], fill=fill, outline=outline, width=line)

    disc(64, 76, 48, (185, 196, 212, 255), (40, 40, 48, 255))
    for a, c in ((200, (243, 217, 242, 255)), (20, (243, 217, 242, 255)), (250, (191, 233, 226, 255)), (70, (191, 233, 226, 255))):
        r = 45 * s
        p = [(64 * s, 76 * s)] + [(64 * s + r * math.cos(math.radians(a + t)), 76 * s + r * math.sin(math.radians(a + t))) for t in range(0, 31, 3)]
        d.polygon(p, fill=c)
    disc(64, 76, 16, (216, 221, 230, 255), (80, 80, 90, 255))
    disc(64, 76, 6, (37, 8, 94, 255))
    d.polygon([(x * s, y * s) for x, y in ((6, 12), (44, 12), (52, 22), (122, 22), (122, 36), (6, 36))], fill=(245, 213, 101, 255), outline=(90, 67, 0, 255), width=line)
    d.polygon([(x * s, y * s) for x, y in ((6, 34), (122, 34), (112, 74), (16, 74))], fill=(255, 232, 154, 255), outline=(90, 67, 0, 255), width=line)
    return im.resize((n, n), Image.BOX)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    sizes = (16, 24, 32, 48, 256)
    data = []
    for n in sizes:
        b = io.BytesIO()
        draw(n).save(b, "PNG")
        data.append(b.getvalue())
    at = 6 + 16 * len(sizes)
    with open(sys.argv[1], "wb") as f:
        f.write(struct.pack("<HHH", 0, 1, len(sizes)))
        for n, b in zip(sizes, data):
            f.write(struct.pack("<BBBBHHII", n & 255, n & 255, 0, 0, 1, 32, len(b), at))
            at += len(b)
        f.write(b"".join(data))


main()
