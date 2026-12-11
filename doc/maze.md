# The 3D mazes (HorrorLand) - working notes

Started 11 December 2026. What the maze game is, as far as decoded; addresses are gb.exe's. Disassembly
scratch: `.tmp/maze/re/` (not in git; `dumpall.py EXE START END` disassembles past data bytes).

## Files (disk1.cfs / disk2.cfs)

- `maze1.maz`-`maze10.maz` (5-39 KB): "DMAZ" files. **Decoded 11 December 2026** (`tools/mmaz.py
  list|check|map`; world reader 0x424240): "DMAZ", u32 version (1: the lists carry no class tags; a file
  without "DMAZ" would be version 0 with MFC class tags), u16 x 4 bounds (0, 0, 23040, 23040: 90 x 90
  squares of 256 units), then four lists, each a count (u16, ffff = u32) of records:
  - *Static* walls (0x427A40, 0x90-byte objects): line, 6 CString texture names (in pairs, one per side:
    ceiling, wall, floor; empty = none, e.g. a door's), u16 x 4 (`0, 256, 0, 0` throughout), u8 x 3, u16 k
    (k >= 5: u8, u16, u16, k -= 5) + k bytes.
  - *Dynamic* walls (0x424960, 0x60 bytes): line, CString texture, u16 x 5, u8, u32 (version 1). Only
    maze2 (1) and maze10 (26) have any.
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
- 0x422150: a typed cheat, "fizbin" (0x442D68), checked letter by letter (0x421F70 = key down?).

## Not yet

The .maz and .tex layouts, the renderer (resolution, texture mapping, lighting), movement and collision,
the beast's and the mummy's behaviour, switches, doors, tokens, exits, how a maze ends, and reference
captures from the original in DOSBox-X.
