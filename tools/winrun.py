#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Boot a reference Windows 95 pack in DOSBox-X and capture its window, for comparing with our engine.

    python tools/winrun.py PACK OUTDIR [--secs N] [--shots 10,20,...] [--every S] [--menu "SECS:text;..."]
                                       [--keys "SECS:keys;..."] [--fresh] [--img IMG]

PACK is a folder holding the Win95 hard-disk image (*.img, or HDD/*.img) and CD/*.iso, e.g.
"D:/Desktop/DreamWorks reference/HorrorLand (DOSBox)".  The disk image is copied to .tmp/winrun/<pack>.img
first (Windows writes to it), so the pack is never touched; --fresh re-copies it, otherwise a previous
copy is reused (faster, but carries over state from earlier runs).  --img boots a given image (e.g. a copy
with test saves imported, see doc/formats.md "The shell") as it is.
Screenshots use PrintWindow, so the window may be covered but must not be minimised.
--keys sends DOSBox-X AUTOTYPE-style key names at given seconds, through the window (WM_KEYDOWN/UP).
"""
import argparse, ctypes, glob, os, shutil, subprocess, sys, time
from ctypes import wintypes
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DOSBOX = Path(os.environ["LOCALAPPDATA"]) / "Programs/DOSBox-X/bin/x64/Release/dosbox-x.exe"
user32 = ctypes.windll.user32
gdi32 = ctypes.windll.gdi32

CONF = r"""
[sdl]
output=opengl
autolock=false
[dosbox]
machine=svga_s3trio64
vmemsize=4
memsize=64
captures={cap}
[render]
aspect=false
scaler=none
[cpu]
core=normal
cputype=pentium
cycles=fixed 60000
[sblaster]
sbtype=sb16
sbbase=220
irq=7
dma=1
hdma=5
oplmode=auto
[gus]
gus=true
gusbase=240
gusirq=5
gusdma=3
[midi]
mpu401=intelligent
[parallel]
parallel1=disabled
parallel2=disabled
[ide, primary]
enable=true
[ide, secondary]
enable=true
[autoexec]
imgmount 2 "{img}" -size 512,63,16,520 -t hdd -fs none
imgmount d "{iso}" -t iso -ide 2m
boot -l c
"""

VK = {"enter": 0x0D, "esc": 0x1B, "space": 0x20, "tab": 0x09, "up": 0x26, "down": 0x28, "left": 0x25,
      "right": 0x27, "alt": 0x12, "f4": 0x73}


def find_window(pid):
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def cb(hwnd, _):
        p = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(p))
        if p.value == pid and user32.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True
    user32.EnumWindows(cb, 0)
    return found[0] if found else None


def grab(hwnd):
    from PIL import Image
    r = wintypes.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(r))
    w, h = r.right, r.bottom
    hdc = user32.GetDC(hwnd)
    mdc = gdi32.CreateCompatibleDC(hdc)
    bmp = gdi32.CreateCompatibleBitmap(hdc, w, h)
    gdi32.SelectObject(mdc, bmp)
    user32.PrintWindow(hwnd, mdc, 3)
    buf = ctypes.create_string_buffer(w * h * 4)
    bi = (ctypes.c_uint32 * 10)(40, w, (-h) & 0xFFFFFFFF, 1 | (32 << 16), 0, 0, 0, 0, 0, 0)
    gdi32.GetDIBits(mdc, bmp, 0, h, buf, bi, 0)
    gdi32.DeleteObject(bmp); gdi32.DeleteDC(mdc); user32.ReleaseDC(hwnd, hdc)
    return Image.frombuffer("RGBA", (w, h), buf, "raw", "BGRA", 0, 1).convert("RGB")


def menu_items(hmenu, path=""):
    out = []
    for i in range(user32.GetMenuItemCount(hmenu)):
        buf = ctypes.create_unicode_buffer(256)
        user32.GetMenuStringW(hmenu, i, buf, 256, 0x400)
        name = buf.value.replace("&", "")
        sub = user32.GetSubMenu(hmenu, i)
        out += menu_items(sub, path + name + " > ") if sub else [(path + name, user32.GetMenuItemID(hmenu, i))]
    return out


def menu_command(hwnd, text):
    hit = [(p, i) for p, i in menu_items(user32.GetMenu(hwnd)) if text.lower() in p.lower()]
    if not hit:
        print("menu: no item like %r" % text, file=sys.stderr); return
    print("menu: %s" % hit[0][0], file=sys.stderr)
    user32.PostMessageW(hwnd, 0x0111, hit[0][1], 0)


def send_keys(hwnd, keys):
    for k in keys.split():
        vk = VK.get(k.lower(), ord(k.upper()) if len(k) == 1 else None)
        if vk is None:
            print("keys: unknown %r" % k, file=sys.stderr); continue
        sc = user32.MapVirtualKeyW(vk, 0)
        user32.PostMessageW(hwnd, 0x0100, vk, 1 | (sc << 16))
        time.sleep(0.08)
        user32.PostMessageW(hwnd, 0x0101, vk, 1 | (sc << 16) | (3 << 30))
        time.sleep(0.15)


def timed(spec):
    out = []
    for part in filter(None, spec.split(";")):
        t, _, what = part.partition(":")
        out.append((float(t), what))
    return sorted(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("pack"); ap.add_argument("out")
    ap.add_argument("--secs", type=float, default=60)
    ap.add_argument("--shots", default="")
    ap.add_argument("--every", type=float, default=0, help="also a shot every S seconds")
    ap.add_argument("--menu", default="")
    ap.add_argument("--keys", default="")
    ap.add_argument("--fresh", action="store_true")
    ap.add_argument("--img", help="boot this disk image instead (used as is, not copied)")
    a = ap.parse_args()
    pack = Path(a.pack)
    imgs = glob.glob(str(pack / "*.img")) + glob.glob(str(pack / "HDD" / "*.img"))
    isos = glob.glob(str(pack / "CD" / "*.iso"))
    if len(imgs) != 1 or len(isos) != 1:
        raise SystemExit("need exactly one .img and one CD/*.iso in %s" % pack)
    work = ROOT / ".tmp" / "winrun"
    work.mkdir(parents=True, exist_ok=True)
    img = work / (pack.name.replace(" ", "_") + ".img")
    if a.img:
        img = Path(a.img).resolve()
    elif a.fresh or not img.exists():
        shutil.copyfile(imgs[0], img)
    out = Path(a.out).resolve(); out.mkdir(parents=True, exist_ok=True)
    conf = out / "winrun.conf"
    conf.write_text(CONF.format(img=img, iso=isos[0], cap=out / "captures"))
    p = subprocess.Popen([str(DOSBOX), "-conf", str(conf), "-nopromptfolder", "-fastlaunch"],
                         cwd=str(out), stdout=open(out / "dosbox.log", "w"), stderr=subprocess.STDOUT)
    t0 = time.time()
    hwnd = None
    while hwnd is None and time.time() - t0 < 20:
        time.sleep(0.2); hwnd = find_window(p.pid)
    if hwnd is None:
        p.kill(); raise SystemExit("no DOSBox-X window")
    events = [(t, "shot", "") for t in (float(s) for s in a.shots.split(",") if s)]
    if a.every:
        t = a.every
        while t < a.secs:
            events.append((t, "shot", "")); t += a.every
    events += [(t, "menu", w) for t, w in timed(a.menu)] + [(t, "keys", w) for t, w in timed(a.keys)]
    events.sort()
    for t, kind, what in events:
        while time.time() - t0 < t:
            if p.poll() is not None:
                raise SystemExit("DOSBox-X exited early")
            time.sleep(0.05)
        if kind == "shot":
            name = out / ("shot_%06.1f.png" % t)
            grab(hwnd).save(name); print("shot", name.name, flush=True)
        elif kind == "menu":
            menu_command(hwnd, what)
        else:
            send_keys(hwnd, what)
    while time.time() - t0 < a.secs and p.poll() is None:
        time.sleep(0.2)
    p.kill()


if __name__ == "__main__":
    main()
