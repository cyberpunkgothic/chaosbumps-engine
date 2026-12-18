# The 3D mazes (HorrorLand) - working notes

Started 11 December 2026. What the maze game is, as far as decoded; addresses are gb.exe's. Disassembly
scratch: `.tmp/maze/re/` (kept locally; `dumpall.py EXE START END` disassembles past data bytes).

## Files (disk1.cfs / disk2.cfs)

- `maze1.maz`-`maze10.maz` (5-39 KB): "DMAZ" files. **Decoded 11 December 2026** (`tools/mmaz.py
  list|check|map`; world reader 0x424240): "DMAZ", u32 version (1: the lists carry no class tags; a file
  without "DMAZ" would be version 0 with MFC class tags), u16 x 4 bounds (0, 0, 23040, 23040: 90 x 90
  squares of 256 units), then four lists, each a count (u16, ffff = u32) of records:
  - *Static* walls (0x427A40, 0x90-byte objects): line, 6 CString texture names (in pairs, one per side:
    ceiling, wall, floor; empty = none, e.g. a door's), u16 x 4 (`0, 256, 0, 0` throughout), u8 x 3, u16 k
    (k >= 5: u8, u16, u16, k -= 5) + k bytes.
  - *Dynamic* objects (CMerlinDynamic, 0x424960, 0x60 bytes): line, CString texture, u16 x 5, u8, u32
    (version 1). Only maze2 (1) and maze10 (26) have any. **Not walls** (checked 11 December 2026): a
    dynamic is a point object, the same class the game makes at run time for every token, beast and mummy
    sprite (0x402E90 -> 0x424820, added to world +0x30 by 0x424670). The line is unused (all zero); the
    u16s are +0x48 bottom, +0x4A top, +0x4C radius, +0x4E x, +0x50 y (constructor defaults 0, 0x100,
    0x80); +0x44 the texture (looked up only if the name isn't empty); the u8 is +0x54 = solid
    (0x426A00: hit when the octagon distance <= radius + r). Named ones join the name map 0x4452E8,
    like the switch/door walls, so the EXIT pass (0x407E70) and the ANIMSEQ pass (0x408320) see them.
    **Maze 2's one** is all defaults: no name, no texture, at 1792, 44032, outside the 23040 map. Nothing
    can reach, draw or trigger it: an editor leftover, ignored on purpose. **Maze 10's 26** are
    `EXIT_19_00`-`_25` (texture `EXIT`, not in mummy.tex; `_25` has none), radius 128, solid: the mummy
    maze's exits.
    Worlds keep the lists at +0x1C statics, +0x30 dynamics, +0x44 locations, +0x58 BSP.
  - *Locations* (0x427640, 0x14 bytes): name, u16 x, u16 y, u16, u16 (players: 255 or 256, then 64 or
    65: facing?), u16 m + m bytes.
  - *BSP* nodes (0x42D680, 0x60 bytes): line, u16 x 4, u16, double x 2, u16 m + m bytes. As many as
    statics in every maze.
  Here *name* (0x42D500) = CString + u16 n + n x u16 and *line* (0x42CED0) = name, u16 x1, y1, x2, y2, u16 m
  + m bytes. All ten parse; mazes 1, 3 and 6 end exactly at the file's end, the others leave 2-10,881
  bytes that the game never reads: fragments of older saves of the same maze (maze4's tail is a bigger
  STONE51 version), left by an editor that didn't truncate.
  Maze 3 (the sewers under the village trash cans): 92 walls, drops `PLAYER_5` / `PLAYER_6`, two beasts,
  32 tokens, `SWITCH0_1` / `SWITCH_2` opening `ENDEXITDOOR_1` / `_2` in front of the exits `EXIT00_6`
  (EXIT_VV) and `EXIT02_5` (EXIT_WV). Named walls and switches pair up by suffix (`SWITCH_SECRETDOOR_2`
  opens `DOOR_SECRETDOOR_2`). Placed things by name:
  `PLAYER_n` (start points, one per drop), `TOKEN00`-`TOKEN94`, `BADGUY_nn` (the beast in the sewers,
  mazes 1-9), `MUMMY_01` (maze 10 only), `SWITCH_*`, `DOOR_*`, `SECRET_DOOR`, `EXIT_<area>` (EXIT_WV,
  EXIT_HP, EXIT_BB, EXIT_VV, EXIT_VK, EXIT_DC: the way out to each part of the park), `ENDEXITDOOR_n`.
- Textures: WALL, FLOOR, CEILING, STONE51, BARS, GRILL, OLDWOOD (maze 10 only), and the door, switch and
  exit ones.
- `nomip.tex` (1.4 MB, 88 textures) and `mummy.tex` (483 KB, 46 pictures `MUM_n`, maze 10). **Decoded 11
  December 2026** (`tools/mtex.py list|png`; reader 0x4267E0, record 0x425860, all 88 + 46 parse to the
  file's last 2 bytes): a palette of 256 x (R, G, B, 0); a count (u16, ffff = u32 follows, 0x4270C0); per
  texture an MFC-style class tag (the first `ffff ffff`, u16 len, "CMerlinTexture"; later a u16) and the
  record: a CString name (u8 length), u16 n + n x u16 (skipped, 0x42D500), u16 flags (+0x14; 0 = opaque
  wall / floor / ceiling, 1 = sprite), u16 levels (all 1 here: "nomip"); per level s16 columns (+8), max
  (+0), rows (+0xC), max (+4), log2 size (+0x10), u32 pixel bytes + the pixels, u32 span count, then per
  **column** s16 k + k x (s16 first row, s16 last row): the column's opaque runs, whose pixels follow one
  another in the data (pointers built at load); then u16 m + m bytes. Walls, floors and ceilings are
  256 x 256 with one full span per column; sprites (tokens 64 x 64, decor 128 x 128, the rest 256 x 256)
  store only their opaque runs. Level 0 only is loaded unless 0x445320 says otherwise.
  Contents: WALL (stone blocks), FLOOR (cobbles), CEILING (planks), SWITCH_0/1 (a carved stone disc),
  SECRET_DOOR, BARS, GRILL?, DECOR1-3, TOKEN_00-14 (the token turning, 15 frames), E_S0_1-E_S7_7 (the
  beast: 8 view directions x 7 frames), EXIT_BB/DC/HP/MG/VK/VV/WV (signs naming the park areas, e.g.
  "WEREWOLF VILLAGE"); `mummy.tex`: the mummy's frames and maze 10's OLDWOOD.
- `tank.3d` (2,373 bytes): a 3D model, with the strings FIRE / GAMEOVER / COLLIDE near it in gb.exe;
  probably a different mini-game, not the mazes (not checked).
- Sounds: `maze.pcm` (music, 1.7 MB), `mazebeep`, `mazedoor`, `mazehowl1-4`, `mazemummy`, `mazeswitch`,
  `mazewin`.

## Code

- The goto (0x411E7B) sees a `.MAZ` name and calls **0x422900** `maze_run(file, drop, hwnd-ish)` instead
  of loading a scene. A result below 0 = ... (not yet followed).
- 0x422900: the drop indexes a table of "won" masks, two bits per maze: drops 0-1 -> 3, 2-4 -> 0x1C, 5-6 ->
  0x60, 7-8 -> 0x180, 9-10 -> 0x600, 11-12 -> 0x1800, 13-14 -> 0x6000, 15-16 -> 0x18000, 17-18 -> 0x60000.
  Already won = mask & game +0x10 (the save's "mazes won"). SetCursorPos(320, 240); a 0x81C-byte maze game
  object (0x421F90); `maze10.maz` sets its +0 = 1 (the mummy maze: `mummy.tex`, engine +0x40F0 = 1).
  Init 0x421FD0, run 0x422730(&won). Won: mazes |= mask and `$C000000F` (tokens) += engine +0x40A8 (the
  tokens picked up). Not won: mazes &= ~mask.
- 0x421FD0: 0x42CA80 (display setup?), the engine object (0x40F4 bytes, constructor 0x407490), its load
  0x408470(texture file, maze file, drop, arg), then 0x408C30, 0x408E40(2).
- Classes (MFC runtime class names): CMerlinStatic, CMerlinDynamic, CMerlinLocation, CMerlinBSP
  (0x423C3B-0x42414B), CMerlinTexture (0x42688A). A sine table at about 0x442E80.
- 0x422150: a typed cheat, "fizbin" (0x442D68), checked letter by letter (0x421F70 = key down); see
  "The cheat" below.

## Units and maths

- 256 world units = one grid square; angles are 0-511 (`& 0x1ff`, 512 = a full turn). Positions are ints.
- Trig: a 512-entry table at 0x487BA8, 64 bytes per angle, built at 0x42CA80; its first dword is
  sin(angle) as 16.16 fixed point (u16 fraction, s16 whole; 0x42C820 turns it into a double). cos(a) is
  read as sin(a + 128). 0x42C8A0 multiplies a 16.16 by an s16 (32-bit product, keep the high s16 =
  arithmetic >> 16).
- Distance (0x426950 and the point case of 0x42D2D0) is the octagon approximation: with dx = |dx|,
  dy = |dy|, `dx + dy - min(dx, dy) / 2` (the halving is `sar`).
- A *line* (wall, 0x42CFD0 after reading): p1 (+0xC, +0x10), p2 (+0x14, +0x18), flags +0x1C (2: x differs,
  4: y differs, 1: a point), bounds +0x20-+0x2C, d = p2 - p1 (+0x30, +0x34), |d|^2 (+0x38), angle +0x3C
  (0-511, from d). Signed distance of p to it (0x42D2D0): t = (p - p1) . d; t < 0: octagon distance to p1;
  t > |d|^2: to p2; else cross / trunc(sqrt(|d|^2)) as s16, where cross = (px - x1) dy + (y1 - py) dx;
  the end-point cases take cross's sign.

## The game loop (0x422730) and the step (0x4087E0)

- 15 frames a second: each frame a cheat check, the step, the 3D render (0x408A30: camera 0x4281E0 with
  the player's position, eye height and angle; renderer 0x42A580), a 10 x 10 box at (10, 10) (0x4089E0:
  filled 0xFF when engine +0x4034 is set; a debug light?), flip, PeekMessage, then sleep out the 67 ms.
- Step: the player's vfunc +0x10 (below) returns -1 (quit), 0, or 1 (left by an exit; player +0x58 = the
  exit's number). Then (if not done) every actor's vfunc +0x10 in turn (list at +0x406C, count +0x4070); a
  2 from one (the beast caught you) ends the maze lost unless +0x4034 (the cheat) is on. Then all
  animations tick (0x421EC0 on +0x4090's list).
- The mummy maze starts with the player turning in place (`0x421770(-8)` a frame) until facing 380-388.

## Camera (0x427EB0 object, 0xA0 bytes; setup 0x427FA0, 0x428B10, 0x428220)

- 3D view 640 x 348 at screen rows 66-414 (per-column clip tables), horizontal field of view 60 degrees
  (half angle 0x43F8A0 = pi / 6). Camera mode 3 = textured walls, floors and ceilings (0x428370 picks the
  span routines).
- 0x428B10(0x80, 0x3C): per column i of n = 640, `trunc((2 - cos((i - n/2) * 60 / n degrees)) * H * 0x80
  / 128)`, H = view height (camera +0x80). 0x428220: 2025 entries, `|(i - 1024) * 2 * (n / 2)| / cos(30)`.

## The player (vtable 0x43F780; step 0x421910, move 0x421550)

- Keys (0x421F70 = key down): Esc or End quits (step returns -1).
- Mouse: GetCursorPos against (320, 240). Turn = dx^2 / 9800 when |dx| >= 30, signed like dx. Speed = 75
  when |dy| > 200, dy^2 / 533 when |dy| >= 30, signed (up = forward).
- Left / Right arrows: turn -13 / +13; Up / Down: speed +75 / -75 (each also re-centres the cursor,
  0x4218F0).
- Action (0x421790), on Space or the primary mouse button (swap-aware: GetSystemMetrics(SM_SWAPBUTTON)),
  once per press: the point 100 units ahead; for each static wall with a switch object (+8), if the octagon
  distance from that point to the wall's midpoint is under 40, the switch's vfunc +4(1); a 2 back means it
  is an exit switch: done, player +0x58 = 0x407270 (its number).
- Move (+0x14): new = pos + (trunc(cos(a) * v), trunc(sin(a) * v)). Up to 3 tries: nearest wall
  (0x426980: smallest |signed distance| over the walls with +0x88 set, also its index and angle); if
  under 100 and not the wall just handled, slide (0x426B10, below); otherwise test the actors (0x426A00:
  octagon distance < their radius +0x4C + 100) and handle a touch (0x4211B0). +0x50 = moving backwards.
- Once moved: eye height +0x24 bobs +4 for three frames then -4 for three; every third move the position
  is added to the footstep trail (0x407390 on engine +0x4094).
- Touching an actor (0x4211B0): `TOKEN*`: the token goes (actor, location list), the beep plays, tokens
  left (+0x40A4) - 1, picked (+0x40A8) + 1. `EXIT*`: done, +0x58 = atoi of the name after its `_`
  (`EXIT00_6` -> 6). `BADGUY*` / `MUMMY*` with player +0x18 set: solid, slide round them (radius + 100).
- Slide (0x426B10(wall, wall angle, move angle, old, new, ..., &tries, backwards, 100)): picks the wall's
  normal facing the mover, pushes `new` out to 100 + 1 from the wall, and if that crossed the wall's line,
  back by twice the push. To port line for line.

## The beast (BADGUY_*, 0xB8 bytes, vtable 0x43F340; the mummy MUMMY_*, 0xBC, 0x43F370, derives from it)

- Init (0x40CFD0): the howls `mazehowl1-3` shared by all beasts (0x444A28, three), 8 animations of 7
  frames (name format at 0x442918, the `E_S<dir>_<frame>` textures), radius from the frame (+0x4C).
  Start: +0x14 = 256, +0x38 = 30, +0x3C = 7, +0x78 = 50.
- Step (0x40E2D0): walk towards the current trail point (0x40E210 -> move 0x40D140, the same slide as
  the player with 126 as the wall distance); within radius + 50 of the trail point, go on to the next
  (0x407470 / +0x58 mod the trail length). Howl: a counter + 1 each frame; when `rand() % (10000 / (d >=
  1280 ? 1 : 10)) < counter`, a random howl at volume -d/2 (0 under 1280, floor -1000), counter = 0.
  Picture: 16 directions from (beast angle - angle to player) & 0x1E0 >> 5; 8-15 mirror 7-0. Caught: d <
  radius + 115 and 0x40D5F0(player) -> the catch sound, step returns 2.

## Walls with objects (0x407FD0), switches and doors

- Static walls are lines with: textures (+0x40 ... +0x54: ceiling A/B, wall A/B, floor A/B), heights +0x70
  (floor, 0) and +0x72 (ceiling, 256), and three flag bytes: +0x7C / +0x80 side A / B see-through (masked
  texture; set from the texture's sprite flag, then from the file), +0x88 solid.
- By the name's start: `SWITCH*` -> a switch (0x406AD0, vtable 0x43F180), `DOOR*` -> a door (0x406E40,
  0x43F190), `EXIT*` -> an exit (0x407150, 0x43F1A0), `ENDEXITDOOR*` -> a door, also on the locked-exit
  list (+0x40C0 count, +0x40C4). Each object's key is the name after its **first** `_` (0x406A50); a
  switch works the door with the same key (`SWITCH_DOOR_3` -> `DOOR_DOOR_3`, `SWITCH_2` -> `ENDEXITDOOR_2`).
- Switch (0x406BF0, any argument): MAZESWITCH.PCM; toggles its door, then itself (+0x20), showing
  `SWITCH_1` when on, `SWITCH_0` when off. So a second press shuts the door again.
- Door (0x406F60): with argument 0 only: MAZEDOOR.PCM, toggles +0x18; open = the wall drops its own height
  below the floor (+0x72 = floor - height, +0x70 = that - height) and stops being solid; shut = back.
- Exit (0x407230): returns 2; its number is atoi(key) (`EXIT00_6` -> 6, `EXIT_19_3` -> 19).
- The action button calls vfunc +4(1) on every object wall in reach, so doors ignore it.
- The last token (0x4087E0 / 0x408730): MAZEWIN.PCM, and every locked exit door still shut opens. A maze
  already won starts that way (0x408730 at set-up) and makes no tokens (0x407AD0 is skipped).

## How a maze ends (0x422730, 0x422900, the goto 0x411E7B)

- The goto's scroll is the drop number. The step's results: quit (Esc / End) or caught (0x422670 first:
  the caught scene) give -1; an exit gives its number.
- Won = every token taken (tokens left 0), whichever way you leave; maze10 (the mummy): left by an exit.
  Won: mazes |= mask, `$C000000F` += tokens taken. Not won: mazes &= ~mask and the tokens don't count.
- -1: back to the scene the goto came from, at its scroll. 0-19: the table at 0x442A08 (scene, scroll):
  0 WV100 224, 1 VK100 2417, 2 WV100 1000, 3 BB300 416, 4 HP100 1960, 5 WV200 224, 6 VV200 2836, 7 WV330 0,
  8 HP100 3728, 9 HP300 2012, 10 VK300 329, 11 HP100 2264, 12 VV300 2399, 13 VV100 1238, 14 VK100 904,
  15 VV150 0, 16 BB100 1092, 17 HP500 416, 18 DC900 0, 19 VK700 2536.

## The footstep trail and the beast, more exactly

- Trail (engine +0x4094, 0x407300 / 0x407390 / 0x407470): a ring of 1000 points, all set to the start
  position, head 0. The player's move counter is `+0x40 = (+0x40 + 1) / 3` (a quotient); at 0 it adds the
  middle of the player's square (`x - (x & 255) + 128`) if that is more than 255 (octagon) from the head,
  and if it wasn't added sets the counter to 2. Lag of point i = head - i, mod 1000.
- Beast state (0x40E210): +0x64 set = wandering. Wandering: +0x7C counts down from 50; at 0, if the
  trail has moved, 0x40D6D0 looks for it (the 10 newest points, newest first; the first with no wall
  between is followed, at once) and otherwise the wander step 0x40DE10, a wall follower in state +0x5C:
  - 0 (0x40D770): turn +0x70 units, 7 a frame, then state +0x60.
  - 1: straight on at speed 30; on hitting walls 0x40DD80 takes the first wall hit that isn't the
    current one (+0x68) and 0x40D9F0: if it's within 189, run along it (0x40CD90 picks the wall's
    direction nearer the heading + 10, with the original's 255s, so the reverse is about +257) towards
    0x40D7A0's point: 126 off the end of the wall nearer to here + the wall's length, at that direction
    +-127, on this side of the wall; state 2.
  - 2: face that point, then walk to it (speed 30, no further than it); hitting a wall that isn't the
    current one (or more than one) takes a new wall; within 10 of the point, 0x40DBC0: from the wall's
    nearer end, look an eighth of a turn at a time (8 tries) at the beast's distance from the wall for a
    wall within 126 (0x40DA80), take it (0x40DB40) and go round the end on an arc (state 4); none: 1.
  - 3: walk up to 10 towards the point, then turn; facing it, state 2 (nothing seen sets 3).
  - 4: on an arc of 131 round the wall end (+0x84), 5 a frame, until within 5 of +0x70; then 2.
  - 6: walk (30, 15 or 1 by +0x74 - |+0x70|) and turn (nothing sets it); 5: nothing.
  Every move (0x40D140) notes the walls it slid on (+0x40, +0x44, +0x48); a move into another beast
  (closer than their radii together) stays put, turns +0x70 = (angle + 128) & 511 units and wanders on
  in state 1. After every move: within radius + 50 of trail point +0x58, the next point, or at the head,
  wandering afresh (0x40D5C0: state 1). Two beasts that end up overlapping (an arc places a beast without
  that test) stay parked, turning, since every move bumps the other. Seen in maze 4 (map:
  `build/preview/maze4_beasts_map.png`, 3000 frames, 11 December 2026): BADGUY_01 and 03 parked from
  frame 310; state 4's arcs (always the same way round, no wall test) took BADGUY_02 through the corner
  of walls 9 and 10 four times and BADGUY_00 through wall 53 once; and a gap in the level data (no wall
  at x 5120, y 2048-2304) let BADGUY_00 out of the maze and round its outside. Checked against gb.exe
  line by line; not yet seen in the original itself. Following: each frame a
  chance of giving up, `rand() % 100 <= min(lag - 20, 40)` (0x40E190), else 0x40D530: turn (0x40D4D0, 7
  a frame, never past the target) until within 10 of the point's direction, then move (0x40D400): speed
  30, or `lag / 30 * 30` when more than 30 behind, but no closer than its radius to the point and radius +
  107 to the player. Within radius + 50 of the point: the next one, or at the trail's head, wander again.
- Caught: radius + 115 from the player with no wall between (0x40D5F0, a segment test against every
  solid wall): the scream, mazehowl2 (0x444A2C: the first beast loads mazehowl1-3 into 0x444A28-30 at
  0x40D014, names at 0x4428E8; the roaming howls are one of those three; mazehowl4 is the mummy's, named
  at 0x40E664), the music stops, the palette turns red (a table at game +0x12; not yet read), and the
  eye height shakes 0, -7, -1, +4, 0, -3, -1, 0 (0x4225D0, one step per 34 ms), then +8 back.
  Then 0x4226FF holds the red view, sleeping 34 ms at a time, while the scream (mazehowl2, kept in
  0x4428E4 by 0x40E503) is still playing, and only then leaves the maze.
- Renderer facts read so far: 0x42A580 spreads the columns by equal angles, 85.33 angle units (60
  degrees) over the width, not by tangent; the camera has separate X and Y scales (+0x3C, +0x38; the
  renderer takes their log2). The 64 shades are built by 0x42C680(0.9, 1.0) from 0x4085EE.

## The drops into the mazes, and the lock (scene scripts)

Each drop is an op 21 goto to `mazeN.maz` whose scroll is the drop number (0-19): wv101 maze1, wv102
maze2, wv220 maze3, wv330 maze4, hp102 maze4, hp131 maze6, hp160 maze2, hp330 maze5, hp500 maze9 (via
slide.gsf), vk170 maze1, vk180 maze7, vk320 maze5, vv140 maze7, vv150 maze8, vv260 maze3, vv340 maze6,
bb110 maze8, bb311 maze2, dc900 maze9, vk600 maze10 (the mummy). Flag 0x80000045 shuts the drops at hp102,
hp160, vk170, vv260, and bb311 (and changes wv800 and wack.gsf). wv300 sets it on the first walk into the
Plaza (with 0xC0000012 = 0x56333087), and hp100 sets it again on the first walk back; no script ever
clears it, so in the original those five drops shut for good early on. For reference shots,
`MazeReference.bat`'s disk has the save "PLAZA MAZES" (slot 5): hp100 at scroll 3728, by hp102, with the
flag clear (built from "MAZE TEST" by `.tmp/plazasave/make.py`, 11 December 2026). Checked with it by
the developer: a Plaza maze gate that sits slightly out of line with its walls is the same in the original
(level data, not our renderer): leave it.

## Our implementation (src/core/cb_maze.c) and what is still to do

- Ported as gb.exe does it: the player's controls, move, wall slide and actor touches; tokens; switches,
  doors, locked exit doors, exits; the win rules and the results; the trail; the beast's following,
  wandering, speeds, howls and catch. Tests: `CB_MAZE_DEBUG=1 cbtool maze ...` prints each beast's place,
  state, wall and target every 30 frames; all of mazes 1-9 ran 3000 frames each without trouble.
- Ours, to be checked against the original: **the renderer** (a column ray caster: walls by their
  textures and heights, floors and ceilings from the nearest wall's side, sprites standing on the floor at
  their texture size in world units; rows outside the view left black). **Matched on 11 December 2026 to
  a DOSBox-X capture of maze 3's start** (`MazeReference.bat`, kept locally: the original with a save at the
  village trash can): equal-angle columns as gb.exe's; a vertical scale of 470 and the horizon at row 236
  (door frame edges within 3 pixels); shade step = distance^2 / 90000 (fitted on floor, walls and the
  door frame; the original's own rule not found). A per-pixel depth buffer, so tokens and the beast hide
  behind bars and other see-through walls. **The beast's wandering**: ported 11 December 2026 (above);
  one change: a new beast's search count starts at 50, where gb.exe leaves it unset (0x40CDF0 calls
  0x40D5C0 before it sets +0x78), which can stop a beast looking for the trail until it has once
  followed it. **Beast fixes (ours, 11 December 2026)**, against the maze 4 findings above and because a
  parked beast can block the player's way:
  - *Inside the maze*: `build_inside` flood-fills a grid of 64-unit cells from every location, blocked by
    solid walls (doors and exit doors count as open), so the outside, and maze 4's gap, are out of
    bounds. A move or arc step out of bounds is refused, and a wandering beast turns round.
  - *Arcs*: a state 4 step stops (state 1) if it would cross a wall, leave the maze or end within 120 of
    a wall, and a first step of more than 40 (the arc starting round the far side) walks on in state 2.
  - *Bumps*: beasts that already overlap may move apart (a move only counts as a bump when it ends
    closer than the radii and no further apart than before). A bump that would turn 0 units turns 256.
    After a bump the beast walks away for 30 frames: state 1 keeps sliding along the walls instead of
    taking a new wall, as in a one-beast-wide corridor every step touches a wall, and the follower could
    send it straight back (in maze 4 that locked BADGUY_01 and 03 in a dead end).
  - *Stuck*: a wanderer that has not moved for 60 frames outside state 0 (in maze 6 BADGUY_02 swapped
    between two walls meeting at a sharp angle, turning on the spot) turns round and walks on.
  Check (scratch, `.tmp/maze4map/check.py`): mazes 1-9, 3000 frames, no wall crossings and no beast
  out of the maze or parked, except maze 7's BADGUY_01 and 02, which start shut in behind DOOR_7 and
  DOOR_5 (the maze's design). Map: `build/preview/maze4_beasts_map_fixed.png`. **The red palette**
  (ours: green and blue quartered). **The caught shake** runs one step per 67 ms frame, not 34 ms.
  **Wall texture sides**: side B (the cross >= 0 side) is mirrored so signs read from both sides.
  **Door opening** is instant, as gb.exe's (0x406F60), not animated.
- The player (src/host/sdl/chaosbumps.c): the drop video's last frame (the grate open) stays up until the
  drop's one-shot sounds have finished, then the maze starts (ours: the original's pause while the maze
  loads, at a length we chose). One-shot scene sounds play on through the maze on a clock of their own
  and are cut afterwards (`cb_vm_mix_once`, `cb_vm_cut_once`), as DirectSound let them; looping ones wait.
  Caught: the red view is held until the scream is over (as 0x4226FF), then ours: half a second's fade
  to black. WASD work as the arrow keys (ours). `--maze-at X,Y,A` (tests) starts somewhere else;
  `--maze-keys` runs also use seed 1. `--maze FILE.maz,DROP` (tests, `cb_vm_goto_maze`) goes straight
  into a maze from the scene given, as if its script had dropped you in (no drop video), e.g.
  `chaosbumps.exe DATA vk600.gsf --maze maze10.maz,19`.
- Not yet: the light setup's per-colour limits; the original's own shade rule.
- **The cheat, "fizbin"** (0x422150, ported 12 December 2026). Typing f-i-z-b-i-n turns it on for that
  maze. A wrong letter starts the word again. gb.exe also wants exactly one key down at a time; ours
  takes the key presses in order. Then:
  - **T** takes every token: they're counted as picked up (+0x40A8 += +0x40A4) and removed. The
    last-token rule then plays MAZEWIN and opens the end doors.
  - **I** (+0x4034): a beast's catch no longer ends the maze. A 10x10 square at (10, 10) is drawn every
    frame (0x4089E0), white (0xFF) while I is on, black otherwise. Ours draws the square only once the
    cheat is on, and skips the scream (gb.exe would scream every frame while the beast stays on you).
    The mummy's catch doesn't count as a 2, so it still costs tokens.
  - **C** (player +0x18): BADGUY and MUMMY become solid, and you slide round them at radius + 100
    (0x4211B0). Ours slides as off a point at the beast. gb.exe's exact angle choice isn't read.
  - **D** in gb.exe (ours **L**, because D is our turn-right key) toggles +0x4030. That is bit 0 of
    the camera mode 0x428370(+0x402C * 2 | +0x4030, size): the span routines with or without the light
    table (0x428DA0 against 0x428E00), so it turns distance shading off and on.
  - **1, 2, 4** (+0x4028) set the renderer's pixel size. gb.exe starts at 2, which is the original's
    blockier look. Ours starts at 1 (sharp); 2 and 4 copy each block's top-left pixel.
  - Tests: in `cbtool maze --keys` and the player's `--maze-keys`, capitals and digits are typed, so
    `FIZBINT` collects every token.

## The mummy maze (maze10, drop 19 from vk600) - ported 11 December 2026

- Set-up: `mummy.tex` (OLDWOOD walls, floor and ceiling; the mummy; the tokens) and `mazemummy.pcm`.
  `PLAYER_19` stands in a long corridor facing away from the mummy (`MUMMY_01`, at its far end).
- **The start turn** (engine +0x40F0, set by 0x422083; 0x408823): until the player faces 0x17C-0x184 the
  player has no control and turns 8 units a frame (0x421770(-8)): from 128 that is 32 frames, about 2 s,
  ending face to face with the mummy down the corridor. The mummy doesn't move until it's over.
- **The mummy** (class 0x43F370, 0xBC bytes, derives from the beast: constructor 0x40E520 calls the
  beast's 0x40CDF0; vtable +8 load 0x40E610, +0x10 step 0x40E8B0; its name map entry is the location).
  - Load: the location's name is split on `!`: `MUMMY_01!MUM!30!60!14!` = name, picture prefix, picture
    count, speed (+0x38; beasts 30) and turn step (+0x3C; beasts 7). The pictures are an animation
    object (0x421B70; frames named `%s_%i` by 0x421DE0: `MUM_1` .. `MUM_30`, looked up by name; a missing
    one makes the load fail and there's no mummy). One picture from every side (no view directions);
    radius = `MUM_1`'s height / 2. The search count starts at 2 and restarts at 1 (+0x7C / +0x78; beasts
    50 / 50), so it looks for the trail every frame until it has found it.
  - Step: frozen while +0xB8 > 0 (counts down); else, unless the start turn is on, it moves exactly as
    the beast (0x40E210) at its own speed and turn. The howl dice are thrown as the beast's, but no
    howl plays. One picture a frame (0x421EC0), frozen or not. **Caught** (d < radius + 115, in sight,
    not frozen): the tokens taken (engine +0x40A8) - 3, not below 0; `mazehowl4` plays (loaded by the
    load into the howl slot 0x444A28 when it is the only beast, 0x4428E0 = beast count); frozen 30
    frames. The step returns 3, which the engine ignores (0x408948 acts on 2 only): **the maze goes on**.
    Standing next to it costs 3 tokens every 30 frames (it re-catches the frame the freeze runs out).
- **The exits**: the 26 dynamic objects `EXIT_19_00`-`_25` (0x407E70 wraps every EXIT* dynamic in an
  object, 0x402D90, on the actor list). Their texture `EXIT` isn't in mummy.tex, so they are unseen.
  Walking within radius (128) + 100 (0x426A00) touches one (0x4211B0): exit atoi("19_nn") = 19, VK700
  2536. One sits at each of the maze's 25 dead ends, and one (`_25`) just behind the mummy's start, at
  the corridor's end: map `build/preview/maze10_exits_map.png` (`mmaz.py map` now draws dynamics as
  green rings).
- Won = left by an exit (0x422730). Drop 19's mazes-won mask is 0 (0x422900's table has 19 entries on
  the stack; the slot after them, [ebp-0x18], is cleared first), so the mummy maze is never recorded as
  won and always has its 95 tokens. The tokens taken (less any the mummy took) are added on leaving.
- **Tokens, all mazes** (found on the way, 0x40EB80 / 0x40EC50; class 0x43F388): the 15 pictures
  `TOKEN_00`-`14` are looked up by name (mummy.tex stores them out of order), and the picture isn't a
  plain cycle: the token turns 32 units a frame and shows picture ((angle - angle to the player) & 511)
  * 15 / 512, so a turn takes 16 frames and depends on where you look from (gb.exe's mirror branch for
  pictures 15-29 can't be reached with 15).
- Checked (11 December 2026, `cbtool maze` and the player with `--maze`): the turn ends at 384 after 32
  frames; the mummy walks 60 a frame, catches at frame 54, then every 30 frames, with `mazehowl4`; walking
  into `EXIT_19_25` gives exit 19, won. Mazes 3, 4 and 7, 3000 frames: the beasts' traces identical to
  before.
- **After it: the fight in VK700** (a scene script, not the maze engine). The mummy `#554D4DA6` walks round
  the wrapping room (range 3000); clicking him (BACKGROUND `#12A0D7D7`) with the torch plays the back-away
  sequence (dx -3 a step), and if his getrect x is in 1600-1700 (the broken pillar) the pillar sequence and
  the roof fall follow. He starts at x -1568, so he only reaches the pillar's x after the per-pass wrap
  (0x4014F0, see formats.md) puts him at 1432. Our VMs had no such wrap until 11 December 2026, and he backed
  round the circle for ever (the developer's play-test). Fixed in both (`wrap_x` in cb_vm.c and hlvm.py); the Python
  run of the fight then plays the pillar and counts the hits 1, 2.
- Reference saves for the original (`MazeReference.bat`, built by `.tmp/mummysave/make.py` from MAZE TEST):
  slot 3 "MUMMY MAZE" (vk600 at 1179, the maze open: the hot spot is the lower half of the dark doorway left
  of the sarcophagus) and slot 4 "MUMMY FIGHT" (vk700 at 2536), 30 tokens each. They replaced slot 3's old
  "RIDDLE TEST".
