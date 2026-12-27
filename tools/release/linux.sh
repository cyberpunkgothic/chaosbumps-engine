#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
# Make the Linux release (x86-64), ready to run with nothing installed beyond a desktop:
#   build/release/ChaosBumpsEngine-<version>-Linux-x86_64/   and   .tar.gz of it
# The programs and their own SDL3 are built with Zig against glibc 2.28 (2018: Debian 10, Ubuntu 20.04, Fedora 29, or
# later).  SDL3 loads X11, Wayland, and the sound systems (PipeWire, PulseAudio, ALSA) when it runs.
# First: tools/release/fetch.sh, and build_ci.bat, build_mu.bat and build_ss.bat on Windows.
set -e
cd "$(dirname "$0")/../.."
. tools/release/common.sh
tools/release/build.sh linux
N=ChaosBumpsEngine-$VER-Linux-x86_64 W=$(mktemp -d) R=build/release
D=$W/$N                                                 # made on Linux's own disk, as Windows' can't hold the modes
mkdir -p "$D/bin" "$D/lib" "$R"
"$Z" objcopy --strip-all build/linux/ChaosBumpsEngine "$D/ChaosBumpsEngine"
for p in horrorland chaosisland mutant smallsoldiers; do "$Z" objcopy --strip-all "build/linux/$p" "$D/bin/$p"; done
"$Z" objcopy --strip-all "$X/sdl3-linux/inst/lib/libSDL3.so.0" "$D/lib/libSDL3.so.0"
cp build/x86/cihost.exe build/x86/muhost.exe build/x86/sshost.exe "$D/bin/"
papers "$D"
modes "$D"; chmod 755 "$D/ChaosBumpsEngine" "$D"/bin/{horrorland,chaosisland,mutant,smallsoldiers}
tar -C "$W" --owner=0 --group=0 -czf "$R/$N.tar.gz" "$N"
mkdir -p "$R/$N"; cp -r "$D/." "$R/$N/"
echo "Built $R/$N.tar.gz ($(stat -c %s "$R/$N.tar.gz") bytes)"
rm -r "$W"
