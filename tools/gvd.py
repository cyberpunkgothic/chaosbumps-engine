#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""HorrorLand .gvd video files.

    gvd.py info FILE.gvd            header, chunk statistics, consistency checks
    gvd.py avi  FILE.gvd OUT.avi    rewrap as AVI (IV32 video + PCM audio), for checking with ffmpeg/players

Layout (see doc/formats.md):
  0x00 u32 0xFFFFFFFF, u32 flags (1 = 16-byte chunk headers, 2 = LZSS-packed chunks, 4 = double size),
  u32 N (frames), u32 ms a frame, u32 largest chunk, N u32 chunk offsets (bit 31 = key frame),
  BITMAPINFOHEADER (40 bytes), palette, then u32 preload length, WAVEFORMAT (16 bytes), preload audio.
  Each chunk: u32 audio length, u32 video length, u32 object-block length (`z`), [u32 matte length in the
  16-byte form], audio bytes, video bytes (Indeo 3 frame, starting with its own frame number), object block
  (.gsf-style objects: scripts, hot spots, events), matte (overlay videos).  Packed files: everything after
  the header is one LZSS stream per chunk; use buf() to get the bytes the offsets refer to.
"""
import struct, sys


def u32(b, o): return struct.unpack_from('<I', b, o)[0]


def parse(d):
    """Header as read by gb.exe 0x41D830: u32 -1, u32 flags (player +0x3C: 1 = 16-byte chunk headers, 2 = chunks
    LZSS-packed, 4 = shown at double size), u32 N, u32 milliseconds a frame (+0x34; 66, or 71 in the two
    packed RRAG files), u32 largest chunk (+0x28, the unpack buffer size), N u32 chunk offsets (bit 31 = key)."""
    if u32(d, 0) != 0xFFFFFFFF:
        raise SystemExit('not a gvd file')
    flags, n, ms = u32(d, 4), u32(d, 8), u32(d, 12)
    raw = struct.unpack_from('<%dI' % (n + 1), d, 16)
    offs = [x & 0x7FFFFFFF for x in raw]
    keys = [x >> 31 for x in raw]
    maxchunk = offs[0]
    bih = 16 + 4 * (n + 1)
    bsize, w, h, planes, bits, fourcc, isize = struct.unpack_from('<IiiHH4sI', d, bih)
    # BITMAPINFOHEADER, 256-entry RGBQUAD palette (also present for 24-bit Indeo: the game ran in 256 colours),
    # then u32 audio preload length: 0 = no audio, else WAVEFORMAT (16 bytes) + preload audio
    palette = d[bih + 40:bih + 40 + 1024]
    p = bih + 40 + 1024
    preload_len = u32(d, p)
    if preload_len:
        fmt = struct.unpack_from('<HHIIHH', d, p + 4)
        pre_start = p + 20
    else:
        fmt = None
        pre_start = p + 4
    chunks = []
    # chunk header: 12 bytes (audio, video, objects) or, with flag 1, 16 (+ matte length).  With flag 2 the
    # rest of the chunk is one LZSS stream (gb.exe 0x41C60F -> 0x402FE0) that unpacks to audio + video +
    # objects + matte; the lengths in the header are the unpacked ones.  Offsets in a packed chunk's entries
    # are then relative to its unpacked bytes (see buf()).
    long_hdr = bool(flags & 1); packed = bool(flags & 2); hl = 16 if long_hdr else 12
    for i in range(1, n + 1):
        if long_hdr:
            a, v, z, x = struct.unpack_from('<4I', d, offs[i])
        else:
            a, v, z = struct.unpack_from('<3I', d, offs[i]); x = 0
        ao = 0 if packed else offs[i] + hl
        # 'extra' = the matte (overlay videos); it follows the object block
        c = dict(i=i, key=keys[i], audio=(ao, a), video=(ao + a, v), objects=(ao + a + v, z),
                 extra=(ao + a + v + z, x), z=z)
        if packed:
            end = offs[i + 1] if i < n else len(d)
            c['packed'] = (offs[i] + hl, end - offs[i] - hl)
        chunks.append(c)
    return dict(n=n, flags=flags, ms=ms, maxchunk=maxchunk, w=w, h=h, bits=bits, fourcc=fourcc, isize=isize,
                preload=(pre_start, preload_len), palette=palette, fmt=fmt, chunks=chunks, long_hdr=long_hdr,
                packed=packed)


def buf(d, c):
    """The bytes a chunk's audio/video/objects/extra offsets refer to: the file, or for a packed chunk its
    unpacked contents."""
    if 'packed' not in c:
        return d
    if 'data' not in c:
        import gsf
        po, pl = c['packed']
        want = c['audio'][1] + c['video'][1] + c['z'] + c['extra'][1]
        data, used = gsf.lzss(d[po:po + pl], want)
        c['data'] = data; c['unpack_ok'] = len(data) == want and used == pl
    return c['data']


def matte(block):
    """Overlay matte (a chunk's extra block in overlay videos; gb.exe 0x41CF20 / 0x402830): u32 left, top, right,
    bottom in the 2x-stretched frame (640 x 352 for a 320 x 176 video), then per row (u8 skip, u8 count) pairs
    until the row is full; `count` pixels from there on are opaque.  Rows are stored bottom-up (like a DIB).
    Returns ((l, t, r, b), mask w*h bytes, top row first)."""
    l, t, r, b = struct.unpack_from('<4i', block, 0)
    w, h = r - l, b - t
    mask = bytearray(w * h); p = 16
    for y in range(h - 1, -1, -1):
        x = 0
        while x < w:
            skip, n = block[p], block[p + 1]; p += 2
            x += skip
            if x + n > w:
                raise ValueError('matte row %d runs past width %d' % (y, w))
            mask[y * w + x:y * w + x + n] = b'\1' * n
            x += n
    while p + 2 <= len(block) and block[p + 1] == 0:
        p += 2
    if p != len(block):
        raise ValueError('matte: %d of %d bytes used' % (p, len(block)))
    return (l, t, r, b), bytes(mask)


def rrag_frame(d, chunk):
    """An RRAG frame (wv810s7; no codec, drawn by gb.exe 0x41CB3C -> 0x402830): s16 left, top, right, bottom in
    the video frame, then the rows of an ordinary .gsf sprite ((u8 skip, u8 count, count pixels) pairs).
    Returns ((left, top, w, h), pixels, mask) - mask 1 = opaque; the video palette applies."""
    import gsf
    vo, v = chunk['video']
    fr = buf(d, chunk)[vo:vo + v]
    l, t, r, b = struct.unpack_from('<4h', fr, 0)
    pix, mask = gsf.sprite(fr[8:], r - l, b - t)
    return (l, t, r - l, b - t), pix, mask


def objects(d, chunk):
    """The chunk's object block (gb.exe 0x41C8D0) as .gsf objects: scripts (0x15), hot spots (0x11),
    triggers (6).  Returns (block bytes, objects); offsets in the objects are relative to the block."""
    o, z = chunk['objects']
    if not z:
        return b'', []
    import gsf
    blk = buf(d, chunk)[o:o + z]
    return blk, [ob for ob in gsf.walk(blk) if ob]


def info(path):
    d = open(path, 'rb').read()
    g = parse(d)
    tag, ch, rate, bps, align, bits = g['fmt'] or (0, 0, 0, 0, 0, 0)
    print('%s: %d bytes, %d frames, flags 0x%X, %d ms a frame, largest chunk %d, %dx%d %d-bit %s' % (
          path, len(d), g['n'], g['flags'], g['ms'], g['maxchunk'], g['w'], g['h'], g['bits'],
          g['fourcc'].decode('latin-1')))
    print('audio: tag %d, %d ch, %d Hz, %d-bit; preload at 0x%X, length %d' %
          (tag, ch, rate, bits, g['preload'][0], g['preload'][1]))
    bad = []
    alens = {}
    fnums = []
    hl = 16 if g['long_hdr'] else 12
    for i, c in enumerate(g['chunks']):
        b = buf(d, c)
        ao, a = c['audio']; vo, v = c['video']
        alens[a] = alens.get(a, 0) + 1
        if v >= 16 and g['fourcc'] == b'IV32':
            fnums.append(u32(b, vo))
        if 'packed' in c:                               # packed: the stream must fill the chunk exactly
            if not c['unpack_ok']:
                bad.append(c['i'])
            continue
        eo, x = c['extra']
        nxt = g['chunks'][i + 1]['audio'][0] - hl if i + 1 < len(g['chunks']) else None
        if nxt is not None and eo + x != nxt:
            bad.append(c['i'])
    seq = sum(1 for i, f in enumerate(fnums) if f != i)
    last = g['chunks'][-1]
    tail = 0 if g['packed'] else len(d) - (last['extra'][0] + last['extra'][1])
    print('%s chunk headers%s' % ('16-byte' if g['long_hdr'] else '12-byte', ', LZSS-packed' if g['packed'] else ''))
    print('chunks %d, keys %d, audio lengths %s, broken links %d, frame numbers out of sequence %d, '
          'trailing bytes %d' % (len(g['chunks']), sum(c['key'] for c in g['chunks']), alens, len(bad), seq, tail))
    print('first frame numbers', fnums[:5], 'last', fnums[-3:])


def avi(path, out):
    d = open(path, 'rb').read()
    g = parse(d)
    fmt = g['fmt'] or (1, 1, 22050, 22050, 1, 8)       # assumed when a file has no WAVEFORMAT
    tag, ch, rate, bps, align, bits = fmt
    fps_num, fps_den = 15, 1                            # 1470 bytes of 22050 Hz audio per frame
    if not any(c['audio'][1] for c in g['chunks']) and not g['preload'][1]:
        fps_num, fps_den = 1000, g['ms'] or 66          # silent: the header's milliseconds a frame
    frames = [(buf(d, c)[c['video'][0]:c['video'][0] + c['video'][1]], c['key']) for c in g['chunks']]
    audio = d[g['preload'][0]:g['preload'][0] + g['preload'][1]] + b''.join(
        buf(d, c)[c['audio'][0]:c['audio'][0] + c['audio'][1]] for c in g['chunks'])

    def chunk(fcc, data):
        return fcc + struct.pack('<I', len(data)) + data + (b'\0' if len(data) & 1 else b'')

    def lst(fcc, data):
        return b'LIST' + struct.pack('<I', len(data) + 4) + fcc + data
    w, h = g['w'], g['h']
    avih = struct.pack('<14I', int(1e6 * fps_den / fps_num), 0, 0, 0x10, len(frames), 0, 2 if audio else 1, 0, w, h,
                       0, 0, 0, 0)
    vstrh = struct.pack('<4s4sIHHIIIIIIIIhhhh', b'vids', g['fourcc'], 0, 0, 0, 0, fps_den, fps_num, 0,
                        len(frames), 0, 0xFFFFFFFF, 0, 0, 0, w, h)
    vstrf = struct.pack('<IiiHH4sIiiII', 40, w, h, 1, g['bits'], g['fourcc'], g['isize'], 0, 0,
                        256 if g['bits'] == 8 else 0, 0) + (g['palette'] if g['bits'] == 8 else b'')
    astrh = struct.pack('<4s4sIHHIIIIIIIIhhhh', b'auds', b'\0\0\0\0', 0, 0, 0, 0, align, rate * align, 0,
                        len(audio) // align, 0, 0xFFFFFFFF, align, 0, 0, 0, 0)
    astrf = struct.pack('<HHIIHH', tag, ch, rate, bps, align, bits)
    hdrl = lst(b'hdrl', chunk(b'avih', avih) + lst(b'strl', chunk(b'strh', vstrh) + chunk(b'strf', vstrf)) +
               (lst(b'strl', chunk(b'strh', astrh) + chunk(b'strf', astrf)) if audio else b''))
    movi = bytearray(b'movi')
    idx = bytearray()
    # audio first (preload), then interleave by one second of audio per 15 frames is not needed for ffmpeg
    if audio:
        pos = len(movi)
        movi += chunk(b'01wb', audio)
        idx += struct.pack('<4sIII', b'01wb', 0x10, pos, len(audio))
    for data, key in frames:
        pos = len(movi)
        movi += chunk(b'00dc', data)
        idx += struct.pack('<4sIII', b'00dc', 0x10 if key else 0, pos, len(data))
    body = b'AVI ' + hdrl + b'LIST' + struct.pack('<I', len(movi)) + bytes(movi) + chunk(b'idx1', bytes(idx))
    open(out, 'wb').write(b'RIFF' + struct.pack('<I', len(body)) + body)
    print('wrote %s: %d frames at %d/%d fps, %.1f s audio' % (out, len(frames), fps_num, fps_den,
          len(audio) / (rate * align) if audio else 0))


if __name__ == '__main__':
    if len(sys.argv) >= 3 and sys.argv[1] == 'info':
        for p in sys.argv[2:]:
            info(p)
    elif len(sys.argv) == 4 and sys.argv[1] == 'avi':
        avi(sys.argv[2], sys.argv[3])
    else:
        print(__doc__)
