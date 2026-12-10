#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""List the entries of a C++ vtable (or any table of code pointers) in a 32-bit PE.

    vtable.py EXE ADDR [COUNT]      ADDR in hex, no 0x; COUNT defaults to 24

Prints 'offset: target' for each u32; stops early at the first value that is not inside the image."""
import sys, struct, pefile
if len(sys.argv) < 3:
    sys.exit(__doc__)
pe = pefile.PE(sys.argv[1]); base = pe.OPTIONAL_HEADER.ImageBase
img = pe.get_memory_mapped_image()
a = int(sys.argv[2], 16); n = int(sys.argv[3]) if len(sys.argv) > 3 else 24
for i in range(n):
    v = struct.unpack_from('<I', img, a - base + 4 * i)[0]
    if not base <= v < base + len(img):
        break
    print('  +%02X: %08X' % (4 * i, v))
