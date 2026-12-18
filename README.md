# ChaosBumps Engine (working name)

Own-code reimplementation of the engine behind late-1990s DreamWorks Interactive games, starting with
*Goosebumps: Escape from HorrorLand*. Work in progress; no playable build yet.

Build (Windows, Visual Studio 2022 Build Tools): `tools\get_sdl3.bat` once (SDL 3.4.22), then `build.bat`.
`build\chaosbumps.exe DATADIR [SCENE.gsf [SCROLL]]` runs the game straight from its archives (DATADIR = the
CD's `DATA` folder with `disk1.cfs` / `disk2.cfs`): from `entry.gsf` (the intro) unless a scene is given, with
the scenes' scripts, animations, overlay videos, full-screen videos, transitions and sound. Space skips a video,
the hand follows the mouse (clicks, hover, the edge scroll, and the purse at the bottom edge as in the
original), Left / Right pan, PageUp / PageDown change scene, F9 switches videos between full colour and the
original's 256-colour look, F11 (or Alt+Enter) full screen, remembered for the next start in
`settings.ini` beside the saves (`--windowed` / `--fullscreen` override it for one run). While the window
has focus the pointer is kept inside the picture, so the edge scroll can't be overshot. F10 switches that
lock off and on, and it is remembered in `settings.ini` too (Alt+Tab frees the pointer). Escape (or End) the options menu: save, load (six slots, typed
names), continue, restart, score, about and its credits, and quit (through the score page, as the original).
`settings.ini` also keeps F9's choice (`fullcolour`), `smoothactors` (0 = actor videos as the original drew them),
and `wasd` (0 = only the arrow keys in the mazes and the tank game); all are on by default.
Saves are `GAME0.reg`-`GAME5.reg` in `%APPDATA%\ChaosBumps\HorrorLand\` (or `--saves DIR`): the original's
own save bytes in a REGEDIT4 file. The player uses only these files, never the registry; on Windows 95/98 or in
an emulator, regedit can import one for the original game (on modern 64-bit Windows the original most likely
won't see it). The magnet fishing for the key (ms210) works. The 3D sewer mazes (through the trash cans and
the other drops) are playable: tokens, switches, doors, exit signs and the beast. The view is our own
renderer and the beast's wandering is simplified; the mummy maze isn't done yet (doc/maze.md).

## Layout

- `src/core/` - the C core: `cb_fsh2` archives, `cb_gsf` scene files, `cb_view` drawing, `cb_gvd` videos,
  `cb_vm` the scene runner (scripts, events, purse, video and sound timing, the sound mix; a port of `hlvm.py`), `cb_video`
  video pictures (Indeo 3, RLE-8, RRAG);
  `ffmpeg/` = FFmpeg's Indeo 3 decoder (LGPL 2.1+, see its README).
- `src/frontend/` - the launcher (`build\ChaosBumpsEngine.exe`): games list, importer, options (doc/frontend.md)
- `src/host/sdl/chaosbumps.c` - the SDL3 player; `src/tools/cbtool.c` - the core from the command line
  (`list`, `extract`, `walk`, `view`, `views`, `iv3`, `vrgb`, `run`, `smoke`), used to check it against the Python tools.
  Note: `run --ms N` (as `hlvm.py run --ms N`) does not count the frames of script pans, so the scene time at the
  end can be later than N (wv100: N + 4267 ms).
  Player test options: `--click X,Y@MS`, `--move X,Y@MS` (the pointer; either turns the real mouse off),
  `--pan DX,FRAMES@MS` (a scripted pan, mouse off), `--dump DIR,MS`
  (the screen every MS of scene time), `--raw OUT.s16` (the sound sent to the device), `--256`, `--sharp` (actor videos as the original drew them).
- `doc/formats.md` - file formats and engine behaviour, worked out from the game files and `gb.exe`.
- `tools/` - Python tools (run with the project `.venv`):
  - `fsh2.py` - `.cfs` archive reader; `gsf.py` - scene files; `gvd.py` - video files; `gbhash.py` - name hashes.
  - `hlvm.py` - headless scene interpreter (scripts, events, overlay videos, sounds; `--shot` screenshots,
    `--wav` sound mix).
  - `winrun.py` - boots a reference Windows 95 pack in DOSBox-X and captures screenshots for comparison.
  - `cpuuse.ps1` - starts a program and prints its CPU use (percent of one core) in chosen time windows.
  - `cicx.py` - unpacks a Clickteam Install Creator installer (exe + `.Dnn` volumes) without running it.
  - `vfwdec.c` - 32-bit Video for Windows test oracle (decodes frames with an installed codec DLL).
  - `re/dump.py`, `re/xref.py`, `re/vtable.py` - disassembly, cross-reference and vtable helpers for `gb.exe`.
  - `re/ghidra.sh` (`GAME=gb|ci|mu`) - Ghidra headless import, names (`re/ghidra/*_names.txt`), and decompiles.
  - `re/memsearch.py` - finds a game variable in host `--dump` files by its values (or changes) at each dump.

## Not in git

- `.tmp/work/` - extracted game data (`hl/`, `gsf/`, `gvd/`, `ci/`, `mu/` ...) and disassembly listings.
  Copyrighted; never commit it.
- Codec DLLs (Intel Indeo) - proprietary; test use only.
- `build/` - preview clips and screenshots (contain game footage).
- `third_party/` - SDL3 (fetched by `tools\get_sdl3.bat`).
- `.venv/`, `.tmp/` scratch.

## Licence

GPL-2.0-or-later; see `LICENSE`. `src/core/ffmpeg/` is LGPL-2.1-or-later (FFmpeg). Not affiliated with DreamWorks Interactive, Scholastic, or Universal.
