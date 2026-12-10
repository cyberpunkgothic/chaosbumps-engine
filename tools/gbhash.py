#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Name hash used by HorrorLand scripts (gb.exe 0x41B2D0).

    gbhash.py NAME ...        print the hash of each name

hash("0x1A2B")  = 0x1A2B & 0x7FFFFFFF  (hex literal)
hash(s)         = for each char c up to '_' or end: h = rotl32(h, 8) + signed(c)
                  then, if stopped at '_': h = (h & 0x7FFFFFFF) + 2 * hash(rest)
                  result & 0x7FFFFFFF
Case-sensitive (no case folding in the original).
"""
import sys


def _hex(s):
    h = 0
    for c in s:
        if '0' <= c <= '9':
            h = (h << 4) + ord(c) - 0x30
        elif 'A' <= c <= 'F':
            h = (h << 4) + ord(c) - 0x37
        elif 'a' <= c <= 'f':
            h = (h << 4) + ord(c) - 0x57
        else:
            break
        h &= 0xFFFFFFFF
    return h


def gbhash(s):
    if s.startswith('0x'):
        return _hex(s[2:]) & 0x7FFFFFFF
    h = 0
    i = 0
    while i < len(s) and s[i] != '_':
        c = ord(s[i])
        if c >= 0x80:
            c -= 0x100
        h = (((h << 8) | (h >> 24)) + c) & 0xFFFFFFFF
        i += 1
    if i < len(s) and s[i] == '_':
        h = ((h & 0x7FFFFFFF) + 2 * gbhash(s[i + 1:])) & 0xFFFFFFFF
    return h & 0x7FFFFFFF


if __name__ == '__main__':
    for n in sys.argv[1:]:
        print('0x%08X  %s' % (gbhash(n), n))
