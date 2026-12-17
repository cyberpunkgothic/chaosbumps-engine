# Goosebumps: Attack of the Mutant (step 7)

Started 17 December 2026. As with Chaos Island (doc/chaosisland.md), the original `goose2.exe` runs in our own
32-bit host, `src/host/mu/muhost.c`, with our DirectDraw, DirectSound and smackw32 (the Chaos Island host's files
in `src/host/ci`, shared). Build: `build_mu.bat [OUTDIR]` -> `build\x86\muhost.exe`; log `muhost.log` beside it.

## The disc

`MUTANT.iso` (the user's) extracted to `.tmp/work/mu` (419 MB; `SETUP\directx` left out):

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
  properly installed" without one (the user saw this in the first build). Only text, not a licence check, as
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

## Next

Main menu and input, sound effects (`.rsrc` WAVs through DirectSound), music (waveOut), the AVI path, then the
3D game itself. Reference: the user's prepacked copy in `D:\Desktop\DreamWorks reference` (not opened yet).
