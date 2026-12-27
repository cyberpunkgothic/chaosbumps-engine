# The frontend (games list and importer)

## What it is to be (the developer, 12 and 18 December 2026)

- Like Shimai Engine: games are imported into the engine, from an ISO, ripped files, or the original discs.
- Grounded in its era: a game compilation for Windows 95/98, themed like Chicago, maybe with Frosting (Plus!).
- Artwork and logos come from the games' own files, and show only for games that are imported.
- **Chosen, 18 December 2026: the Windows 95 window with a Plus! style theme per game**. The CD-ROM menu mock-up was not chosen.

## Options (the developer, 18 December 2026)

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

Small Soldiers uses Full screen, Keep the pointer inside the game and Deinterlace videos, with the same defaults
as Chaos Island. It keeps its own `SmallSoldiers` folder. See [Small Soldiers](smallsoldiers.md) for its controls.

"Deinterlace" is the developer's wording, because people know it: really the black lines between the video's lines are filled by
doubling each line.

"Low end graphics mode" is the one option that starts unticked. It is Chaos Island's own 8 MB version (`setchaos.exe`:
"Always use 8 MB version"), in for nostalgia: a separate mode with different map graphics, not a lower quality of the same
ones, which is why Chaos Island has it and Mutant has nothing like it (the developer, 18 December 2026).

The programs' own defaults are the same except full screen, which is off until chosen; the frontend must write
`fullscreen=1` when it imports a game.

## About box (the developer, 18 December 2026)

Name, icons of the imported games, "Version 1.0.1", "Copyright © 2026 cyberpunkgothic", the dedication, and a scrolling box
with our licence and the original notices. The dedication, word for word:

> Made for my mum, who wanted to play these games again.

The original notices are copied from each game's own start-up screen (HorrorLand `entry.gsf`; Chaos Island `copyright.SPR`;
Mutant's first screen), without the "Warning: ..." paragraph all three end with, and without the Microsoft lines in
HorrorLand's and Mutant's (the developer: only what is directly related to the games). Full text in the mock-up:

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

## The launcher (`src/frontend/cb_launcher.c`, `build\ChaosBumpsEngine.exe`, 18 December 2026)

- **Drawing:** one bitmap in the mock-up's units (640 x 536) times a scale in quarter steps that fits the screen.
  Everything, boxes and menus too, is drawn by us; only Browse opens a Windows dialog.
- **Always a window** (the developer, 18 December 2026): no full screen, so no wallpapers either. The first version had both.
- **Pictures (`cb_art.c`):** read from the imported game.
- **Icons (the developer, 18 December 2026: every game has its own on the desktop, title bar, and so on):** the launcher writes
  `icon.ico` in the game's folder, 16 to 256 pixels, each from the best original picture. The games' own `.ico` files won't
  do: at 48 x 48 Windows would show Chaos Island's cartoon animal. The launcher passes it to the players (`--icon`), which
  set the title bar and taskbar sizes separately, and name their windows with the game's whole name.
- **Desktop icons:** "Put an icon on the desktop" when importing (ticked), or Game > Desktop Icon. A shortcut that runs the
  launcher with `--play HorrorLand` (`ChaosIsland`, `Mutant`, `SmallSoldiers`): it stays out of sight and ends with the game. Ours are known
  by those arguments, so another shortcut of the same name is left alone. Remove takes ours away.
- **The engine's own icon** (the developer asked for one, 18 December 2026): a compact disc with a reptile's eye for its hub and
  green slime over the top; dinosaur, horror, and 1990s CD-ROM. All drawn by `tools/make_icon.py OUT.ico [SHEET.png]`,
  nothing from the games. Used for the programs, the launcher's title bar (before, the chosen game's icon), and About.
- **The program files** carry the engine's own icon and each game's name (`src/frontend/version.rc2`), as no game art may be
  in what we give out.
- **Playing:** runs `chaosbumps.exe`, `cihost.exe`, `muhost.exe` or `sshost.exe` (from `bin`, its own folder, or `x86`), hides, and comes
  back when the game ends. An exit code other than 0 is reported; the hosts give 0 whenever the game ends itself.
- **Games folder:** `Games` beside the program, or `%LOCALAPPDATA%\ChaosBumps\Games` if that can't be written.
- **Also:** an ISO or folder can be dropped on the window. The keyboard works throughout (Tab, arrows, Alt + letters, F10).
- **Tests:** `--games DIR --settings DIR --script FILE` runs it without showing a window (commands at the top of the source).
  Clicks and keys go through the window procedure: the first version's called the click code directly, and so missed that
  no button answered the mouse (ReleaseCapture sends WM_CAPTURECHANGED, which dropped the click; found by the developer).
  `tools/test_launcher.py` clicks every control. Desktop icons made in a test go in its settings folder's `Desktop`.

## The package (`tools/package.py`, 18 December 2026)

