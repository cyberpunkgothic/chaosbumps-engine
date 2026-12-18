# The frontend (games list and importer)

## What it is to be (the user, 12 and 18 December 2026)

- Like Shimai Engine: games are imported into the engine, from an ISO, ripped files, or the original discs.
- Grounded in its era: a game compilation for Windows 95/98, themed like Chicago, maybe with Frosting (Plus!).
- Artwork and logos come from the games' own files, and show only for games that are imported.
- **Chosen, 18 December 2026: the Windows 95 window with a Plus! style theme per game** (mock-up
  `.tmp/fe/mock/a.html`, not in git). The CD-ROM menu mock-up was not chosen.

## Options (the user, 18 December 2026)

Every option is worded so that ticked is the best setting, and every game starts with all of them ticked. Mutant has no
quality options: they were for slow PCs, and it always runs at full detail. The frontend writes these to each game's
`settings.ini` (`%APPDATA%\ChaosBumps\<game>`):

| Option | HorrorLand | Chaos Island | Mutant |
|---|---|---|---|
| Full screen (F11) | `fullscreen=1` | `fullscreen=1` | `fullscreen=1` |
| Keep the pointer inside the game (F10) | `mouselock=1` | `mouselock=1` | `mouselock=1` |
| Full-colour videos (F9) | `fullcolour=1` | - | - |
| Smooth actor videos | `smoothactors=1` | - | - |
| Deinterlace videos (F9) | - | `interlaced=0` | - |
| Low end graphics mode (starts unticked) | - | `lowend=0` | - |
| Enhanced AI (tab "Game") | - | `enhancedai=1` | - |
| W, A, S, and D | `wasd=1` (mazes, tank game) | `keyscroll=1` (scrolls the map, arrows too) | `wasd=1` |

"Deinterlace" is the user's wording, because people know it: really the black lines between the video's lines are filled by
doubling each line.

"Low end graphics mode" is the one option that starts unticked. It is Chaos Island's own 8 MB version (`setchaos.exe`:
"Always use 8 MB version"), in for nostalgia: a separate mode with different map graphics, not a lower quality of the same
ones, which is why Chaos Island has it and Mutant has nothing like it (the user, 18 December 2026).

The programs' own defaults are the same except full screen, which is off until chosen; the frontend must write
`fullscreen=1` when it imports a game.

## About box (the user, 18 December 2026)

Name, icons of the imported games, "Version 1.0", "Copyright © 2026 cyberpunkgothic", the dedication, and a scrolling box
with our licence and the original notices. The dedication, word for word:

> Made for my mum, who wanted to play these games again.

The original notices are copied from each game's own start-up screen (HorrorLand `entry.gsf`; Chaos Island `copyright.SPR`;
Mutant's first screen), without the "Warning: ..." paragraph all three end with, and without the Microsoft lines in
HorrorLand's and Mutant's (the user: only what is directly related to the games). Full text in the mock-up:

- **Goosebumps™: Escape from Horrorland**
  - (C) 1996 DreamWorks Interactive LLC. All rights reserved.
  - "Escape from Horrorland" is a trademark of Parachute Press. Scholastic, Scholastic Productions, and associated logos are trademarks and/or registered trademarks of Scholastic Inc.
  - (C) 1996 Scholastic. All rights reserved.
  - Goosebumps and associated logos are trademarks and/or registered trademarks of Parachute Press, Inc.
  - (C) 1994, 1996 Parachute Press Inc. All rights reserved.
- **The Lost World: Jurassic Park - Chaos Island**
  - © 1997 DreamWorks Interactive L.L.C. All rights reserved. DreamWorks Interactive is a trademark of DreamWorks L.L.C.
  - The Lost World: Jurassic Park ™ & © 1997 Universal City Studios, Inc. and Amblin Entertainment, Inc. All rights reserved. Licensed by Universal Studios Licensing, Inc.
  - Chaos Island is a trademark of Universal City Studios, Inc. and Amblin Entertainment, Inc.
- **Goosebumps: Attack of the Mutant™**
  - © 1997 DreamWorks Interactive L.L.C. All rights reserved. DreamWorks Interactive is a trademark of DreamWorks L.L.C.
  - GOOSEBUMPS, PARACHUTE PRESS, ATTACK OF THE MUTANT and associated logos are trademarks of Parachute Press, Inc. Based on the Goosebumps book series by R. L. Stine (© Parachute Press, Inc.) published by Scholastic in the U.S. and other countries. All rights reserved. Scholastic and associated logos are trademarks of Scholastic, Inc.

## Launcher artwork: `setup95.exe` on each disc

The `.tmp/work` copies of HorrorLand and Chaos Island lack `setup95.exe`; it is on both ISOs. The importer must copy it
(or the picture from it).

| Game | Resource | Picture |
|---|---|---|
| Chaos Island | type `DIB`, id 111 | 400 x 302, 8-bit BMP |
| Mutant | type `DIB`, id 111 | 350 x 350, 8-bit BMP (id 110, same size: the Goosebumps Fan Club advert) |
| HorrorLand | type `ZDIB`, id 111 | 296 x 360, 8-bit BMP, packed |

`DIB` resources are whole BMP files, "BM" header included.

`ZDIB`: 28-byte header ("DLTH", u32 2, u32 4096 = block size, two more u32, u32 unpacked size at +20, u32 at +24), then
blocks of 4096 bytes unpacked, each a u32 packed size and LZSS data: flag bytes read from the low bit, 0 = literal, 1 =
u16 match with distance (w & 0xFFF) + 1 and length (w >> 12) + 3. Distances may reach back past the block's start;
whether blocks are in fact independent was not checked. The last block's packed size covers some extra bytes.

Icons: the launcher shows the largest real icon of each game at its own size, centred in a 48 x 48 space (the user wants
the highest resolution, and HorrorLand's with the red eyes). The title bar uses the 16 x 16, 4-bit ones.

| Game | Largest | Where |
|---|---|---|
| HorrorLand | 48 x 48, 8-bit, red eyes | `hland.ico`, `gb.exe` icon 101, `setup95.exe` icon 102 |
| Chaos Island | 32 x 32, 8-bit | `CIsland.exe` icon 102, `lwk.ico`, `setup95.exe` icon 102 |
| Mutant | 32 x 32, 4-bit | `GOOSE2.ICO`, `goose2.exe`, `setup95.exe` icon 102 |

Choose by size **and** colour depth: HorrorLand's 1-bit 32 x 32 has no red eyes (the first mock-up showed that one), and the
48 x 48 and 1-bit pictures in Chaos Island's `lwk.ico` and `setup95.exe` are an unrelated cartoon animal.
