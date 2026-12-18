# File formats

Working notes. Little-endian throughout.

## FSH2 archive (`.cfs`)

Used by Goosebumps: Escape from HorrorLand (`disk1.cfs`, `disk2.cfs`) and The Lost World: Chaos Island
(`disk1.cfs`, `disk2.cfs`). Attack of the Mutant does not use it (loose files).

**No disc swap in ours (the developer's decision, 12 December 2026).** gb.exe opens one disc's archive at a
time, and when a file is on the other disc it draws "Please insert disk %i into the drive. Press Enter
when ready..." (0x4065B0, using `index.mdi` and `diskid.N`). It does this even on the fan-merged disc,
which has both archives; the first time is between the forest and Vampire Village (bb310, `xx_vv.gvd`,
then vv200 from disk 2). Our engine opens both archives at start-up and looks every name up in both,
so there's no prompt and no pause: bb310 goes straight through `xx_vv.gvd` into vv200. The planned
frontend will import the games into the engine (from an ISO, from ripped files, or from the original
discs, as Shimai Engine does), copying both discs' archives, so play never needs a disc.

Header:

| Offset | Size | Meaning |
|---|---|---|
| 0x00 | 4 | `FSH2` |
| 0x04 | 4 | 0x1D |
| 0x08 | 4 | number of entries |
| 0x0C | 12 | zero |
| 0x18 | 4 | 1 (one root) |
| 0x1C | n | `Root\0` |
| +0 | 4 | unknown (Chaos Island 0, HorrorLand 0x40007731 / differs per disc) |

Then one directory record per entry, packed:

| Size | Meaning |
|---|---|
| 4 | record length = 8 + name length including NUL |
| 4 | type (always 2 = file in all four archives) |
| 4 | offset of the file header |
| n | name, NUL-terminated, mixed case |

File header (at the offset above):

| Offset | Size | Meaning |
|---|---|---|
| 0x00 | 4 | header length (not counting this field) |
| 0x04 | 4 | data start (absolute) |
| 0x08 | 4 | data end (absolute, exclusive) = next file header |
| 0x0C | 8 | Windows FILETIME (file date, 1996/1997) |
| 0x14 | 4 | 0 |
| 0x18 | 4 | type (2) |
| 0x1C | n | name, NUL-terminated, then padding up to data start |

Checked with `tools/fsh2.py check`: every entry in all four archives (HorrorLand 312 + 288, Chaos Island
185 + 709) agrees with its file header.

## Contents

HorrorLand: `.gsf` 285 (117 MB; scene files - script records and other data, see below), `.gvd` 263
(1.1 GB, video), `.pcm` 29 (raw 8-bit unsigned PCM, rate to be found), `.maz` 19, `.tex` 3, `.3d` 1.
The two HorrorLand discs' data files are byte-identical to the fan-merged single ISO.

Chaos Island: `.smk` 25 (Smacker), `.aud` 82 (music/speech), `.ast` 8 (sound banks), `.spr` 609 (sprites),
`.pal` 21, `.ldf` 147, `.udf` 1, `.txt` 1.

### HorrorLand `.gsf` scene files

Tool: `tools/gsf.py tree|walk|dis|check|bg|compose`. 258 files. A file is a list of objects read by the
generic object reader (gb.exe 0x40B980): `u32 type` (0 or -1 = end of a list), `u32 version` (must be 0x401,
else the object is dropped), `u32 1` (stored at object +4), then the class's load routine. Top level is
always a script (0x15) then a scene (0x08), sometimes with a 0x0B or 0x09 between: 205 files `15 08`, 45 `15 0B
08`, 7 `15 09 08`, 1 `09 08`. The scene's children follow its palette, up to a type-0 terminator. Checked: all
258 files walk exactly to their last byte (`gsf.py walk`).

**Object types.** Classes register `{type, create function}` in a linked list (head gb.exe 0x44275C) at
start-up; vtable slot 1 is the class's load routine, slot 2 returns the type.

| type | create | vtable | load | count | what |
|---|---|---|---|---|---|
| 01 | 401980 | 43F000 | 401A00 | 409 | still sprite (base + one picture) |
| 02 | 41A5A0 | 43F5C8 | 41AD90 | 673 | animated sprite (type 5 + sequence tables) |
| 03 | 40AC10 | 43F238 | 40AE60 | 2 | type 5 that starts on frame 0 |
| 04 | 408ED0 | 43F1C0 | 409750 | 23 | picture + video child (type 9); op15 works on these |
| 05 | 41A680 | 43F570 | 41A930 | 7 | multi-frame sprite |
| 06 | 40B380 | 43F2A0 | 40B8F0 | 62 | base + flag byte |
| 08 | 405520 | 43F290 | 4055A0 | 258 | scene picture; container (child objects follow) |
| 09 | 41C180 | 43F680 | 41E130 | 31 | video player (the file name is all it stores); top level in a `.gsf` = a video scene |
| 0B | 41EF40 | 43F750 | 41F100 | 45 | link table: u32 pairs (a, b), a uses b's data (see Sounds at run time) |
| 0C | 41E930 | 43F6F8 | 41EAE0 | 28 | text (op27 sprintf target) + font child |
| 0D | 412790 | 43F528 | 41A4B0 | 1 | base only |
| 0E | 40C860 | 43F528 | 41A4B0 | 1 | base only: ms210's fishing rope (run-time class vtable 0x43F2F8; "The rope", under op 1E) |
| 11 | 4030E0 | 43F070 | 4033E0 | 1027 | hot spot: base + polygon (in scenes and in video object blocks) |
| 15 | 409C40 | 43F218 | 409E20 | 257 | script |
| 16 | 40BAB0 | 43F2E8 | 40BE60 | 0 | variable table (sizes only) |
| 18 | 4058D0 | 43F128 | 405DE0 | 456 | sound in memory (DirectSound buffer) |
| 19 | 41B840 | 43F628 | 41C070 | 5 | streamed sound (raw `.PCM` file from the archive) / text (op27 sprintf target) |

**Base part** (gb.exe 0x41A4B0; all display objects start with it): `u32 name hash (+0x24)`, `u32 position
(+0x0C: s16 x, s16 y)`, `u32 box size (+0x10: s16 w, s16 h)`, `4 x s16 rect (+0x14: left, top, right,
bottom)`, `u16 flags (+0x28)`, `u32 n` + n bytes skipped. Flags: 1 = screen-fixed (does not scroll), 2 =
hidden (ops 05/06), 4 = no picture data stored, 0x10 = shadow sprite format, 0x20 = follows the curve, 0x100 =
hover events, 0x1000 = inventory item, 0x4000 = not clickable; 0x1000 / 0x2000 / 0x4000 set by ops 17 / 23 /
28. **Flag 8 is never read** (no test of it in all of gb.exe's code, direct or through a register) and no
script sets or clears it (ops 28/29 only use 0x4000, 1 and 0x1000), yet 2,882 scene objects carry it:
an editor-side flag, ignored at run time. Screen rectangle (0x41A410) = position + rect, minus the scene scroll unless flag 1, wrapped
by the panorama width.

**Packed data** (pictures and sounds): `u32 raw size`, `u32 packed size` (version >= 0x401), packed bytes; LZSS
(below) when the sizes differ.

| type | after the base part |
|---|---|
| 01 | `u32 +0x48`; unless flag 4: `u32 raw size, u32 +0x34, u32 packed size`, data |
| 05, 03 | type 01, then `u32 frame count`; unless flag 4, per frame: `4 x s16 rect, u32 raw size, u32 packed size`, data |
| 02 | type 05, then `u32 +0x68, u32 +0x70, u32 start frame (+0x50), u32 na, u32 nb, u32 n`, na x 14 bytes, nb x 6 bytes, n bytes |
| 04 | type 01, `u8` (bit 4 kept), then one child object; if it is not type 9 it is dropped and the next one is read |
| 06 | `u8 f` (bits 3-4 cleared); if `f & 0x20`: `u16` |
| 0C | type 01, `u32 n` + n bytes text, `u32 +0x154, u32 +0x15C` (+0x15C = the longest a typed save name may be, 10 for the slot labels); unless flag 4: 255 bytes (kept only if the first is 0xFF, else unread), then one child object (font) |

**Drawing text** (0x41ECC0; the text's own picture is not drawn): a pen starts at the text's box left/top
(position + rect, minus the scroll unless flag 1). A space moves it 20 pixels; any other character c draws the
font's (a type 05 object's) frame `table[c]` with that frame's box left/top at the pen, then the pen moves on by
the frame's width; a table value of 0xFF skips the character without moving; a frame number past the font's last
is frame 0. Without a table (0x41EB75): A-Z and a-z = frames 0-25, 0-9 = 26-35, everything else skipped. The
font draws with the text's flags 1 and 0x1000. ChaosBumps: `text()` in `cb_view.c`; `gsf.py view` draws the same
(both match on all 1,000 test views).
| 11 | `u32` (read and dropped), `u32 n` (+0x2C), n x u32 polygon points (+0x30): `u16 x, u16 y`, relative to the object's position |
| 18 | `u8 +0x30` (& 0x7F; 1 = loop), `s32 +0x38` volume (hundredths of a dB, 0 = full; only for version >= 0x3FF); unless flag 4: 16-byte WAVEFORMAT (PCM 8-bit mono; 22050 Hz in 451, 30000 in 2, 11025 in 1), `u32 raw size`, packed sound |
| 19 | `u8 +0x30` (& 0x73; 1 = loop), 16-byte WAVEFORMAT, `s32 +0x38` volume, `u32 n` + n bytes: the `.PCM` file name |

Types 08, 09, 0B, 15 and 16 have no base part. 09: `u32 n` + n bytes file name. 0B: `u32 n`, n x (u32, u32).
16: `u16, u32 n` + n bytes, `u16, u32 m` + m bytes.

**Sprite pictures** (flag 0x10 clear): rows top to bottom; each row is `(u8 skip, u8 count, count pixels)` pairs
until the row is exactly full (skips over 255 chain as `ff 00`); a few sprites end with a spare `xx 00` pair.
**Shadow sprites** (flag 0x10, only WV810.GSF): codes below 5 are two bytes (`00 n` skip n, `01 n` n shadow
pixels that darken the background), codes 5 and up are `code, count, count pixels`. Checked: all 5124 sprite
pictures decode exactly. Type 02 starts on frame `+0x50` (352 of 352 in range match the object rect); -1 = no
frame shown until an animation starts.

**Drawing a scene** (`gsf.py view FILE SCROLL OUT.png`). Object positions are *screen* coordinates (640x480);
the 348-row scene sits at y = 66. The **curve table** (scene +0x88: the 26-byte block at the start of the type
08 object, copied to gb.exe 0x444D18; if absent, 0x40B230 builds `(26-i)^2 / 1170`) bends the outer 26 of the
80 eight-pixel screen strips on each side: strip c uses `k = table[c]` (c < 26), `table[79-c]` (c > 53), else 0.
Background (0x41B3xx): strip rows `k .. h-k` of the panorama are stretched over the full height (Bresenham,
0x41B403: output row j shows source row `k + j * (h - 2k) / h`; when `k > h / 2` the step is negative and
the sum never turns, so every row shows row k - only `credits_misc`'s odd table would do that, and it is a
flat picture). **Flat pictures** (panorama flag +0x54 = 0, e.g. `entry.gsf`'s copyright card,
`credits_misc`): the loader keeps the pixels at +0x18 instead of +0x14 (0x40572A), the draw takes the plain
path 0x41B6F0 (rows copied straight, centred, from +0x44 / +0x4C on, no curve, no wrap; 0x404C17 picks it),
and the scene's table is not installed (0x40B102 copies it to 0x444D18 only if +0x54 is set, so curve-following
sprites in a flat scene would use the last panorama's table; not modelled). Found 10 December 2026: we had
bent entry's card, making its text wobble at the sides. The scroll lives at the picture's +0x44; the only
code that changes it is 0x405070 (dx, dy), called by the edge scroll, the pan (op 13) and the purse slide.
**Scroll range** (found 10 December 2026): the loader sets +0x30 = picture width - 640 (0x405742, for every
picture). If the picture's +0x58 is set (the header word before the panorama flag) it wraps: its last 640
columns repeat its first 640 (checked: all 33 such panoramas, column for column), and 0x405070 goes round by
+0x30, keeping the scroll in (0, +0x30] (0 becomes +0x30; 0x404F80 does the same when a scene is put in).
Otherwise the scroll stops at 0 and +0x30. The panorama draw (0x41B510) has no wrap of its own: it reads 640
columns on from the scroll. Until then both VMs went round the full width (a whole turn showed 640 px twice)
and never scrolled the 10 wide flat pictures (the credits, which wrap). Without +0x58: wv400, wv404-406,
wv500, wv600, vv500, dc850. An object's wrap width +0x2A is +0x30 if the picture wraps, else 0 (0x405300).
Sprites (0x4014F0): screen rect = position + frame rect - scroll (unless flag 1), wrapped: when the right edge
is off the left of the screen and left + wrap width < 640, on by the wrap width (0x41A410; never the other
way). Every pass (0x4048E0, called from the loop at 0x4114A5) also runs vfunc +0x24 on each object (0x4014F0 for
types 1, 2, 5 and 0C; types 3 and 4 reach it through 0x40AD80 and 0x409080), which keeps x on the circle in a
wrapping scene: if x + box width < 0, x += wrap width; if x + box width >= wrap width, x -= wrap width. So a
sprite walked off one end of the panorama comes back at the other, and getrect (op 2B, 0x4106F3 -> 0x41A410 at
scroll 0) sees the normalised x. vk700's mummy fight needs it: the mummy starts at x -1568 and backs away 3 a
step; only after the wrap (x 1432) can his rect reach the pillar test (1600-1700). Until 11 December 2026 both
VMs left x alone and he backed round the room for ever. The stamp (op 0E, 0x4021D0) paints at scroll 0 and again one wrap width on when it starts left of 640,
so the repeated end matches (until 11 December 2026 the C core re-tested "left of 640" after moving on, so it
never painted that copy: vk700's stamped fire vanished just before the wrap point); if `+0x48 != 0` the object is a parallax layer, shifted by `((l + r - 640) / 2) / f48`; if flag 0x20 it
follows the curve: column `((r - l) / 2 + l) >> 3`, `e = bottom if bottom > 240 else top`, y += `(e - k) * 480 /
(2 * (240 - k)) - e` (C division throughout). Checked against DOSBox-X in `wv100` at scroll 1256: outer
columns match to 0.4-0.6/255 mean difference; the rest is Lizzy's video overlay, the pointer and the lantern
flicker frame.

**Type 8, scene picture** (load gb.exe 0x4055A0): after `u32 8, u32 version (0x401), u32 1`:
`u32 n` (26) and n bytes of shade table (if n != 26 the bytes are skipped and a default table is built),
`u32 width, u32 height, u32 bits (8), u32 +0x58, u32 panorama flag (+0x54)`, `u32 +0x34` (version >= 0x3F2),
`u32 data size` (version >= 0x401; otherwise width x height), the pixel data, then a Windows LOGPALETTE
(`00 03 00 01` + 256 x R,G,B,flags = 0x404 bytes). Data smaller than width x height is LZSS (gb.exe 0x402FE0):
a flag byte per 8 items, LSB first; set = u16 w, copy `(w >> 12) + 3` bytes from `(w & 0xFFF) + 1` back; clear =
one literal. Panoramas (flag +0x54 = 1, 640x348 window, widths 1496-5072) store the pixels as vertical strips 8
pixels wide, each strip top to bottom. Child objects follow the palette.

Checked: 244 pictures decode (every LZSS stream ends exactly at its size), including 41 panoramas; 14 scenes
have no stored picture (height 0 or data size 0: video-backed scenes, `keep` and the 3D maze `ms*` scenes).

**Names** are 31-bit hashes (`tools/gbhash.py`, gb.exe 0x41B2D0): `h = rotl32(h, 8) + char` up to `_` or the
end; at `_`, `h = h + 2 * hash(rest)`; "0x..." = hex literal; result `& 0x7FFFFFFF`. Confirmed with
`BACKGROUND`, `ONFRAME`, `POINTER`. Script-defined names exist only as hashes.

**Script section** (type 0x15): `u32 0x15, 0x401, 1, count, 0, 0`, then `count - 1` entry points
`(u32 name hash, u32 code offset)` sorted by hash, `u32 code length`, code, `u32 n` + n bytes that the loader
skips (0 everywhere except `spray.gsf`, which carries 1133 bytes of the original script source text, e.g.
`hide spray` / `let %ldoor = 0`).

Statement (decoder gb.exe 0x409EE0): `u32 op`; if bit 31 is set, a condition expression follows first (op 0x26
inverts it). Arguments follow the signature table built at 0x409820 (45 ops, 0x00-0x2C): type 1/2 = expression,
3 = raw u32, `-1` (ops 0x1E, 0x25, 0x27) = u32 count then count-1 expressions.

| op | args | op | args | op | args | op | args |
|---|---|---|---|---|---|---|---|
| 00 | - | 0C | e,e,e | 18 | e | 24 | e,e,e |
| 01 | - | 0D | e,e | 19 | e | 25 | variadic |
| 02 | e,e | 0E | e | 1A | - | 26 | u32 |
| 03 | e,e | 0F | e,e,e | 1B | e | 27 | variadic |
| 04 | - | 10 | e,e | 1C | e,e | 28 | e,e |
| 05 | e | 11 | e | 1D | e,e | 29 | e,e |
| 06 | e | 12 | e,e | 1E | variadic | 2A | e x5 |
| 07 | e,e | 13 | e | 1F | - | 2B | e x5 |
| 08 | e | 14 | e | 20 | e | 2C | e,e |
| 09 | e | 15 | e,e,e | 21 | e x4 | | |
| 0A | e | 16 | e | 22 | e | | |
| 0B | e | 17 | - (return) | 23 | e,e | | |

Expression (evaluator gb.exe 0x401000): reverse Polish, ends with byte 08. `00 u32` = variable,
`01 u32` = constant, `22 text\0` = string, `+ - * d(unsigned div)`, `= /(not equal) < > G(>=) L(<=)`,
`& |` (logical), `!` (not), `U` (negate), `[` (array: variable (a+b) with bit 31 set), `_` (name join, as in
the hash).

Op meanings (executor gb.exe 0x40FEB1..0x4107A5, `case = op - 1`; `obj` = the scene object whose name is
argument 0, looked up with 0x405250; `var` = variable store at scene+0x4C, written by 0x40BD20). Working names,
as used by `gsf.py dis`:

| op | name | effect |
|---|---|---|
| 01, 02 | obj_v34 | obj->vfunc[0x34](a1). Type 2: start the animation named a1 (table b). Type 4 (0x409600): open the overlay video if not open (a1 = -2: load the file into memory first, 0x41D5B0; else stream, 0x41D710); a1 < 0: open only; else play from frame a1, or seek there if already playing. Types 18/19: play the sound from byte a1 (a1 < 0: carry on if playing, else from 0), looping if `+0x30 & 1` (Sounds at run time) |
| 03 | obj_set24 | obj+0x24 = a1 (renames the object) |
| 04, 1A, 25 | nop | - |
| 05 / 06 | hide / show | obj flags \|= 2 / &= ~2 (flag 2 = hidden) |
| 07 | obj_v38 | a0 = 0 and a video is playing: video 0x423530; else obj->vfunc[0x38](a1): type 4 stops the overlay (0x409580: decoder stopped, `playing` cleared, so no END); sounds: a1 = 0 stop now (no event), a1 != 0 let the current pass finish (its end is then posted) |
| 08 | obj_v44 | obj->vfunc[0x44]() (0x405DA0): sounds toggle: sounding -> stop(0), else play from 0 |
| 09 / 0A | later / earlier | move obj one place later / earlier in the draw list (0x405350 / 0x4053B0) |
| 0E | stamp | paint obj's current picture into the scene's background (0x4049B0 -> vfunc +0x1C, 0x4021D0: position at scroll 0, y less the picture's top, a panorama wraps; drawn whatever obj's own flags, so a hidden object can be stamped). wv100: when Lizzy's video ends her overlay is removed and the hidden `#10E3E801`, a tiny Lizzy at the stocks, is stamped. Until 10 December 2026 both VMs ignored it (taken for a repaint) and she vanished |
| 14 | fade | palette flash, mode a0 0-5 (0x404CC0; red, dark red, brighter, shake; see **Fade** below) |
| 0B | event | raise event a0 (0x4108A0; key presses use the same path with KEY_DOWN etc.) |
| 0C | getpos | (obj, or the held object if a0 = POINTER) screen box left/top (scrolled) -> var a1, var a2 |
| 0D | set | var a0 = a1 |
| 0F | moveto | obj position = (a1, a2 + scene list +0x4C, normally 0) |
| 10 | video_41dff0 | seek the full-screen video to frame a0 (a1 != 0: relative; clamped at 0), 0x41DFF0 |
| 11 | sleep | Win32 Sleep(a0 ms): the whole game waits |
| 12 | scale | object types 1-3 only: rects scaled by a1/128 (0x401C00) |
| 13 | pan | scroll the panorama to a0 the short way round, 8 px a step (0x411B50), held object hidden meanwhile |
| 15 | obj4 | object type 4 only (0x4095C0): seek the overlay to frame a1 (a2 != 0: relative), 0x41DFF0 |
| 16 | gosub | continue at entry point a0 (0x40A030) |
| 17 | end | stop this handler |
| 18 / 19 | grab / release | grab (0x4101DC): stow what is held, hold obj (see Inventory). release (0x410236): a0 != 0 stow the held item into the purse; a0 = 0 put it back into the scene and hold the pointer again |
| 1B | post | append a0 to a global queue (critical section 0x444B0C) |
| 1C | swappos | swap the positions of objects a0 and a1 |
| 1D | invsel | (0x410431) a1 != 0: take purse item a0 into the hand; a1 = 0: put scene object a0 away into the purse, hidden (stowed first if held) |
| 1E | scene | variadic, 0x40C6F0: sub-function a0 (table 0x442870; see "Op 1E" below) |
| 1F | stop | end handler and set scene+0x54 = 1 |
| 20 | remove | take obj out of the scene lists |
| 21 | goto | if a2 >= 0 pan the current scene to a2; fade; raise LEAVING (0x411C8B; both our VMs since 13 December 2026, log line `LEAVING`); play transition video a0 ("" = none); load scene a1 at scroll a3 (0x411B50 + 0x411C50). `entry.gsf`: `"gbv1.gvd", "wv100.gsf", 0, 2280` = the whole intro, then the village square at scroll 2280. **It returns** (12 December 2026): the destination's start-up runs inside the goto, then the calling handler goes on with its next statement, now finding objects in the new scene. vk710 takes the ring, goes to vk700, then plays `#320C0FFA`, vk700's key-item jingle. dc400, hp140, vk600, vv200 and wv800 hide, set or test things after coming back (wv800: 2 tokens off after the wolf). The C VM keeps the rest of each running scene handler (`keep_rest`, innermost first; a nested goto's leftovers go in front) and, in follow mode, runs it once the destination is in (`run_cont`; log line "after the goto"). hlvm and `cbtool run` without `--follow` stop at the goto as before |
| 22 | set58 | game +0x58 = a0: may the purse open (install sets 1 unless it is a video scene) |
| 23 | flag2000 | obj flag 0x2000 = a1 != 0 |
| 24 | random | var a0 = a1 + rand() % (a2 - a1 + 1) (MSVC rand) |
| 26 | jump | go to code offset a0 (raw u32; 0x410627) unless its condition is true: 0x409EE0 runs a statement when its condition holds, but op 26 when it does NOT, so a plain `jump` always jumps. The overlay mini-interpreter (0x409260, ops 05-1B only) skips it |
| 27 | sprintf | variadic: text object a0, format a1, values a2...; wvsprintfA into it (object types 0x0C / 0x19), e.g. `"%i OF", tokens` |
| 28 / 29 | setflags / clrflags | obj flags \|= a1 / &= ~a1 |
| 2A | setrect | obj->vfunc[0x20](a1, a2, a3, a4): clip rectangle, flag 0x40 (0x4016C0) |
| 2B | getrect | (obj or held) rectangle in panorama coordinates -> vars a1..a4 (0x4106F3; x already kept on the circle each pass, see the wrap under the panorama notes) |
| 2C | play | a0 = 0 and a video is open: video resume/pause (a1); else obj->vfunc[0x3C] / [0x40] (type 4: pause / resume; sounds: see Sounds at run time - pausing a type 18 sound ends it) |

**Op 1E** sub-functions (a0; the rest are a1...):
- 0 (0x40C710): the type 4 overlay named `ridwall` (wv130's riddle wall) gets video a1 from the table at
  0x442888 (19 names: `wv130r1/r2/n3/r5-r10/r12/r13/r15/r19/n4/n11/n14/n16-n18.gvd`), 0x409690. The token
  slot runs it with `$C0000011` (14-18 = the n videos when no riddle is left).
- 1 (0x40C760): a **shell request**: game +4 (0x444B54) = a1 (hash `#1A82A38A` -> 2), +8 = a2 (e.g. a scene
  name), +0xC = a3. Used by the menus: credits pages `1, 5, "credits_*.gsf"` (5 = go to that scene) and `1,
  0` (back), options `1, 1..4`, save / restore `1, 10..15, slot name` and `1, 16 / 17 / 25 / 26 / 27`. The
  save-name typing (0x41F230: 0-9, A-Z, space; Backspace; Enter -> 0x14; Escape -> 1, or 0x15 while
  typing; End -> 0) posts the same way. What each request does is under "The shell" below.
- 2 (0x40C7A0): move the mouse (SetCursorPos(a1, a2)) and put the held object's left/top there (wr100).
- 3 (0x40C7E0): game +0x5C = a1 (only dc850 and wrstart, both with 0; the goto sets it to 1 after every
  transition, 0x411E29). It doesn't stop Space skipping: while it is **clear**, Space also cancels the
  transition's goto (+0x38, tested at 0x411E52), so the game goes back to the scene that started it (game +0x88)
  at its scroll from the goto's start. So Space in the ball (dc850r1) puts you back in the ballroom, and in the
  wolf chase back at its start. (Corrected 13 December 2026: this read "Space cannot skip" before.)
- 4 (0x40CD00): ms210's magnet fishing, `4, #488F979A, #6A171018` on every ONFRAME: if a1 is a type 0E
  **rope** (below), a2 (the magnet) is put at the rope's end with 0x41A310(scroll, end x, list +0x4C + end
  y, 1): x plus the scroll unless flag 1, centred on x, top at y. The script then moves it 15 lower. See
  "The rope" below.
- `hlvm` models 0, 2, 3 and 4 (so dc850 and wrstart now go on into their video scenes, the riddle wall
  plays its video, and ms210's fishing runs); 1 ends the run as `('scene', args)` (outside a menu).

**The rope** (type 0E, ms210's `#488F979A`; decoded 11 December 2026; class 0x40C860, vtable 0x43F2F8, 0x58
bytes). Only the base part is read (flag 0x80 added). Its own coordinates are relative to its box's left/top
(ms210: (0, 63), 640 x 348). Constructor: length +0x2C = 348, +0x30 (the part from the hand to the pulley)
= 0, hand (+0x3C, +0x40) = (320, 240), pulley x +0x44 = 320 (y +0x48 = 0, the box's top), end (+0x4C,
+0x50) = (320, 140). Its setrect (vfunc +0x20) does nothing, so the script's `setrect` leaves it alone.
- *Hit test* (+0x2C, 0x40C970): unless hidden, the box (position + rect, PtInRect); on a hit the point, less
  the box's left/top (0x41A410 with 0), becomes the hand. The scene sweep (0x4051D0) asks every object
  front to back and keeps the last hit, so each hover pass (and each click) moves the hand.
- *Tick* (+0x28, 0x40C9E0, every 66 ms, hidden or not): d = trunc(sqrt((hx - ax)^2 + hy^2)); +0x30 =
  max(+0x30 - 10, d); slack = 348 - +0x30. The pulley follows the hand: ax - 40 > hx and ax > 86: ax -= 5;
  else ax + 40 < hx and ax < 554: ax += 5. If slack < 0 (taut): ax = hx +- trunc(sqrt(348^2 - hy^2)) (on the
  side it was), the end's x moves by half that change (C division), +0x30 = 348, slack = 0. Then the end
  steps 2 towards ax while more than 5 away, its y = trunc(sqrt(slack^2 - (ax - ex)^2)), repeating until
  ey + 5 >= |ax - ex|. A negative square root is NaN, which `_ftol` (0x436790, fistp to 64 bits) turns into
  0 in the low half, so the loop always ends. So the line pays out 10 a tick (the magnet sinks) but is
  taken up at once when the hand moves away.
- *Draw* (+0x30, 0x40CB00; its +0x24 does nothing), in list order: GDI on the surface's DC, clip region =
  the box, window origin at the box's left/top; a solid pen 2 wide, RGB(200, 200, 200) (on the 8-bit
  surface, the nearest palette colour); PolyBezier (hx, hy), (hx, m), (ax, m), (ax, 0) with m = hy + (+0x30
  - hy - |hx - ax|) / 2; MoveToEx (ax, 0), LineTo the end.
- ms210's script: MAGNETSTRING used on the pool (`#7513434F`) shows the rope and the magnet; on ONFRAME, op
  4 hangs the magnet, and while the KEY (`#4B4559`, shown when the overlay posts `#019394B0`) is not caught,
  the magnet's and the key's rectangles overlapping catches it ($80000000, the magnet's "stop" animation);
  once caught the key follows the magnet (+40, +50) and the magnet's top above y 70 wins: MAGNETSTRING back
  in the purse, `#764BAEC7` (the key) taken in hand, rope, magnet and KEY hidden, sound `#320C0FFA`.
- `cb_vm` / `hlvm` model the hit, tick and op 4 identically (logs match, including the moment of the catch,
  on 15 test runs); the player draws the curve (`cb_view.c`, 64 straight steps, the 2-wide pen as 2 x 2 dots;
  not compared pixel for pixel with the original). The static views (`cbtool view`, `gsf.py`) leave it out.
- The string forms in keep.gsf and at the end of wv130 are never reached: they only list files (videos,
  maze data, sounds) so that the makers' tools ship them.

All arguments are evaluated the same way (a "type 1" argument is just a computed variable name). Variadic
ops keep the count in the first slot, so their arguments start one place later.

**Variables** (one store for the whole game; gb.exe 0x40BD20 write, 0x40BDA0 read), by the top three bits of the
name: `100` = bit flags (index = low 29 bits), `101` = reads back the constant itself, `110` = 32-bit integers,
`111` = always 0; any other name reads back as itself, which is how object names pass through expressions.
`[` = read variable `(a + b) | 0x80000000` (arrays). Expressions: signed 32-bit compares, `d` unsigned divide
(by 0 leaves the value), `!` = (x == 0), `_` = join (below).

Example, `entry.gsf`:

```
  0000  set58     0
  ...   set       0xC000001E, 0
#12A0D7D7 (BACKGROUND):
  00AE  op21      "gbv1.gvd", "wv100.gsf", 0, 2280
#52909B8B (ONFRAME):
  00D9  set       0xC000001E, ($#C000001E + 1)
  00EF  sleep     100
  00F9  unless ($#C000001E > 30): jump 0x134
  010D  op21      "gbv1.gvd", "wv100.gsf", 0, 2280
```

Checked: the scripts of 257 of 258 files parse exactly to their code length (dc7_mg1.gsf has no script; it
starts with a video reference). Examples: `about.gsf` handlers end with op17; `op1E 1, 5, "credits.gsf", 0`
loads another scene.

### Running a scene

Model: `tools/hlvm.py` (headless interpreter; `smoke` runs every scene 10 s: 183 run, 75 move on by
themselves - dc600 since sound ends are posted, dc7_mg1 / wolf_hp / wv_hp since video scenes end with their
video, wack since its moles now all run and nobody hits them - 0 fail; `smoke --list` names them). Game object fields: +0x14 held object, +0x20 view list, +0x24 inventory list, +0x28 scene
list, +0x30 hovered name, +0x4C variables, +0x50 scene script, +0x54 stop, +0x58 inventory bar allowed, +0x80
video player (its +0x18 = the current video's script).

- **Handlers** are entry points named by hash; hash 0 = the start-up code. `run(script, hash)` (0x40FE80)
  binary-searches the entry table; missing = not handled. **Raise** (0x4108A0) runs the handler in the video
  player's script, then in the scene script; handled if either has it.
- **Names join** like the hash's `_`: `join(a, b) = (a + 2b) & 0x7FFFFFFF` (0x41B210). Engine event names
  (hashed at start-up, 0x40EF70...): TOKEN, invTOKEN, LEAVING, ONFRAME, DROP, OVER, EXIT, POINTER, BACKGROUND,
  SCARAB, MAGNET, STRING, MAGNETSTRING, invHAND, fontCOUNT; keys `KEY_<code>` / KEY_DOWN, KEY_UP, KEY_LEFT,
  KEY_RIGHT, KEY_SPACE and KEYUP_...
- **Scene loop** (0x411940): raise 0 (start-up); loop until `stop`: per pass 0x411340 then the edge scroll
  0x4111F0; at the end raise LEAVING.
- **Each pass** (0x411340): move the held object to the pointer; raise ONFRAME; raise events posted by op 1B
  and by animations; tick the object lists (every 66 ms, catching up, 0x411308); draw (0x4048E0: each
  object's vfunc 0x24, which also runs view triggers and overlay videos, below); hover: the object under
  the pointer counts only with flag 0x100; on change raise `EXIT_old`, `held_EXIT_old`, `OVER_new`,
  `held_OVER_new`. Inventory bar: pointer below y 475 opens it (if +0x58), above y 20 closes it; token count =
  variable 0xC000000F, shown with `fontCOUNT`.
- **Mouse** (window procedure 0x411140): WM_LBUTTONDOWN = click (0x4108F0), WM_LBUTTONUP = drop (0x410DB0),
  WM_KEYDOWN / UP 0x410EE0 / 0x411060. Inside the window the Windows cursor is hidden (WM_SETCURSOR ->
  SetCursor(NULL), 0x40A235): the held object is the only pointer.
- **Click** (0x410CF9): on an object `held_target` then `target`; on nothing `held_BACKGROUND` then
  `BACKGROUND`. **Drop** (0x410DB0): `DROP_target`, `held_DROP_target`, `held_DROP`.
- **Edge scroll** (0x4111F0, after every pass of the scene loop, and every frame of a pan or a purse slide):
  pointer x (GetCursorPos less the window's corner, no bounds check: the game ran full screen) > 635 / < 5:
  16 px, > 590 / < 50: 8, > 540 / < 100: 4, then dx = speed x 60 / (fps + 1), at most 64, fps = frames x 1000
  / (ms since start + 1) capped at 180; 0x405070(dx, 0) on the view list. Ours (10 December 2026): fps =
  ceil(1000 / frame ms) - 1 = 29 on the fixed 30 fps clock, so 32 / 16 / 8 px a frame; the player stops it
  when the mouse leaves its window (CB_IN_LEAVE) and pins the pointer to the screen edge over the window's
  black borders. Both VMs run it, so `--move` tests compare.
- **Between scenes** (found 10 December 2026): a goto runs the unload (0x40F2E0, which sets game +0x34) and
  installs the next scene from inside the scene loop; the loop's end (0x411B08) then raises LEAVING and shows
  the default pointer (+0x18, flag 2 off); the outer loop (0x41186B, +0x34 set) moves the mouse to (320, 240)
  (SetCursorPos) with the held object (+0x14) placed there, restarts the default pointer with vfunc +0x34(0)
  and clears the hovered name (+0x30); the next loop's start (0x411976) shows the held object. Type 2's
  vfunc +0x34 (0x41B1B0) starts the animation named a1 from table b, and with no such name and a1 = 0
  starts sequence 0: so the hand drops its "exit" look. Without the showing, the hand stayed hidden after a
  transition video (carried objects are hidden in video scenes, 0x40F730) into a scene with no POINTER of its
  own (wv100 -> wv1_2LZY.GVD -> wv200). After the start-up event, a video scene (+0x80 set) with no default
  pointer (+0x18 = 0) hides the held object again (0x4119E6), so an item taken just before a goto video isn't
  drawn over it (vk710: the ring, `grab` then vk710r1.gvd; until 11 December 2026 both VMs drew it there, black,
  as video scenes get no colour remap). The next scene's start shows it. Both VMs now do all of it (LEAVING aside); the default pointer is
  shown only when it is what's held (with an item held the original would show both; not checked). The
  player moves the real mouse too (cb_vm_take_warp).
- **Sprites and the black bands:** scene sprites stay inside the picture's rows, but the hand shows over
  the bands (both seen in the original by the developer, 10 December 2026). The sprite draw's own cull (0x444678 /
  0x44467C) is against the full 640 x 480 screen, so the cut to the picture is elsewhere (not found). Ours:
  screen-fixed sprites (flag 1, which the hand and anything held have) are cut only by the screen, the rest
  by the picture.
- **Pan** (0x411B50): range R = +0x30; a target below 8 on a wrapping picture means R; the step is -8 when
  the scroll is above the target by less than R / 2 or below it by more, else +8 (0 when there); then 8 px per
  drawn frame (no timer: speed depended on the PC) until within 8 or R / 8 frames. Each frame runs the edge
  scroll, **which also runs the 66 ms ticks, catching up** (0x4111F0 -> 0x404920, same clock as the pass; found 12 December 2026 after the developer saw vk700's mummy flail during the collapse pan in the original), so animations, the shake and animation-posted events go on through a pan and the purse slide. Both VMs: `anim_catchup` at the end of `edge_scroll`.
  With game +0x34 clear it does one still frame even when already there; we do none. Each step parks
  the pointer at (320, 0) with SetCursorPos, so the edge scroll inside it scrolls nothing (its ticks still run); both VMs do this and
  the player moves the real mouse there (10 December 2026).
- **Fade** (op 14, 0x404CC0; found 10 December 2026): a1 picks a palette and a length in 66 ms ticks;
  entries 1-253 change, 0, 254 and 255 stay. 0 = end a running fade now; 1 = red (R = (r+g+b)/3, G = B = 0),
  8 ticks; 2 = dark red (R as 1, G = B = 0x21), 10, shaking; 3 = red, 12, shaking; 4 = brighter (each
  channel x ((r+g+b)/2 + 100) / 100, at most 255), 10; 5 = palette unchanged, 14, shaking. The tick
  (0x404920) counts down and puts the palette back at 0. The shake moves only the background (list +0x4C):
  offset += count when below 0, else offset = -count, so it swings shrinking up and down. The plant in
  wv140 grabbing the hand runs mode 1 (the red flash).
- **Sounds at the unload** (0x40F2E0): each object gets vfunc +0x38(1); for an in-memory sound that is
  Stop(1) (0x405D40), which lets a one-shot play to its end and a loop finish its current pass. So a goto
  does not cut a sound just started (wv220's trash can: the 5.4 s fall sound, whose first 1.6 s are silent,
  runs on through the video, which itself is silent: see the format-less video audio under `.gvd`).
  Ours cut them until 10 December 2026. For an overlay video (type 4) vfunc +0x38 is 0x409580, its stop
  (op 07's): video, soundtrack and its hold on the sound timer. We cut the soundtrack only when the scene's
  file was freed, and the timer still pointing at the overlay kept the file: Lizzy (wv100v1) talked on
  over wv102 after a trash-can click. Both VMs now stop every overlay of the scene left (11 December 2026).
- **3D mazes:** a goto's scene can be a `mazeN.maz` (the sewers: wv101, wv102, wv220, wv330 trash cans ->
  maze3.maz); that is the separate 3D maze game (doc/maze.md, src/core/cb_maze.c). The goto's scroll is
  the drop number. The VM stops with CB_STOP_MAZE after the video; the player plays the maze and calls
  cb_vm_maze_end, which sets the mazes-won bits and the tokens and loads where the exit leads (or the scene
  the drop left).
- **Maze-drop sound sync (our fix, not the original's; the developer's request, 10 December 2026).** All 18 drops
  play the fall sound #33C7BE27 (5.4 s, identical bytes everywhere; 1.6 s of silence, the slide, the grate's
  clank from 4.54 s) and then a video whose last frame, the biggest change, is the grate flying open: frame
  64 of the 65-frame wv*r1 videos (4.27 s), 65 of the 66-frame ones (4.33 s), 33 of dc900r1 (2.2 s). In the
  original the clank comes 0.2-0.3 s after the grate opens (more in dc900). `maze_sync` (cb_vm.c, run when a
  goto with a video leads to a `.maz`) moves the sound's start earlier so the clank meets that frame; it
  plays on from the same moment, further into its data. Checked in wv220: clank and frame both at 8.267 s.
  Only the player follows gotos, so the Python reference has no counterpart.
- **Frame rate (our choice, 10 December 2026): a fixed 30 fps loop.** The original loop had no cap, so panning
  and everything run per frame (ONFRAME handlers, e.g. wack's moles: each idle mole has a 1-in-101 chance a
  frame) went faster on faster PCs. At 30 fps wv100's opening pan (128 steps) takes 4.3 s and a mole comes up
  about every 3.4 s (60 fps: 2.1 s and 1.7 s, which the developer found too fast). `hlvm --fps N` compares;
  `build/preview/fps_compare_wv100_pan.mp4` and `fps_compare_wack_moles.mp4` show 60 vs 30 side by side.
  The 66 ms animation clock and the video clocks don't depend on it.

**Animations.** Type 2 tick (0x41AFF0, every 66 ms): `count += 1`; when `count >= ticks`: without a sequence
table, next frame (wrapping); with one, start entry `a[seq].next`. Then, with a table, position += `(dx, dy)` of
the current entry, and on the last tick of an entry its 32-bit event (if any) is posted. Sequence entry `a[i]`
= `(s16 frame, s16 ticks - 1, s16 next, s16 dx, s16 dy, u32 event)`; frame -1 = draw nothing. Table `b[i]` =
`(u32 name, u16 first entry)`: op 01 starts an animation by name. Sequence 0 starts at load.
Type 3 (0x40AD80) has no clock: its frame is picked by where it is on screen, `((x - scroll) + w/2) / (640 /
frames)` - the wv100 lantern glows brightest at the screen centre.

**Triggers** (type 6). Flag byte +0x2E: `1` = post the object's name when it comes into view, `2` = when it
leaves the view (both checked in the draw pass, 0x40B550: screen box against 640 x 480), `4` = once only (bit
`0x10` = has fired), `8` = in view now, `0x20` = random: each 66 ms tick (0x40B790) posts the name when
`rand() % (15 * n + 1) == 1`, n = the u16 at +0x2C (same MSVC `rand` as op 24).

**Overlay videos at run time** (type 4; player object at obj+0x50; flag byte +0x4C: 1 = playing, 2 = open).
Frames advance on the video clock (below): exactly 15 fps for a header value of 66. As each frame arrives its
object block is loaded (0x41C8D0): type 6 objects post their names at once; a type 0x15 script is handed to
the object (replacing one not yet run); type 0x11 hot spots are kept for clicks on the video (not modelled
yet). In the draw pass (0x409080), while the decoder runs, the pending script runs from offset 0 through the
object's own **mini-interpreter** (0x409260), which knows only ops 05/06 (hide/show), 0B/1B (post), 0F
(moved by (a1, a2) from where it is now: 0x4093C5 -> 0x41A340 with 5, left / top; until 10 December 2026
`hlvm` and `cb_vm` added them to the position from the file, which put Lizzy 1065 instead of 677 at the end
of her run; checked again with the player panned the way a play-tester did: with the old rule her last
move put her in front of the carved face, with the new one she runs on into the street), 16 and 17, each on name 0 or the object's own name; other ops
are skipped. Once the decoder has stopped, `playing` is cleared and `END_name` (`join(hash("END"), name)`,
0x41B230) is posted. A stopped (op 07) overlay posts no END.

Checked in `wv100` (entered from the intro at scroll 2280): the start-up code removes and hides objects, opens
the overlay video `wv100v1` (op 01 with -1, then op 07) and starts the ambient sound, and pans to 1252; the pan
stops at 2280 - 128 x 8 = 1256, the scroll measured from the DOSBox-X screenshot. The trigger `#654CACCF` (flags
5, x 1298, 359 wide) is then in view; its handler shows Lizzy and plays her video from frame 0. Her video's
scripts move her to +90 (frame 86), -478 (766) and -200 (789), post `#1B89A7CD` (frame 863: the scene plays a
sound), and at the end `END_#69E7D5A3` (= `#5414F98A`) reaches the scene. `hlvm.py run ... --shot` at frames
211, 332 and 454 matches the DOSBox-X shots in pose and place (mean differences 2.2-4.0/255; the rest is the
256-colour darkening and the pointer). The reference played her at ~12 frames/s, not 15: DOSBox-X lags, so
timing comes from the data.

**Inventory (the purse).** Game fields: +0x14 held object, +0x18 default pointer (the hand, POINTER =
`#4EA4949B`), +0x1C objects carried to the next scene, +0x20 view list, +0x24 inventory list, +0x28 scene
list, +0x2C the held object's own flags. Lists are linked through object +0x20 (head +0x24, tail +0x28;
0x405250 find by name, 0x4052A0 unlink, 0x405300 append, which sets the object's wrap width +0x2A).
- *The purse* is `purse.gsf`, loaded once by the first scene (0x40F3E3) as the inventory list, every item
  hidden; `fontCOUNT` is made unclickable (0x4000). Its picture is a full 640 x 348 open bum bag; it holds
  `#38AFB99A` (8 frames), `PORK`, `invTOKEN` (the pile), `TOKEN` (one token), `invHANDSCARAB`, `fontCOUNT`,
  `MAGNETSTRING`. Other items (SCARAB, invHAND, MAGNET, STRING, ...) come from scenes.
- *The hand travels*: entry.gsf flags its POINTER 0x2000. Leaving a scene (0x40F6B0) moves flag-0x2000
  objects (not the held or default one) and the default pointer to the carry chain; unload (0x40F2E0) keeps
  `held` only if it is an item. Install (0x40F520): default = the scene's own POINTER (122 of 516 scenes have
  one), flag 0x1000, on top; a held item stays held (the default hides), else the default is held; +0x58 =
  1 if no video. Merge (0x40F730): each carried object replaces a same-named one (taking over held / default)
  and goes on top (hidden in a video scene); then, still without a default and not a video scene, the
  carried POINTER becomes the default and is held if nothing is (0x40F7AF). So the one hand from entry.gsf
  is the pointer everywhere.
- *Holding*: each pass the held object is centred on the pointer (0x4113C5 -> 0x41A340; 0x41A340(x, y, how):
  how 4/8 = x is the left/right edge, 1/2 = y is the top/bottom edge, else centre). Taking an object hides
  the old held one, saves the object's flags in +0x2C, sets 1 (screen-fixed) and 0x1000. **Stow** (0x40F850):
  a held item (not the pointer) gets its flags back, goes to the end of the purse list, shown; the pointer is
  held again, shown, on top of the view list. grab stows first.
- *Opening* (0x411631, each pass after hover, if +0x58): pointer below y 475 -> token items updated from
  `$C000000F` (fontCOUNT = "%d", hidden at 0; TOKEN shown when 2 or more, unless a token is in the hand,
  which counts as taken; invTOKEN shown when any), then **slide** (0x40FB40): purse and scene move up 30 px a
  drawn frame (11 frames for 348 rows; the edge scroll it runs each frame keeps the 66 ms ticks going, see Pan); the pointer back above y 420 within the
  first 180 px reverses it, and back at the start it gives up. The held object and the pointer move into the
  purse list, which becomes the view. Pointer above y 20: slide back down (0x40FCF0, counted by the scene
  picture's height, no reversal), they move back to the scene list. Geometry (0x404F80's dy half): the purse
  starts at offset h - 1, the scene at 0, and 0x405070(0, -30) moves both each frame (closing: the scene from
  1 - h, both +30). A picture at offset d is drawn d rows down but clipped to its own rows (+0x7C..+0x84), so
  the scene rises out of the top of its band and the purse up from the bottom of its band; their objects move
  with them; the held object is put back at the pointer each frame. Modelled 10 December 2026 in both VMs
  (`vm->slide`, how far the purse has risen); the player draws the purse, then the scene, then the held
  object. The purse keeps its pixels in the scene's colours (the install remap), so it is drawn with the
  scene's palette.
- *Clicks in the open purse* (0x410956) raise no events. Holding the pointer: take the item hit (else the
  last whose rectangle holds the point, pixels ignored); TOKEN or the pile gives a TOKEN, the pile hiding
  when the last one goes. Holding an item: a TOKEN is placed on its pile (+10, +10); anything else is moved
  inside the opening (picture or box between y 150 and 350); stow; a token goes back right after its pile
  (0x4053F0). **Combinations**: stowing SCARAB while invHAND is there (or the reverse) hides both and shows
  invHANDSCARAB at the dropped item's place; MAGNET + STRING -> MAGNETSTRING (0x410BAC).
- *Using items*: 40 handlers are `item_target` clicks (14 `#38AFB99A`, 10 TOKEN, 6 POINTER, 4 PORK, ...), a
  few `item_DROP_target`. E.g. wv130: with a token held, clicking `SLOT` (`TOKEN_SLOT`, `#75E3E44A`) takes 1
  off `$C000000F`, puts the token away and starts the slot machine (op 1E). The drop (button up, not in the
  purse) raises `DROP_target`, then `held_DROP_target`, then `held_DROP`, each only while the same object
  is held; nothing without a named target.
- `hlvm` models all of the above (`--move`, `--down`, `--up`, `--click` = down, then up a frame later).
  Not modelled: the slide's reversal, the purse layout routine 0x404F80 (list y offsets).
- *Colours of things that move between scenes* (install 0x40F579, skipped for video scenes, game +0x80):
  0x4057F0 builds a table from the purse's palette to the new scene's, each colour to the nearest one
  (0x405780: squared RGB distance, the first of equals); vfunc +0xC applies it in place to the held object
  and to every carried object (sprites 0x401B30: skip, count, pixels; shadow sprites 0x420BD0: codes below 5
  take one byte), and 0x405110 applies it to the purse's picture and items, then copies the new palette
  into the purse. So the table is always "last scene -> this scene", and the hand from `entry.gsf` keeps
  its colours everywhere. `cb_vm` does this (from 10 December 2026; before, the hand was drawn with entry's
  indices in each scene's palette and came out blue in wv100); `hlvm` does not (its screenshots of a
  carried hand are wrong). Starting at a scene other than entry, `cb_vm` first moves the purse to entry's
  colours, as if entry had been installed.

**Clicks and hit tests.** A click (0x410900) takes the pointer relative to the view (game +0x60 / +0x64) and
asks the scene list (0x4051D0): the **last** object in draw order whose vfunc 0x2C says hit, skipping the
held object and objects with flags 2 (hidden) or **0x4000 (not clickable)**; near the edges of the view (a
strips above and below the scene picture: list +0x10 = screen height 480, +0x20 = picture height read by the
loader at 0x4055EA; inside iff `(480 - h) / 2 <= y <= h + (480 - h) / 2`) only objects with flag 0x1000
(inventory items) count. In a video scene (no picture, h = 0) that is everywhere but row 240. If no scene
object is hit and a full-screen video plays, its current hot spots are asked (0x41CAC0: again the last one
hit). Then as before: `held_name` / `name`, or `held_BACKGROUND` / `BACKGROUND`. Hover (0x41155C) uses the
same two steps but only counts an object with flag 0x100; a scene object without it hides the video's hot
spots from hover, not from clicks. 910 scene objects have flag 0x100; their scenes have 796 `OVER_` and 830
`EXIT_` handlers, which mostly change the hand pointer: e.g. hp130's left edge (`#58DEE8BF`, a type 11 strip)
runs op 01 on the hand `#4EA4949B` with `#6261636B` (= `gbhash("back")`; names of four characters or
fewer hash to their own bytes), which starts the hand's "back" animation. `hlvm --move X,Y@MS` puts the pointer somewhere and
models hover (`VM.hover_pass`); `--click` moves it too. Hit tests (vfunc 0x2C; rectangle 0x41A410 = position + rect (a3 = 1) or
position + box size +0x10 (a3 = 0), minus scroll unless flag 1, wrapped by the width at +0x2A):
- type 11 (0x4032B0): position + box size, then an even-odd ray test against the polygon (point (u16 x, u16
  y) relative to the rectangle; an edge counts when the pointer's y is in [y1, y2) either way round and its
  crossing `x1 + (x2 - x1) * (y - y1) / (y2 - y1)` (C division) lies right of the pointer);
- sprites, types 1/2/3/5/0C (0x4013F0 -> 0x401810, or 0x420F10 for flag-0x10 shadow sprites): the current
  picture's rectangle, then the point scaled into the picture and tested against its opaque runs; no picture
  = the whole rectangle;
- overlays, type 4 (0x4091E0): the rectangle, then the matte (0x41CFF0) when open;
- types 0D/0E: the rectangle; types 6, 18, 19: never.

Flag 8 (1,441 objects, 793 of them hot spots) does not affect rectangles or hit tests; gb.exe never reads it
(see the base flags above).

**Video scenes** (full-screen interactive videos). A `.gsf` with a top-level type 9 object (the loader 0x41E2F0
returns type 8 as the scene, type 9 as the **video player**, 0B as the link table, 15 as the script) is a video
scene: dc400r3, dc500r2, dc7_mg1, dc850r1 (the masquerade ball), slide (intro.gvd), wolf_hp, wolfrun, wv_hp.
They are reached as the *transition* of a goto (op 21's first argument may be a `.gsf` as well as a `.gvd`;
e.g. dc850 does `goto "dc850r1.gsf", "dc500.gsf"`): 0x411C50 loads it, installs its scene, script and player
(0x40F520), runs the scene loop on it, then loads the destination. A plain `.gvd` transition gets a bare
player and an empty scene the same way. The loop for a scene with a player (0x4119E6):
- raise 0 (start-up), then play from frame 0 with the game object as the sound manager's client (0x41DC40(5,
  game, 0); priority 2);
- per turn: wait for the video clock's tick (0x4236E0: up to 100 ms; returns at once while the video is paused
  or has no timer, so a paused video scene runs passes as fast as an ordinary scene with the picture held);
  if the video still plays (0x41C5C0: the manager's timer runs and the game is its client), run the current
  block script's start-up code (0x40FE80(script, 0)), one pass (0x411340: the frame is drawn by 0x41CB00, the
  scene objects on top), then drop the script (0x41C8A0);
- it ends when the video stops or `stop` is set: the player is stopped (0x41D350). No END is posted.
Each frame's object block (0x41C8D0) clears the player's hot-spot list (+0x14) and script (+0x18), then: type 6
posts its name, type 15 becomes the script, everything else (the hot spots) goes into the list. So hot spots
can move every frame (dc850r1 frames 793-810 track one across the screen). Every event goes first to the
current block script (0x4108A0), during the one pass it lives. In the scene's script, op 2C with a0 = 0 pauses
(a1 != 0) / resumes the video, op 10 seeks it (0x41DFF0; a1 != 0: relative).
- dc850r1 (2285 frames, 64 hot spots in 22 blocks): at frame 363 the video script shows two glow sprites and
  posts `#2794E2CC`, whose handler pauses the video and grabs the hand. The `#5449434B` animation tick counts
  60 ticks (~4 s); a click on hot spot `#73D8DEE8` resumes straight on, `#68A5100F` sets the seek target 530
  (also the default when nothing is clicked in time), which the frame 369 script performs.
- The two glow sprites (`#63F64CD2/3`, shown by the frame 363 script, hidden by frame 365's, so they stay up
  for the whole pause: blocks load as frames are shown, 0x41CED2 in 0x41CBB0) lie over 46-55 % of each hot
  spot and have no handler, but they never take the click: a video scene has no scene picture (height 0), so
  the 0x4051D0 band leaves only row 240 "inside the picture", and everywhere else only flag-0x1000 objects can
  be hit. The click falls through to the hot spot, so clicking the glowing pocket works, as the developer remembers
  from the original. (A first reading missed this and predicted the glows would swallow clicks.)
- Coordinates: object and hot-spot positions, and the click point, are **screen** coordinates (640 x 480;
  the 0x4051D0 band is `(480 - picture height) / 2` above and below the picture). A full-screen 320 x 172
  video is shown doubled, centred at y 68. `build/preview/dc850r1_frame362_hotspots.png`: the paused frame
  alone (left) and with the glows and hot-spot outlines (right); the glows sit on the pockets. (A first
  version drew sprites and hot spots in picture coordinates, 66 px too low.)
- `hlvm.py run ... dc850r1.gsf --click X,Y@MS` runs the choice; clicks at (405, 162) and at (401, 215), on
  the glow, both reach `#68A5100F`.
- **wolfrun** (the wolf chase, `wolfrunsm.GVD`, 944 frames) is a dodge game. The video runs in three lanes
  (restart points 0, 180, 345). In each lane a block posts `#229AAAA2` (frames 43, 129, 217, ...): the scene
  shows the arrow pointer `#20A494F2` (grabbed at the start), arms `$80000080`, sets the choice `$C0000013` =
  3 (none), picks the way out `$C0000016` = random 0-2 but never the same twice running, and plays its cue:
  `#3BBAB52B` = left, `#0C11096D` = straight, `#3EB62015` = right. The three hot spots split the screen in
  thirds: `#401E253C` left (x 0-204) = 0, `#1074797E` middle = 1, `#2226311A` right (x 402-) = 2; their OVER_
  handlers turn the arrow (`left` / `straight` / `right`, EXIT_ = `start`). A click while armed records the
  choice, plays `#57C8BAC1` if it matches the cue, else `#6ED7BDC4`, hides the arrow and disarms. About 2.6 s
  later the next block (`#45909898`, frames 82, 170, ...) judges: a match counts `$C0000014` up and switches
  to the chosen lane (relative seek, `#48D6DE13`); the **third match in a row** seeks to 691, the escape,
  and the video plays to its end (944), which ends the scene. A miss (or no click) clears the count; with
  probability 4/10 (`random 1-10 > 6`) the chosen lane is taken anyway, else the wolf catches you: seek 516
  / 609, frames 550-607 with two red flashes (`list_404cc0 1`), the hit sounds, and 2 tokens off `$C000000F`
  each (not below 0/1), then frame 607 restarts in the chosen lane (0 -> 0, 2 -> 180, else 345). Without
  input it loops for ever. `.tmp/hot/wolfplay.py`-style runs: answering each cue 0.7 s after it escapes at
  16.3 s (three dodges) and the scene ends at 33.2 s.

**Sounds at run time.** Both kinds sit on a DirectSound buffer at +0x2C, created with pan and volume control
(flags 0xC2); `+0x38` goes to SetVolume (gain = 10^(v / 2000)); nothing calls SetPan. Flag byte +0x30: 1 = loop,
0x80 = playing (the object's own idea), 0x10 = paused, and for streams 4 = file open, 8 = file finished.

- *Type 18, in memory* (vtable 0x43F128). Play (0x405C80): a1 < 0 and playing: nothing; a1 < 0 otherwise: from
  0; else Stop, SetCurrentPosition(a1), Play(loop = +0x30 & 1), set 0x80. Stop (0x405D40): a1 = 0: clear 0x80,
  Stop; a1 != 0: if sounding, Play again without the loop flag, so the current pass finishes. Toggle (0x405DA0).
  Pause / resume (0x405CF0 / 0x405D10): Stop + 0x10 / Play + clear 0x10, only while 0x80. **Draw pass**
  (0x405AE0): 0x80 set and the buffer not sounding: clear 0x80 and post `END_name` (as overlays do). The draw
  pass ignores 0x10, so a paused type 18 sound is taken as finished on the next pass and can never be resumed
  (original behaviour; no script seems to rely on it). 65 of the 456 named in-memory sounds have an `END_name`
  handler in their own scene; e.g. dc600 plays `#57B7BEC2` (1.41 s) when its overlay posts `#71E1E7D6`, and its
  END handler moves on to the full-screen video `dc5_6` 2.5 s later.
- *Shared buffers*: the type 0B **link table** (applied at scene load, 0x41E420) calls `a->vfunc[0x10](b)` for
  each pair (a, b) in order, so chains work. For sounds (0x405C10) a type 18 takes a duplicate of a type 18 b's
  buffer, keeps its own volume and gets flag 4; only vv522_4 uses it for sounds (#22DB1709 / 170A share 1708's).
  37 scenes use the same table for pictures (every pair joins two objects of the same type; 114 + 60 type 2,
  82 + 41 type 1, 21 type 0C). Type 1/4/0C (0x401B90): a takes b's picture, rect (+0x14) and picture size
  (+0x34); 0C (0x41EC00) also b's font child and 255-byte table (+0x50). Types 2/3/5 (0x41AB50): a frees its
  own frames, takes b's frame list (+0x4C count, +0x54 entries of 16 bytes: picture, ?, rect) and b's current
  frame (+0x50, 0 if past the end), whose rect becomes a's (0x41A890; that routine also scales the rect by the
  byte +0x58 / 128 when non-zero, not seen used). a keeps its position, box, flags and its own sequence
  tables, so it animates b's frames its own way. All of them set a's flag 4. `gsf.link()` does this for both
  `gsf.py compose/view` and `hlvm`; e.g. WV810 shows all three valve wheels and bb100 all its eyes.
- *Type 19, streamed* (vtable 0x43F628): the `.PCM` file (raw 8-bit 22050 Hz mono, no header; 18 in the
  archives, 5 used by scenes: bb300luke, tsybtsy0, vk700Mum, Mdc05, Mdc07; the maze ones are not scene objects)
  plays through a 44,100-byte (2 s) looping DirectSound ring (0x41BEB0), filled 8 KB at a time (0x41BDB0 ->
  0x41BCF0) by the sound manager's timer at 250 ms - the same single-client manager (0x445278) that times the
  overlay videos. Play (0x41BA20): open the file, seek to a1, two fills, start the timer, Play(looping). A fill
  only happens when the writer is at least 8 KB behind the play cursor. At the end of the file: looping seeks
  back to 0; otherwise the rest of the chunk is padded with 0x80, flag 8 is set and the ring is told to play
  once, so it stops at its next end. Every later fill pads silence, so what is heard after the file is silence,
  but the stream's end comes on a 2 s boundary: e.g. bb300luke (13.29 s) ends at 14.00 s. One archive file
  (mazehowl2, 4.04 s) would lose its last 0.04 s this way. Draw pass (0x41BBC0): 0x80 and 8 set, buffer
  stopped, not paused: stop and post the object's **own name** (not `END_name`); none of the five has such a
  handler in its scene. Stop with a1 != 0 (0x41BB90) stops the timer first, so the ring plays out to its end
  without setting flag 8: nothing is posted and 0x80 stays set.
- *Stream names can change*: op 27 (sprintf) on a type 19 object sets its file name (0x41BFC0: releases and
  recreates the DirectSound buffer, so anything sounding stops, and closes the file); the next play opens the
  new file. vk700 uses one stream object for Luke's lines (vk700lk2/lk4) and the mummy (vk700Mum).
- *Streams and videos share one timer.* The sound manager (0x445278: +0x24 client, +0x08 priority, +0x0C timer
  id) has a single client. Start (0x423720): if a client's timer is running and its priority is higher, refuse
  (return 0); otherwise stop it (0x423530(old, 0)), call `old->vfunc[4]` ("you lost the timer") and take
  over. Videos, overlay and full-screen, start at priority 2 (0x41DF74 / 0x41E0EF), streams at 1 (0x41BAC9 /
  0x41BB69); 0x40FAA1 starts client 0 at priority 0 on shutdown. Stop (0x423530(client, release)) acts only
  for the current client: it kills the timer, and with release also frees the slot. Consequences:
  - **A stream started while a video plays is refused**: play returns before Play, so nothing is heard, 0x80
    stays clear and nothing is posted. A paused video keeps its timer (0x41D2C0 only pauses the manager), so
    it blocks streams too. Resume of a paused stream (0x41BB40) ignores a refusal and plays anyway, so its 2 s
    ring would repeat with no refills.
  - **A video started while a stream plays wins**: the stream's vfunc 4 (0x41BDA0) is stop(1), so its ring
    plays on to its next end and stops; flag 8 is not set (unless the file end had already been read), so no
    end is posted and the object stays flagged playing (a later play with a1 < 0 then does nothing).
  - Two videos: a second video takes the timer (equal priority wins); the first one's next frame (0x41D1E0)
    finds it is no longer the client, stops its decoder, and the overlay then posts `END_name` as if it ended.
  - A video that ends by itself only kills the timer (0x41D277), so streams can start again; stopping it
    (0x41D350, op 07) also frees the slot.
  - In the shipped scenes the clash is avoided by hand: only bb300 has both an overlay (tracy1) and a stream,
    and the handler that plays Luke's stream (`#1B1018E6`) stops the tennis zombie's overlay (`tracy1`) first. wv500 / wv600 start
    their music streams (Mdc07 / Mdc05) at start-up and stop them before leaving; the transition videos that
    end coffin and vk700 come after the scene, when its objects are gone.

`hlvm.py run ... --wav OUT.wav` mixes every sound and overlay soundtrack of the run: 8-bit samples centred on
0x80, scaled by volume and summed, as DirectSound did. The original then clipped (wv100's loudest moment is
1.3 dB over full scale). **Our choice** (10 December 2026): mix 6 dB lower and soft-limit anything still over
(straight up to 80 % of full scale, then a tanh bend), so nothing hard-clips; `--headroom 0` gives the
original's hard clipping. The C engine's mixer does the same (`cb_vm_mix` / `cb_mix_out`): `cbtool run ...
--wav OUT.wav [--headroom DB]` writes the same WAV, sample for sample, as `hlvm.py run ... --wav` on all 258
scenes (10 s and 60 s runs). The player mixes up to the interpreter's time after every frame and queues it
for the sound device (SDL3 stream, 16-bit mono 22050 Hz, 50 ms of slack after a gap, the queue dropped if it
gets 0.3 s behind); `--raw OUT.s16` copies what it sends.

**The C scene runner** (`src/core/cb_vm.c`, 10 December 2026) is a line-for-line port of `hlvm.py`: the same
model, the same order of events and the same log lines, so `cbtool run GSFDIR SCENE.gsf ...` (same options
as `hlvm.py run` except `--trace`, `--shot` and `--save`) can be diffed against it. Values keep
Python's behaviour: 64-bit numbers (constants raw u32, results s32), strings as a second kind of value, and
the Python errors as VM errors (a string in arithmetic, a position outside s16, a stream that never ends).
Checked on all 258 scenes, identical logs each time: 10 s and 60 s runs; a 12 s run with pointer moves,
clicks, a drag and the purse opening and closing; a 48-click grid over the screen (1,888 clicks); 30 s at
47 fps; dc850r1's choice clicks and wolfrun's dodge game (hot-spot polygons); `smoke --list` (identical
output, 0.9 s against 46 s). Not covered by the diff: taking items out of the purse and putting them back
(no scene gives an item without a longer chain of clicks). Loaded scene files are freed once nothing refers
to them (carried objects, the purse and the sound timer's client keep theirs). When a load lets a file go its
objects' sounds and soundtracks stop at that moment (assumed: gb.exe's DirectSound buffers should go with
their objects, not yet checked in the disassembly; `hlvm.py` keeps them, but in a single-scene run nothing is let go, so the diffs are unaffected); the file is
freed at the next load. Videos nothing refers to, and sound buffers (stream files, what the rings played),
are freed once no sound segment still plays from them; a player calls `cb_vm_mixed` as it mixes so that
played segments can go. The player is told before a video is freed (it drops the decoder). A shell request
outside a menu, asked again with no time passing, halts the player and ends a `cbtool run --follow`
instead of looping at 0 ms (ms210's `scene op [4, ...]` used to, until the fishing was written).

Screen size globals (static start-up 0x40EDE0, never written again): 0x444AC4/0x444AC8 = 640 x 480 (screen,
used by triggers and overlay clipping), 0x444ACC/0x444AD0 = 640 x 348 (scene view).

### The shell: keys, menus, saving and restoring

**Keys** (0x410EE0, WM_KEYDOWN): Escape or End opens the **options menu** (0x420510) when no video is playing
(+0x80) and no menu is up (+0x3C); inside a menu they are request 1 (back). Space while a video plays
(+0x80) always stops it (0x423530, 0x410F6F) and raises nothing; if +0x5C is clear it also sets +0x38, which
cancels a transition's goto (see op 1E sub 3); with no video it raises `KEY_SPACE`. Key releases (WM_KEYUP,
~0x411050) raise `KEYUP_SPACE`, `KEYUP_LEFT`... and `(gbhash("KEYUP") + 2 * code) & 0x7FFFFFFF`, but no script
handles any of them, so neither VM raises them; the arrows raise `KEY_LEFT`, `KEY_UP`,
`KEY_RIGHT`, `KEY_DOWN`; Enter does nothing; any other key raises `(gbhash("KEY") + 2 * code) & 0x7FFFFFFF`.

**Menu loop.** Each menu parks the game's lists (+0x14 held, +0x18 default, +0x20 view, +0x28 scene, +0x50,
+0x58, +0x80), loads its own `.gsf`, installs it, raises event 0, then runs passes (0x411930) and reads the
request that op 1E sub 1 left in game +4 after each one. At the end it unloads, puts the lists back, sends
`start` to the default pointer (its vfunc +0x34), and redraws. The options menu first closes the purse
(0x404F80; a held item goes back to the scene list) and calls 0x412000(2).

**Options** (`options.gsf`; switch 0x42083C): the menu reads SAVE GAME, LOAD GAME, CONTINUE, RESTART, SCORE, ABOUT, QUIT. 0 = **quit** (+0x54 = 1, the
quit flag); 1 = continue (back); 2 = save (calls the stow 0x40F850 first, but the options menu has already parked the game's held object and
holds its own pointer, so it does nothing: a held item stays held in the save; tested by the developer with the chalk,
13 December 2026); 3 = restore; 4 = new game (clear every variable 0x40BCE0, mazes
won = 0, drop a held item, reload `purse.gsf`, go to `ENTRY.GSF`); 5 = show the page named in a2
(`score.gsf`, `about.gsf`; 0x420860 runs it the same way).

**QUIT goes through the score page**: its button sets `$800000E1` and asks for `score.gsf`. A click outside the
token slots on that page (`#58DEE8BF` left, `#58DEE8C5` right), or Escape, leaves it; the options loop then raises
event 0 again, and options.gsf's start-up code sees `$800000E1` and asks for request 0. So the player sees the
tokens collected before the game ends. (Pages nest: about -> credits -> credits_dwi ..., each request 5 opening
the next, 0 or 1 going back.)

**Save menu** (`savegame.gsf`, 0x41FD50; switch 0x420204 -> 0x4201DC). The six slot labels are text objects
whose text 0x41FC30 fills from the registry's `SAVEGAME0`-`9` (`fontGAME0`-`9`, up to 19 characters).
Requests:
- 10-15 (slot = request - 10, a2 = its label): a slot with a name shows `OVERWRITE`, `OVERWRITEOK` and
  `OVERWRITECANCEL`; an empty one starts **typing** its name at once. Typing (0x41F1F0) swaps the label's
  text for an empty edit buffer and sends keys there (the window's `SaveGameInfo` property routes WM_KEYDOWN
  to 0x41F230): 0-9, A-Z and space are added, Backspace removes, Enter = request 20 (save), Escape = 21
  (cancel typing) or 1 (leave), End = 0.
- 26 (`OVERWRITEOK`): hide the prompt and start typing in that slot; 27 (`OVERWRITECANCEL`): hide it.
- 16: stop typing (the old label comes back); 17: as if Enter were pressed.
- 20: **save** (0x41FB70: put the game's own scene back, write the slot with 0x41F370, park it again); success
  leaves the menu, failure shows `ERRORSAVINGGAME` and `ERRORSAVINGGAMEOK`; 25 hides them.
- 0: quit the game (+0x54 = 1); 1: leave the menu.

**Restore menu** (`restoregame.gsf`, 0x420230; switch 0x4204F4 -> 0x4204E0): the same labels. 10-15: a slot
with a name is loaded (0x41F6F0); if that fails, `ERRORLOADINGGAME` and `ERRORLOADINGGAMEOK` show (25 hides
them, and slot clicks are ignored while they show); an empty slot shows `OUTLINE` and hides `entry`. A
successful restore leaves both menus straight into the restored scene. 0 and 1 as above.

**Where saves live**: the registry, `HKLM\Software\DreamWorks Interactive\Horrorland` (0x404700 open or
create; 0x404740 / 0x4047B0 / 0x404850 set a dword / string / binary value; 0x404870 read). `SAVEGAMEn` is the
slot's label (string), `GAMEn` the save (binary). Slots 0-5 are used.

**The save** (written 0x41F370, read 0x41F6F0; little-endian):

| Field | Notes |
|---|---|
| `u32` mazes won | game +0x10, one bit per maze of the 3D maze game (set when a maze is won, 0x422A7E, which also adds its tokens to `$C000000F`) |
| `u32 n`, `n` bytes | the scene's file name with its NUL; loading rejects n > 0x40 |
| `u32` scroll | the scene's scroll (+0x48) |
| `u16` flag count, `count/8 + 1` bytes | the bit flags (`$8...`): bit k = byte k >> 3, mask `1 << (k & 7)` |
| `u16` number count, `count` x `s32` | the numbers (`$C...`); the table holds 400 (0x40F454) |
| `u32 n`, `n` x (`u32` name, `s16` x, `s16` y, `u16` flags) | scene objects with flag 0x2000 (carried) and the held object |
| `u32 n`, `n` x the same | every object in the purse |
| `u32` held name | absent if nothing was held |

x, y are the object's left and top (0x41A410 out; 0x41A340 with 5 back in). Loading (0x41F6F0):
1. read the mazes and the name, load that scene (0x41E2F0), unload the current one and install it (as a goto
   does, 0x40F2E0 / 0x40F520), set the scroll (0x404F80);
2. read the variables (0x40BF20; a table smaller than the save's counts is grown to fit);
3. load `keep.gsf` as a store; each carried object is **taken from keep.gsf** (so the hand, `POINTER`, which
   is there, comes back the same way), placed, and given its saved flags plus 0x2000; they go into the scene
   through the usual carry and merge (0x40F6B0, 0x40F730), and the purse is reloaded (`purse.gsf`, all
   hidden, `fontCOUNT` gets 0x4000);
4. each purse entry is looked up in the purse, or moved there from keep.gsf if missing, placed, and given its
   saved flags;
5. default = the scene's `POINTER`, held = default; if a held name follows and is in the scene, it is held:
   its flags are saved (+0x2C), it gets 0x1001 and goes on top, and the default hides (flag 2);
6. raise event 0 (as a scene start), and show the held object.

Saves can be made and read with `tools/gbsave.py` (`make` builds one for any scene with chosen variables and
items; `show` prints one), and `hlvm.py run ... --save OUT.reg:SLOT` writes the save of a run's end state.
Both write REGEDIT4 files for `regedit`. **Checked 10 December 2026:** the decoder re-encodes the reference
pack's own two saves (bb310 "CHAMBER", wv100) byte for byte, and a `make` save for wv130 (3 tokens, the token
pile) loaded in DOSBox-X exactly where intended; the pack's saves loaded too.

**In ChaosBumps** (`cb_vm.c`, the shell section; 10 December 2026): the menus run as in gb.exe, but as a stack
inside the normal frame loop rather than nested loops: entering a menu parks the scene, view, held object,
pointer and purse state, pauses every sound and video (resumed on the way out), loads the menu's `.gsf` and
raises event 0; after each pass `shell_pass()` acts on the request op 1E left. Op 1F (`stop`) inside a menu only
ends the menu. The host passes keys in as `CB_IN_KEY` (Windows virtual-key codes, so the typing rules above
apply as written), and quitting ends the run with `CB_STOP_QUIT`. Saves are the same bytes as gb.exe's (checked
identical with `hlvm.py --save` for wv100, wv200, wv130 and bb310), but kept as one file per slot instead of in
the registry: `GAMEn.reg` (n = 0-5) in the save folder, a REGEDIT4 file holding the same `SAVEGAMEn` and
`GAMEn` values under the original key (`cb_slots.c`). The player reads and writes only these files, never the
registry. Importing one with regedit gives the save to the original game on Windows 95/98 (or in an emulator
such as DOSBox-X, as tested with gbsave.py's files). On modern 64-bit Windows it probably won't: the import
needs admin rights and lands in the 64-bit view of HKLM, while the 32-bit gb.exe is redirected to
`WOW6432Node` (and, without admin rights, to its per-user `VirtualStore`). Untested there. The player's save folder is `%APPDATA%\ChaosBumps\HorrorLand\` (SDL's pref path), or `--saves DIR`.
Restored keep.gsf objects are re-mapped, as keep.gsf's palette differs: those going into the purse from
keep.gsf's palette to the purse's; the carried ones (the hand among them) **straight from keep.gsf's palette to
the restored scene's**, in that scene's install remap (`vm->carried_pal`). Our choice, 11 December 2026: going
through the purse's palette first (a green bag, no skin tones) turned the hand yellow after every load. What
gb.exe's 0x41F6F0 does with keep.gsf's colours is not checked. A restored video scene has no install remap, so
there the carried objects go into the purse's colours as before.

To put saves into a **copy** of the Win95 image without booting Windows, run Win95's real-mode regedit in
DOSBox-X's own shell: `imgmount c COPY.img -size 512,63,16,520 -t hdd`, `ver set 7 10` (else "Incorrect MS-DOS
version"), then `c:\windows\regedit /L:c:\windows\system.dat /R:c:\windows\user.dat FILE.reg` (`/E OUT.reg`
exports; a full export takes about 40 s). Boot the copy with `tools/winrun.py PACK OUT --img COPY.img`.

### HorrorLand `.gvd` video

Tool: `tools/gvd.py info|avi`. 260 distinct files (both discs).

| Offset | Size | Meaning |
|---|---|---|
| 0x00 | 4 | 0xFFFFFFFF (gb.exe 0x41D830 also accepts an older form without it: then this is N and flags = 0) |
| 0x04 | 4 | flags (player +0x3C): 1 = 16-byte chunk headers (10 files), 2 = LZSS-packed chunks (7 files), 4 = shown at double size (93 files) |
| 0x08 | 4 | N = number of frames (+0x20) |
| 0x0C | 4 | frame period code (+0x34; at most 1000): 66 (258 files) = **exactly 15 fps**, 71 (the two packed `'G'` files, tracy1 and wv810s7, both silent) = 71 ms, unlocked. See "Video clock" below |
| 0x10 | 4 | largest chunk in bytes (+0x28; the read / unpack buffer). Earlier notes misread this as "entry 0 = end of the audio preload" |
| 0x14 | 4N | chunk offsets (+0x2C); bit 31 = key frame |
| +0 | 40 | BITMAPINFOHEADER: 253 files `IV32` (Indeo 3.2, 24-bit; 82,954 frames = 99.2%), 6 files 8-bit `BI_RLE8` (hp320r2, hp350s2, hp360s1a/s1b/s2, tracy1; 527 frames), 1 file 8-bit `RRAG` (wv810s7, 138 frames) |
| +40 | 1024 | RGBQUAD palette, 256 entries. Filled in many Indeo files too: the game ran in 256 colours |
| +1064 | 4 | audio preload length in bytes (0 = none) |
| +1068 | 16 | WAVEFORMAT, only if preload > 0: always PCM, mono, 22050 Hz, 8-bit |
| | n | preload audio (44100 bytes = 2 s in gbv1) |

Frame chunk, at its offset: `u32 audio, u32 video, u32 objects` (12-byte form) or `u32 audio, u32 video, u32
objects, u32 matte` (16-byte form, flag 1), then audio bytes, video bytes (an Indeo 3 frame, starting with its
frame number), `objects` bytes, `matte` bytes. With flag 2 everything after the header is **one LZSS stream**
(the scene-picture LZSS, 0x402FE0; read and unpacked by 0x41C60F) that unpacks to exactly audio + video +
objects + matte bytes; the header's lengths are the unpacked ones. `tools/gvd.py`: `buf()` gives the bytes a
chunk's offsets refer to. Audio is 1470 bytes per frame (= 22050/15) in some files, 1456 in many; 17 files have
audio chunks but no preload/WAVEFORMAT: the maze entrances (wv101r1, wv102r1, wv220r1, wv330r1: 57476 bytes from
frame 16; bb110s1a, bb311r1, hp*r1, vk*s1, vv*r1: 29392 from frame 17). With no preload gb.exe skips the
WAVEFORMAT and never makes the video's sound buffer (0x41D9F2 jumps past 0x412550, its only caller), and the
frame-audio code tests the buffer and drops the audio (0x41C7DE, 0x41D3A9): **these tracks are never heard**.
Found 10 December 2026 when the developer heard a hiss over wv220's trash-can fall that the original doesn't have.

**Object blocks** (gb.exe 0x41C8D0; 147 blocks in 18 files, all parse exactly): a list of objects as in `.gsf`
files: type 0x15 = the script for this stretch of video (92), type 0x11 = hot spots on the video (64), type 6 =
events posted when the frame shows (4 + the 2 in the packed wv810s7, at frames 82 and 89: `#178ED9DB`,
`#0594A091`). (Earlier notes called these "script blocks between chunks"; the 2 "unparsable" wv810s7 blocks were
packed data read as if unpacked.)

**Overlay videos** (type 4 objects; e.g. Lizzy in `wv100`): actors filmed on flat grey (110, 110, 110),
drawn through a **matte**: the chunk's matte block = `u32 left, top, right, bottom`, then rows **bottom-up** of
`(u8 skip, u8 count)` pairs (count = opaque pixels), in the displayed size (the `sm` 320x176 videos are shown
stretched 2x to 640x352). Screen position = object position + rect - scroll + matte left/top (0x409480 ->
0x41CF20). `tools/gvd.py`: `matte()`, `objects()`; all 3135 mattes decode exactly (3035 + 100 inside packed
files; the matte follows the object block, and reading it straight after the video lost 11).
File names: the game opens `name.gvd` and falls back to `namesm.gvd` (0x41D740; a setting at 0x444B08 swaps the
order); 32 names referenced by scenes exist only as `...sm.gvd`, and `wv130r2.gvd` does not exist at all.
Frames are decoded through Video for Windows (`ICDecompress`/`ICDecompressEx`) into the 256-colour screen,
which is why the original's actors look darker than a full-colour decode.

**RRAG** (wv810s7 only): no codec is opened for it (0x41DA32); each unpacked frame is `s16 left, top, right,
bottom` (inside the 131 x 182 frame) + the rows of an ordinary `.gsf` sprite (`(u8 skip, u8 count, count
pixels)`, top-down), drawn by the game's sprite routine 0x402830 (0x41CB3C) with its own transparency (no matte)
and the video's palette (the same as scene wv810's), never doubled (the doubling at 0x41DA7B is on the codec
path). `tools/gvd.py rrag_frame()`; all 138 frames decode exactly. Content: a stop-motion big-eyed creature
peeking in at the bottom left of the gas-valve room (overlay `#574F524D` at (13, 240)); the scene seeks it to
frames 0, 46 and 92, i.e. separate animations of ~46 frames; its events at frames 82 and 89 are handled by the
scene. 71 ms a frame. Previews: `build/preview/wv810s7_creature.mp4` (all 138 frames over the scene, 2x crop),
`build/preview/wv810s7_frames_sheet.png`; `hlvm.py --shot` draws it.

Verified: all 260 files' chunks link exactly (or unpack exactly when packed). Rewrapped as AVI, the Indeo files
decode in ffmpeg with no errors, and so do the RLE8 files now that they are unpacked (checked hp360s1a,
tracy1); RRAG frames decode with `rrag_frame()`, so all 260 files now decode. **Video clock** (sound manager 0x445278: start 0x423720, tick 0x423610, lead 0x423340). A multimedia timer
(`timeSetEvent`, periodic) fires every header-period ms. With period 66 exactly, a sync mode is on (+0x18 = 1,
+0x14 = 15): lead = `1000 * frames - 15 * elapsed_ms` (i.e. 15 x how far the shown frames are ahead of 1000/15
ms each). Each tick: lead >= 66: skip the tick; lead > 33: Sleep, then advance; else advance (frames += 1,
player's next-frame method 0x41D290). So a 66 header plays at **exactly 15.000 fps** (66.67 ms; about one tick
in 100 is skipped). Any other period: lead is always 0, so one frame per tick (71 ms). Frames running late
(lead <= -250) may skip non-key frames when 0x4452A8 is set (0x41CCA4). Audio is streamed separately at 22050 Hz:
1470-byte files match the video exactly; in 1456-byte files the sound runs 0.9% ahead (Lizzy: 61.5 s of sound
over 62.1 s of video), as in the original. The reader thread (0x41C6B0) only fills an 8-chunk ring ahead of
the display; its 66 ms wait is a poll timeout, not the clock. The clock stops when the frames run out
(0x41D1E0 -> 0x41D25F), not the sound: frames without audio add 1470 bytes of silence to the stream
(0x41D3F7), but nothing waits for it. A video scene's loop (0x411A2C) ends there, the player is closed
(0x41D350, no wait), and the goto (0x411C50) loads the next scene with the last frame still on screen,
so any hold after a transition video is the next scene's load time (vk700.gsf is 2.1 MB); no timed hold was
found (checked 11 December 2026 for vk710r1, after the developer saw the ringless hand held in the original;
3-4 s there and after Lizzy's fire video). **Our fix:** the player holds a transition's last frame 2 s
(`TRANSITION_HOLD_MS`, cb_vm.c; not when skipped, Space ends it). hlvm stops at the video's end as before. The approved opening preview (15 fps) is right;
`hlvm` uses 1000/15 ms for 66.

**dc850r1 frame 777** (0-based; Indeo frame number 0xC9 of the clip at frames 576-1193, played by the
video-backed scene `dc850r1.gsf`; the masquerade ball, close-up of Jeff Goldblum's outfit highlighting the
pocket with the hidden item; the highlight editing probably caused the damage). **Decided:** our player drops
the frame and holds 776, as ffmpeg does. the container is sound (sizes link, the `FRMH` check value is right), but the
Indeo data is damaged as shipped (no other file holds this clip; the two-disc original has the same bytes).
ffmpeg rejects it ("Mode 0: invalid VQ data") and draws 778-785 on top of 776. Intel's own decoder (IR32_32.DLL
of 24 Aug 1996, from the Win95 reference image, run through `tools/vfwdec.c`) accepts it but draws a dark smear
in 777, a shifted block in 778, and vertical streaks to 785; the key frame at 786 clears it. 780-785 show the
same streaks in both decoders, so the damage is in the data, and the original game showed a ~0.6 s blemish
too. On undamaged frames the two decoders agree to 1.3/255. Preview:
`build/preview/dc850r1_frames775-785_intel_vs_ffmpeg.png` (Intel above, ffmpeg below; frames 775, 776, 777,
778, 780, 785) and `build/preview/dc850r1_frame777_damage.mp4` (frames 726-831 side by side, normal then
quarter speed).

**Our decoder** (10 December 2026, the developer's choice): FFmpeg's `indeo3.c` taken as source into
`src/core/ffmpeg/` (FFmpeg n9.1, LGPL 2.1+; changes listed in its README), behind `cb_iv3_*`. `cbtool iv3`
gives **byte-identical** yuv410p output to FFmpeg 9.0.2 for all 253 Indeo videos (82,872 pictures). The only
frame it rejects is dc850r1's 777 above (the player holds 776). `hpwvl`'s last six chunks (1020-1025) hold
no video bytes at all: nothing new is shown, nothing is wrong. `src/core/cb_video.c` (10 December 2026) adds
the rest: BI_RLE8 (drawn over the last picture, rows from the bottom; runs, literals, end of line, move) and
RRAG; `cbtool vrgb` output is **identical** to ffmpeg's for all 6 RLE-8 files and to `gvd.rrag_frame()` for
all 138 RRAG frames. Seeking decodes from the last key frame before (RLE-8 files have one, at frame 0).
Colour: BT.601, limited range, chroma interpolated between the 4 x 4 block centres; this equals ffmpeg's
`-sws_flags bilinear+accurate_rnd+full_chroma_int` exactly on wv100v1sm and to within 2/255 elsewhere.
ffmpeg's default (fast) conversion is about 2/255 darker throughout (flat grey Y 112 gives 110 there, 112
here; the "(110, 110, 110)" grey above was read through the fast path). **The 256-colour look** (the
the developer's option) maps video colours to the nearest colour of the screen palette (the scene's; a bare video's
own).

**Smooth actor videos (our choice, 10 December 2026).** In full colour the player draws cut-out (matte)
videos smoothly: bilinear instead of pixel-doubled, with the matte's edge pixels coloured only from source
pixels wholly inside the matte (the edge ones are part figure, part the grey backdrop, which showed as a pale
paper-cut outline against dark scenes) and blended 70 / 30 with the scene. The 256-colour look (F9) and
`--sharp` draw them as the original did.

**How the game draws videos** (from gb.exe, 10 December 2026):
- Doubling (0x41DA7B): the video's frame is shown at twice its size when header flag 4 is set, or when the
  opener asks for it and the video is at most 320 wide; **never for BI_RLE8**. Overlays open with 0
  (0x409625 / 0x409630), the full-screen player with 1 (0x40F4BC / 0x40F640). So tracy1 (219 wide) and
  msg400v1 (240) are not doubled (their mattes fit the plain size); `hlvm --shot` doubled them and is fixed.
- An overlay frame (0x41CF20): with header flag 1 (mattes) and no matte this frame, nothing is drawn;
  without flag 1, the whole frame is drawn as a rectangle (0x402500 with no matte -> 0x4023E0) at the
  object's position + rect - scroll. hp320r2 and the hp350 / hp360 clips (640 x 348, the whole room again
  with something moving) are drawn this way. RRAG frames go through the sprite routine (0x41CB3C).
