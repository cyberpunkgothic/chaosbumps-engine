#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Disassemble a range of a 32-bit PE (e.g. gb.exe) for reverse engineering.

    dump.py EXE START END [TABLE COUNT [INDEX_TABLE]]     (addresses in hex, no 0x)

TABLE/COUNT mark the targets of a switch jump table ('<== case nn'); INDEX_TABLE is an optional byte table
mapping cases to TABLE entries.  Needs capstone + pefile (project .venv)."""
import sys, pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32
if len(sys.argv) < 4:
    sys.exit(__doc__)
pe = pefile.PE(sys.argv[1]); base = pe.OPTIONAL_HEADER.ImageBase
img = pe.get_memory_mapped_image()
a, b = int(sys.argv[2], 16), int(sys.argv[3], 16)
md = Cs(CS_ARCH_X86, CS_MODE_32)
marks = {}
if len(sys.argv) > 5:   # switch: table addr, count, [index table]
    tab, n = int(sys.argv[4], 16), int(sys.argv[5])
    idx = list(img[int(sys.argv[6], 16) - base:int(sys.argv[6], 16) - base + n]) if len(sys.argv) > 6 else list(range(n))
    for case, k in enumerate(idx):
        t = int.from_bytes(img[tab - base + 4 * k: tab - base + 4 * k + 4], 'little')
        marks.setdefault(t, []).append(case)
for ins in md.disasm(img[a - base:b - base], a):
    m = '   <== case ' + ' '.join('%02x' % c for c in marks[ins.address]) if ins.address in marks else ''
    print('%08x %-6s %s%s' % (ins.address, ins.mnemonic, ins.op_str, m))
