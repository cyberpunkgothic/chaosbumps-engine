# The tank game (vv321's arcade machine) - survey, 11 December 2026

**Status: paused 11 December 2026.** Next: decide how to read the code - Ghidra (decompiler, recommended;
~600 MB with Java, into `.tmp`, local only; not installed yet) or by hand from the disassembly
(`tools/re/xref.py dis`, full listing in `.tmp/mummy/gbfull.txt`, scratch). Then port the game as a
type 0x0D class in both VMs, with its drawing in the player.

A hidden vector-graphics tank game (Battlezone-like) on the arcade machine in scene `vv321`. Not ported yet:
both VMs reach it and then do nothing (a type 0x0D object is treated as a plain base).

## How it starts (vv321's script)

- The machine has a 4-digit keypad: hot spots `#58DEE8A3`-`AC` = digits 0-9 (var `C0000015`), gosub
  `#59889499`. `#14989C73` (a click on the machine) arms it (`80000000` = 1). Each digit appends to
  `C000001F` (x 10 + digit) and lights one of 4 lamps (`#139CAC76`-`79`).
- After the 4th digit: **1313** hides the attract objects (`#43A69291`, `#52524F97`, `#0050494E`), shows
  `TANK` (`#54414E4B`, type 0x0D, at (47, 150), box 340 x 120, flags 0x8A) and starts it with
  `obj_v34 TANK, #20CDCC89`; sets `80000080` = 1 (game on). Any other code: `obj_v34 #52524F97, 'play'`.
- Events while it runs: `#46495245` ("FIRE") plays `#35BEC11C`; `#4C8C9391` plays `#23FC0900`;
  `#16979297` shows the `#16979297` object and plays `#6B424412` (game over?); `#20CDCC89` / clicking
  `TANK` restarts (`obj_v34 TANK, #20CDCC89`). `#554D8D9D` runs op `scene "tank.3d"`.
  (gb.exe's strings beside `tank.3d`: FIRE, GAMEOVER, COLLIDE - posted as events by the game object.)

## gb.exe code

- Type 0x0D create 0x412790: a 0x70-byte object, run-time vtable **0x43F460**; box set to 0x154 x 0x78
  (340 x 120); loads `tank.3d` with 0x4169C0 (+0x48 = load failed); then builds a 0x130-byte object with
  vtable **0x43F440** (the player's tank / camera?; ctor 0x412E60).
- 0x43F460 slots: +0x24 per-pass update 0x414810, +0x28 0x416480, +0x2C 0x4159D0, +0x30 0x415AA0,
  +0x34 (obj_v34: start) 0x414820, +0x48 0x413AA0, +0x4C 0x413310.
- 0x43F440 slots: 0x414780, 0x413310, 0x4136F0, 0x414760, 0x413AD0, 0x413AE0, 0x414770.
- Code range about 0x412790-0x416E20 (~17 KB): function starts 0x412A30, A70, AB0, B00 (vector maths?),
  0x412E20, E60, 0x413290-0x4138B0, 0x413AA0-0x413E10, 0x414050, 0x4142B0, 0x414660-0x414820,
  0x414C10, C70, F40, F90, 0x4150C0, 0x415440-0x415620, 0x4158C0, 0x415960, 0x4159D0, 0x415AA0,
  0x4160D0, 0x416480, 0x4169C0 (loader, objects 0x140 bytes; 'T' -> 0x4178C0, 'S' -> ...).

## tank.3d (2,373 bytes, text, CRLF; in disk1.cfs)

    N <kind>            M, T, M, S (letter decides the class: 0x416A71 'N', then 'T', 'S', ...)
    x y z F             the model's place in the world
    n                   point count
    x y z F|T           n points: F = move to, T = line to (a wireframe)
    r g b               its colour
    [n]                 (T only: 3 = copies that follow)
    C k                 a copy: model k's ...
    x y z F             ... place
    a b c F             ... and a direction / turn
    
Models: `M` 500,0,100 (9 points, yellow 66 66 13: the shell / missile), `T` 5000,0,-100 (60 points,
green 0 128 0: the enemy tank; 3 more), `M` -2000,0,0 (23 points, olive 106 106 13: a mountain; 7
copies `C 4` round the edge at +-15000 / 20000), `S` -1000,0,-1000 (23 points, dark green 0 64 0: a
building; copies `C 12` and `C 0`).
