#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
# Make the macOS release on Linux (no Mac or Apple SDK needed):
#   build/release/ChaosBumpsEngine-<version>-macOS/   "ChaosBumps Engine.app", the manual, and the licences, and .zip
# The app is universal (Apple silicon and Intel), for macOS 11 or later: the programs built by Zig for each, joined by
# macho.py, with SDL3 from its official macOS release as a plain dylib (a framework needs symlinks, which a FAT or exFAT
# USB stick can't carry), and signed ad hoc by rcodesign (not notarised).
# First: tools/release/fetch.sh, and build_ci.bat, build_mu.bat and build_ss.bat on Windows.
set -e
cd "$(dirname "$0")/../.."
. tools/release/common.sh
RCS=$X/dl/rcs/apple-codesign-0.29.0-x86_64-unknown-linux-musl/rcodesign
tools/release/build.sh macos-aarch64 & a=$!
tools/release/build.sh macos-x86_64 & b=$!
wait $a; wait $b
N=ChaosBumpsEngine-$VER-macOS W=$(mktemp -d) R=build/release
D=$W/$N U="$W/unsigned/ChaosBumps Engine.app"
C=$U/Contents
mkdir -p "$D" "$C/MacOS" "$C/Resources" "$C/Frameworks" "$R"
for p in ChaosBumpsEngine horrorland chaosisland mutant smallsoldiers; do
    python3 tools/release/macho.py fat "$C/MacOS/$p" "build/macos-aarch64/$p" "build/macos-x86_64/$p"
done
cp build/macos-aarch64/sdl/libSDL3.0.dylib "$C/Frameworks/"
cp src/frontend/macos/Info.plist "$C/"
grep -q "<string>$VER</string>" "$C/Info.plist"
printf 'APPL????' > "$C/PkgInfo"
cp src/frontend/macos/ChaosBumps.icns build/x86/cihost.exe build/x86/muhost.exe build/x86/sshost.exe "$C/Resources/"
papers "$D"
cp -r "$D/Manual.html" "$D/Licences" "$C/Resources/"    # also inside, for when the app is moved by itself
modes "$U"; chmod 755 "$C"/MacOS/* "$C/Frameworks/libSDL3.0.dylib"
"$RCS" sign "$U" "$D/ChaosBumps Engine.app" > "$R/macos-sign.log" 2>&1 || { cat "$R/macos-sign.log"; exit 1; }
modes "$D"; chmod 755 "$D/ChaosBumps Engine.app/Contents"/{MacOS,Frameworks}/*
python3 tools/release/macho.py zip "$W/$N.zip" "$D"
cp "$W/$N.zip" "$R/"
mkdir -p "$R/$N"; cp -r "$D/." "$R/$N/"
echo "Built $R/$N.zip ($(stat -c %s "$R/$N.zip") bytes)"
rm -r "$W"