`python tools\package.py` (after all four build scripts) makes the Windows release, with VERSION from the script:
`build\ChaosBumps Engine VERSION\`, and in the project's root `ChaosBumpsEngine-VERSION.zip` and
`ChaosBumpsEngine-VERSION-source.zip` (the committed source). The macOS and Linux releases are in [portable.md](portable.md).
Published so far: 1.0 (Windows) and 1.0.1 (all three systems), both on 18 December 2026.

- **In it:** the launcher, `Manual.html` (made from `MANUAL.md`; Help > Manual or F1), `bin` with the four players and SDL3,
  and `Licences`.
- **Logs:** the launcher passes `--logs`, so `cihost.log`, `muhost.log`, `sshost.log` and `crash.dmp` go in the game's settings folder, and
  Chaos Island's memory dump on every lost mission (for our tests) isn't made.
- **Tested on the original three games:** unzipped into a folder with a space and an accent, Chaos Island and Mutant imported by it, and all three games
  started. This found that HorrorLand's player couldn't open accented paths (it now sets the UTF-8 locale).

## The importer (`src/frontend/cb_import.c`, 18 December 2026)

Shared by the window and `build\cbimport.exe` (command line, for tests: `find`, `import`, `list`, `remove`).

- **Sources:** an ISO; a raw `.bin` / `.img` (mode 1 or 2) or a `.cue` naming one; a folder; or a drive, which is just a
  folder. The original is only read. A folder may hold the game at any depth up to 8, or HorrorLand's and Chaos Island's
  files loose. Mutant and Small Soldiers need their `DATA` and `SETUP` folders side by side.
- **Telling the games apart:** Chaos Island, Mutant and Small Soldiers by their exe. HorrorLand's archives have the same names as Chaos
  Island's (`disk1.cfs`, `disk2.cfs`); only HorrorLand's list `.gvd` videos.
- **HorrorLand's two discs:** either can come first. The first is copied, then the import asks for the other (`cb_need_disc`),
  as both may go in the same drive.
- **What is copied:** the files in `src/frontend/cb_known.h` (made by `tools/gen_known.py` from the developer's ISOs: name, size,
  CRC-32), including `setup95.exe` and the icons for the artwork. No drivers, DirectX, or installers.
- **Different files:** copied and reported, not refused (another release, or damage). A missing required file stops it.
- **Where:** `Games\HorrorLand`, `ChaosIsland`, `Mutant` and `SmallSoldiers`. `imported.txt` is written last, so a half-copied game never
  counts. A failed or cancelled import takes its files away again; Remove deletes only what was copied and keeps saves.
- **Settings:** `fullscreen=1` is added to the game's `settings.ini` unless it already says.
- **Saves:** Chaos Island's now live in `%APPDATA%\ChaosBumps\ChaosIsland` like the other games' (`redirect` in `cihost.c`).
  Ones in the game's folder are copied there once (`savesmoved=1`); the old files stay.

Tested with the developer's five ISOs (HorrorLand merged and as two discs), raw images made from one, loose files, accented
folder names, a cancelled copy, a cut-short ISO, an altered file, and missing files; all three games start from their imported copies. **Not tested:**
real discs (the developer will, if he finds his).

## Launcher artwork: `setup95.exe` on each disc

Each game's launcher picture is in `setup95.exe` on its disc, which the importer copies.

| Game | Resource | Picture |
|---|---|---|
| Chaos Island | type `DIB`, id 111 | 400 x 302, 8-bit BMP |
| Mutant | type `DIB`, id 111 | 350 x 350, 8-bit BMP (id 110, same size: the Goosebumps Fan Club advert) |
| HorrorLand | type `ZDIB`, id 111 | 296 x 360, 8-bit BMP, packed |
| Small Soldiers | type `DIB`, name `IDB_SPLASH` in `setup/SETUP95.EXE` | 640 x 480, 8-bit BMP |

`DIB` resources are whole BMP files, "BM" header included.

`ZDIB`: 28-byte header ("DLTH", u32 2, u32 4096 = block size, two more u32, u32 unpacked size at +20, u32 at +24), then
blocks of 4096 bytes unpacked, each a u32 packed size and LZSS data: flag bytes read from the low bit, 0 = literal, 1 =
u16 match with distance (w & 0xFFF) + 1 and length (w >> 12) + 3. Distances may reach back past the block's start;
whether blocks are in fact independent was not checked. The last block's packed size covers some extra bytes.

Icons: the launcher shows the largest real icon of each game at its own size, centred in a 48 x 48 space (the developer wants
the highest resolution, and HorrorLand's with the red eyes). The title bar uses the 16 x 16, 4-bit ones.

| Game | Largest | Where |
|---|---|---|
| HorrorLand | 48 x 48, 8-bit, red eyes | `hland.ico`, `gb.exe` icon 101, `setup95.exe` icon 102 |
| Chaos Island | 32 x 32, 8-bit | `CIsland.exe` icon 102, `lwk.ico`, `setup95.exe` icon 102 |
| Mutant | 32 x 32, 4-bit | `GOOSE2.ICO`, `goose2.exe`, `setup95.exe` icon 102 |
| Small Soldiers | 32 x 32, 4-bit | `setup/ssoldier.exe` icon 102 |

Choose by size **and** colour depth: HorrorLand's 1-bit 32 x 32 has no red eyes (the first mock-up showed that one), and the
48 x 48 and 1-bit pictures in Chaos Island's `lwk.ico` and `setup95.exe` are an unrelated cartoon animal.
