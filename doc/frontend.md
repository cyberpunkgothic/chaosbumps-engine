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

Icons: HorrorLand `setup\hland.ico` (48, 32, 16; same as gb.exe's), Mutant `SETUP\GOOSE2.ICO` (32, 16), Chaos Island
`CIsland.exe` icon 102 (32, 16). `setup\lwk.ico` on the Chaos Island ISO is a cartoon animal, not the game's icon.
