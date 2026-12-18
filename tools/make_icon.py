#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
"""Draw the engine's own icon, a compact disc with a reptile's eye for its hub and slime over the top (all ours: nothing
from the games): make_icon.py OUT.ico [SHEET.png]  (needs Pillow and numpy; SHEET = every size, to look at)
make_icon.py OUT.icns draws the same for the macOS app"""
import io
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

INK = (22, 12, 34)
SIZES = (16, 20, 24, 32, 40, 48, 64, 128, 256)
ICNS = ((b"icp4", 16), (b"icp5", 32), (b"ic11", 32), (b"ic12", 64), (b"ic07", 128), (b"ic13", 256), (b"ic08", 256), (b"ic14", 512), (b"ic09", 512))


def ramp(t, stops):
    """Colours along t (0-1): stops = [(position, (r, g, b)), ...]"""
    p = [s[0] for s in stops]
    return np.stack([np.interp(t, p, [s[1][k] for s in stops]) for k in range(3)], -1)


def draw(n):
    k = 16 if n <= 32 else 8 if n <= 64 else 4
    w = n * k
    u = w / 128                                         # pixels to one unit of a 128 x 128 drawing
    small = n <= 24
    line = max(2.6, 128 / n * (.95 if n <= 32 else .8))
    y, x = (np.mgrid[0:w, 0:w] + .5) / u
    out = np.zeros((w, w, 4))

    def paint(mask, colour):
        out[mask, :3] = colour[mask] if np.ndim(colour) > 1 else colour
        out[mask, 3] = 255

    cx, cy, rad = 64, 66, 60 if small else 58
    r, a = np.hypot(x - cx, y - cy), np.arctan2(y - cy, x - cx)

    # the disc: silver, with rainbow light in two opposite fans
    paint(r < rad, INK)
    fan = np.abs(((a - .72) % np.pi) / np.pi - .5) * 2     # 0 in the middle of a fan, 1 between them
    paint(r < rad - line, ramp(fan, [(0, (255, 250, 214)), (.14, (255, 190, 92)), (.27, (240, 104, 158)), (.42, (158, 102, 226)),
                                     (.58, (92, 150, 228)), (.74, (168, 186, 214)), (1, (226, 231, 242))]))
    if not small:
        paint((r < rad - line) & (r > rad - line - 3), np.array((236, 240, 248)))

    # the eye
    er = 33 if small else 27
    if not small:                                       # the clear ring round a disc's hub
        paint(r < er + line + 6, np.array((150, 158, 182)))
        paint(r < er + line + 4.6, np.array((222, 228, 242)))
    paint(r < er + line * (.75 if small else 1), INK)
    t = np.clip(r / er, 0, 1)
    iris = ramp(t, [(0, (255, 246, 120)), (.45, (255, 196, 30)), (.78, (232, 92, 10)), (1, (132, 22, 12))])
    if n >= 40:                                         # streaks from the pupil outwards
        iris *= (1 + .13 * np.sin(a * 34) * np.clip(t * 2 - .4, 0, 1))[..., None]
    paint(r < er, np.clip(iris, 0, 255))
    half = 11 if small else 7.5
    tall = er - (3 if small else 4)
    v = np.clip(1 - ((y - cy) / tall) ** 2, 0, 1)
    paint((np.abs(x - cx) < half * v) & (np.abs(y - cy) < tall), np.array((12, 6, 14)))

    # the slime: a cap along the disc's top edge, and drips
    m = Image.new("L", (w, w), 0)
    d = ImageDraw.Draw(m)
    drips = ((17, 54, 10), (110, 74, 11)) if small else \
            ((17, 48, 5), (32, 68, 6.5), (49, 30, 5), (80, 34, 5.5), (98, 86, 7), (112, 52, 5))
    big = 61 if small else 60.5
    d.ellipse([(cx - big) * u, (cy - big) * u, (cx + big) * u, (cy + big) * u], fill=255)
    cap = np.array(m) > 0
    edge = 21 + 3 * np.cos((x - 64) / 8.2)              # its lower edge waves
    reach = np.clip(np.abs(x - 64) / 58, 0, 1) ** 2 * 22
    slime = cap & (y < (edge + reach if not small else 21 + reach))
    for dx, dy, dr in drips:
        slime |= (np.abs(x - dx) < dr) & (y > 16) & (y < dy) & ((y > 44) | cap)
        slime |= np.hypot(x - dx, (y - dy) * .85) < dr * 1.14
    im = Image.fromarray((slime * 255).astype("uint8"))
    if not small:                                       # rounded inner corners, as a thick liquid has
        b = im.filter(ImageFilter.GaussianBlur(2.6 * u))
        slime = np.array(b) > 118
        im = Image.fromarray((slime * 255).astype("uint8"))
    blur = np.array(im.filter(ImageFilter.GaussianBlur(4.2 * u))).astype(float) / 255
    size = int(line * u) * 2 + 1
    paint(np.array(im.filter(ImageFilter.GaussianBlur(line * u * .9))) > 18 if n > 32 else
          np.array(im.filter(ImageFilter.MaxFilter(min(size, 63)))) > 0, np.array((10, 44, 14)))
    gy, gx = np.gradient(blur)
    light = np.clip(.55 + (gx + gy) * u * 7, 0, 1)      # lit from the top left
    paint(slime, ramp(light, [(0, (18, 98, 22)), (.35, (44, 160, 30)), (.58, (98, 214, 40)), (.85, (190, 250, 96)), (1, (240, 255, 190))]))
    if n >= 32:                                         # goosebumps
        for bx, by, br in ((40, 19, 3.4), (56, 14.5, 3.8), (75, 15.5, 3.2), (92, 24, 3.8), (26, 32, 3.2), (107, 39, 3), (30, 56, 2.5), (97, 68, 2.9)):
            s = np.hypot(x - bx, y - by) / br
            lit = ((bx - x) + (by - y)) / br
            paint(s < 1, ramp(np.clip(.5 + lit * .42, 0, 1), [(0, (28, 120, 24)), (.5, (112, 222, 48)), (1, (244, 255, 206))]))

    # a glint on the eye, over everything
    g = np.hypot((x - cx + (13 if small else 11)) / (7.5 if small else 5.8), (y - cy + (11 if small else 10)) / (6.5 if small else 4.8)) < 1
    paint(g, np.array((255, 255, 255)))

    rgba = Image.fromarray(np.clip(out, 0, 255).astype("uint8"), "RGBA")
    f = np.array(rgba).astype(float)                    # shrink with the colours weighted by alpha, or the edges go dark
    al = f[..., 3:] / 255
    f[..., :3] *= al
    f = f.reshape(n, k, n, k, 4).mean((1, 3))
    f[..., :3] /= np.maximum(f[..., 3:] / 255, 1e-6)
    return Image.fromarray(np.clip(f + .5, 0, 255).astype("uint8"), "RGBA")


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    if sys.argv[1].endswith(".icns"):
        out = b""
        for kind, n in ICNS:
            b = io.BytesIO()
            draw(n).save(b, "PNG")
            out += kind + struct.pack(">I", len(b.getvalue()) + 8) + b.getvalue()
        with open(sys.argv[1], "wb") as f:
            f.write(b"icns" + struct.pack(">I", len(out) + 8) + out)
        return
    pics = [draw(n) for n in SIZES]
    data = []
    for n, p in zip(SIZES, pics):
        if n == 256:
            b = io.BytesIO()
            p.save(b, "PNG")
            data.append(b.getvalue())
        else:
            px = p.transpose(Image.FLIP_TOP_BOTTOM).tobytes("raw", "BGRA")
            data.append(struct.pack("<IiiHHIIiiII", 40, n, 2 * n, 1, 32, 0, 0, 0, 0, 0, 0) + px + bytes((n + 31) // 32 * 4 * n))
    at = 6 + 16 * len(SIZES)
    with open(sys.argv[1], "wb") as f:
        f.write(struct.pack("<HHH", 0, 1, len(SIZES)))
        for n, b in zip(SIZES, data):
            f.write(struct.pack("<BBBBHHII", n & 255, n & 255, 0, 0, 1, 32, len(b), at))
            at += len(b)
        for b in data:
            f.write(b)
    if len(sys.argv) == 3:
        sheet = Image.new("RGB", (1200, 560), (255, 255, 255))
        for row, back in enumerate(((0, 128, 128), (192, 192, 192), (24, 24, 28))):
            sheet.paste(back, (0, row * 140, 860, (row + 1) * 140))
            x = 8
            for n, p in zip(SIZES[:-1], pics):
                sheet.paste(p, (x, row * 140 + 6), p)
                x += n + 14
        sheet.paste((0, 128, 128), (0, 420, 860, 560))
        x = 8
        for i in (0, 2, 3):                             # the small ones, enlarged
            z = 128 // SIZES[i]
            q = pics[i].resize((SIZES[i] * z, SIZES[i] * z), Image.NEAREST)
            sheet.paste(q, (x, 426), q)
            x += 140
        sheet.paste(pics[-1], (900, 40), pics[-1])
        sheet.save(sys.argv[2])


main()
