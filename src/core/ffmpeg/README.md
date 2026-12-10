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
