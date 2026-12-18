#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""HorrorLand script interpreter: a headless model of gb.exe's scene runner, for working out behaviour before
the C core.  Facts and addresses are in doc/formats.md ("Running a scene").

    hlvm.py run GSFDIR SCENE.gsf [--scroll X] [--ms N] [--event NAME|0xHASH@MS ...] [--click X,Y@MS ...]
                                 [--move X,Y@MS ...] [--down X,Y@MS ...] [--up X,Y@MS ...]
                                 [--shot OUT.png] [--save OUT.reg[:SLOT]]
                                 [--gvd GVDDIR] [--pcm PCMDIR] [--wav OUT.wav [--headroom DB]] [--fps N] [--trace]
        load a scene, run its start-up code, then N milliseconds of frames (ONFRAME, posted events, 66 ms
        animation ticks, draw pass: view triggers, overlay videos, sound ends), raising the given events at the
        given times; print what happened (videos, sounds, scene changes, pans, fades); optionally save the
        screen view at the end, overlay video included (needs ffmpeg), and the run's sound mix (scene sounds +
        overlay soundtracks; 6 dB headroom + soft limiter by default, --headroom 0 = the original's hard
        clipping).  GVDDIR / PCMDIR default to 'gvd' / 'pcm' folders next to GSFDIR.  --event clicks an object
        by name; --click clicks at a view position with the game's hit tests (scene objects, then the
        full-screen video's hot spots); --move puts the pointer there (hover: OVER_ / EXIT_ events; below y 475 the purse
        opens, above y 20 it closes); --down / --up press / release the button (a drag = down, move, up; the
        release raises DROP_ events); --click = down, then up a frame later.  A scene with a full-screen video (type 9, e.g. dc850r1) runs as a
        video scene: one pass per video frame, ending with the video.  --save writes the save game gb.exe would
        make at the end of the run (scene, variables, carried objects, purse) as a regedit file (tools/gbsave.py).
    hlvm.py smoke GSFDIR [FILE ...] [--list]
        start every scene and run 10 s of frames; report scripts that fail (unknown ops, bad objects);
        --list also names each scene that left and why

