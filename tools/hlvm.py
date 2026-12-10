#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""HorrorLand script interpreter: a headless model of gb.exe's scene runner, for working out behaviour before
the C core.  Facts and addresses are in doc/formats.md ("Running a scene").

    hlvm.py run GSFDIR SCENE.gsf [--scroll X] [--ms N] [--event NAME|0xHASH@MS ...] [--shot OUT.png]
                                 [--gvd GVDDIR] [--trace]
        load a scene, run its start-up code, then N milliseconds of frames (ONFRAME, posted events, 66 ms
        animation ticks, draw pass: view triggers and overlay videos), raising the given events at the given
        times; print what happened (videos, sounds, scene changes, pans, fades); optionally save the screen
        view at the end, overlay video included (needs ffmpeg).  GVDDIR defaults to a 'gvd' folder next to
        GSFDIR.
    hlvm.py smoke GSFDIR [FILE ...]
        start every scene and run 10 s of frames; report scripts that fail (unknown ops, bad objects)

Timing model: the original ran its loop as fast as the PC allowed (no frame cap) with animations on a 66 ms
clock; here a frame is 1000/60 ms and the 66 ms clock is kept exactly.  Sleep (op 11) advances the clock.
"""
import struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gsf, gvd
from gbhash import gbhash

ANIM_MS = 66                    # gb.exe 0x411308: object lists tick every 0x42 ms
FRAME_MS = 1000 / 60
ONFRAME, BACKGROUND, POINTER = gbhash('ONFRAME'), gbhash('BACKGROUND'), gbhash('POINTER')
LEAVING, DROP, OVER, EXIT = gbhash('LEAVING'), gbhash('DROP'), gbhash('OVER'), gbhash('EXIT')
TOKEN, INVTOKEN = gbhash('TOKEN'), gbhash('invTOKEN')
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
    def __init__(self, d, o):
        self.d = d
        ents, self.cs, self.cl = gsf.script(d, o)
        self.entries = {0: 0}
        self.entries.update({h: off for h, off in ents})


class Scene:
    """A loaded .gsf: script + type-8 scene + live copies of its objects."""
    def __init__(self, path, scroll=0):
        d = open(path, 'rb').read()
        self.name = os.path.basename(path)
        objs = gsf.walk(d)
        sc = [o for o in objs if o and o['type'] == 0x15]
        self.script = Script(d, sc[0]['at']) if sc else None
        pic = [o for o in objs if o and o['type'] == 8][0]
        self.pic = dict(pic)
        self.objs = []
        for c in pic['children']:
            o = dict(c); o['x'], o['y'] = gsf.pos(c)[:2]
            init_object(o)
            self.objs.append(o)
        self.pic['children'] = self.objs           # draw order = list order
        self.width = pic['w'] if pic['f54'] else 0  # panorama wrap width (0 = no scrolling)
        self.scroll = scroll % self.width if self.width else 0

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
        if o['frames'] and o['a']:
            start_seq(o, 0)
    elif o['type'] in (3, 5):
        o['cur'] = 0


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

    def position(self, t):
        if self.paused is not None:
            t = self.paused
        return self.f0 + int((t - self.t0) / self.ms)


class VM:
    def __init__(self, gsfdir, trace=False, seed=1, gvddir=None):
        if gvddir is None:                       # default: a 'gvd' folder next to the .gsf folder
            sib = os.path.join(os.path.dirname(os.path.abspath(gsfdir)), 'gvd')
            gvddir = sib if os.path.isdir(sib) else gsfdir
        self.gvddir = gvddir
        self.dir = gsfdir; self.vars = Vars(); self.rand = MSRand(seed)
        self.t = 0.0; self.next_anim = ANIM_MS
        self.log = []; self.trace = trace
        self.scene = None; self.held = None; self.queue = []
        self.inventory = []; self.inv_enabled = 0
        self.hover = 0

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
        self.scene = Scene(self.path(name), scroll)
        self.say('scene', self.scene.name, 'scroll', self.scene.scroll)
        self.raise_event(0)                      # start-up code (gb.exe 0x4119B0)

    # --- events ------------------------------------------------------------------------------------------
    def raise_event(self, h):
        """gb.exe 0x4108A0: run handler h in the video's script (not modelled yet) and the scene's; True if
        either had it."""
        s = self.scene.script
        if s is None or h not in s.entries:
            return False
        if self.trace and h:
            self.say('event', EVENT_NAMES.get(h, gsf.name(h)))
        self.run(s, s.entries[h])
        return True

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

    # --- frames ------------------------------------------------------------------------------------------
    def frame(self):
        """gb.exe 0x411340: ONFRAME, posted events, then the 66 ms animation clock."""
        self.raise_event(ONFRAME)
        q, self.queue = self.queue, []
        for h in q:
            self.raise_event(h)
        while self.t >= self.next_anim:
            self.next_anim += ANIM_MS
            for o in list(self.scene.objs):
                tick(self, o)
        for o in list(self.scene.objs):        # draw pass (0x4048E0 -> vfunc 0x24 of each object)
            if o['type'] == 6:
                self.view_trigger(o)
            elif o['type'] == 4:
                self.overlay_pass(o)
        self.t += FRAME_MS

    # --- type 6 triggers (gb.exe 0x40B550 draw, 0x40B790 tick) ------------------------------------------
    def screen_x(self, o):
        sc = self.scene
        x = o['x'] - (0 if o['flags'] & 1 else sc.scroll)
        if sc.width and x < 0 and x + sc.width < SCREEN_W:
            x += sc.width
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
        if not o.get('playing'):
            o['playing'] = True
            self.say('overlay video', gsf.name(o['f24']), 'play from frame', a1)
        else:
            self.say('overlay video', gsf.name(o['f24']), 'seek to frame', a1)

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
        elif op == 0x0F and me:                  # position = the position from the file + (a1, a2)
            x0, y0 = struct.unpack('<hh', struct.pack('<I', o['f0c_orig']))
            o['x'], o['y'] = x0 + s32(a[1]), y0 + s32(a[2]); sync_pos(o)
            if self.trace:
                self.say('overlay', gsf.name(o['f24']), 'moved to', o['x'], o['y'])
        elif op == 0x16:
            return ('gosub', a[0] & 0xFFFFFFFF)
        elif op == 0x17:
            return 'end'

    def run_for(self, ms, events=()):
        end = self.t + ms
        ev = sorted(events, key=lambda e: e[1])
        while self.t < end:
            while ev and ev[0][1] <= self.t:
                h, _ = ev.pop(0)
                self.say('input', EVENT_NAMES.get(h, gsf.name(h)))
                self.click(h) if h != BACKGROUND else self.click(None)
            self.frame()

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
            cond = True
            if op & 0x80000000:
                op &= 0x7FFFFFFF
                c, p = self.eval(d, p); cond = bool(c)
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
            if op == 0x26:                              # jump unless condition
                if not cond:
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
                for e in obj['b']:                  # (name lo, name hi, first sequence entry)
                    if (e[0] | e[1] << 16) == (a[1] & 0xFFFFFFFF):
                        start_seq(obj, e[2]); break
            elif obj['type'] == 4:
                self.overlay_play(obj, a[1])
            elif obj['type'] in (0x18, 0x19):
                self.say('sound', gsf.name(obj['f24']), 'play from', a[1], 'loop' if obj['f30'] & 1 else '')
        elif op == 0x03:
            if obj: obj['f24'] = a[1] & 0xFFFFFFFF
        elif op == 0x05:
            if obj: obj['flags'] |= 2
        elif op == 0x06:
            if obj: obj['flags'] &= ~2
        elif op == 0x07:
            if obj and obj['type'] == 4:
                if obj.get('ov'):
                    obj['ov'].running = False; obj['ov'].script = None
                if obj.get('playing'):
                    self.say('overlay video', gsf.name(obj['f24']), 'stop')
                obj['playing'] = False
            elif obj and obj['type'] in (0x18, 0x19):
                self.say('sound', gsf.name(obj['f24']), 'stop' if not a[1] else 'stop-if-done')
        elif op == 0x08:
            if obj and obj['type'] in (0x18, 0x19):
                self.say('sound', gsf.name(obj['f24']), 'toggle')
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
                x = o['x'] - (0 if o['flags'] & 1 else sc.scroll)
                if sc.width and x < 0 and x + sc.width < SCREEN_W:
                    x += sc.width
                self.vars.write(a[1], x); self.vars.write(a[2], o['y'])
        elif op == 0x0D:
            self.vars.write(a[0], a[1])
        elif op == 0x0E:
            pass                                   # repaint now
        elif op == 0x0F:
            if obj: obj['x'], obj['y'] = s32(a[1]), s32(a[2]); sync_pos(obj)
        elif op == 0x10:
            self.say('video player call', a)
        elif op == 0x11:
            self.t += a[0]
        elif op == 0x12:
            if obj: obj['scale'] = a[1]
        elif op == 0x13:
            self.pan(a[0])
        elif op == 0x14:
            self.say('fade', a[0])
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
        elif op == 0x18:
            if obj: self.held = obj; obj['held_flags'] = obj['flags']; obj['flags'] |= 0x1001
        elif op == 0x19:
            if self.held:
                self.held['flags'] = self.held.pop('held_flags', self.held['flags']) & ~2
                self.held = None
        elif op == 0x1B:
            self.queue.append(a[0] & 0xFFFFFFFF)
        elif op == 0x1C:
            o2 = sc.find(a[1])
            if obj and o2:
                obj['x'], obj['y'], o2['x'], o2['y'] = o2['x'], o2['y'], obj['x'], obj['y']
                sync_pos(obj); sync_pos(o2)
        elif op == 0x1D:
            self.say('inventory', gsf.name(a[0]), 'take' if a[1] else 'put')
        elif op == 0x1E:
            self.say('scene op', a)
            raise Stop(('scene', a))
        elif op == 0x1F:
            self.say('stop'); raise Stop(('stop',))
        elif op == 0x20:
            if obj: sc.objs.remove(obj)
        elif op == 0x21:
            if s32(a[2]) >= 0:
                self.pan(a[2])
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
            if o is not None:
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
            if ov:                                 # a1 != 0: pause (0x41D2C0), else resume (0x41D300)
                if a[1] and ov.paused is None:
                    ov.paused = self.t
                elif not a[1] and ov.paused is not None:
                    ov.t0 += self.t - ov.paused; ov.paused = None
            self.say('play/pause', gsf.name(a[0]) if a[0] else 'video', a[1])
        elif op in (0x04, 0x1A, 0x25, 0x00):
            pass
        else:
            raise gsf.Bad('op 0x%X not modelled' % op)

    def pan(self, target):
        """gb.exe 0x411B50: scroll the shorter way round to target, 8 pixels a step."""
        sc = self.scene
        if not sc.width:
            return
        target = s32(target) % sc.width
        steps = 0
        while abs(sc.scroll - target) >= 8 and steps < sc.width // 8:
            diff = (target - sc.scroll) % sc.width
            sc.scroll = (sc.scroll + (8 if diff < sc.width // 2 else -8)) % sc.width
            steps += 1
            self.t += FRAME_MS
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
    if o['type'] != 2 or not o['frames']:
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
    if not x:
        return
    (l, t, r, b), m = gvd.matte(gvd.buf(ov.d, c)[xo:xo + x])
    fr = video_frame(ov.path, i)
    # 0x41DA7B: doubled when header flag 4 is set, or (when asked) the video is at most 320 wide
    scale = 2 if ov.g['flags'] & 4 or ov.g['w'] <= 320 else 1
    fr = fr.resize((fr.width * scale, fr.height * scale), Image.NEAREST)
    mask = Image.frombytes('L', (r - l, b - t), bytes(255 * v for v in m))
    pic_y = (SCREEN_H - vm.scene.pic['h']) // 2        # the scene picture is centred (y 66 for 348 rows)
    im.paste(fr.crop((l, t, r, b)), (vm.screen_x(o) + o['rect'][0] + l, o['y'] + o['rect'][1] + t - pic_y), mask)


def parse_event(s):
    name, _, ms = s.partition('@')
    h = int(name, 16) if name.lower().startswith('0x') else gbhash(name)
    return h, float(ms or 0)


def main():
    a = sys.argv[1:]
    if len(a) < 2:
        print(__doc__); return
    if a[0] == 'run':
        gdir, f = a[1], a[2]
        opt = {'--scroll': '0', '--ms': '0', '--shot': None, '--gvd': None}
        events = []; trace = False; i = 3
        while i < len(a):
            if a[i] == '--event':
                events.append(parse_event(a[i + 1])); i += 2
            elif a[i] == '--trace':
                trace = True; i += 1
            else:
                opt[a[i]] = a[i + 1]; i += 2
        vm = VM(gdir, trace, gvddir=opt['--gvd'])
        try:
            vm.load(f, int(opt['--scroll']))
            vm.run_for(float(opt['--ms']), events)
        except Stop as e:
            vm.say('scene ended:', e.args[0])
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
    elif a[0] == 'smoke':
        gdir = a[1]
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
            except Stop:
                ended += 1
            except (gsf.Bad, KeyError, IndexError, TypeError, ValueError, ZeroDivisionError,
                    FileNotFoundError, struct.error) as e:
                bad += 1; print(os.path.basename(f), 'ERROR', type(e).__name__, e)
        print('%d ran 10 s, %d left the scene, %d failed' % (ok, ended, bad))


if __name__ == '__main__':
    main()
