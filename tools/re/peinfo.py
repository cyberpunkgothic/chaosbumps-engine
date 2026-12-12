#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Survey a 32-bit Windows PE (e.g. CIsland.exe): header, sections, imports, exports, resources.

    peinfo.py EXE [--imports-only] [--strings MINLEN]

Imports are listed by DLL with every function (name or ordinal), so the set of Win32 / DirectX calls a
host has to supply can be read straight off.  --strings prints printable ASCII runs from the data sections.
Needs pefile (project .venv)."""
import re, sys, pefile


def main():
    a = sys.argv[1:]
    if not a or a[0] in ('-h', '--help'):
        sys.exit(__doc__)
    pe = pefile.PE(a[0])
    only = '--imports-only' in a
    if not only:
        oh, fh = pe.OPTIONAL_HEADER, pe.FILE_HEADER
        print('machine %#x  subsystem %d  image base %#x  entry %#x  linker %d.%d  timestamp %#x' % (
            fh.Machine, oh.Subsystem, oh.ImageBase, oh.ImageBase + oh.AddressOfEntryPoint,
            oh.MajorLinkerVersion, oh.MinorLinkerVersion, fh.TimeDateStamp))
        print('sections:')
        for s in pe.sections:
            print('  %-8s va %#08x vsize %#08x raw %#08x flags %#010x' % (
                s.Name.rstrip(b'\0').decode('latin-1'), oh.ImageBase + s.VirtualAddress, s.Misc_VirtualSize,
                s.SizeOfRawData, s.Characteristics))
    total = 0
    for d in getattr(pe, 'DIRECTORY_ENTRY_IMPORT', []):
        names = [(i.name.decode() if i.name else 'ord %d' % i.ordinal, i.address) for i in d.imports]
        total += len(names)
        print('%s (%d)' % (d.dll.decode(), len(names)))
        for n, ad in names:
            print('  %#x  %s' % (ad, n))
    print('%d imported functions' % total)
    if only:
        return
    for e in getattr(getattr(pe, 'DIRECTORY_ENTRY_EXPORT', None), 'symbols', []) or []:
        print('export', e.name, e.ordinal)
    if hasattr(pe, 'DIRECTORY_ENTRY_RESOURCE'):
        print('resources:')
        for t in pe.DIRECTORY_ENTRY_RESOURCE.entries:
            tn = str(t.name) if t.name else pefile.RESOURCE_TYPE.get(t.id, t.id)
            ids = [str(e.name) if e.name else e.id for e in t.directory.entries]
            print('  %s: %d %s' % (tn, len(ids), ids[:12]))
    if '--strings' in a:
        k = int(a[a.index('--strings') + 1])
        img = pe.get_memory_mapped_image()
        for s in pe.sections:
            if s.Characteristics & 0x20000000:      # executable: skip
                continue
            b = img[s.VirtualAddress:s.VirtualAddress + s.Misc_VirtualSize]
            for m in re.finditer(rb'[\x20-\x7e]{%d,}' % k, b):
                print('%#x  %s' % (pe.OPTIONAL_HEADER.ImageBase + s.VirtualAddress + m.start(), m.group().decode()))


if __name__ == '__main__':
    main()