Timing model: the original ran its loop as fast as the PC allowed (no frame cap) with animations on a 66 ms
clock, so panning (8 px a frame) and per-frame games (ONFRAME, e.g. wack's moles) ran faster on faster PCs; here
the loop runs at a fixed 30 fps (our choice; --fps N to compare) and the 66 ms clock is kept exactly.
Sleep (op 11) advances the clock.
"""
import math, struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gsf, gvd
from gbhash import gbhash
import hltank

ANIM_MS = 66                    # gb.exe 0x411308: object lists tick every 0x42 ms
FPS = 30                        # our engine's loop rate (the developer, 10 December 2026; the original had no cap)
FRAME_MS = 1000 / FPS
ONFRAME, BACKGROUND, POINTER = gbhash('ONFRAME'), gbhash('BACKGROUND'), gbhash('POINTER')
LEAVING, DROP, OVER, EXIT = gbhash('LEAVING'), gbhash('DROP'), gbhash('OVER'), gbhash('EXIT')
TOKEN, INVTOKEN = gbhash('TOKEN'), gbhash('invTOKEN')
FONTCOUNT = gbhash('fontCOUNT')
# purse combinations (gb.exe 0x410BAC): dropping one into the purse while the other is there gives the third
COMBOS = [(gbhash('SCARAB'), gbhash('invHAND'), gbhash('invHANDSCARAB')),
          (gbhash('MAGNET'), gbhash('STRING'), gbhash('MAGNETSTRING'))]
TOKENS_VAR = 0xC000000F
# 0x442888; None = named in gb.exe but not on the disc (wv130r2, wv130r7, wv130n4).  bb200 unlocks riddle 5
# (wv130r7): the original plays nothing and the wall stays busy.  Ours skips them (as cb_vm.c): their unlock
# flags ($80000002 + k) are never set, and an old save with one set gets END_ridwall at once.
RIDWALL = ['wv130r1.gvd', None, 'wv130n3.gvd', 'wv130r5.gvd', 'wv130r6.gvd', None, 'wv130r8.gvd',
           'wv130r9.gvd', 'wv130r10.gvd', 'wv130r12.gvd', 'wv130r13.gvd', 'wv130r15.gvd', 'wv130r19.gvd',
           None, 'wv130n11.gvd', 'wv130n14.gvd', 'wv130n16.gvd', 'wv130n17.gvd', 'wv130n18.gvd']
RIDDLE_UNLOCK, NRIDDLES = 0x80000002, 13
END = gbhash('END')                     # gb.exe 0x4421A0: END_<overlay> is posted when an overlay video ends
EVENT_NAMES = {h: n for n, h in (('ONFRAME', ONFRAME), ('BACKGROUND', BACKGROUND), ('POINTER', POINTER),
                                 ('LEAVING', LEAVING), ('DROP', DROP), ('OVER', OVER), ('EXIT', EXIT))}


def s32(v):
    v &= 0xFFFFFFFF
    return v - 0x100000000 if v & 0x80000000 else v


def join(a, b):
    """gb.exe 0x41B210: the '_' name join."""
    return (a + 2 * b) & 0x7FFFFFFF


class Stop(Exception):
    """The scene is over (scene change, op21, op1F)."""


class Vars:
    """Variable store (gb.exe 0x40BD20 write / 0x40BDA0 read), shared by all scenes.  Top three bits of the
    name: 100 = bit flags, 101 = the constant itself, 110 = 32-bit ints, 111 = always 0; anything else reads
    back as the name (that is how object names travel through expressions)."""
    def __init__(self):
        self.bits = set(); self.ints = {}

    def read(self, n):
        n &= 0xFFFFFFFF; top = n & 0xE0000000
        if top == 0x80000000:
            return int((n & 0x1FFFFFFF) in self.bits)
        if top == 0xA0000000:
            return n & 0x1FFFFFFF
        if top == 0xC0000000:
            return self.ints.get(n & 0x1FFFFFFF, 0)
        if top == 0xE0000000:
            return 0
        return n

    def write(self, n, v):
        n &= 0xFFFFFFFF; top = n & 0xE0000000
        if top == 0x80000000:
            if 0 <= n - RIDDLE_UNLOCK < NRIDDLES and RIDWALL[n - RIDDLE_UNLOCK] is None:
                v = 0                                   # ours: no video, no riddle
            (self.bits.add if v else self.bits.discard)(n & 0x1FFFFFFF)
        elif top == 0xC0000000:
            self.ints[n & 0x1FFFFFFF] = s32(v) if isinstance(v, int) else v


class MSRand:
    """MSVC rand(): seed * 214013 + 2531011, bits 16-30."""
    def __init__(self, seed=1):
        self.s = seed

    def __call__(self):
        self.s = (self.s * 214013 + 2531011) & 0xFFFFFFFF
        return (self.s >> 16) & 0x7FFF


class Script:
    def __init__(self, d, o, start=True):
        self.d = d
        ents, self.cs, self.cl = gsf.script(d, o)
        self.entries = {0: 0} if start else {}
        self.entries.update({h: off for h, off in ents})


class Scene:
    """A loaded .gsf: script + type-8 scene + live copies of its objects."""
    def __init__(self, path, scroll=0):
        d = open(path, 'rb').read()
        self.name = os.path.basename(path)
        objs = gsf.walk(d)
        sc = [o for o in objs if o and o['type'] == 0x15]
        self.script = Script(d, sc[0]['at']) if sc else None
        # a top-level type 9 object is a full-screen video player (gb.exe loader 0x41E2F0): a "video scene"
        vids = [o['file'] for o in objs if o and o['type'] == 9]
        self.video = vids[0] if vids else None
        pic = [o for o in objs if o and o['type'] == 8][0]
        self.pic = dict(pic)
        self.objs = []
        for c in pic['children']:
            o = dict(c); o['x'], o['y'] = gsf.pos(c)[:2]
            init_object(o)
            self.objs.append(o)
        self.pic['children'] = self.objs           # draw order = list order
        # type 0x0B link table: a uses b's pictures / frames / sound (gsf.link)
        gsf.link(objs, self.find)
        # the scroll range is the picture width less 640 (0x405742); a wrapping picture (+0x58: its last 640
        # columns repeat its first) goes round by that range, keeping the scroll in (0, range]; others stop
        self.range = max(pic['w'] - SCREEN_W, 0)
        self.wrap = bool(pic['f58'] and self.range)
        self.scroll = 0
        self.set_scroll(scroll)

    def set_scroll(self, s):
        """0x404F80 (a negative scroll leaves it as it is)."""
        if s < 0:
            return
        if self.wrap:
            s = self.range if s == 0 else (s - 1) % self.range + 1   # the original's s - R / s + R, in range
        else:
            s = min(s, self.range)
        self.scroll = s

    def scroll_by(self, dx):
        """0x405070: returns the distance moved."""
        R, s = self.range, self.scroll
        if not dx:
            return 0
        if s + dx >= R:
            if self.wrap: s -= R
            else: dx = R - s
        if s + dx <= 0:
            if self.wrap: s += R
            else: dx = -s
        self.scroll = s + dx
        return dx

    def find(self, h):
        for o in self.objs:
            if o['f24'] == h:
                return o
        return None


def init_object(o):
    """Runtime fields; type 2 starts its sequence 0 at load (gb.exe 0x41AD90 -> 0x41AEF0)."""
    o['f0c_orig'] = o['f0c']
    if o['type'] == 2:
        o['cur'] = s32(o['f50']); o['ticks'] = o['f68']; o['count'] = o['f70']; o['seq'] = 0
        if o['a']:                          # also with no frames of its own (flag 4): a link may give it some
            start_seq(o, 0)
    elif o['type'] in (3, 5):
        o['cur'] = 0
    elif o['type'] == 0x0E:                 # the rope's constructor (0x40C860)
        o['rope'] = {'len': 348, 'cur': 0, 'slack': 0, 'hx': 320, 'hy': 240, 'ax': 320, 'tx': 320, 'ty': 140}


def rope_sqrt(v):
    """fsqrt then _ftol (0x436790: fistp to 64 bits, low half): truncated; a negative gives NaN -> 0."""
    return 0 if v < 0 else int(math.sqrt(v))


def cdiv2(a):
    return -((-a) // 2) if a < 0 else a // 2


def rope_tick(o):
    """The rope's 66 ms tick (vfunc +0x28, 0x40C9E0); see cb_vm.c rope_tick."""
    r = o['rope']
    hx, hy, ax = r['hx'], r['hy'], r['ax']
    d = rope_sqrt((hx - ax) ** 2 + hy * hy)
    r['cur'] -= 10
    if r['cur'] <= d:
        r['cur'] = d
    slack = r['slack'] = r['len'] - r['cur']
    if ax - 40 > hx and ax > 86:
        r['ax'] = ax - 5
    elif ax + 40 < hx and ax < 554:
        r['ax'] = ax + 5
    if slack < 0:
        old = r['ax']
        e = rope_sqrt(r['len'] ** 2 - hy * hy)
        r['ax'] = hx + e if hx < old else hx - e
        r['tx'] += cdiv2(r['ax'] - old)
        r['cur'] = r['len']; r['slack'] = 0
    ax = r['ax']
    s2 = r['slack'] ** 2
    while True:
        tx = r['tx']
        if tx - 5 > ax:
            r['tx'] = tx - 2
        elif tx + 5 < ax:
            r['tx'] = tx + 2
        dx = ax - r['tx']
        r['ty'] = rope_sqrt(s2 - dx * dx)
        if r['ty'] + 5 >= abs(dx):
            break


def start_seq(o, i):
    """gb.exe 0x41AEF0: sequence entry = (frame, ticks - 1, next, dx, dy, event lo, event hi)."""
    if not o['a']:
        o['seq'] = i; return
    if i >= len(o['a']) or i < 0:
        i = 0
    o['seq'] = i
    e = o['a'][i]
    fr = struct.unpack('<h', struct.pack('<H', e[0]))[0]
    o['cur'] = min(fr, len(o['frames']) - 1)
    o['ticks'] = struct.unpack('<h', struct.pack('<H', e[1]))[0] + 1
    o['count'] = 0


def sync_pos(o):
    o['f0c'] = struct.unpack('<I', struct.pack('<hh', o['x'], o['y']))[0]


class Overlay:
    """A type 4 object's video (gb.exe player object at obj+0x50).  The decoder thread waits the header's
    milliseconds a frame (+0x34, 66 = ~15 fps; 0x41C7C0); each frame's object block (0x41C8D0) posts its type 6
    names at once and hands its script to the object, which runs it in the next draw pass (0x409260)."""
    def __init__(self, path):
        self.path = path
        self.d = open(path, 'rb').read()
        self.g = gvd.parse(self.d)
        # gb.exe 0x423720 / 0x423610: a header value of 66 means exactly 15 fps (the 66 ms timer is kept locked
        # to 1000/15 ms by skipping ticks); any other value is used as is, unlocked (71 in two silent files)
        self.ms = 1000 / 15 if self.g['ms'] in (0, 66) else self.g['ms']
        self.cur = -1; self.t0 = 0.0; self.f0 = 0; self.paused = None; self.script = None; self.running = False

    def start(self, t, frame):
        """0x41DFF0 / 0x41DC40: run from `frame` (negative = 0)."""
        self.f0 = min(max(frame, 0), self.g['n'] - 1); self.t0 = t; self.cur = self.f0 - 1
        self.paused = None; self.running = True

    def audio(self, frame):
        """The video's sound from `frame` on: the preload then each chunk's audio, one stream (22050 Hz u8),
        entered at the audio of the frames before `frame` (for the --wav mix; not timed against gb.exe's own
        audio stream, which runs on its own clock)."""
        g = self.g
        if not hasattr(self, '_audio'):
            pre = self.d[g['preload'][0]:g['preload'][0] + g['preload'][1]]
            # no preload = no WAVEFORMAT: gb.exe makes no sound buffer and drops the frames' audio (0x41D9F2,
            # 0x41C7DE); the maze-entrance videos (wv220r1 ...) carry a track the original never plays
            parts = [gvd.buf(self.d, c)[c['audio'][0]:c['audio'][0] + c['audio'][1]] if g['preload'][1] else b''
                     for c in g['chunks']]
            self._audio = pre + b''.join(parts); self._start = [0]
            for p in parts:
                self._start.append(self._start[-1] + len(p))
        return self._audio[self._start[min(frame, len(self._start) - 1)]:]

    def position(self, t):
        if self.paused is not None:
            t = self.paused
        return self.f0 + int((t - self.t0) / self.ms)


class FullVideo(Overlay):
    """The full-screen video of a video scene (type 9 player, game +0x80).  Each frame's object block
    (0x41C8D0) replaces the hot-spot list (player +0x14: its type 0x11 objects, positions in view
    coordinates) and hands over its type 0x15 script (player +0x18), which the scene loop runs once from the
    start (0x411A66) and which also gets first go at every event (0x4108A0)."""
    def __init__(self, path):
        super().__init__(path)
        self.hotspots = []; self.script = None; self.pending = False

    def deliver(self, vm, upto):
        while self.cur < min(upto, self.g['n'] - 1):
            self.cur += 1
            c = self.g['chunks'][self.cur]
            if not c['z']:
                continue
            blk, objs = gvd.objects(self.d, c)
            self.hotspots = []; self.script = None
            for ob in objs:
                if ob['type'] == 6:
                    vm.post(ob['f24'], 'from video frame %d' % self.cur)
                elif ob['type'] == 0x15:
                    self.script = Script(blk, ob['at'], start=False); self.pending = True
                elif ob['type'] != 9:
                    o = dict(ob); o['x'], o['y'] = gsf.pos(ob)[:2]; o['frame'] = self.cur
                    self.hotspots.append(o)


def point_in_poly(pts, px, py):
    """gb.exe 0x4032B0's even-odd test: points are u32 = u16 x | u16 y << 16, relative to the rectangle; an
    edge counts when py lies in [y1, y2) either way round, and its crossing x = x1 + (x2 - x1) * (py - y1) /
    (y2 - y1) (C division, towards 0) is greater than px."""
    inside = False; n = len(pts)
    for i in range(n):
        x1, y1 = pts[i] & 0xFFFF, pts[i] >> 16
        x2, y2 = pts[(i + 1) % n] & 0xFFFF, pts[(i + 1) % n] >> 16
        if (py < y1) == (py < y2) or y1 == y2:
            continue
        num = (x2 - x1) * (py - y1); den = y2 - y1
        q = abs(num) // abs(den) * (1 if (num >= 0) == (den > 0) else -1)
        if q + x1 > px:
            inside = not inside
    return inside


STREAM_RING, STREAM_CHUNK, STREAM_TICK = 44100, 0x2000, 250     # gb.exe 0x41BEF5, 0x41BE2C, 0x41BAC3


def stream_output(data, ring, rate):
    """What a non-looping streamed sound (type 0x19) really plays: gb.exe keeps a 2 s DirectSound ring
    (STREAM_RING bytes, playing looped), filled 8 KB at a time from the .PCM file on a 250 ms timer (fill
    0x41BDB0, read 0x41BCF0), only when the writer is at least 8 KB behind the play cursor.  At the end of the
    file it pads the rest of the chunk with silence (0x80), sets flag 8 and switches the buffer to play once,
    so it stops at the next end of the ring: up to 2 s of silence and old ring data after the file, or the
    file's tail cut off if the writer was a lap ahead.  `ring` is the object's bytearray (kept between plays,
    as the real buffer is).  Returns the bytes played, in order, and how many had played when flag 8 was set."""
    out = bytearray(); rp = 0; w = 0; once = False; stop_at = None; once_at = None
    def fill(p):
        nonlocal rp, w, once
        if (p > w and p < w + STREAM_CHUNK) or (p <= w and STREAM_RING + p < w + STREAM_CHUNK):
            return
        parts = [(w, min(STREAM_CHUNK, STREAM_RING - w))]
        if parts[0][1] < STREAM_CHUNK:
            parts.append((0, STREAM_CHUNK - parts[0][1]))
        for off, n in parts:
            r = max(0, min(n, len(data) - rp))
            ring[off:off + r] = data[rp:rp + r]; rp += r
            if r < n:
                if not once and w + r > p:
                    once = True                          # Play(0, 0, 0): stop at the end of the ring
                ring[off + r:off + n] = b'\x80' * (n - r)
            w += n
        if w >= STREAM_RING:
            w -= STREAM_RING
    fill(0); fill(0)                                     # 0x41BA95: two fills before Play
    played = 0; t = 0
    while played < len(data) + 4 * STREAM_RING:
        t += STREAM_TICK
        upto = int(t * rate / 1000)
        if once and stop_at is None:
            stop_at = (played // STREAM_RING + 1) * STREAM_RING; once_at = played
        if stop_at is not None:
            upto = min(upto, stop_at)
        while played < upto:
            p = played % STREAM_RING; n = min(upto - played, STREAM_RING - p)
            out += ring[p:p + n]; played += n
        if stop_at is not None and played >= stop_at:
            break
        fill(played % STREAM_RING)
    return bytes(out), once_at


class Sound:
    """A sound object's state.  Type 0x18 (gb.exe 0x405C80 play, 0x405D40 stop, 0x405DA0 toggle, 0x405CF0 /
    0x405D10 pause / resume, 0x405AE0 draw pass) is one static DirectSound buffer; type 0x19 (0x41BA20,
    0x41BB90, 0x41BB00 / 0x41BB40, 0x41BBC0) streams a .PCM file through a ring (stream_output).  `playing`
    is the object's 0x80 flag; `hw` is whether the DirectSound buffer itself is playing.  Every stretch of
    sound is kept as a segment (start ms, bytes, rate, gain, loop, cut ms) for the --wav mix."""
    def __init__(self, o, data, rate):
        self.o = o; self.data = data or b''; self.rate = rate
        self.gain = 10 ** (s32(o.get('f38', 0)) / 2000)   # +0x38: SetVolume, hundredths of a dB
        self.playing = False; self.paused = False; self.loop = False; self.flag8_at = None
        self.ring = bytearray(b'\x80' * STREAM_RING)
        self.seg = None; self.segs = []

    def _open(self, t, src, loop):
        self._cut(t)
        self.seg = [t, src, self.rate, self.gain, loop, None]; self.segs.append(self.seg)

    def _cut(self, t):
        if self.seg and self.seg[5] is None:
            self.seg[5] = t
        self.seg = None

    def end_time(self):
        """When the open segment stops by itself (None = never)."""
        s = self.seg
        if not s or s[4]:
            return None if s else 0
        return s[0] + len(s[1]) * 1000 / s[2]

    def hw(self, t):
        e = self.end_time()
        return self.seg is not None and (e is None or t < e)


class VM:
    def __init__(self, gsfdir, trace=False, seed=1, gvddir=None, pcmdir=None, fps=FPS):
        self.frame_ms = 1000 / fps
        self.on_frame = None                     # hook(vm) after each drawn frame, pan steps included
        if gvddir is None:                       # default: a 'gvd' folder next to the .gsf folder
            sib = os.path.join(os.path.dirname(os.path.abspath(gsfdir)), 'gvd')
            gvddir = sib if os.path.isdir(sib) else gsfdir
        if pcmdir is None:                       # streamed sounds' .PCM files: a 'pcm' folder next to it
            sib = os.path.join(os.path.dirname(os.path.abspath(gsfdir)), 'pcm')
            pcmdir = sib if os.path.isdir(sib) else gsfdir
        self.gvddir = gvddir; self.pcmdir = pcmdir; self.sounds = []
        self.mgr = {'client': None, 'prio': 0, 'timer': False}     # sound manager 0x445278
        self.dir = gsfdir; self.vars = Vars(); self.rand = MSRand(seed)
        self.t = 0.0; self.next_anim = ANIM_MS
        self.log = []; self.trace = trace
        self.scene = None; self.held = None; self.queue = []
        self.tank_spot = 0; self.tank_keys = 0   # the tank's respawn counter (global 0x442C04) and held keys
        self.pointer_obj = None                  # the scene's POINTER object, held when nothing else is (+0x18)
        self.saved_flags = 0                     # the held object's own flags (+0x2C)
        self.purse = None                        # inventory list (+0x24): purse.gsf, loaded once
        self.view = None                         # view list (+0x20): the scene, or the purse while it is open
        self.inv_enabled = 0                     # +0x58: the purse may open
        self.up_pending = None                   # a --click's button-up, delivered the frame after
        self.carried = []                        # flag-0x2000 objects on their way to the next scene (+0x1C)
        self.hover = 0; self.pointer = None    # name under the pointer (game +0x30); pointer (x, y) or None
        self.fade_kind = self.fade_count = self.fade_off = self.fade_shake = 0   # op 14 (list +0x38..+0x40)

    def say(self, *a):
        line = '%8.0f ms  %s' % (self.t, ' '.join(str(x) for x in a))
        self.log.append(line)
        print(line)

    # --- scene ------------------------------------------------------------------------------------------
    def path(self, name):
        for f in os.listdir(self.dir):
            if f.lower() == name.lower():
                return os.path.join(self.dir, f)
        raise FileNotFoundError(name)

    def load(self, name, scroll=0):
        first = self.scene is None
        # 0x40F2E0 (unload): only a held item (not the pointer) stays held into the next scene
        held = None if first or self.held is self.pointer_obj else self.held
        self.leave_scene()
        if self.scene is not None:               # the unload's vfunc +0x38(1): overlays stop (0x409580)
            for o in list(self.scene.objs):
                if o['type'] == 4:
                    self.overlay_stop(o)
        self.scene = Scene(self.path(name), scroll)
        self.player = None
        self.say('scene', self.scene.name, 'scroll', self.scene.scroll)
        self.purse_load()
        if first and name.lower() != 'entry.gsf':
            self.carry_hand()
        # 0x40F520: the view is the scene; its POINTER object becomes the default (flag 0x1000, top of the
        # list); an object still held from the last scene stays held (the default hides), else the default is
        # held; the purse may open unless this is a video scene (+0x58 = no player)
        sc = self.view = self.scene
        p = sc.find(POINTER)
        if p:
            p['flags'] |= 0x1000
            self.to_top(sc, p)
        self.pointer_obj = p
        if held:
            self.to_top(sc, held)
            if p and p is not held:
                p['flags'] |= 2
            self.held = held
        else:
            self.held = p
        # 0x40F730: carried objects replace same-named ones (taking over as held / default), on top; hidden in
        # a video scene
        for c in self.carried:
            ex = next((o for o in sc.objs if o['f24'] == c['f24'] and o is not c), None)
            if ex:
                if self.held is ex:
                    self.held = c; c['flags'] &= ~2
                if self.pointer_obj is ex:
                    self.pointer_obj = c
                sc.objs.remove(ex)
            self.to_top(sc, c)
            if sc.video:
                c['flags'] |= 2
        self.carried = []
        # 0x40F7AF: no default yet (no POINTER of the scene's own) and no video: the carried hand becomes the
        # default, and is held unless an item is; the default goes on top
        if self.pointer_obj is None and not sc.video:
            self.pointer_obj = sc.find(POINTER)
            if self.held is None:
                self.held = self.pointer_obj
        if self.pointer_obj:
            self.to_top(sc, self.pointer_obj)
        self.inv_enabled = 0 if sc.video or not self.purse else 1
        if self.scene.video:
            path = self.find_gvd(self.scene.video)
            if path:
                self.player = FullVideo(path)
                self.say('video scene: full-screen video', os.path.basename(path))
            else:
                self.say('video scene: video', self.scene.video, 'not found')
        self.fade_kind = self.fade_count = self.fade_off = self.fade_shake = 0   # a new list, its own palette
        self.scene_change()
        self.raise_event(0)                      # start-up code (gb.exe 0x4119B0)
        if self.player and self.pointer_obj is None and self.held is not None:
            self.held['flags'] |= 2              # 0x4119E6: a video scene without a default hides the held item
        if self.player:                          # 0x411A21: play from frame 0, the game as the clock's client
            self.player.start(self.t, 0); self.mgr_start(self.player, 2)
            self.player_obj = {'ov': self.player}
            self.overlay_sound(self.player_obj, 0)

    # --- events ------------------------------------------------------------------------------------------
    def raise_event(self, h):
        """gb.exe 0x4108A0: run handler h in the full-screen video's current script (player +0x18), then in
        the scene's; True if either had it."""
        done = False
        p = getattr(self, 'player', None)
        if p and p.script and h and h in p.script.entries:
            if self.trace:
                self.say('event', EVENT_NAMES.get(h, gsf.name(h)), '(video script)')
            self.run(p.script, p.script.entries[h]); done = True
        s = self.scene.script
        if s is None or h not in s.entries:
            return done
        if self.sunglasses_covered(h):
            self.say('sunglasses on a covered statue: kept (ours)')
            return done
        if self.trace and h:
            self.say('event', EVENT_NAMES.get(h, gsf.name(h)))
        self.collapse_recoil(h)
        try:
            self.run(s, s.entries[h])
        finally:
            self.recoil_hold = None
        return True

    def sunglasses_covered(self, h):
        """Our fix, not the original's (asked for by the developer, 12 December 2026; Microsoft KB Q158339; as
        cb_vm.c).  hp340's sunglasses drops (#56D1EE5E/5F left statue, #56D1EE60/61 right) remove the pair
        before checking whether that statue is already covered ($80000087 / $80000088), so a second pair was
        destroyed and the scarab refused for good.  Ours skips the drop: the pair stays in the hand."""
        if h in (0x56D1EE5E, 0x56D1EE5F):
            return bool(self.vars.read(0x80000087))
        if h in (0x56D1EE60, 0x56D1EE61):
            return bool(self.vars.read(0x80000088))
        return False

    def collapse_recoil(self, h):
        """Our fix, not the original's (asked for by the developer, 12 December 2026; as cb_vm.c).  vk700: at the
        ceiling's collapse (#059BA3C2) the mummy #554D4DA6 always recoils from the torch.  In gb.exe that needs
        a torch click in the ~130 ms between the third hit and the collapse; otherwise it is attacking.  It goes
        into its in-place push #56E1E70F (a37-a52, frames 0-15), from the frame it is on if already being
        pushed, else from 0; while the collapse runs its ticks stop and the pan sets its frame by how far the
        pan has got (recoil_step), so the recoil plays once and ends with the pan."""
        if h != 0x059BA3C2:
            return
        m = self.scene.find(0x554D4DA6)
        if not m or m['type'] != 2:
            return
        self.recoil_hold = m
        q = m['seq']
        f = q - 21 if 21 <= q <= 36 else q - 37 if 37 <= q <= 52 else 0
        self.anim_named(m, 0x56E1E70F)
        start_seq(m, 37 + f)
        self.recoil_from = f
        if self.trace:
            self.say('anim #554D4DA6 -> #56E1E70F frame %d at the collapse, slowed to the pan (our fix)' % f)

    def recoil_step(self, left, total):
        """The pan's part of collapse_recoil: frame from + (15 - from) x the share of the way done."""
        m = getattr(self, 'recoil_hold', None)
        if m is None or total <= 0:
            return
        if left > total:                        # past the target round the wrap
            left = 0
        f = min(15, self.recoil_from + int((15 - self.recoil_from) * (total - left) / total + 0.5))
        if m['seq'] != 37 + f:
            start_seq(m, 37 + f)

    # --- clicks at a position (gb.exe 0x410CF9 with the hit tests below) -------------------------------------
    def hit(self, o, x, y, scrolled=True):
        """Object vfunc 0x2C: does the view point (x, y) hit o?  Type 0x11 (0x4032B0): its screen rectangle,
        then an even-odd test against its polygon (u16 x, u16 y points relative to the rectangle).  Sprites
        (0x401810; types 1, 2, 3, 5, 0C): the rectangle, then the current picture's opaque pixels (no picture:
        the whole rectangle).  Overlays (0x4091E0): the rectangle (then the matte, not modelled).  Types 0D/0E:
        the rectangle.  Triggers and sounds: never."""
        t = o['type']
        if t in (6, 0x18, 0x19, 9, 0x0B, 0x15, 0x16):
            return False
        pic = gsf.current_picture(o) if t in (1, 2, 3, 5, 0x0C) else None
        if t == 0x11:                            # 0x41A410(.., 0): position + box size (+0x10), not the rect
            l, tp = 0, 0; r, b = gsf.pos(o)[2:]
        else:
            l, tp, r, b = pic[0] if pic else o['rect']
        sx = self.screen_x(o) if scrolled else o['x']     # the video's hot spots are tested at scroll 0
        L, T, R, B = sx + l, o['y'] + tp, sx + r, o['y'] + b
        if not (L <= x < R and T <= y < B):
            return False
        if t == 0x11:
            return point_in_poly(o['list'], x - L, y - T)
        if pic and pic[1]:
            w, h = r - l, b - tp
            try:
                _, mask = gsf.decode_sprite(pic[1], w, h, o['flags'])
            except Exception:
                return True
            return bool(mask[(y - T) * w + (x - L)])
        return True

    def hit_scene(self, x, y, lst=None):
        """0x4051D0: the last object in draw order that is hit; skips the held object and objects with flags
        2 (hidden) or 0x4000 (not clickable).  In the strips above and below the scene picture only flag-0x1000
        objects (inventory items) count.  Points are screen coordinates."""
        # list +0x10 = 480, +0x20 = the scene picture's height (loader 0x4055EA reads width, height into
        # +0x1C / +0x20): inside the picture iff half <= y <= height + half.  A video scene has no picture
        # (height 0), so only row 240 is "inside": there only flag-0x1000 objects can be hit, and clicks
        # fall through to the video's hot spots
        lst = lst or self.view or self.scene
        pic_h = lst.pic.get('h') or 0
        half = (SCREEN_H - pic_h) >> 1
        edge = y < half or y > pic_h + half
        found = None
        for o in lst.objs:
            if o is self.held or o['flags'] & 0x4002 or (edge and not o['flags'] & 0x1000):
                continue
            if self.hit(o, x, y, scrolled=lst is self.scene):
                found = o
                if o['type'] == 0x0E:       # the rope's hit test (0x40C970) keeps the point as its hand
                    o['rope']['hx'] = x - (self.screen_x(o) if lst is self.scene else o['x'])
                    o['rope']['hy'] = y - o['y']
                elif o['type'] == 0x0D:     # the tank's hit test (0x4159D0) steers by the point
                    self.tank_of(o).mouse(x - (self.screen_x(o) if lst is self.scene else o['x']), y - o['y'])
        return found

    def click_at(self, x, y):
        """Button down at view position (x, y) (WM_LBUTTONDOWN -> 0x410900): with the purse open, the purse's
        own rules (purse_click); else the view's hit test, then the full-screen video's hot spots (0x41CAC0:
        the last of the current list that is hit); then as click()."""
        self.pointer = (x, y)
        if self.purse and self.view is self.purse:
            self.purse_click(x, y)
            return
        o = self.hit_scene(x, y)
        if o is None and getattr(self, 'player', None):
            for h in self.player.hotspots:
                if self.hit(h, x, y, scrolled=False):
                    o = h
        self.say('click at', (x, y), '->', gsf.name(o['f24']) if o and o['f24'] else 'background')
        self.click(o['f24'] if o and o['f24'] else None)

    def click(self, target=None):
        """gb.exe 0x410CF9: HELD_TARGET then TARGET; on the background HELD_BACKGROUND then BACKGROUND."""
        held = self.held['f24'] if self.held else 0
        if target:
            if held and self.raise_event(join(held, target)):
                return
            self.raise_event(target)
        else:
            if held and self.raise_event(join(held, BACKGROUND)):
                return
            self.raise_event(BACKGROUND)

    def drop_at(self, x, y):
        """Button up (WM_LBUTTONUP -> 0x410DB0), not while the purse is open: on a named object (scene, else
        the video's hot spots) raise DROP_target, then held_(DROP_target) and held_DROP, each only while the
        same object is still held."""
        self.pointer = (x, y)
        if self.purse and self.view is self.purse:
            return
        o = self.hit_scene(x, y)
        if o is None and getattr(self, 'player', None):
            for h in self.player.hotspots:
                if self.hit(h, x, y, scrolled=False):
                    o = h
        if not o or not o['f24']:
            return
        held = self.held['f24'] if self.held else 0
        e = join(DROP, o['f24'])
        self.say('drop at', (x, y), 'on', gsf.name(o['f24']), 'holding', gsf.name(held) if held else 'nothing')
        self.raise_event(e)
        if (self.held['f24'] if self.held else 0) != held:
            return
        self.raise_event(join(held, e))
        if (self.held['f24'] if self.held else 0) != held:
            return
        self.raise_event(join(held, DROP))

    # --- the held object and the purse (inventory) ----------------------------------------------------------
    @staticmethod
    def to_top(lst, o):
        """0x4052A0 + 0x405300: take o out of the list and append it (drawn last, hit first)."""
        if o in lst.objs:
            lst.objs.remove(o)
        lst.objs.append(o)

    @staticmethod
    def unlist(lst, o):
        if lst and o in lst.objs:
            lst.objs.remove(o)

    def overlay_stop(self, obj):
        """0x409580 (vfunc +0x38): stop an overlay video, its sound and its hold on the sound timer; op 07,
        and the unload (0x40F2E0) for every overlay of the scene left."""
        if obj.get('ov'):
            obj['ov'].running = False; obj['ov'].script = None
            self.overlay_sound(obj)
            self.mgr_stop(obj, True)             # 0x41D350: stop and release the sound timer
        if obj.get('playing'):
            self.say('overlay video', gsf.name(obj['f24']), 'stop')
        obj['playing'] = False

    def leave_scene(self):
        """0x40F6B0: flag-0x2000 objects other than the held and default ones leave the scene for the next;
        the default pointer always goes too."""
        sc = self.scene
        if sc is None:
            return
        for o in list(sc.objs):
            if o['flags'] & 0x2000 and o is not self.held and o is not self.pointer_obj:
                sc.objs.remove(o); self.carried.append(o)
        p = self.pointer_obj
        if p:
            self.unlist(sc, p); self.unlist(self.purse, p); self.carried.append(p)

    def carry_hand(self):
        """A run that does not start at entry.gsf: carry in entry.gsf's hand (its POINTER, flagged 0x2000 by
        entry's start-up), as the game would have."""
        try:
            e = Scene(self.path('entry.gsf'))
        except FileNotFoundError:
            return
        h = e.find(POINTER)
        if h:
            h['flags'] |= 0x2000
            self.carried.append(h)

    def purse_load(self):
        """0x40F3E3: the first scene loads purse.gsf as the inventory list, every item hidden; fontCOUNT is not
        clickable (0x4000)."""
        if self.purse is not None:
            return
        try:
            self.purse = Scene(self.path('purse.gsf'))
        except FileNotFoundError:
            self.purse = False
            return
        for o in self.purse.objs:
            o['flags'] |= 2
        fc = self.purse.find(FONTCOUNT)
        if fc:
            fc['flags'] |= 0x4000

    def take(self, o):
        """Hold o: the old held object hides, o's flags are saved, it becomes screen-fixed (1) and an inventory
        item (0x1000) and goes to the top of the scene list (op 18, 0x4101DC)."""
        if self.held:
            self.held['flags'] |= 2
        self.saved_flags = o['flags']
        o['flags'] |= 0x1001
        self.held = o

    def stow(self):
        """0x40F850: the held object (unless it is the pointer) gets its flags back and goes into the purse,
        shown; the pointer is held again, shown, on top of the view list."""
        h, p = self.held, self.pointer_obj
        if h is p or h is None:
            return False
        h['flags'] = self.saved_flags
        self.unlist(self.scene, h)
        if self.purse:
            self.to_top(self.purse, h)
        h['flags'] &= ~2
        self.held = p
        if p:
            p['flags'] &= ~2
            self.to_top(self.view or self.scene, p)
        self.say('purse: put', gsf.name(h['f24']))
        return True

    def stamp(self, o):
        """Op 0E (0x4049B0 -> vfunc +0x1C, 0x4021D0): paint o's current picture into the scene's background
        (its screen rectangle at scroll 0, y less the picture's top), whatever o's own flags, and again one wrap
        width on if it starts left of 640 (the repeated end of a wrapping picture).  Its opaque pixels only
        (shadow pixels are not drawn by our views either)."""
        pic = gsf.current_picture(o); sc = self.scene.pic
        if pic is None or not sc.get('pixels'):
            return
        (l, t, r, b), data = pic
        w, h = sc['w'], sc['h']
        if not isinstance(sc['pixels'], bytearray):
            sc['pixels'] = bytearray(sc['pixels'])
        px, m = gsf.decode_sprite(data, r - l, b - t, o['flags'])
        ww = self.scene.range if self.scene.wrap else 0
        x0 = o['x'] + l; y0 = o['y'] + t - (SCREEN_H - h) // 2
        if ww and o['x'] + r < 0 and x0 + ww < SCREEN_W:
            x0 += ww
        for x0 in ((x0, x0 + ww) if ww and x0 < SCREEN_W else (x0,)):
            for yy in range(b - t):
                y = y0 + yy
                if not 0 <= y < h:
                    continue
                for xx in range(r - l):
                    x = x0 + xx
                    if m[yy * (r - l) + xx] == 1 and 0 <= x < w:
                        sc['pixels'][y * w + x] = px[yy * (r - l) + xx]
        self.say('stamp', gsf.name(o['f24']), 'into the background') if self.trace else None

    def fade(self, mode):
        """Op 14 (0x404CC0): a palette effect for some ticks.  Mode 1 red (grey level in red, 8 ticks), 2 dark red
        (green and blue 0x21, 10 ticks, shaking), 3 red (12, shaking), 4 brighter (x (r+g+b)/2+100 %, 10), 5 the
        colours as they are (14, shaking); 0 ends it at once.  Other modes: as 3."""
        mode = s32(mode)
        if mode == 0:
            if self.fade_count:
                self.fade_kind = self.fade_count = self.fade_off = self.fade_shake = 0
            return
        kind, count, shake = {1: (1, 8, 0), 2: (2, 10, 1), 4: (4, 10, 0), 5: (None, 14, 1)}.get(mode, (1, 12, 1))
        if kind is not None:
            self.fade_kind = kind
        self.fade_count, self.fade_shake = count, shake

    def fade_tick(self):
        """0x404920, each animation tick: count down; at 0 the colours come back and the picture goes back to
        its place; while shaking the background moves by the count, up and down in turn."""
        if not self.fade_count:
            return
        self.fade_count -= 1
        if not self.fade_count:
            self.fade_kind = self.fade_off = 0
        elif self.fade_shake:
            self.fade_off += self.fade_count if self.fade_off < 0 else -self.fade_count

    def anim_named(self, o, name):
        """Type 2 vfunc +0x34 (0x41B1B0): start the animation named `name` (table b); none named 0 = sequence 0."""
        for e in o['b']:                            # (name lo, name hi, first sequence entry)
            if (e[0] | e[1] << 16) == (name & 0xFFFFFFFF):
                start_seq(o, e[2]); return
        if name & 0xFFFFFFFF == 0:
            start_seq(o, 0)

    def scene_change(self):
        """Between scenes (0x411B08, the scene loop's end, which runs after a goto has put the next scene in;
        then 0x41186B, as the unload set game +0x34; then 0x411976, the next loop's start): the default pointer
        is shown, the mouse goes to the middle of the screen (SetCursorPos) with the held object there, the
        default pointer restarts its animation 0 (its normal look) and nothing is hovered; then the held object
        is shown.  (We show the default pointer only when it is what's held; with an item held the original
        would show both, not checked.)"""
        p, h = self.pointer_obj, self.held
        if p is not None and h in (None, p):
            p['flags'] &= ~2
        if self.pointer is not None:
            self.pointer = (320, 240)
        if h is not None:
            self.place(h, 320, 240, 0)
        if p is not None and p['type'] == 2:
            self.anim_named(p, 0)
        self.hover = 0
        if h is not None:
            h['flags'] &= ~2

    def place(self, o, x, y, how=0):
        """0x41A340: put o's box at (x, y); how 4/8 = x is the left/right edge, 1/2 = y is the top/bottom
        edge, else the centre."""
        w, h = gsf.pos(o)[2:]
        o['x'] = x if how & 4 else x - w if how & 8 else x - (w >> 1)
        o['y'] = y if how & 1 else y - h if how & 2 else y - (h >> 1)
        sync_pos(o)

    def purse_slide(self, opening):
        """0x40FB40 / 0x40FCF0: the purse and the scene, stacked, slide up (or back down) 30 px a drawn frame,
        the held object kept at the pointer, the edge scroll run each frame; no ticks in the loop.  Opening
        counts by the purse's height, closing by the scene's (11 frames for 348 rows).  An opening turns back
        while the pointer is above y 420 in its first 180 px; back at the start it gives up.  Otherwise the
        held object and the pointer move into the new view list.  self.slide = how far the purse has risen."""
        hp = self.purse.pic.get('h') or 0
        h = hp if opening else (self.scene.pic.get('h') or 0)
        steps = 0; done = 30; step = 30
        self.slide = 0 if opening else hp
        while h > done and done > 0:
            self.slide += step if opening else -30
            if self.held is not None and self.pointer is not None:
                self.place(self.held, self.pointer[0], self.pointer[1], 0)
            if opening and self.pointer is not None:
                step = -30 if self.pointer[1] < 420 and done <= 180 else 30
            done += step if opening else 30
            steps += 1
            self.t += self.frame_ms
            if self.on_frame:
                self.on_frame(self)
            self.edge_scroll()
        self.slide = None
        if done <= 0:
            self.say('purse turns back (%d frames)' % steps)
            return
        new = self.purse if opening else self.scene
        for o in (self.held, self.pointer_obj):
            if o is not None:
                self.unlist(self.view, o)
                if o not in new.objs:
                    new.objs.append(o)
        self.view = new
        self.say('purse', 'opens' if opening else 'closes', '(%d frames)' % steps)

    def purse_pass(self):
        """0x411631, each pass after hover: pointer below y 475 opens the purse (if +0x58), above y 20 closes
        it.  Opening first updates the token items from the token count (variable 0xC000000F): fontCOUNT shows
        the count (hidden at 0); the single TOKEN shows when 2 or more are left (unless one is in the hand,
        which counts as taken); the pile invTOKEN shows when any are left."""
        if not self.purse or self.pointer is None or not self.inv_enabled:
            return
        y = self.pointer[1]
        if y > 475 and self.view is not self.purse:
            n = s32(self.vars.read(TOKENS_VAR))
            fc = self.purse.find(FONTCOUNT)
            if fc:
                if n == 0:
                    fc['flags'] |= 2
                else:
                    fc['text'] = '%d' % n; fc['flags'] &= ~2
            if self.held and self.held['f24'] == TOKEN:
                n -= 1
            else:
                tk = self.purse.find(TOKEN)
                if tk:
                    tk['flags'] = tk['flags'] | 2 if (n & 0xFFFFFFFF) <= 1 else tk['flags'] & ~2
            pile = self.purse.find(INVTOKEN)
            if pile:
                pile['flags'] = pile['flags'] | 2 if n == 0 else pile['flags'] & ~2
            self.purse_slide(True)
        elif y < 20 and self.view is self.purse:
            self.purse_slide(False)

    def purse_click(self, x, y):
        """0x410956, button down with the purse open; no script events.  Holding only the pointer: take the
        item hit (else, ignoring pixels, the last whose rectangle holds the point); a token or the pile gives a
        TOKEN (the pile hides when the last one goes).  Holding something: put it back (0x410A77) - a TOKEN on
        its pile (+10, +10), anything else kept inside the opening (y 150-350) - and stow it; then the
        combinations (SCARAB + invHAND, MAGNET + STRING) replace the pair with the joined item."""
        P = self.purse
        o = self.hit_scene(x, y, P)
        if self.held is self.pointer_obj:
            if o is None:
                for it in P.objs:
                    if it is self.held or it['flags'] & 0x4002:
                        continue
                    l, t, r, b = (gsf.current_picture(it) or (it['rect'], None))[0]
                    if it['x'] + l <= x < it['x'] + r and it['y'] + t <= y < it['y'] + b:
                        o = it
            if o is None:
                return
            if o['f24'] == TOKEN:
                o = P.find(INVTOKEN)
            if o and o['f24'] == INVTOKEN:
                if s32(self.vars.read(TOKENS_VAR)) == 1:
                    o['flags'] |= 2
                o = P.find(TOKEN)
                if o is None:
                    return
                o['flags'] &= ~2
            self.take(o)
            self.to_top(P, o)
            self.say('purse: take', gsf.name(o['f24']))
            return
        h = self.held
        if h is None:
            return
        pile = None
        if h['f24'] == TOKEN:
            pile = P.find(INVTOKEN)
            if pile:
                self.place(h, pile['x'] + 10, pile['y'] + 10, 5)
        bw, bh = gsf.pos(h)[2:]
        l, t, b = h['x'], h['y'], h['y'] + bh
        if bh > 300:
            pl, pt, pr, pb = (gsf.current_picture(h) or (h['rect'], None))[0]
            if t + pt < 150:
                self.place(h, l, t - (t + pt) + 150, 5)
            elif t + pb > 350:
                self.place(h, l, b - (t + pb) + 350, 6)
        elif t < 150:
            self.place(h, l, 150, 5)
        elif b > 350:
            self.place(h, l, 350, 6)
        self.stow()
        if pile and h in P.objs and pile in P.objs:     # 0x4053F0: back right after its pile
            P.objs.remove(h); P.objs.insert(P.objs.index(pile) + 1, h)
        for a, b2, joined in COMBOS:
            other = b2 if h['f24'] == a else a if h['f24'] == b2 else None
            o2 = P.find(other) if other else None
            if o2:
                o2['flags'] |= 2; h['flags'] |= 2
                j = P.find(joined)
                if j:
                    j['flags'] &= ~2
                    self.place(j, h['x'], h['y'], 5)
                    self.say('purse: combine', gsf.name(h['f24']), '+', gsf.name(other), '->', gsf.name(joined))
                break

    # --- frames ------------------------------------------------------------------------------------------
    def frame(self, dt=None):
        """gb.exe 0x411340: ONFRAME, posted events, then the 66 ms animation clock."""
        if self.held and self.pointer is not None:      # 0x4113C5: the held object sits on the pointer
            self.place(self.held, *self.pointer)
        self.raise_event(ONFRAME)
        q, self.queue = self.queue, []
        for h in q:
            self.raise_event(h)
        self.anim_catchup()
        for o in list(self.scene.objs):        # draw pass (0x4048E0 -> vfunc 0x24 of each object)
            if o['type'] in (1, 2, 3, 4, 5, 0x0C):
                self.wrap_x(o)
            if o['type'] == 6:
                self.view_trigger(o)
            elif o['type'] == 4:
                self.overlay_pass(o)
            elif o['type'] in (0x18, 0x19):
                self.sound_pass(o)
        self.hover_pass()
        self.purse_pass()
        self.edge_scroll()
        self.t += self.frame_ms if dt is None else dt
        if self.on_frame:
            self.on_frame(self)

    def wrap_x(self, o):
        """0x4014F0 (vfunc 0x24 of types 1, 2, 5, 0C; types 3 and 4 call it first), every pass: in a wrapping
        scene the object's x stays on the circle: x + box width < 0 -> + the wrap width, >= it -> - it (no flag
        test).  So a sprite walking round vk700's room comes back into getrect's 0 .. 3000 (the mummy's pillar
        test, x 1600 - 1700).  Parallax and curve offsets (+0x40 / +0x44) are ours at draw time, not in x."""
        sc = self.scene
        ww = sc.range if sc.wrap else 0
        if not ww:
            return
        w = gsf.pos(o)[2]
        x = o['x']
        if x + w < 0:
            x += ww
        if x + w >= ww:
            x -= ww
        if x != o['x']:
            o['x'] = x
            sync_pos(o)

    def anim_catchup(self):
        """The 66 ms clock, catching up: the fade / shake count and each object's tick.  The pass (0x411308) and
        the edge scroll (0x4111F0) both run it on one clock."""
        while self.t >= self.next_anim:
            self.next_anim += ANIM_MS
            self.fade_tick()
            for o in list(self.scene.objs):
                tick(self, o)

    def edge_scroll(self):
        """0x4111F0, after each pass: the pointer near a side edge scrolls the panorama, 16 / 8 / 4 px scaled by
        60 / (measured frame rate + 1), at most 64.  The game measured frames / elapsed ms; on our fixed clock
        that is ceil(1000 / frame ms) - 1 (30 fps: 29, so 32 / 16 / 8 px a frame).  Then the 66 ms clock catches
        up (0x41124F), so animations, the shake and animation-posted events go on through a scripted pan and the
        purse slide, which call this every step (vk700's mummy flails during the collapse pan, as the developer saw
        in the original, 12 December 2026); after a pass there is nothing left to catch up."""
        sc = self.scene
        if sc is None:
            return
        view = getattr(self, 'view', None)
        if not (self.pointer is None or getattr(self, 'pointer_out', False) or (view is not None and view is not sc)):
            x = self.pointer[0]
            speed = 16 if x > 635 else -16 if x < 5 else 8 if x > 590 else -8 if x < 50 else -4 if x < 100 else 4 if x > 540 else 0
            if speed:
                fps = min(math.ceil(1000 / self.frame_ms) - 1, 180)
                dx = max(-64, min(64, int(speed * 60 / (fps + 1))))
                sc.scroll_by(dx)
        self.anim_catchup()

    def hover_pass(self):
        """gb.exe 0x41154A, every frame after drawing: what is under the pointer (the click hit tests: scene, then
        the video's hot spots) counts only with flag 0x100 (+0x29 & 1).  When that changes, EXIT_old, then
        HELD_(EXIT_old), then OVER_new, then HELD_(OVER_new) are raised (0x4108A0, handled or not); with nothing
        held the second name is the join of 0 and the first, as the code does."""
        if self.pointer is None or self.scene is None:
            return
        x, y = self.pointer
        o = self.hit_scene(x, y)
        if o is None and getattr(self, 'player', None):
            for h in self.player.hotspots:
                if self.hit(h, x, y, scrolled=False):
                    o = h
        new = o['f24'] if o and o['flags'] & 0x100 else 0
        if new == self.hover:
            return
        old, self.hover = self.hover, new
        for kind, h in ((EXIT, old), (OVER, new)):
            if h:
                e = join(kind, h)
                self.say('pointer', 'leaves' if kind == EXIT else 'over', gsf.name(h))
                self.raise_event(e)
                self.raise_event(join(self.held['f24'] if self.held else 0, e))

    # --- type 6 triggers (gb.exe 0x40B550 draw, 0x40B790 tick) ------------------------------------------
    def screen_x(self, o):
        """0x41A410: less the scroll unless flag 1; off the left edge, on by the wrap width (+0x2A, 0x405300)."""
        sc = self.scene
        if o['flags'] & 1:
            return o['x']
        x = o['x'] - sc.scroll
        ww = sc.range if sc.wrap else 0
        if ww and x + o['rect'][2] < 0 and x + o['rect'][0] + ww < SCREEN_W:
            x += ww
        return x

    def view_trigger(self, o):
        """Flag byte +0x2E: 1 = post the name on coming into view, 2 = on leaving it, 4 = only once (with 0x10
        = has fired), 8 = in view now, 0x20 = random (in tick)."""
        f = o['f2e']
        if f & 0x14 == 0x14 or not f & 3:
            return
        l, t, r, b = o['rect']; x = self.screen_x(o)
        seen = x + l < SCREEN_W and x + r > 0 and o['y'] + t < SCREEN_H and o['y'] + b > 0
        if seen and not f & 8:
            if f & 1:
                self.post(o['f24'], 'comes into view'); f |= 0x10
            f |= 8
        elif not seen and f & 8:
            if f & 2:
                self.post(o['f24'], 'leaves the view'); f |= 0x10
            f &= ~8
        o['f2e'] = f

    def post(self, h, why=''):
        if self.trace:
            self.say('post', gsf.name(h), why)
        self.queue.append(h & 0xFFFFFFFF)

    # --- the tank game (type 0x0D; hltank.py, doc/tank.md) --------------------------------------------------
    def tank_file(self):
        try:
            with open(self.path('tank.3d'), 'rb') as f:
                return f.read()
        except FileNotFoundError:
            return None

    def tank_of(self, o):
        """Created on first use (gb.exe at load, 0x412790: nothing between the two can tell)."""
        if o.get('tank') is None:
            o['tank'] = hltank.Tank(self.tank_file())
        return o['tank']

    def tank_tick(self, o):
        t = self.tank_of(o)
        was = t.over
        w, h = gsf.pos(o)[2:]
        t.tick(w, h, self.tank_keys, self, lambda n: self.post(n, 'tank'))
        if not was and t.over:
            self.say('tank %s: game over' % gsf.name(o['f24']))

    def tank_key(self, o, a1):
        t = self.tank_of(o)
        was = t.over
        t.key(a1, self.tank_file() if was else None, lambda n: self.post(n, 'tank'))
        if was and not t.over:
            self.say('tank %s: new game' % gsf.name(o['f24']))

    # --- type 4 overlay videos (gb.exe 0x409600 play, 0x409580 stop, 0x4095C0 seek, 0x409080 draw) --------
    def find_gvd(self, name):
        """0x41D740: name.gvd, else namesm.gvd."""
        base, ext = os.path.splitext(name)
        files = {f.lower(): f for f in os.listdir(self.gvddir)}
        for n in (name, base + 'sm' + ext):
            if n.lower() in files:
                return os.path.join(self.gvddir, files[n.lower()])
        return None

    def overlay_play(self, o, a1):
        """Not open: open it (a1 = -2 loads the file into memory first).  a1 < 0: open only.  Not playing:
        play from frame a1; playing: seek to a1."""
        a1 = s32(a1)
        if not o.get('ov'):
            name = o['video']['file'] if o.get('video') else None
            path = self.find_gvd(name) if name else None
            if not path:
                self.say('overlay video', name, 'not found'); return
            o['ov'] = Overlay(path)
            self.say('overlay video', os.path.basename(path), 'open')
        if a1 < 0:
            return
        o['ov'].start(self.t, a1)
        self.mgr_start(o, 2)                     # 0x41DF74 / 0x41E0EF: videos take the sound timer
        self.overlay_sound(o, o['ov'].f0)
        if not o.get('playing'):
            o['playing'] = True
            self.say('overlay video', gsf.name(o['f24']), 'play from frame', a1)
        else:
            self.say('overlay video', gsf.name(o['f24']), 'seek to frame', a1)

    def overlay_sound(self, o, frame=None):
        """The overlay's soundtrack in the --wav mix: from `frame` on, or (None) stop it."""
        snd = o.get('ovsnd')
        if snd is None:
            snd = o['ovsnd'] = Sound({}, b'', 22050); self.sounds.append(snd)
        if frame is None:
            snd._cut(self.t)
        else:
            snd._open(self.t, o['ov'].audio(frame), False)

    def overlay_pass(self, o):
        """Per draw pass: deliver the object blocks of the frames the decoder has reached, then (0x409080) if the
        decoder still runs, run the pending script; if it has stopped, clear `playing` and post END_name."""
        ov = o.get('ov')
        if not ov or not o.get('playing'):
            return
        if ov.running:
            n = ov.g['n']
            target = ov.position(self.t)
            while ov.cur < min(target, n - 1):
                ov.cur += 1
                try:
                    blk, objs = gvd.objects(ov.d, ov.g['chunks'][ov.cur])
                except gsf.Bad as e:             # 2 of 147 blocks (wv810s7, RRAG) do not parse yet
                    self.say('overlay video', gsf.name(o['f24']), 'frame', ov.cur, 'bad object block:', e)
                    continue
                for ob in objs:
                    if ob['type'] == 6:
                        self.post(ob['f24'], 'from video frame %d' % ov.cur)
                    elif ob['type'] == 0x15:
                        ov.script = Script(blk, ob['at'])
            if target >= n:
                ov.running = False               # the decoder thread ends after the last frame
                self.mgr_stop(o, False)          # 0x41D277: timer stopped, slot kept (a stream may start now)
        if ov.running or ov.script:
            s, ov.script = ov.script, None
            if s:
                self.run(s, 0, overlay=o)
            if ov.running:
                return
        o['playing'] = False
        self.say('overlay video', gsf.name(o['f24']), 'ended at frame', ov.cur)
        self.post(join(END, o['f24']), 'END')

    def overlay_op(self, o, op, a):
        """The overlay's own mini-interpreter (0x409260): only these ops; names 0 or the object's own."""
        me = not a or a[0] in (0, o['f24'])
        if op == 0x05 and me:
            o['flags'] |= 2
        elif op == 0x06 and me:
            o['flags'] &= ~2
        elif op in (0x0B, 0x1B):
            self.post(a[0], 'from overlay script')
        elif op == 0x0F and me:                  # 0x4093C5: moved by (a1, a2) from where it is now (0x41A340, 5)
            self.place(o, o['x'] + s32(a[1]), o['y'] + s32(a[2]), 5)
            if self.trace:
                self.say('overlay', gsf.name(o['f24']), 'moved to', o['x'], o['y'])
        elif op == 0x16:
            return ('gosub', a[0] & 0xFFFFFFFF)
        elif op == 0x17:
            return 'end'

    # --- the sound manager's single timer (gb.exe 0x445278: start 0x423720, stop 0x423530) ----------------
    def mgr_start(self, client, prio):
        """One client at a time.  If a client's timer runs and its priority is higher, refuse; otherwise stop
        it, tell it (client vfunc +4) and take over.  Videos (overlay and full-screen) start at priority 2
        (0x41DF74 / 0x41E0EF), streamed sounds at 1 (0x41BAC9 / 0x41BB69)."""
        m = self.mgr
        if m['client'] is not None and m['timer']:
            if m['prio'] > prio:
                return False
            if m['client'] is not client:
                self.mgr_preempted(m['client'])
        m.update(client=client, prio=prio, timer=True)
        return True

    def mgr_stop(self, client, release):
        """0x423530(client, release): only for the current client; stops the timer, and with release also
        frees the slot.  A video that ends by itself only stops the timer (0x41D277); stopping it (0x41D350)
        releases."""
        m = self.mgr
        if m['client'] is client:
            m['timer'] = False
            if release:
                m['client'] = None

    def mgr_preempted(self, old):
        if old['type'] == 4 and old.get('ov') and old['ov'].running:
            # 0x41D1E0: the next frame finds the video is no longer the manager's client and stops the
            # decoder, so the draw pass then posts END_name as if it had ended
            old['ov'].running = False
            self.say('overlay video', gsf.name(old['f24']), 'loses the sound timer and stops')
        elif old['type'] == 0x19 and old.get('snd') and old['snd'].hw(self.t):
            # 0x41BDA0 -> stop(1): the ring plays to its end with no more fills; nothing is posted
            self.stream_ring_out(old)
            self.say('sound', gsf.name(old['f24']), 'loses the sound timer; plays out its ring')

    def stream_ring_out(self, o):
        """A stream whose fills stop: the ring plays on to its end and stops; flag 8 is not set, so nothing is
        posted and the object stays flagged playing."""
        snd = o['snd']; s = snd.seg
        if snd.flag8_at is not None and self.t >= snd.flag8_at:
            return                               # already told to play once: ends and posts as simulated
        played = int((self.t - s[0]) * s[2] / 1000)
        stop_at = (played // STREAM_RING + 1) * STREAM_RING
        src = s[1] * (stop_at // max(len(s[1]), 1) + 1) if s[4] else s[1]
        s[1] = src[:stop_at]; s[4] = False; snd.flag8_at = None

    # --- sounds: type 0x18 in memory, type 0x19 streamed from a .PCM file -------------------------------
    def sound(self, o):
        snd = o.get('snd')
        if snd is None:
            rate = o['wfx'][2] if o.get('wfx') else 22050
            data = o.get('data')
            if o['type'] == 0x19:
                name = o['ref'].split(b'\0')[0].decode('latin-1')
                files = {f.lower(): f for f in os.listdir(self.pcmdir)}
                if name.lower() in files:
                    data = open(os.path.join(self.pcmdir, files[name.lower()]), 'rb').read()
                else:
                    self.say('sound', gsf.name(o['f24']), name, 'not found')
            elif data is None:                   # flags 4 with no link-table pair: no buffer at all
                self.say('sound', gsf.name(o['f24']), 'has no data (flags 4, not linked)')
            snd = o['snd'] = Sound(o, data, rate); self.sounds.append(snd)
        return snd

    def sound_play(self, o, a1):
        """Op 01/02.  a1 < 0: carry on if playing, else play from the start; else play from byte a1
        (type 0x19: from file offset a1).  Loops if +0x30 & 1 (type 0x19: the ring loops the file)."""
        snd = self.sound(o); a1 = s32(a1)
        if a1 < 0:
            if snd.playing:
                return
            a1 = 0
        if o['type'] == 0x19 and not self.mgr_start(o, 1):
            # 0x41BAC9: a video holds the sound manager (priority 2 > 1), so start fails before Play: nothing is
            # heard, 0x80 stays clear, nothing is posted
            self.say('sound', gsf.name(o['f24']), 'refused: a video holds the sound timer')
            return
        snd.loop = bool(o['f30'] & 1); snd.paused = False
        if o['type'] == 0x19:
            src = snd.data[a1:]; snd.flag8_at = None
            if not snd.loop:
                src, once_at = stream_output(src, snd.ring, snd.rate)
                snd.flag8_at = self.t + once_at * 1000 / snd.rate
            snd._open(self.t, src, snd.loop)
        else:
            snd._open(self.t, snd.data[a1:] if not snd.loop else snd.data, snd.loop)
            if snd.loop and a1:                  # looping from a1: the first pass starts part-way in
                snd.seg[0] -= a1 * 1000 / snd.rate
                snd.seg.append(self.t)           # (sounding from here)
        snd.playing = True
        self.say('sound', gsf.name(o['f24']), 'play from', a1, 'loop' if snd.loop else '',
                 '(%.2f s)' % ((snd.end_time() - self.t) / 1000) if not snd.loop else '')

    def sound_stop(self, o, a1):
        """Op 07.  a1 = 0: stop now (no event).  a1 != 0: if it is sounding, play it once more without looping,
        i.e. let the current pass finish; the draw pass then posts its end."""
        snd = self.sound(o)
        if o['type'] == 0x19:
            self.mgr_stop(o, False)              # 0x41BB90: the fill timer stops first
        if not a1:
            snd._cut(self.t); snd.playing = False
            self.say('sound', gsf.name(o['f24']), 'stop')
        elif o['type'] == 0x19:
            if snd.hw(self.t):
                # the ring plays on to its end and stops; unless flag 8 was already set, nothing is posted and
                # the object stays flagged playing
                self.stream_ring_out(o)
                self.say('sound', gsf.name(o['f24']), 'stop at the end of the ring')
        elif snd.hw(self.t) and snd.seg[4]:
            s = snd.seg; n = len(s[1]); per = n * 1000 / s[2]
            done = int((self.t - s[0]) // per) + 1
            s[4] = False; s[1] = s[1] * done              # sounds to the end of the current pass
            self.say('sound', gsf.name(o['f24']), 'finish this pass (%.2f s)' % ((s[0] + done * per - self.t) / 1000))

    def sound_pass(self, o):
        """Draw pass (0x405AE0 / 0x41BBC0): a sound flagged playing whose buffer has stopped posts its end:
        type 0x18 END_<name>, type 0x19 its own name (and only after the stream reached the end of the file,
        and not while paused).  A paused 0x18 sound counts as stopped, so pausing one ends it (see op 2C)."""
        snd = o.get('snd')
        if not snd or not snd.playing or snd.hw(self.t):
            return
        if o['type'] == 0x19:
            if snd.paused or snd.flag8_at is None or self.t < snd.flag8_at:
                return
            self.mgr_stop(o, False)              # vfunc 0x38(0) -> 0x41BB90
        snd.playing = False; snd._cut(self.t)
        if o['f24']:
            self.say('sound', gsf.name(o['f24']), 'ended')
            self.post(join(END, o['f24']) if o['type'] == 0x18 else o['f24'], 'sound end')

    def sound_pause(self, o, pause):
        """Op 2C on a sound: pause (0x405CF0 / 0x41BB00) stops the buffer and sets flag 0x10; resume
        (0x405D10 / 0x41BB40) plays it on, looping as before.  Type 0x18's draw pass does not look at 0x10, so a
        paused 0x18 sound is taken as finished (END posted, 0x80 cleared) and cannot be resumed."""
        snd = self.sound(o)
        if pause and snd.playing and not snd.paused:
            s = snd.seg
            if s:
                done = (self.t - s[0]) * s[2] / 1000
                rest = s[1][int(done) % len(s[1]):] if s[4] and s[1] else s[1][int(done):]
                snd._cut(self.t); snd.rest = (rest, s[4])
            snd.paused = True
            if o['type'] == 0x19:
                self.mgr_stop(o, False)          # 0x41BB00
            self.say('sound', gsf.name(o['f24']), 'pause')
        elif not pause and snd.playing and snd.paused:
            rest, loop = getattr(snd, 'rest', (b'', False))
            snd.paused = False
            if o['type'] == 0x19 and not self.mgr_start(o, 1):
                # 0x41BB40 ignores the refusal and plays anyway: the 2 s ring would loop with no refills
                self.say('sound', gsf.name(o['f24']), 'resumed without the sound timer (ring repeats)')
            snd._open(self.t, rest if not loop else rest + snd.data, loop)   # loop: rest, then whole passes
            if loop:
                snd.seg[1] = snd.data; snd.seg[0] -= (len(snd.data) - len(rest)) * 1000 / snd.rate
                snd.seg.append(self.t)
            self.say('sound', gsf.name(o['f24']), 'resume')

    def run_for(self, ms, events=()):
        """events: (name hash, ms) = a click on that object, or ((x, y), ms) = a click at that view position."""
        end = self.t + ms
        ev = sorted(events, key=lambda e: e[1])
        while self.t < end:
            while ev and ev[0][1] <= self.t:
                h, _ = ev.pop(0)
                if isinstance(h, tuple) and h[0] == 'move':
                    self.pointer = h[1:]; self.say('pointer to', h[1:])
                elif isinstance(h, tuple) and h[0] == 'down':
                    self.click_at(*h[1:])
                elif isinstance(h, tuple) and h[0] == 'up':
                    self.drop_at(*h[1:])
                elif isinstance(h, tuple):         # a click: button down now, up after the next frame
                    self.click_at(*h); self.up_pending = h
                else:
                    self.say('input', EVENT_NAMES.get(h, gsf.name(h)))
                    self.click(h) if h != BACKGROUND else self.click(None)
            if getattr(self, 'player', None):
                self.video_scene_step()
            else:
                self.frame()
            if self.up_pending:
                xy, self.up_pending = self.up_pending, None
                self.drop_at(*xy)

    def video_scene_step(self):
        """One turn of the video-scene loop (gb.exe 0x411A2C): wait for the video clock's tick (0x4236E0; no
        wait while paused, so a paused video scene runs passes as fast as an ordinary scene and the frame
        holds), deliver the frames' object blocks, run a new block script once from its start (0x411A66),
        one pass, then drop the script (0x41C8A0).  The scene ends when the video stops (0x41C5C0 false):
        the player is stopped (0x41D350) and no END is posted."""
        p = self.player
        if p.paused is None:
            nxt = p.t0 + (p.position(self.t) - p.f0 + 1) * p.ms
            dt = max(nxt - self.t, 0.001)
        else:
            dt = self.frame_ms
        p.deliver(self, p.position(self.t))
        if p.paused is None and p.position(self.t) >= p.g['n']:
            self.mgr_stop(p, True)
            self.say('video scene: video ended at frame', p.cur)
            # 0x411B03: the scene loop's end raises LEAVING in the video scene (dc850r1 and wolfrun drop what
            # the hand holds)
            if self.scene.script is not None and LEAVING in self.scene.script.entries:
                self.say('LEAVING')
            self.raise_event(LEAVING)
            raise Stop(('video scene ended', self.scene.name))
        s = p.script if p.pending else None
        p.pending = False
        if s:
            self.run(s, 0)
        self.frame(dt)
        if s:
            p.script = None

    # --- the executor (gb.exe 0x40FE80) ----------------------------------------------------------------
    def eval(self, d, p):
        st = []
        while True:
            b = d[p]; p += 1
            if b == 0x08:
                break
            if b == 0x00:
                st.append(self.vars.read(struct.unpack_from('<I', d, p)[0])); p += 4
            elif b == 0x01:
                st.append(struct.unpack_from('<I', d, p)[0]); p += 4
            elif b == 0x22:
                e = d.index(b'\0', p); st.append(d[p:e].decode('latin-1')); p = e + 1
            elif b == 0x21:
                st[-1] = int(not st[-1])
            elif b == 0x55:
                st[-1] = s32(-st[-1])
            else:
                r = st.pop(); l = st.pop()
                if isinstance(l, int) and isinstance(r, int):
                    a, c = s32(l), s32(r)
                else:
                    a, c = l, r
                v = {0x2b: lambda: a + c, 0x2d: lambda: a - c, 0x2a: lambda: a * c,
                     0x64: lambda: ((l & 0xFFFFFFFF) // (r & 0xFFFFFFFF)) if r & 0xFFFFFFFF else l,
                     0x3d: lambda: int(a == c), 0x2f: lambda: int(a != c), 0x3c: lambda: int(a < c),
                     0x3e: lambda: int(a > c), 0x47: lambda: int(a >= c), 0x4c: lambda: int(a <= c),
                     0x26: lambda: int(bool(a) and bool(c)), 0x7c: lambda: int(bool(a) or bool(c)),
                     0x5b: lambda: self.vars.read((a + c) | 0x80000000),
                     0x5f: lambda: join(a, c)}[b]()
                st.append(s32(v) if isinstance(v, int) else v)
        return st[0] if st else 0, p

    def run(self, s, pc, overlay=None):
        d = s.d; end = s.cs + s.cl; p = s.cs + pc
        steps = 0
        while p < end:
            steps += 1
            if steps > 100000:
                raise gsf.Bad('script runs away at 0x%X' % (p - s.cs))
            q = p
            op = struct.unpack_from('<I', d, p)[0]; p += 4
            cond = True; has_cond = False
            if op & 0x80000000:
                op &= 0x7FFFFFFF
                c, p = self.eval(d, p); cond = bool(c); has_cond = True
            sig = gsf.SIG.get(op, '?')
            args = []
            if sig is None:
                n = struct.unpack_from('<I', d, p)[0]; p += 4
                for _ in range(n - 1):
                    a, p = self.eval(d, p); args.append(a)
            else:
                for t in sig:
                    if t == '3':
                        args.append(struct.unpack_from('<I', d, p)[0]); p += 4
                    else:
                        a, p = self.eval(d, p); args.append(a)
            if op == 0x26:
                # gb.exe 0x409EE0: a statement runs unless its condition is false, but op 26 runs unless its
                # condition is TRUE, so a plain `jump` always jumps (0x410627: code start + a0).  The overlay
                # mini-interpreter (0x409260) only knows ops 05-1B, so op 26 is skipped there.
                if not overlay and not (has_cond and cond):
                    p = s.cs + args[0]
                continue
            if not cond:
                continue
            if self.trace:
                self.say('  %04X %s %s' % (q - s.cs, gsf.MNEM.get(op, 'op%02X' % op),
                                           ', '.join(gsf.name(a) if isinstance(a, int) and a > 0xFFFF
                                                     else repr(a) for a in args)))
            r = self.overlay_op(overlay, op, args) if overlay else self.op(op, args)
            if r == 'end':
                return
            if isinstance(r, tuple):                    # gosub = jump to an entry point
                if r[1] not in s.entries:
                    return
                p = s.cs + s.entries[r[1]]

    def op(self, op, a):
        sc = self.scene
        obj = sc.find(a[0]) if a and isinstance(a[0], int) else None
        if op in (0x01, 0x02):                     # obj vfunc 0x34
            if obj is None:
                return
            if obj['type'] == 2:
                self.anim_named(obj, a[1])
            elif obj['type'] == 4:
                self.overlay_play(obj, a[1])
            elif obj['type'] in (0x18, 0x19):
                self.sound_play(obj, a[1])
            elif obj['type'] == 0x0D:
                self.tank_key(obj, a[1] & 0xFFFFFFFF)
        elif op == 0x03:
            if obj: obj['f24'] = a[1] & 0xFFFFFFFF
        elif op == 0x05:
            if obj: obj['flags'] |= 2
        elif op == 0x06:
            if obj: obj['flags'] &= ~2
        elif op == 0x07:
            if obj and obj['type'] == 4:
                self.overlay_stop(obj)
            elif obj and obj['type'] in (0x18, 0x19):
                self.sound_stop(obj, a[1])
        elif op == 0x08:                           # 0x405DA0: sounding -> stop(0), else play(0)
            if obj and obj['type'] in (0x18, 0x19):
                if self.sound(obj).hw(self.t):
                    self.sound_stop(obj, 0)
                else:
                    self.sound_play(obj, 0)
        elif op in (0x09, 0x0A):                   # one place later / earlier in the draw order
            if obj:
                L = sc.objs; i = L.index(obj); j = i + 1 if op == 0x09 else i - 1
                if 0 <= j < len(L):
                    L[i], L[j] = L[j], L[i]
        elif op == 0x0B:
            self.raise_event(a[0] & 0xFFFFFFFF)
        elif op == 0x0C:                           # screen position (box) -> vars
            o = self.held if (a[0] & 0xFFFFFFFF) == POINTER else obj
            if o:
                self.vars.write(a[1], self.screen_x(o)); self.vars.write(a[2], o['y'])
        elif op == 0x0D:
            self.vars.write(a[0], a[1])
        elif op == 0x0E:
            if obj: self.stamp(obj)
        elif op == 0x0F:
            if obj: obj['x'], obj['y'] = s32(a[1]), s32(a[2]); sync_pos(obj)
        elif op == 0x10:                           # 0x41DFF0: seek the full-screen video (a1 != 0: relative)
            p = getattr(self, 'player', None)
            if p:
                f = s32(a[0]) + (max(p.cur, 0) if a[1] else 0)
                f = min(max(f, 0), p.g['n'] - 1)
                paused = p.paused
                p.start(self.t, f); p.cur = f - 1
                if paused is not None:
                    p.paused = self.t
                else:
                    self.overlay_sound(self.player_obj, f)
                self.say('video seek to frame', f)
            else:
                self.say('video seek (no full-screen video)', a)
        elif op == 0x11:
            self.t += a[0]
        elif op == 0x12:
            if obj: obj['scale'] = a[1]
        elif op == 0x13:
            self.pan(a[0])
        elif op == 0x14:
            self.say('fade', a[0])
            self.fade(a[0])
        elif op == 0x15:                           # overlay seek (0x4095C0 -> 0x41DFF0): a2 != 0 = relative
            ov = obj.get('ov') if obj and obj['type'] == 4 else None
            if ov:
                f = s32(a[1]) + (ov.position(self.t) if a[2] else 0)
                if f != ov.position(self.t) or not ov.running:
                    ov.start(self.t, f)
                obj['playing'] = ov.running
                self.say('overlay video', gsf.name(obj['f24']), 'seek to frame', ov.f0)
        elif op == 0x16:
            return ('gosub', a[0] & 0xFFFFFFFF)
        elif op == 0x17:
            return 'end'
        elif op == 0x18:                           # grab (0x4101DC): stow what is held, hold obj
            if obj:
                self.stow(); self.take(obj); self.to_top(sc, obj)
                self.say('grab', gsf.name(obj['f24']))
        elif op == 0x19:                           # release (0x410236)
            if a[0]:
                self.stow()                        # a0 != 0: into the purse
            elif self.held and self.held is not self.pointer_obj:
                h = self.held                      # a0 = 0: back into the scene, the pointer held again
                h['flags'] = self.saved_flags
                self.unlist(sc, h); self.unlist(self.purse, h); sc.objs.append(h)
                p = self.held = self.pointer_obj
                if p:
                    self.unlist(sc, p); self.unlist(self.purse, p); sc.objs.append(p)
                    p['flags'] &= ~2
                self.say('release', gsf.name(h['f24']))
        elif op == 0x1B:
            self.queue.append(a[0] & 0xFFFFFFFF)
        elif op == 0x1C:
            o2 = sc.find(a[1])
            if obj and o2:
                obj['x'], obj['y'], o2['x'], o2['y'] = o2['x'], o2['y'], obj['x'], obj['y']
                sync_pos(obj); sync_pos(o2)
        elif op == 0x1D and self.purse:            # invsel (0x410431)
            if a[1]:                               # take a0 out of the purse into the hand
                self.stow()
                o = self.purse.find(a[0])
                if o:
                    o['flags'] &= ~2
                    self.unlist(self.purse, o); sc.objs.append(o)
                    self.take(o)
                    self.say('inventory: take', gsf.name(o['f24']))
            elif obj:                              # put scene object a0 into the purse, hidden
                if obj is self.held:
                    self.stow()
                else:
                    self.unlist(sc, obj); self.purse.objs.append(obj)
                obj['flags'] |= 2
                self.say('inventory: put away', gsf.name(obj['f24']))
        elif op == 0x1E:                           # 0x40C6F0: sub-function a0 (hlvm's list has no count)
            sub = a[0] if a else None
            if sub == 0 and len(a) > 1:            # 0x40C710: ridwall's video = table entry a1
                o = (self.view or sc).find(gbhash('ridwall'))
                if o and o['type'] == 4 and 0 <= s32(a[1]) < len(RIDWALL) and RIDWALL[s32(a[1])] is None:
                    self.vars.write(RIDDLE_UNLOCK + s32(a[1]), 0)   # ours: skip it, as if it had played
                    self.post(join(END, o['f24']))
                    self.say('ridwall video %d is not on the disc: skipped' % s32(a[1]))
                elif o and o['type'] == 4 and 0 <= s32(a[1]) < len(RIDWALL):
                    if o.get('playing'):
                        self.mgr_stop(o, True)
                    o['ov'] = None; o['playing'] = False
                    o['video'] = {'type': 9, 'file': RIDWALL[s32(a[1])]}
                    self.say('ridwall video', RIDWALL[s32(a[1])])
            elif sub == 2 and len(a) > 2:          # 0x40C7A0: move the mouse; the held object's left/top there
                if self.held:
                    self.pointer = (s32(a[1]), s32(a[2]))
                    self.place(self.held, s32(a[1]), s32(a[2]), 5)
                    self.say('pointer moved to', self.pointer)
            elif sub == 3 and len(a) > 1:          # 0x40C7E0: game +0x5C
                self.f5c = a[1]
            elif sub == 4 and len(a) > 2:          # 0x40CD00 (ms210): a2 hangs from rope a1's end (0x41A310)
                r = sc.find(a[1] & 0xFFFFFFFF)
                m = sc.find(a[2] & 0xFFFFFFFF) if r and r['type'] == 0x0E else None
                if m:
                    self.place(m, r['rope']['tx'] + (0 if m['flags'] & 1 else sc.scroll), r['rope']['ty'], 1)
            else:                                  # 1: a shell request (game +4..+0xC)
                self.say('scene op', a)
                raise Stop(('scene', a))
        elif op == 0x1F:
            self.say('stop'); raise Stop(('stop',))
        elif op == 0x20:
            if obj: sc.objs.remove(obj)
        elif op == 0x21:
            if s32(a[2]) >= 0:
                self.pan(a[2])
            # 0x411C8B: the goto (0x411C50) raises LEAVING in the old scene before anything else; 14 scenes
            # use it (wv60b puts the chalk back, ms210 puts the fishing line away, sounds stop, ...)
            if self.scene.script is not None and LEAVING in self.scene.script.entries:
                self.say('LEAVING')
            self.raise_event(LEAVING)
            self.say('goto', 'video %r' % a[0] if a[0] else '(no video)', '-> %s scroll %d' % (a[1], s32(a[3])))
            raise Stop(('goto', a[0], a[1], s32(a[3])))
        elif op == 0x22:
            self.inv_enabled = a[0]
        elif op == 0x23:
            if obj: obj['flags'] = (obj['flags'] | 0x2000) if a[1] else (obj['flags'] & ~0x2000)
        elif op == 0x24:
            lo, hi = s32(a[1]), s32(a[2])
            self.vars.write(a[0], lo + self.rand() % (hi - lo + 1) if hi >= lo else lo)
        elif op == 0x27:
            o = sc.find(a[0]) if a else None
            text = c_format(a[1], a[2:]) if len(a) > 1 else ''
            if o is not None and o['type'] == 0x19:
                # a stream's text is its .PCM file name (0x41BFC0: releases and recreates the DirectSound
                # buffer, so anything sounding stops; closes the file, clears flag 4); the next play opens the
                # new one (vk700 picks the mummy's lines this way)
                o['ref'] = text.encode('latin-1') + b'\0'
                if o.get('snd'):
                    old = o['snd']; old._cut(self.t); o['snd'] = None; snd = self.sound(o)
                    snd.segs = old.segs; snd.playing = old.playing
                    self.sounds.remove(old)
            elif o is not None:
                o['text'] = text
            self.say('text', gsf.name(a[0]), repr(text))
        elif op == 0x28:
            if obj: obj['flags'] |= a[1] & 0xFFFF
        elif op == 0x29:
            if obj: obj['flags'] &= ~a[1] & 0xFFFF
        elif op == 0x2A:
            if obj: obj['clip'] = tuple(s32(v) for v in a[1:5])
        elif op == 0x2B:
            o = self.held if (a[0] & 0xFFFFFFFF) == POINTER else obj
            if o:
                pic = gsf.current_picture(o)
                l, t, r, b = pic[0] if pic else o['rect']
                for k, v in zip(a[1:5], (o['x'] + l, o['y'] + t, o['x'] + r, o['y'] + b)):
                    self.vars.write(k, v)
        elif op == 0x2C:
            ov = obj.get('ov') if obj and obj['type'] == 4 else None
            if not a[0] and getattr(self, 'player', None):
                ov = self.player                   # a0 = 0: the full-screen video (0x41D2C0 / 0x41D300)
                obj = self.player_obj
            if ov:                                 # a1 != 0: pause (0x41D2C0), else resume (0x41D300)
                if a[1] and ov.paused is None:
                    ov.paused = self.t
                    if obj: self.overlay_sound(obj)
                elif not a[1] and ov.paused is not None:
                    ov.t0 += self.t - ov.paused; ov.paused = None
                    if obj and (obj.get('playing') or obj is getattr(self, 'player_obj', None)):
                        self.overlay_sound(obj, max(ov.position(self.t), 0))
            elif obj and obj['type'] in (0x18, 0x19):
                self.sound_pause(obj, a[1])
            self.say('pause' if a[1] else 'resume', gsf.name(a[0]) if a[0] else 'video')
        elif op in (0x04, 0x1A, 0x25, 0x00):
            pass
        else:
            raise gsf.Bad('op 0x%X not modelled' % op)

    def pan(self, target):
        """gb.exe 0x411B50: 8 px a frame the shorter way round the range; a target below 8 on a wrapping picture
        is its end.  Each frame also runs the edge scroll.  (The original does one still frame when already
        there unless game +0x34; we do none, as before.)"""
        sc = self.scene
        R, cur, target = sc.range, sc.scroll, s32(target)
        if target < 8 and sc.wrap:
            target = R
        half = int(R / 2)
        step = -8 if cur > target and cur - target < half else -8 if target - cur > half else 8 if cur != target else 0
        steps = 0

        def left():                             # the way still to go, in the pan's direction (collapse_recoil)
            if not sc.wrap:
                return abs(target - sc.scroll)
            return (sc.scroll - target) % R if step < 0 else (target - sc.scroll) % R
        total = left() if step else 0
        while step and abs(sc.scroll - target) >= 8 and steps < int(R / 8):
            steps += 1
            if self.pointer is not None:         # SetCursorPos(320, 0): the edge scroll can't fight the pan
                self.pointer = (320, 0)
            self.edge_scroll()
            sc.scroll_by(step)
            self.recoil_step(left(), total)
            self.t += self.frame_ms                # one drawn frame per step (no timer in the original)
            if self.on_frame:
                self.on_frame(self)
        self.say('pan to', target, '(%d steps)' % steps)


SCREEN_W, SCREEN_H = 640, 480           # gb.exe 0x444AC4 / 0x444AC8, set once at start-up (0x40EE05)


def c_format(fmt, args):
    """wvsprintfA subset: %d %i %s %x with width/zero flags."""
    import re
    out = []; k = 0
    for m in re.finditer(r'%(-?0?\d*)([disxXcu%])|[^%]+|%', fmt):
        if not m.group(0).startswith('%') or m.group(0) == '%':
            out.append(m.group(0)); continue
        if m.group(2) == '%':
            out.append('%'); continue
        v = args[k] if k < len(args) else 0; k += 1
        spec = m.group(1)
        if m.group(2) in 'diu':
            out.append(('%' + spec + 'd') % s32(v) if isinstance(v, int) else str(v))
        elif m.group(2) in 'xX':
            out.append(('%' + spec + m.group(2)) % (v & 0xFFFFFFFF))
        elif m.group(2) == 'c':
            out.append(chr(v & 0xFF))
        else:
            out.append(str(v))
    return ''.join(out)


def tick(vm, o):
    """One 66 ms animation tick for one object (type 2: gb.exe 0x41AFF0; type 6: 0x40B790)."""
    if o['type'] == 6:                          # random trigger: post the name when rand() % (15n + 1) == 1
        if o['f2e'] & 0x20 and vm.rand() % (s32(o.get('f2c', 0)) * 15 + 1) == 1:
            vm.post(o['f24'], 'random'); o['f2e'] |= 0x10
        return
    if o['type'] == 0x0E:
        rope_tick(o)
        return
    if o['type'] == 0x0D:
        vm.tank_tick(o)
        return
    if o['type'] != 2 or not o['frames']:
        return
    if o is getattr(vm, 'recoil_hold', None):   # our fix: the collapse's pan sets its frame (collapse_recoil)
        return
    o['count'] += 1
    if o['ticks'] <= o['count']:
        if not o['a']:
            o['count'] = 0
            o['cur'] = o['cur'] + 1 if o['cur'] + 1 < len(o['frames']) else 0
        else:
            nxt = struct.unpack('<h', struct.pack('<H', o['a'][o['seq']][2]))[0]
            start_seq(o, nxt)
            o['count'] += 1
    if o['a']:
        e = o['a'][o['seq']]
        o['x'] += struct.unpack('<h', struct.pack('<H', e[3]))[0]
        o['y'] += struct.unpack('<h', struct.pack('<H', e[4]))[0]
        sync_pos(o)
        if o['count'] + 1 >= o['ticks']:
            ev = e[5] | e[6] << 16
            if ev:
                vm.queue.append(ev)


def video_frame(path, i):
    """Frame i of a .gvd as a PIL image, decoded by ffmpeg from an AVI rewrap (cached in .tmp/hlvm)."""
    import subprocess, tempfile
    from PIL import Image
    cache = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), '.tmp', 'hlvm')
    os.makedirs(cache, exist_ok=True)
    avi = os.path.join(cache, os.path.basename(path) + '.avi')
    if not os.path.exists(avi):
        import contextlib, io
        with contextlib.redirect_stdout(io.StringIO()):
            gvd.avi(path, avi)
    fd, png = tempfile.mkstemp(suffix='.png', dir=cache); os.close(fd)
    subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', avi, '-vf', r'select=eq(n\,%d)' % i, '-frames:v', '1',
                    png], check=True)
    im = Image.open(png).convert('RGB'); im.load(); os.remove(png)
    return im


def draw_overlay(vm, o, im):
    """0x409480 -> 0x41CF20: the frame, stretched to the matte's size (2x for the 320 x 176 videos), drawn
    through the matte at object position + rect - scroll + matte left/top.  y is relative to the scene picture."""
    from PIL import Image
    ov = o['ov']; i = max(ov.cur, 0); c = ov.g['chunks'][i]
    pic_y = (SCREEN_H - vm.scene.pic['h']) // 2
    if ov.g['fourcc'] == b'RRAG':                       # sprite frames, own transparency, never doubled
        (l, t, w, h), pix, mask = gvd.rrag_frame(ov.d, c)
        sp = Image.frombytes('P', (w, h), pix)
        pal = ov.g['palette']; sp.putpalette([pal[k * 4 + j] for k in range(256) for j in (2, 1, 0)])
        m = Image.frombytes('L', (w, h), bytes(255 * v for v in mask))
        im.paste(sp.convert('RGB'), (vm.screen_x(o) + o['rect'][0] + l, o['y'] + o['rect'][1] + t - pic_y), m)
        return
    xo, x = c['extra']
    if not x and ov.g['flags'] & 1:
        return                                          # 0x41CF42: a file with mattes, none this frame
    fr = video_frame(ov.path, i)
    # 0x41DA7B: an overlay (opened with 0, 0x409625) is doubled only when header flag 4 is set, never when
    # BI_RLE8 (the full-screen player passes 1: also when at most 320 wide)
    rle8 = ov.g['fourcc'][:1] == b'\x01'
    scale = 2 if ov.g['flags'] & 4 and not rle8 else 1
    fr = fr.resize((fr.width * scale, fr.height * scale), Image.NEAREST)
    if x:
        (l, t, r, b), m = gvd.matte(gvd.buf(ov.d, c)[xo:xo + x])
    else:                                               # no matte at all: the whole frame (0x402500 -> 0x4023E0)
        l, t, r, b = 0, 0, fr.width, fr.height; m = b'\1' * (r * b)
    mask = Image.frombytes('L', (r - l, b - t), bytes(255 * v for v in m))
    pic_y = (SCREEN_H - vm.scene.pic['h']) // 2        # the scene picture is centred (y 66 for 348 rows)
    im.paste(fr.crop((l, t, r, b)), (vm.screen_x(o) + o['rect'][0] + l, o['y'] + o['rect'][1] + t - pic_y), mask)


HEADROOM_DB = 6                 # our engine's choice (the developer, 10 December 2026): mix 6 dB below the original


def limit(v, full=32767.0, knee=0.8):
    """Soft limiter: straight up to knee * full, then bends smoothly towards full instead of clipping."""
    a = abs(v); k = knee * full
    if a <= k:
        return v
    import math
    y = k + (full - k) * math.tanh((a - k) / (full - k))
    return y if v > 0 else -y


def mix(vm, out, rate=22050, until=None, headroom=HEADROOM_DB):
    """Write every sound segment of the run to a 16-bit mono WAV at `rate`: 8-bit samples centred on 0x80,
    scaled by each object's volume and summed, as DirectSound did.  The original then clipped; we keep
    `headroom` dB in reserve (default 6) and soft-limit anything still over.  headroom 0 = the original's
    hard clipping.  Other rates are resampled by nearest sample."""
    import array, wave
    until = vm.t if until is None else until
    n = int(until * rate / 1000) + 1
    acc = array.array('f', bytes(4 * n))
    for snd in vm.sounds:
        for seg in snd.segs:
            t0, src, srate, gain, loop, cut = seg[:6]
            if not src:
                continue
            frm = seg[6] if len(seg) > 6 else t0         # a looped segment may start sounding part-way in
            end = min(cut if cut is not None else until, until)
            if not loop:
                end = min(end, t0 + len(src) * 1000 / srate)
            i0 = max(int(frm * rate / 1000), 0); i1 = min(int(end * rate / 1000), n)
            step = srate / rate; L = len(src)
            for i in range(i0, i1):
                k = int((i - t0 * rate / 1000) * step)
                if loop:
                    k %= L
                elif k >= L:
                    break
                acc[i] += (src[k] - 128) * gain
    g = 256 * 10 ** (-headroom / 20)
    over = sum(1 for v in acc if abs(v * g) > 32767)
    if headroom:
        pcm = array.array('h', (int(limit(v * g)) for v in acc))
    else:
        pcm = array.array('h', (max(-32768, min(32767, int(v * g))) for v in acc))
    with wave.open(out, 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(rate); w.writeframes(pcm.tobytes())
    print('sound mix %.2f s, %g dB headroom, %d samples %s -> %s' %
          (until / 1000, headroom, over, 'soft-limited' if headroom else 'clipped', out))


def parse_event(s):
    name, _, ms = s.partition('@')
    if ',' in name:                                     # X,Y = a click at that view position
        x, y = name.split(',')
        return (int(x), int(y)), float(ms or 0)
    h = int(name, 16) if name.lower().startswith('0x') else gbhash(name)
    return h, float(ms or 0)


def main():
    a = sys.argv[1:]
    if len(a) < 2:
        print(__doc__); return
    if a[0] == 'run':
        gdir, f = a[1], a[2]
        opt = {'--scroll': '0', '--ms': '0', '--shot': None, '--gvd': None, '--pcm': None, '--wav': None,
               '--headroom': str(HEADROOM_DB), '--fps': str(FPS)}
        events = []; sets = []; trace = False; i = 3
        while i < len(a):
            if a[i] in ('--event', '--click'):
                events.append(parse_event(a[i + 1])); i += 2
            elif a[i] in ('--move', '--down', '--up'):
                (x, y), ms = parse_event(a[i + 1]); events.append(((a[i][2:], x, y), ms)); i += 2
            elif a[i] == '--trace':
                trace = True; i += 1
            elif a[i] == '--set':                   # VAR=VALUE (hex names, e.g. 0x80000087=1), before the start
                k, _, v = a[i + 1].partition('='); sets.append((int(k, 0), int(v, 0))); i += 2
            else:
                opt[a[i]] = a[i + 1]; i += 2
        vm = VM(gdir, trace, gvddir=opt['--gvd'], pcmdir=opt['--pcm'], fps=float(opt['--fps']))
        for k, v in sets:
            vm.vars.write(k, v)
        try:
            vm.load(f, int(opt['--scroll']))
            vm.run_for(float(opt['--ms']), events)
        except Stop as e:
            vm.say('scene ended:', e.args[0])
        if opt['--wav']:
            mix(vm, opt['--wav'], headroom=float(opt['--headroom']))
        if opt['--shot']:
            from PIL import Image
            sc = vm.scene
            pix = gsf.view(sc.pic, sc.scroll)
            im = Image.frombytes('P', (640, sc.pic['h']), pix); im.putpalette(sc.pic['palette'])
            im = im.convert('RGB')
            for o in sc.objs:
                if o['type'] == 4 and o.get('ov') and o.get('playing') and not o['flags'] & 2:
                    draw_overlay(vm, o, im)
            im.save(opt['--shot']); print('view at scroll', sc.scroll, '->', opt['--shot'])
        hidden = [gsf.name(o['f24']) for o in vm.scene.objs if o['flags'] & 2]
        print('hidden at end:', ' '.join(hidden))
        print('scroll at end:', vm.scene.scroll)
        if opt.get('--save'):                   # OUT.reg[:slot]: the save gb.exe would write now (gbsave.py)
            import gbsave
            out, _, slot = opt['--save'].partition(':')
            print('save slot', slot or 0, '"%s"' % gbsave.write_vm(vm, out, int(slot or 0)), '->', out)
    elif a[0] == 'smoke':
        gdir = a[1]
        listing = '--list' in a; a = [x for x in a if x != '--list']
        files = a[2:] or sorted(f for f in os.listdir(gdir) if f.lower().endswith('.gsf'))
        ok = 0; bad = 0; ended = 0
        import io, contextlib
        for f in files:
            vm = VM(gdir)
            try:
                with contextlib.redirect_stdout(io.StringIO()):
                    vm.load(os.path.basename(f))
                    vm.run_for(10000)
                ok += 1
            except Stop as e:
                ended += 1
                if listing:
                    print(os.path.basename(f), 'left:', e.args[0])
            except (gsf.Bad, KeyError, IndexError, TypeError, ValueError, ZeroDivisionError,
                    FileNotFoundError, struct.error) as e:
                bad += 1; print(os.path.basename(f), 'ERROR', type(e).__name__, e)
        print('%d ran 10 s, %d left the scene, %d failed' % (ok, ended, bad))


if __name__ == '__main__':
    main()