- The full-screen video (0x41CB00 -> 0x402280) is centred; the scene's objects are drawn over it.
- Object flag 0x40 clips an overlay to its rectangle at +0x38 (0x40949E; not done yet).

**Test oracle** `tools/vfwdec.c`: a 32-bit program (build with the x86 MSVC tools) that loads a Video for
Windows codec DLL and calls its `DriverProc` directly (nothing installed), decoding dumped frames to BMP. The
codec DLL is not part of the project; take it from your own Windows 95 install. The output buffer must
keep the previous picture between frames: Indeo 3 repaints only changed areas (clearing it per frame left
black holes). A `LIST.txt` argument (one input file per line) avoids the command-line length limit.

Indeo 3.2 builds tested (10 December 2026): 3.23.15.02 (Win95 reference image, 1996) and **3.24.15.03**, the
newest found, from github.com/Bladez1992/Indeo-Video-Codecs release v1.0.0.0 (an installer re-packaging Intel's
32-bit x86 codecs for Windows 10/11; no source; unsigned; the repository's GPLv3 label cannot cover Intel's
binaries). Output is byte-identical: wv100v1sm (932 frames), gbv1 (2964) and dc850r1 726-831, damage included.
3.24 is now the reference build. Intel's DLLs are a test oracle only and are not bundled.

`gbv1.gvd` = the opening (DreamWorks logo, ticket, live-action intro), 2964 frames, 197.7 s; matches the
DOSBox-X reference film.
