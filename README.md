# ChaosBumps Engine (working name)

Own-code reimplementation of the engine behind late-1990s DreamWorks Interactive games, starting with
*Goosebumps: Escape from HorrorLand*. Work in progress; no playable build yet.

## Layout

- `doc/formats.md` - file formats and engine behaviour, worked out from the game files and `gb.exe`.
- `tools/` - Python tools (run with the project `.venv`):
  - `fsh2.py` - `.cfs` archive reader; `gsf.py` - scene files; `gvd.py` - video files; `gbhash.py` - name hashes.
  - `hlvm.py` - headless scene interpreter (scripts, events, overlay videos, sounds; `--shot` screenshots,
    `--wav` sound mix).
  - `winrun.py` - boots a reference Windows 95 pack in DOSBox-X and captures screenshots for comparison.
  - `vfwdec.c` - 32-bit Video for Windows test oracle (decodes frames with an installed codec DLL).
  - `re/dump.py`, `re/xref.py`, `re/vtable.py` - disassembly, cross-reference and vtable helpers for `gb.exe`.

## Not in git

- `.tmp/work/` - extracted game data (`hl/`, `gsf/`, `gvd/`, `ci/`, `mu/` ...) and disassembly listings.
  Copyrighted; never commit it.
- Codec DLLs (Intel Indeo) - proprietary; test use only.
- `build/` - preview clips and screenshots (contain game footage).
- `.venv/`, `.tmp/` scratch.

## Licence

GPL-2.0-or-later; see `LICENSE`. Not affiliated with DreamWorks Interactive, Scholastic, or Universal.
