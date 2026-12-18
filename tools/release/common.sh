# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
# What linux.sh and macos.sh share (they read this in, from the project's root)
X=${XBUILD:-$HOME/xbuild}
Z=$X/dl/zig/zig-x86_64-linux-0.14.1/zig
VER=$(sed -n 's/^VERSION = "\(.*\)"/\1/p' tools/package.py)

# Chaos Island's and Mutant's hosts are the Windows ones, run by our emulator of a PC
for h in cihost muhost; do
    [ -f "build/x86/$h.exe" ] || { echo "build/x86/$h.exe is missing: run build_ci.bat and build_mu.bat on Windows first"; exit 1; }
done

papers() { # DIR: the manual and the licences
    mkdir -p "$1/Licences"
    python3 tools/package.py --manual "$1/Manual.html"
    cp LICENSE "$1/Licences/ChaosBumps Engine (GPL 2).txt"
    cp src/core/ffmpeg/COPYING.LGPLv2.1 "$1/Licences/FFmpeg (LGPL 2.1).txt"
    tar -xzOf "$X/dl/SDL3-3.4.22.tar.gz" SDL3-3.4.22/LICENSE.txt > "$1/Licences/SDL 3 (zlib).txt"
    cp third_party/portable/liberation-fonts-ttf-2.1.5/LICENSE "$1/Licences/Liberation fonts (OFL 1.1).txt"
    sed -n '/^This software is available under 2 licenses/,/^\*\//p' third_party/portable/stb_truetype.h | sed '/^\*\//d' > "$1/Licences/stb_truetype (MIT).txt"
    [ -s "$1/Licences/stb_truetype (MIT).txt" ]
}
modes() { find "$1" -type d -exec chmod 755 {} +; find "$1" -type f -exec chmod 644 {} +; }
