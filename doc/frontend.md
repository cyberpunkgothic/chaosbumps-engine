# The frontend (games list and importer)

## What it is to be (the user, 12 and 18 December 2026)

- Like Shimai Engine: games are imported into the engine, from an ISO, ripped files, or the original discs.
- Grounded in its era: a game compilation for Windows 95/98, themed like Chicago, maybe with Frosting (Plus!).
- Artwork and logos come from the games' own files, and show only for games that are imported.
- Two mock-ups made 18 December 2026, awaiting the user's choice: A = the user's idea (Windows 95 window, a Plus!
  style theme per game), B = a rendered CD-ROM autorun menu. Sources `.tmp/fe/mock/a.html`, `b.html` (not in git).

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
