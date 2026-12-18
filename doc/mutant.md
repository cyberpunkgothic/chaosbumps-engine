# Goosebumps: Attack of the Mutant (step 7)

Started 17 December 2026. As with Chaos Island (doc/chaosisland.md), the original `goose2.exe` runs in our own
32-bit host, `src/host/mu/muhost.c`, with our DirectDraw, DirectSound and smackw32 (the Chaos Island host's files
in `src/host/ci`, shared). Build: `build_mu.bat [OUTDIR]` -> `build\x86\muhost.exe`; log `muhost.log` beside it.

## The disc

`MUTANT.iso` (the developer's) extracted to `.tmp/work/mu` (419 MB; `SETUP\directx` left out):

- `SETUP\goose2.exe` (16 September 1997, 5.4 MB), `GOOSE2.INI`, `SMACKW32.DLL` (23 September 1996).
- `DATA\`: 68 `.SMK` videos, 26 `.WAV`, `GOOSE2.ID` (the CD's marker file), and `DX\<n>\` world folders
  (`2 3 5 6 7 8 B C L R W X`), each `DX.RES`, `FLATS.FLT`, `GAME.0`, `META.BIN`, `LOOKS.TXT`.

## goose2.exe (`tools/re/peinfo.py`)

- Watcom C/C++ (linker 2.18). Sections `BEGTEXT` (code, 0x401000), `DGROUP`, `.bss`, `.idata`, `.reloc`,
  `.rsrc` (4.4 MB: 144 WAV sound effects). Every section's VirtualSize is 0; `.bss` has a raw size but no file
  data. Image 0x400000-0x99E000. It has relocations, but we keep it at its own base, as Chaos Island.
- Imports: kernel32, user32, gdi32, advapi32 (RegOpenKeyExA / RegQueryValueExA only), winmm (waveOut,
  mmio, joystick, timeGetTime), smackw32 (10 functions, incl. SmackSummary), DDRAW (DirectDrawCreate),
  DSOUND (DirectSoundCreate), MSVFW32 + AVIFIL32 (AVI with ICDecompress; real DLLs for now).
- `GOOSE2.INI` is read by the game's own code (no GetPrivateProfile). Keys: keys, joystick, volumes,
  `CDEmulationDir`, `Detail`, `ScreenSize`, `SmallMovie`, `SaveSlot`, jump tuning.
- `tools/re/xref.py` now takes the first executable section when there is no `.text`.

## Start-up

- `HKLM\SOFTWARE\DreamWorks Interactive\Mutant` "Data Drive" (REG_SZ): the game opens
  `<Data Drive>data\goose2.id` (0x491F3E). If that fails it tries every drive A-Z for a CD-ROM holding it, then shows
  "Missing CD" (Retry / Cancel). Ours: the data folder.
- "PID": the copyright screen (0x48B360) shows the product ID Setup saved, or "Attack of the Mutant is not /
  properly installed" without one (the developer saw this in the first build). Only text, not a licence check, as
  Chaos Island's "Unlicenced Copy". Ours: "ChaosBumps Engine".
- DirectDraw: SetCooperativeLevel 0x51, 640 x 480 x 8, one back buffer; system-memory surfaces 640 x 480,
  320 x 240 (video), 480 x 24 (two strips).
- DirectSound primary 22050 Hz, 8-bit, stereo.

## Videos (smackw32 from September 1996)

- The 320 x 240 intro (4045 frames, 67 ms) is decoded into the 320 x 240 surface. The game copies
  each SmackToBufferRect rectangle on itself (0x4677E5, list at 0x4E4CAC, copy 0x468130).
- **Older Smack struct:** the game reads FrameNum at +0x374 and LastRect x, y, w, h at +0x378-0x384. Chaos
  Island's newer DLL has FrameSize and SndSize there and LastRect at +0x380. With the newer layout the game
  saw width 0 and copied nothing (black video). `ci_smack_old_layout = 1` (set by muhost) writes the
  rectangle where the 1996 struct has it.
- **SmackColorRemap type 0:** the game passes the video's own palette (`Smack->Palette`, RGB triples), with
  type 0. Chaos Island passes PALETTEENTRYs with type 4. Ours reads the palette by type (3 or 4 bytes a colour).
- Checked 17 December 2026: intro plays right (DreamWorks Interactive / And / Present / Goosebumps); Chaos
  Island's intro unchanged (still 1 colour moved).

## First play-test (17 December 2026)

The developer watched the intro in `build\x86\muhost.exe`:

- **Crash at the end of the intro** (0x466EA8 reading 0x1B). The game prints SmackSummary's figures to its
  debug log after a video (0x466C43). Its SmackSum is 20 dwords on the stack (ebp-0x60 to -0x10), with the video's
  pointer at ebp-8. Our stub zeroed 0x60 bytes and wiped that pointer. Now exactly 0x50 bytes.
- **Choppy video, sound in and out of sync.** Measured with `CI_SMKTIME=1`: frames fell up to 2.2 s behind
  and the sound queue ran dry. Cause: before every video frame the game spins on
  `IDirectDraw::GetVerticalBlankStatus` (0x495A34). Ours was `(GetTickCount() % 17) < 2`, and GetTickCount moves
  in 15.6 ms steps, so it came true only about every 187 ms. Ours now reports the last 8 % of each 60 Hz refresh
  on Flip's clock. WaitForVerticalBlank waits for the next refresh on that clock too. The Smacker frame clock
  uses timeGetTime (was GetTickCount).
- After: the whole 4045-frame intro, worst lateness 16 ms, sound queue steady at about 1.06 s (the video's own
  sound lead), no crash. The main menu (the castle, a hand holding the comic) follows. Chaos Island's intro and
  menu checked as well.
- New test aids: `CI_SMKTIME=1` (frame lateness and queued sound every 75 frames, both hosts) and
  `MU_STALL=MS` (muhost: where the game's thread is when it makes no calls for 80 ms).

## Settings (17 December 2026)

- **goose2.ini** is the game's only settings file. The game sets the current folder to its own (SETUP), reads
  `goose2.ini` there at start (0x437530), and writes it back when an option changes (0x43665C). Ours redirects
  any CreateFileA of `goose2.ini` to the settings folder (`%APPDATA%\ChaosBumps\Mutant`, or `--settings DIR`).
  The game folder stays as it came off the CD, and tests never touch the player's copy.
- A missing copy is made from the CD's `SETUP\GOOSE2.INI` with the best options (log: "goose2.ini: made ..."):
  - **Detail 3**: 0-3 (game +0x5F; the reader clamps to 3). The 3D view is drawn at 7/16, 1/2, 3/4, or full
    size, then stretched (0x46C7C4). The CD has 2; the code's own default is 1. F3 cycles it in debug mode.
  - **ScreenSize 3**: 0-3 (+0x60, DAT_004E4FFC). The view is 320x240, 400x300, 520x390, or 640x480 (0x46CB2C).
    The CD already has 3. F4 ("letterbox") cycles it in debug mode.
  - **SmallMovie no** (full-size videos; the CD already has it).
- The INI's `FullScreen` only picks the DirectDraw co-operative mode. Ours never switches the display mode
  (always a scaled window).
- **Full screen:** F11 or Alt+Enter switches borderless full screen, as in Chaos Island (shared `ci_ddraw.c`).
  It is remembered as `fullscreen=` in the settings folder's `settings.ini`. Checked: F11 in one run, and the
  next run starts full screen.
- `GAME=mu tools/re/ghidra.sh` now works (import done; full decompile in `.tmp/muaggro/all.c`).

## Menu and mouse (17 December 2026)

- **The title is the game's own 3D scene:** after the intro you stand at the castle holding the comic. Escape
  opens the comic (the menu): New Game, Load, Super Power, Save, Resume, Settings..., About, and Quit. Escape closes it.
  The Settings page shows Detail HIGH and Screen Size LARGE (from our goose2.ini). Music and Sound Volume are
  Medium (66/50/66 in the INI); left as they are.
- **Keys:** every key is read with GetAsyncKeyState (the INI's key numbers are scan codes, mapped with
  MapVirtualKey). Posted test keys (`--key`) don't reach it; tests use `--hold FROM:TO:VK`. GetAsyncKeyState
  reads the keyboard whichever window is active, so ours now answers "not pressed" while the game's window
  isn't the active one (shared `ci_ddraw.c`; Chaos Island too).
- **Relative mouse:** the game draws its own pointer and works on movement only. Every frame its controls
  update (0x4915D4) calls SetCursorPos at a centre point: 320,240 with FullScreen = yes (meant as the middle of
  a 640 x 480 screen), otherwise the desktop's middle. It then reads the point back with GetCursorPos. Each
  WM_MOUSEMOVE gives the delta "lParam - that point" (0x497DAA). The controls object (DAT_0051649C) keeps the
  delta at +8/+0xA and an unclamped running total at +4/+6.
  - A menu's pointer is 16.16 in its panel (+0x56/+0x5A), moved by the delta times 32000 (about 0.49 pixel per
    unit) and clamped to x 48 to width-48, y 0 to height-48 (0x48120C). The button set hit-tests with it
    (0x47F8B8, 0x47F348).
  - Ours (`ci_mouse_relative`, set by muhost):
    - SetCursorPos puts the real pointer in the middle of our picture, and GetCursorPos hands the game its own point.
    - WM_MOUSEMOVE becomes that point plus the movement in game pixels. Real pixels are scaled down to the
      picture, and the part under a game pixel carries over. Like the original at 640 x 480, the pointer moves
      about half as far as the mouse would move the Windows pointer.
    - The real pointer is left alone while the window isn't active or is being moved. With mouse lock off
      (F10), movement is measured from where the pointer was the frame before.
    - Before, 320,240 landed somewhere on the desktop and the menu couldn't be used.
  - Tests: real mouse moves are dropped. `--click X,Y` pushes the menu pointer into its corner, then moves it
    by (X - 48, Y) / 0.49. The new `--move MS:DX,DY` sends a raw movement.
- Found with the new `tools/re/memsearch.py` (`--dump` files after known `--move`s). Ghidra now names the
  import slots (`tools/re/ghidra/mu_names.txt`, `label` lines in Annotate.java), so the decompile reads
  `imp_GetAsyncKeyState` and so on.
- New Game plays the story intro (`1.smk`, the same video as the start-up intro); Escape during it returns to
  the comic. Played to the end, it ends at the castle.
- **Arrow keys** don't go through GetAsyncKeyState: scan codes H, K, M, P (the INI's 72/75/77/80) read flags
  DAT_005169A1-A4, set from WM_KEYDOWN/WM_KEYUP. Test aid `--press FROM:TO:VK` posts key-down (repeating), then key-up.
  Checked: Up walks to the castle door, Left turns. A raw `--move` doesn't turn the view (no mouse look
  seen yet; to check in the play-test).
- Commit f0e650f. Chaos Island's intro checked after the shared changes.

## Play-test 2 (17 December 2026): mouse fine, WASD, sound effects

- The developer: the mouse feels fine, arrow keys work, and the mouse turns the view in the 3D scene. Asked for WASD; no sound effects.
- **The game's own log:** the command-line word `abracadabra` (`muhost ... -- abracadabra`) makes it write
  `runlog.txt` in SETUP (DAT_005169A7, 0x4975F0), and likely its debug keys too (DAT_005169A0: F1 help, F2 frame
  rate, F3 detail, F4 letterbox). It showed "sound not loaded (pdsb==0, sound 16(WALK_TILE_1))" for every effect.
- **No sound effects, cause:** the effects are 144 `WAV` resources in goose2.exe, loaded with FindResourceA /
  LoadResource / LockResource (0x462064). Windows doesn't know our hand-mapped image, so FindResource failed.
  Ours walks the mapped image's resource directory (type, then name or id, then the first language).
  LoadIconA does the same for `GOOSE2_ICON`, so the window now has the game's icon. After the fix the log has
  no "sound not loaded" lines. One lookup with an empty name still fails (logged, harmless).
- **WASD:** W/A/S/D set the arrow flags directly (0x5169A3 up, A1 left, A4 down, A2 right; `ci_msg_hook` in the
  shared window procedure). The letters still reach the game as themselves, for typing names of saved games.
  Flags set by WASD are cleared when the window loses focus. Checked with `--press`: W walks to the door, A turns,
  and S backs off.

## Hidden things (checked 18 December 2026; read only)

- **Debug switch `abracadabra`** (command line): turns on the log (`SETUP\runlog.txt`, DAT_005169A7) and debug
  mode (DAT_005169A0). Debug mode gives:
  - F1 help ("Debug Commands"), F2 frame rate and health, F3 detail cycle, F4 screen-size cycle (0x474170,
    0x42060-ish in the 3D panel).
  - The splash and legal screens can be skipped (0x48BB9A).
  - New Game doesn't force the FullScreen and two other start flags (+0x2B, +0x40, +0x41; 0x4363C8).
- **Hidden debug page (options page 8, 0x48729C)** with:
  - "Level": a scene list (Scene 1 - lobby ... Scene 16B - roof, Scene 10B - Water, "Scene 14 - 5th
    (precedes 13)"; 0x4E5CC8).
  - "Invincible mode" toggled by **I** (DAT_004E9CCC) and "Recharge enabled" by **R** (DAT_004E9CCD).
  - Only the main menu's button 30 opens it, and only in debug mode (0x4848CC). Its hit area is
    963-1032 x 990-1007, off the 640 x 480 screen (frames 12/13 of `title.out`, records at 0x4E5E58). No
    keyboard neighbour leads to it either, so it can't be reached in the shipped game, even with `abracadabra`.
    The other buttons' areas, read from a dump, match the art (Settings 322-464 x 221-330).
- **Typed cheats (`cheat.cpp`, 0x403A60):** an engine that matches typed key sequences while control bit 4 is
  set, then calls a function. Each scene's cheat list (16-byte records at 0x4E1F00, +8) is empty in the
  shipped game, both in the file and at run time, so there are no cheat words.
- **Leftovers:**
  - A second scene list in the title panel (`ptitle.cpp`, 0x4E6860) adds "Scene 6 - lobby", "generic
    basement/lobby/5/7/8", and "(Test room)". No code reads it.
  - The movie table's `wtalk320.avi`, `17.avi`, and `pinkey01.avi` aren't on the disc.
  - **`DATA\30.SMK` is never used:** 18 s, the League of Good Guys celebrating in the Mutant's base (Pinky,
    the Gazelle, the girl on skates, Molecule Man, the ice hero). The exe and the level data never name it.
    Probably a cut ending. To watch it: `ffmpeg -i .tmp\work\mu\DATA\30.SMK -vf scale=640:-2:flags=neighbor
    -c:v libx264 -crf 16 -pix_fmt yuv420p -c:a aac 30.mp4` (or `ffplay` it directly).
- **Not secrets but worth knowing:**
  - Finding all 7 costume pieces (boots, gloves, cape, emblem, mask, belt, the whole costume) gives the
    better ending text ("...and found your costume!"). Otherwise: "Next time you play, try to find all the
    pieces".
  - `SETUP\ALL.SCR` is the sprite archive, not a screen saver.
- **Credits typos** (in the exe):
  - "Tina: Tim Steve Shatzberg" and "Tom: Tim Steve Shatzberg" (a stray "Tim" from Toadie Tim).
  - "David J. Wrigt".
  - **Fixed in muhost** (`fix_text`, was `fix_credits`; more fixes in mutant-oddities.md): the credits are a pointer table at 0x4E5784, drawn by
    0x482E7C. Tina's (0x4E59C8) and Tom's (0x4E59DC) entries now point at Toadie Tim's "Steve Shatzberg"
    (0x4D3E91); David's (0x4E5B64) points at muhost's own "David J. Wright" (no room in place). Each slot is
    checked against the 1997 exe first. Checked with a `--dump`.
- No special names at the name prompt and no other hidden key handlers were found. The big event switch at
  0x470318 is scene scripting.

## Higher colour? (checked 17 December 2026: none to recover)

Unlike HorrorLand (Indeo 3.2 videos are 24-bit, and the original showed them in 256 colours), Mutant has no
hidden colour:
- **Videos:** every video the game plays is Smacker, which is always 256 colours per frame. The movie table
  (0x4DF988, 80 entries of 0x1E bytes) also names `wtalk320.avi`, `17.avi`, and `pinkey01.avi` (four times). None
  is on the disc: they're leftovers. The Cinepak path (ICOpen 'vidc'/'CVID', `movie\video.cpp`) decodes to an
  8-bit 320x240 surface anyway. SmackColorRemap (to the video's own palette, 254 colours) moves 2 of the
  intro's colours to near ones; that's the only loss.
- **3D view and art:** the textures and art are PCX files in each level's `DX.RES` (897 headers, all 8-bit,
  one plane). Lighting goes through 33 shading tables (`pal%i.shd`, `palette.shd`): colour + light level ->
  palette index.
- The only way to get more colour would be to replace the game's span drawers with our own true-colour ones,
  working the light out from the palette rather than the shading tables. That would mean rewriting the
  renderer, not just changing the host. Not planned.

## Music, AVIs, and saved games (17 December 2026)

- **Music** isn't waveOut: the 26 `DATA\*.WAV` tunes are read with mmio (0x464E50) and streamed into a
  DirectSound buffer (88200 bytes, 22050 Hz 8-bit mono, flags 0xE8), so it already plays through our
  `ci_dsound.c`. A `--wav` recording has sound every second from the castle on (peaks 8000-20000).
- **The waveOut code** (0x46613C) is the AVI player's audio. None of the AVIs it names are on the disc. Nothing
  to do.
- **Does the game ask for the AVIs? (checked 18 December 2026)** The movie table at 0x4DF988 has 80 entries
  (0-0x4F, 0x1E bytes each; not 70). AVI entries: 1 `wtalk320.avi`, 2 `17.avi`, 3, 4, 24, and 33
  `pinkey01.avi`. The only reader is the movie player 0x436DA4, which takes the number in EDX; its 84 call sites
  all pass constants. Of the AVI numbers only **33** is ever asked for:
  - 0x444F15, in the player object's message handler (0x444460, vtable 0x4D9A74, set up at 0x43FA6C): on
    message 0x20E, if the player's heading (+0x46) is within 0xFA4 of 0x2000 and +0x56 (high word) > 0x800.
  - Message 0x20E is sent only by the enemy in `game\enemies\flo.cpp` (0x412B12): on its message 0x4C, when its
    byte +0x60 is 1. Whether any level has such a Flo, and in that spot, isn't known yet.
  - 1, 2, 3, 4, and 24 are never asked for.
  - **A missing AVI is harmless:** test with `--poke 11500:4df988=5023801` (New Game's entry 0 pointed at
    `pinkey01.avi`). The runlog says "Error: cannot open movie ...pinkey01.avi", the movie is skipped, and the
    game carries on to the castle. No crash, no message box. The same happens on a real install, so this is the
    original's behaviour.
- **Saved games** are `save.00`-`save.09` ("G2SV" header, then the name; 0x439700 scans them) in the game's own
  folder (SETUP). muhost now sends them to the settings folder, like goose2.ini: CreateFileA, DeleteFileA, and
  GetFileAttributesA go through `redirect()`. Checked: Save, slot 1, typed "TEST", Enter wrote
  `<settings>\save.00` (119 bytes from the castle), and the Load page lists "TEST" on the next run. Nothing is
  written to SETUP.
- Test aid note: the save name takes posted `--key` letters, but Enter must be `--hold` (key state).
  Comic buttons: Save 110,332; Load 90,228; slot 1 450,160.

## Game speed (18 December 2026)

- **The game's own counter:** `-- abracadabra`, then F2 in play (`--hold MS:MS:113` in tests) shows "25 fps" and
  "Health: 100/100" top left (0x47416C, `%i fps`). In the castle at Detail 3, Screen Size 3: a steady **25 fps**.
- **Why 25:** the game caps itself. 0x493A17, once a frame: spin on `timeGetTime` until the time stored at +0x18,
  then store now + 40 (`add eax, 0x28`). So a frame never takes less than 40 ms. It then tells 0x496500 (+0x39)
  whether it had to wait (0) or was already late (1). Our DirectDraw allows up to 60 flips a second, so the cap
  is the game's, and ours runs at its top speed, the same as a 1997 PC fast enough to keep up. Nothing to
  change for speed.
- `--stats` in the castle: Flip, Blt, Lock, and the text calls all 25.0 a second; **timeGetTime about 30 million
  a second**: the spin keeps one CPU core busy the whole time the 3D game runs (and during movies the
  GetVerticalBlankStatus spin, see above).
- Window X / Alt+F4: the shared confirm ("Quit Attack of the Mutant?") checked by the developer.

### CPU fix (the developer's request, 18 December 2026)

- **3D game:** `patch_frame_wait` replaces the 23-byte spin at 0x493A17 with a call to `frame_wait`, which
  sleeps (1 ms timer, `timeBeginPeriod(1)`) until 2 ms before the game's due time, yields the rest, and gives the
  same "had to wait" answer in [ebp-8]. Checked against the 1997 bytes first.
- **Movies:** `ci_vblank_sleep` (set by muhost only): GetVerticalBlankStatus sleeps until the blank starts and
  answers yes, rather than "no" millions of times. Chaos Island is unchanged (flag off; its intro checked).
- **Measured** (castle, 10 s, `TotalProcessorTime`): old build 103 % of one core, new 11.6 %; `--stats` Flip 25.0
  a second, timeGetTime about 250 a second (was 30 million). (A first try slept to 1 ms before and lost a little:
  24.8 fps.) Intro with `CI_SMKTIME=1`: frames at most 2 ms late after the first second, sound queue steady at
  about 1.06 s, 8 % of a core.

### The other two games (checked 18 December 2026, `tools/cpuuse.ps1`)

Neither has Mutant's spin. Chaos Island's frame cap sleeps (our 15 fps patch); HorrorLand's player waits with
`SDL_DelayNS`. Measured, percent of one core: Chaos Island intro 0.5, main menu 3.1, Mission 1 game world 1.7;
HorrorLand opening 4.7, a scene 6.9, maze 10 3.9. Mutant with the fix, same tool: 10.8 (castle).

## Reference copy (18 December 2026)

- The developer's pack `Install-GB2.exe` (+ `.D01`, `.D02`, about 489 MB) is a
  Collection Chamber Clickteam Install Creator installer. It was unpacked **without running it** by
  `tools/cicx.py` into `.tmp\muref` (111 files, 757.7 MB, every file's zlib/bzip2 stream complete at its listed
  size). The original pack is never touched.
- Contents: DOSBox SVN-Daum renamed `Run.exe`, `dosbox.conf` (S3 Trio64, Pentium, dynamic core, `cycles=max 105%`,
  512 MB, Glide emulation, windowed, Direct3D output), Windows 95 on `250.img`, and the CD as `CD\GB2.iso`
  (label "Mutant OEM"). Its goose2.exe is byte-identical to ours.
- `MutantReference.bat` (local, not published) checks for `.tmp\muref\250.img` and runs
  `Run.exe -conf dosbox.conf` there. Shut Windows 95 down before closing DOSBox (Ctrl+F9).
- Frame rate in the reference: the game's own counter (debug mode with `abracadabra` on the command line, then
  F2), the same one used for ours (25 fps cap).

## Palette ends: castle windows (the developer's play-test, 18 December 2026)

- **Bug:** the lit windows above the castle door (the "eyes") were black in ours, white in the reference copy.
- **Cause:** goose2 makes its palette with `CreatePalette(DDPCAPS_8BIT)` only (flags 0x4, no `DDPCAPS_ALLOW256`).
  Real DirectDraw then keeps entry 0 black and entry 255 white whatever the game sets, and the windows are
  index 255; our palette took the game's own (black) 255.
- **Fix (ci_ddraw.c `pal_lock_ends`):** palettes made without ALLOW256 keep 0 black and 255 white on create and
  every SetEntries; GetCaps returns the real flags. Castle now matches the reference. Chaos Island asks for
  ALLOW256 (0x44), so it is unchanged: screenshots at 5, 20, and 30 s are identical to the old build.
- **The developer confirmed** (18 December 2026). It also fixed the lobby vases: their highlight's centre was black, now
  white as meant. Any other black spot in a highlight or light was probably this same bug.
- **Frame cap in the reference:** the pack's goose2.exe is byte-identical, so the same 40 ms limiter (0x493A17)
  caps it at 25 fps; on slow hardware it can only run slower, never faster.

## Next

The 3D game itself: a play-test by the developer (levels, enemies, costume pieces, saving inside a level, the ending),
with the reference copy above to compare against.

## Options (18 December 2026)

The frontend shows no quality options for Mutant (the developer's choice): `goose2.ini` already starts at full detail. New in
`settings.ini`: `wasd=0` turns W, A, S, and D off (default on; both checked at the castle). Test runs (`--settings`) get a
private copy of the game's "already running" lock, so they can go side by side.
