# FFmpeg's Smacker decoders

Chaos Island's videos are Smacker (`SMK2`, packed audio). ChaosBumps Engine decodes them with FFmpeg's
Smacker video and audio decoders, taken as source in the same way as the Indeo 3 decoder below.

- `smacker.c`: from FFmpeg **n9.1** (`libavcodec/smacker.c`), identical to FFmpeg's master branch on 12
  December 2026. Copyright (c) 2006 Konstantin Shishkov. Licence: GNU LGPL 2.1 or later.
- Changes, each marked `ChaosBumps`: the `#include` lines now include `ff_compat.h` (with
  `BITSTREAM_READER_LE` defined first) and `cb_smacker.h`; FFmpeg's codec glue at the end
  (`ff_smacker_decoder`, `ff_smackaud_decoder`) is replaced by the `cb_smkv_*` / `cb_smka_*` functions,
  which call the file's own `decode_init`, `decode_frame`, `decode_end`, `smka_decode_init` and
  `smka_decode_frame`. The decoders themselves are unchanged.
- `ff_compat.h` additions for it (ours): the little-endian bit reader (only when `BITSTREAM_READER_LE` is
  defined, so `indeo3.c` still gets the big-endian one), `get_bits1` / `skip_bits1` / `init_get_bits8`, VLC
  tables (`ff_vlc_init_from_lengths` assigns codes as FFmpeg's `vlc.c` does, but stores them as a binary
  tree read a bit at a time instead of FFmpeg's multi-level lookup tables; the symbols decoded are the
  same), and minimal frames, packets and channel layouts.
- `cb_smk.c` / `cb_smk.h` (ours, LGPL 2.1 or later): the `.smk` container, read as FFmpeg's demuxer
  (`libavformat/smacker.c`, n9.1) reads it: header, frame sizes and flags, palette chunks with their delta
  coding, audio chunks.
- `cb_smacker.h` (ours, LGPL 2.1 or later): the decoder interface.

**Check:** `cbtool smk FILE.smk OUT.rgb OUT.pcm` must give the same bytes as FFmpeg (`ffmpeg -i FILE.smk
-map 0:v -f rawvideo -pix_fmt rgb24 -fps_mode passthrough B.rgb` and `-map 0:a:0 -f u8 B.pcm`). On 12
December 2026 all 25 Chaos Island videos matched ffmpeg 9.0.2, pictures and sound (`.tmp/smkcmp/all.sh`).

# FFmpeg's Indeo Video 3 decoder

HorrorLand's videos are Intel Indeo Video 3.2 (`IV32`). ChaosBumps Engine decodes them with FFmpeg's
decoder, taken as source rather than linked as a library.

- `indeo3.c`, `indeo3data.h`: from FFmpeg **n9.1** (`libavcodec/`), the newest release on 10 December 2026;
  `indeo3.c` was also identical to FFmpeg's master branch that day. Copyright (c) 2009 - 2011 Maxim
  Poliakovski and the FFmpeg developers. Licence: GNU LGPL 2.1 or later (`COPYING.LGPLv2.1`).
- Changes, each marked `ChaosBumps` in the files:
  - `indeo3.c`: the `#include` lines now include `ff_compat.h` and `cb_indeo3.h`; FFmpeg's codec glue at
    the end (`decode_init`, `decode_frame`, `decode_close`, `ff_indeo3_decoder`) is replaced by the
    `cb_iv3_*` functions, which do the same steps without FFmpeg's frame allocation and frame skipping. The
    decoder itself is unchanged.
  - `indeo3data.h`: `#include "config.h"` became `#include "ff_compat.h"`.
- `ff_compat.h` (ours, LGPL 2.1 or later): small stand-ins for the FFmpeg internals the decoder uses (bit
  reader, byte reader, block copies, unaligned loads and stores), written to behave the same way.
- `cb_indeo3.h` (ours, LGPL 2.1 or later): the interface the engine calls.

The engine as a whole is GPL 2.0 or later, which the LGPL 2.1 allows. To update: take the new `indeo3.c` /
`indeo3data.h` from FFmpeg, reapply the changes above, and rerun the check below.

**Check:** `cbtool iv3 FILE.gvd OUT.yuv` must give the same bytes as FFmpeg itself
(`gvd.py avi FILE.gvd T.avi`, then `ffmpeg -i T.avi -map 0:v -f rawvideo -pix_fmt yuv410p -fps_mode
passthrough F.yuv`) for every Indeo video in the game.
