#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Cross-references in a 32-bit PE's .text (addresses in hex, no 0x):

    xref.py EXE xref ADDR...      every place the 32-bit value ADDR appears in the code
    xref.py EXE dis ADDR [N]      disassemble N instructions from ADDR
    xref.py EXE calls ADDR...     every call to ADDR, with the 6 instructions before it
    xref.py EXE callers ADDR...   every E8 call to ADDR by byte scan (gets past data; may include false hits)"""
import pefile, sys, struct
from capstone import Cs, CS_ARCH_X86, CS_MODE_32
if len(sys.argv) < 3:
    sys.exit(__doc__)
pe = pefile.PE(sys.argv[1]); base = pe.OPTIONAL_HEADER.ImageBase
# the code section: .text, or the first executable one (Watcom's BEGTEXT in goose2.exe)
t = ([s for s in pe.sections if s.Name.startswith(b'.text')] or
     [s for s in pe.sections if s.Characteristics & 0x20000000])[0]
code = t.get_data(); va0 = base + t.VirtualAddress
def dis(start, n=60):
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    off = start - va0
    for i, ins in enumerate(md.disasm(code[off:off + n * 8], start)):
        print('  %08x %-8s %s' % (ins.address, ins.mnemonic, ins.op_str))
        if i >= n: break
if sys.argv[2] == 'xref':
    for a in sys.argv[3:]:
        v = struct.pack('<I', int(a, 16)); p = 0
        while True:
            p = code.find(v, p)
            if p < 0: break
            print(a, 'ref at', hex(va0 + p)); p += 1
elif sys.argv[2] == 'dis':
    dis(int(sys.argv[3], 16), int(sys.argv[4]) if len(sys.argv) > 4 else 60)
elif sys.argv[2] == 'calls':        # calls TARGET...: every call site, with the 6 instructions before it
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    tg = {int(a, 16) for a in sys.argv[3:]}
    win = []
    for ins in md.disasm(code, va0):
        win.append(ins); win = win[-7:]
        if ins.mnemonic == 'call' and ins.op_str.startswith('0x') and int(ins.op_str, 16) in tg:
            print('--', ins.op_str, 'from', hex(ins.address))
            for w in win:
                print('  %08x %-6s %s' % (w.address, w.mnemonic, w.op_str))
elif sys.argv[2] == 'callers':      # callers TARGET...: every E8 rel32 that lands on TARGET (a byte scan, so
    tg = {int(a, 16) for a in sys.argv[3:]}     # it gets past data that stops 'calls'; may include false hits)
    for p in range(len(code) - 4):
        if code[p] == 0xE8:
            to = (va0 + p + 5 + struct.unpack_from('<i', code, p + 1)[0]) & 0xFFFFFFFF
            if to in tg:
                print('%08x calls %08x' % (va0 + p, to))
