#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
# Build the programs for one system on Linux, with Zig (tools/release/fetch.sh first):
#   tools/release/build.sh linux | macos-aarch64 | macos-x86_64      into build/<that>/
set -e
cd "$(dirname "$0")/../.."
SYS=$1 O=build/$1 X=${XBUILD:-$HOME/xbuild}
Z=$X/dl/zig/zig-x86_64-linux-0.14.1/zig
export ZIG_GLOBAL_CACHE_DIR=$X/zigcache ZIG_LOCAL_CACHE_DIR=$X/zigcache
mkdir -p "$O/obj"
case $SYS in
linux)
    CC="$Z cc -target x86_64-linux-gnu.2.28"
    INC="-I$X/sdl3-linux/inst/include" LIB="-L$X/sdl3-linux/inst/lib -lSDL3 -Wl,-rpath,\$ORIGIN/lib -Wl,-rpath,\$ORIGIN/../lib -lm -lpthread" ;;
macos-*)
    CC="$Z cc -target ${SYS#macos-}-macos.11.0" M=$O/sdl
    mkdir -p "$M" "$O/inc"                              # SDL3 as a plain dylib beside the app's program
    [ -e "$O/inc/SDL3" ] || cp -r "$X/SDL3.framework/Versions/A/Headers" "$O/inc/SDL3"
    if [ ! -f "$M/libSDL3.dylib" ]; then
        cp "$X/SDL3.framework/Versions/A/SDL3" "$M/libSDL3.0.dylib"
        python3 tools/release/macho.py rename "$M/libSDL3.0.dylib" "@rpath/libSDL3.0.dylib"
        cp "$M/libSDL3.0.dylib" "$M/libSDL3.dylib"
    fi
    INC="-I$O/inc" LIB="-L$M -lSDL3 -Wl,-rpath,@executable_path/../Frameworks -Wl,-headerpad_max_install_names" ;;
*) echo "build.sh linux | macos-aarch64 | macos-x86_64"; exit 1 ;;
esac
CF="-O2 -ffp-contract=off -std=gnu17 -fno-sanitize=all -Wall -Wextra -Wno-unused-parameter -Wno-comment -Wno-missing-field-initializers -Wno-date-time -Wno-c23-extensions $INC -Isrc/core"
FF="-O2 -std=gnu17 -fno-sanitize=all -w"

pids=() objs=()
cc() { # OUT SOURCE FLAGS...: compile in the background
    local o=$O/obj/$1.o s=$2; shift 2
    objs+=("$o")
    $CC "$@" -c "$s" -o "$o" & pids+=($!)
}
wait_all() { local bad=0; for p in "${pids[@]}"; do wait "$p" || bad=1; done; pids=(); [ $bad = 0 ]; }

for f in src/core/cb_*.c; do cc "$(basename "$f" .c)" "$f" $CF; done
for f in indeo3 smacker cb_smk; do cc "$f" "src/core/ffmpeg/$f.c" $FF -Isrc/core; done
core=("${objs[@]}"); objs=()
cc chaosbumps src/host/sdl/chaosbumps.c $CF
player=("${objs[@]}"); objs=()
cc cbtool src/tools/cbtool.c $CF
tool=("${objs[@]}"); objs=()
WF="$CF -Isrc/compat -Isrc/frontend -Ithird_party/portable --embed-dir=third_party/portable/liberation-fonts-ttf-2.1.5 --embed-dir=src/frontend"
for f in cb_launcher cb_import cb_art cb_sys_unix; do cc "$f" "src/frontend/$f.c" $WF; done
cc win_sdl src/compat/win_sdl.c $WF
launcher=("${objs[@]}"); objs=()
EF="$CF -fno-strict-aliasing -Isrc/emu -Ithird_party/portable --embed-dir=third_party/portable/liberation-fonts-ttf-2.1.5"
for f in cpu mem threads files k32 user gdi winmm main; do cc "emu_$f" "src/emu/$f.c" $EF; done
emu=("${objs[@]}"); objs=()
wait_all
$CC "${core[@]}" "${player[@]}" $LIB -o "$O/horrorland" & pids+=($!)
$CC "${core[@]}" "${tool[@]}" -lm -o "$O/cbtool" & pids+=($!)
$CC "${launcher[@]}" $LIB -o "$O/ChaosBumpsEngine" & pids+=($!)
$CC "${emu[@]}" $LIB -o "$O/chaosisland" & pids+=($!)           # one emulator, selecting the host by its name
wait_all
cp "$O/chaosisland" "$O/mutant"
cp "$O/chaosisland" "$O/smallsoldiers"
echo "Built $O"
