# The tank game (vv321, the Monster Blood Bank cash machine)

**Status, 12 December 2026:** gb.exe's tank code fully read with Ghidra (`tools/re/ghidra.sh`; names in
`tools/re/ghidra/gb_names.txt`). **Ported** in both VMs: `src/core/cb_tank.c` (game + drawing, called
from `cb_vm.c` tick / op 0x01-0x02 / hit test and `cb_view.c`) and `tools/hltank.py` (same sums, same
order, no drawing; hooked into `hlvm.py`). Logs match on vv321 (fire, game over at 10833 ms, new game,
mouse steering) and the full 258-scene sweep. The `S` fix is in (below). Our enhancement (the developer's request):
WASD beside the arrow keys in the SDL player (Space already fired in the original). Play-tested by the
the developer, 12 December 2026: buildings load and stay put, game behaves as expected.

A hidden vector-graphics tank game (Battlezone-like) on the screen of the "Monster Blood Bank" cash
machine (scene `vv321`, a close-up; not an arcade machine as the first survey said), drawn with GDI lines
into a 340 x 120 box. Keypad digits are clickable at once (screen y = picture y + 66); 1313 needs nothing
else first (checked in hlvm). Original-game save: slot 2 "TANK GAME" in MazeReference.bat's disk
(`.tmp/tanksave/make.py`; disk backup before it `.tmp/mazeref/maze_before_tank.img`).

## How it starts (vv321's script)

- The machine has a 4-digit keypad: hot spots `#58DEE8A3`-`AC` = digits 0-9 (var `C0000015`), gosub
  `#59889499`. `#14989C73` (a click on the machine) arms it (`80000000` = 1). Each digit appends to
  `C000001F` (x 10 + digit) and lights one of 4 lamps (`#139CAC76`-`79`).
- After the 4th digit: **1313** hides the attract objects (`#43A69291`, `#52524F97`, `#0050494E`), shows
  `TANK` (`#54414E4B`, type 0x0D, at (47, 150), box 340 x 120, flags 0x8A) and calls
  `obj_v34 TANK, KEY_SPACE`; sets `80000080` = 1 (game on). Any other code: `obj_v34 #52524F97, 'play'`.
- Script handlers: `FIRE` (`#46495245`) plays `#35BEC11C`; `COLLIDE` (`#4C8C9391`) plays `#23FC0900`;
  `GAMEOVER` (`#16979297`) shows the `#16979297` object and plays `#6B424412`; `KEY_SPACE` (`#20CDCC89`)
  and clicking `TANK` call `obj_v34 TANK, KEY_SPACE`. `#554D8D9D` runs op `scene "tank.3d"`.
- **The game runs from the moment vv321 loads**: every object ticks hidden or not (0x411308), so the
  hidden player can already be dead when 1313 is typed. `obj_v34` then restarts it (see Space below);
  if the hidden player is still alive, 1313 just fires a shell.

## Objects and maths (gb.exe 0x412790-0x419CA0)

- **Vector**: 32 bytes, `double x, y, z; s32 w` (w = 1 "line to" in models). y points DOWN (ground at
  y 0, the camera at y -40).
- **Model instance** (base vtable 0x43F4A8; slots +0 dtor, +4 clone, +8 assign, +0x0C add score,
  +0x10 type, +0x14 update, +0x18 hit): +0x08 points, +0x0C count, +0x10 position, +0x30 box centre,
  +0x50 half sizes (x, y, z), +0x70 touched this tick (drawn white), +0x78 frame, +0x108 COLORREF,
  +0x10C on screen. Box = min/max of the points (0x4138B0).
- **Frame** (+0x78, 0x88 bytes): origin (+0x78), axes u (+0x98, starts (0,1,0)), b (+0xB8, (1,0,0)),
  c (+0xD8, (0,0,1), forward); +0xF8 = 170, +0xFC = 60 (screen centre), +0x100 = rotated flag.
  Model points go to the world as `p' = (-(b.p), u.p, c.p) + position` (0x4158C0) when +0x100 is set,
  else `p + position` (so model +x shows on screen to the left: a mirror, as shipped).
- **Turns** (yaw only in play): 0x413E10(n): `b = normalise((n+1) b - c)`, 0x414050(n):
  `b = normalise((n-1) b + c)`, then `c = b x u`. Not symmetric (n = 10: 5.19 deg / 6.34 deg). Pitch and
  roll versions (0x4195C0...) exist but nothing calls them with a non-zero angle.
- **Move** 0x412B00(frame, base, i, j, k) = base + b i + u j + c k (ints). 0x413DC0 = axis x int.
- **Projection** (0x414F90, camera = the player's frame): `d = p - origin; z = c.d (0 -> 1);
  x = 200 (b.d) / z + 170; y = 300 (u.d) / z + 60`, truncated (`__ftol`).
- **On screen** (0x414C70 / inline in the tick): world box centre = position + rotated centre; visible if
  centre + half or centre - half projects to 0 < x < 340, 0 < y < 120, z > 0. Objects not visible are
  not drawn at all (big ones pop out at the edges, as shipped).
- **Touching** (0x4142B0): plain axis-aligned box overlap of the two world box centres +- half sizes
  (half sizes NOT rotated); sets +0x70 on both.

## tank.3d (2,373 bytes, text, CRLF; in disk2.cfs)

Reader: skip spaces / CR / LF, read one char; ints = optional '-', digits, the char after the number is
eaten; a non-digit first char reads as 0 and is eaten. Flag char `F`/`f` = 0, anything else = 1.

    N <kind>                 kind M = plain model (0x417530), T = enemy (0x4178C0, vtable 0x43F508),
                             S = enemy too (0x4178C0, vtable 0x43F4E8, only its destructor differs)
      x y z F                position
      n                      point count
      x y z F|T              n points (F = move to, T = line to)
      r g b                  colour -> COLORREF r | g << 8 | b << 16
      (T/S only) x y z F     direction: frame from it (0x416E30), points rotated into it, box redone
      (T/S only) s           speed: velocity (0, 0, s); state 0
    C k                      copy of object k (clone keeps the class)
      x y z F                position
      x y z F                direction (0x416E30 on a fresh frame, points rotated, box redone)
    anything else            stop

0x416E30(dir): if x or z: `c = normalise(x, 0, z)`, `b = u x c`; then if y or z: `c = normalise(c.x, y, z)`
(raw y, z), `u = c x b`.

Objects as loaded: 0 `M` yellow (500,0,100), 1 `T` green tank (5000,0,-100) facing +x speed 3, 2-3 two
copies at (-8000,0,-500) and (-500,0,1000) facing +z, 4 `M` olive mountain (-2000,0,0), 5-11 seven
mountain copies at +-15000 / 20000, **12 `S`**. **Shipped bug**: `S` (a dark green building, 23 points)
goes through the enemy reader but the file has no direction / speed after its colour, so it reads
`C 12 / -1500 0 4700` as direction (0, 12, -1500) and speed **4700**, then stops at the next `F`: the 7
later copies (4 buildings, 3 yellow `M`s) never load and the building is a type 2 "enemy" moving 4700 a
tick. **Seen in the original** (the developer, 12 December 2026): a green shape flies across the screen in the
distance (always there); too fast to see on the radar. **THE DEVELOPER'S DECISION: fix it in our port.** Fix (approved and done): read `S` as a still building (like `M`: no direction / speed, no AI, not on the
radar), so the file reads to the end and the 4 building and 3 yellow copies appear.

## The game object (type 0x0D, 0x70 bytes, vtable 0x43F460)

Create 0x412790: box 340 x 120 (+0x10/+0x18), list +0x2C (count +0x30), loads tank.3d (0x4169C0), +0x48 =
load failed (always 0: the loader returns 1 even without the file), then the **player** (vtable 0x43F440):
a clone of object 1 (the tank), frame origin moved to (0, -40, 0), position = origin + (50, 40, -150),
speed (+0x128) 10, box redone; appended last. +0x54 = player.

Slots: +0x24 per pass (returns 1), +0x28 **tick** 0x416480 (every 66 ms = 15 a second), +0x2C hit test
0x4159D0 (mouse), +0x30 draw 0x415AA0, +0x34 `obj_v34` 0x414820 (Space / restart), +0x48 dtor.

- **Tick** (0x416480): nothing if +0x48 (game over). Box size -> +0x38/+0x40. Arrow keys (GetAsyncKeyState
  VK_LEFT/RIGHT/UP/DOWN) or +0x60 set -> player +0x114 left, +0x118 right, +0x11C forward, +0x120 back,
  +0x124 = Shift (strafe), +0x60 = 1 (keys own the controls until the mouse moves). Clear +0x70 on all.
  For i = 0 while i < count (re-read): `moved = obj->update(&player.frame.origin, &list)`; if moved:
  player -> on-screen test for every object, else for that object. (A shell that removes itself shifts
  the list, so the next object misses this tick; shells added during the loop run in the same tick.)
  Then player +0x70 -> post `COLLIDE`; player +0x110 (killed) -> +0x48 = 1, post `GAMEOVER`.
- **Mouse** (hit test 0x4159D0, a side effect of the hover / click hit test): point inside the box ->
  relative (x, y); if changed: right = x > 210, left = x < 130, forward = y < 35, back = y > 85; +0x60 = 0.
  The flags stay when the pointer leaves the box.
- **Space** (0x414820, a1 = 0 or KEY_SPACE, anything else ignored): if playing: shell from origin + 300 c
  towards origin + 1000 c, owner the player, speed 50; post `FIRE`. If game over and a player exists:
  clear the list, reload tank.3d, new player (as in create), on-screen test for all, +0x48 = 0.
- **Draw** (0x415AA0, GDI, clipped to the box, origin at its corner; pens green RGB(0,128,0), white, red
  RGB(128,0,0)): playing: every object but the player (player +0x70 cleared) as wireframe (0x4160D0:
  only if on screen; colour +0x108, white if +0x70; prev = projected position, each point projected,
  line prev -> cur if point w and both z > 0); gun sight (green): circle Arc(163,53,177,67), brackets
  (150,50)-(150,40)-(160,40), (180,40)-(190,40)-(190,50), (160,80)-(150,80)-(150,70),
  (180,80)-(190,80)-(190,70); radar (green): circle Arc(0,0,60,60), view lines (8,8)-(30,30)-(52,8);
  blips (d = position - camera, bx = int(b.d) x 60 / 15000, by = int(c.d) x 60 / 15000 + 30): type 2
  Rectangle(bx+30, 60-by, bx+35, 65-by), green pen if on screen else white; type 1 (shells)
  Rectangle(bx+30, 60-by, bx+32, 62-by) red. Rectangle fills with the DC's brush (white by default).
  Game over: a fixed "cracked screen" of green lines from (260,110) (see 0x415AA0 in the decompile).

## Player (vtable 0x43F440, 0x130 bytes)

Slots: +0x0C add score (+0x12C += a; never shown), +0x10 type 3, +0x14 update 0x413AE0, +0x18 hit ->
+0x110 = 1 (killed). Update: strafe mode: right/left = +-40 along b, no turning or forward; else forward /
back = +-10 (speed) along c, right = turn 0x413E10(10), left = 0x414050(10) (the later check wins). None
-> not moved. Else save frame + position, turn, move origin and position (new axes), test against the
list (first touching object); touching -> restore, not moved.

## Shell (vtable 0x43F4C8, 0x158 bytes; ctor 0x4150C0)

6 points (0,-50,0) (0,-50,50) (0,0,50) (0,0,0) (100,-25,25) (0,-50,50), all "line to", colour RGB(128,0,0),
not rotated; velocity = normalise(target - start) x speed; spin axis +0x130 = (1,0,0); owner +0x154;
age +0x150. Type 1. Hit (0x415610): age = 100. Update (0x415620): `s = normalise(v x axis).y`; s <= -0.2
-> turn a fresh frame 0x414050(10), s > 0.3 -> 0x413E10(10); if turned, rotate the points and the axis by
it (looks only); position += velocity; first touching object: none or the owner -> age += 1, alive while
age < 101 (moved), else drop from the list; another object -> its hit(), owner's add score(result), drop.

## Enemy (vtable 0x43F508 `T` / 0x43F4E8 `S`, 0x140 bytes)

+0x110/+0x118/+0x120 velocity (x, y, z per tick), +0x130 state, +0x134 count, +0x13C fire timer, +0x138
speed. Type 2. Clone (0x417CF0) copies velocity, state, speed (not the count or timer: ours start at 0).
Hit (0x4181F0): unless dying, score = int(v.z x 1000); state 3, colour 0x106363, count 40.
Update (0x418240, a1 = the camera point): timer -= 1, then by state (moves via 0x419220(turn, i, j, k):
save, yaw, origin and position += b i + u j + c k with i, j, k = int(v.x), int(v.y), int(v.z); first
touching object -> restore, return it):

- 0 hunt: `t = a1 - position; h = (-(b.v), u.v, c.v); s = normalise(t x h).y`; turn = s <= -0.2 -> +40,
  s > 0.3 -> -40, else 0 (only once rotated; before that 0); move.
- 1 evade (never entered): turn = s <= -0.2 -> -40, s > 0.2 -> +40; move; count -= 1 < 1 -> state 0.
- 2 blocked: move turning -20; free -> count -= 1 < 1 -> 0; else move straight; blocked again -> state 4.
- 3 dying: count -= 1; below 0 -> respawn at spot n (global counter 0x442C04, starts 0, never reset):
  (-3000,0,-3000), (3000,0,-3000), (3000,0,3000), (-3000,0,3000), then (3000,0,0) and back to the first;
  position only (not the frame), colour green 0x8000, velocity x 1.2, timer 0, state 0. Returns not moved.
- 4 reverse: save; turn 0x413E10(20); origin and position -= b i + u j + c k; touching -> restore, then
  move straight back (no turn); blocked -> state 2; free (first try) -> count -= 1 < 1 -> state 0.

After states 0/1 a touching object -> state 2, count 5, not moved. Otherwise (states 0, 1, 2, 4): if the
timer < 0 and rotated: timer = 150, `h` as above, shell from position + 100 h towards position + 1000 h,
owner this enemy, speed 50 (no FIRE event); moved.
