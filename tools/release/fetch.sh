#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
# Fetch what the Linux and macOS builds need, into $XBUILD (default ~/xbuild, shared with Shimai Engine's).  Runs on
# Ubuntu (24.04 in WSL) with no root: Debian packages are only downloaded and unpacked there, never installed.
#   Zig 0.14.1        the compiler for both: macOS without Apple's SDK, Linux against glibc 2.28
#   rcodesign 0.29.0  signs the app (ad hoc)
#   CMake 3.31.6      for SDL3
#   SDL3 3.4.22       its source (built here for Linux) and its official macOS framework (from the dmg)
#   stb_truetype and the Liberation fonts: the launcher's text, and Chaos Island's, into third_party/portable/
#   Ubuntu's -dev packages for SDL3's Linux backends (X11, Wayland, PulseAudio, PipeWire, ALSA)
set -e
cd "$(dirname "$0")/../.."
X=${XBUILD:-$HOME/xbuild}
ZIGV=0.14.1 RCSV=0.29.0 SDLV=3.4.22 CMV=3.31.6
mkdir -p "$X/dl"
get() { [ -s "$2" ] || { curl -sSLf -o "$2.part" "$1" && mv "$2.part" "$2"; }; }

T=third_party/portable FV=2.1.5
mkdir -p "$T"
get "https://raw.githubusercontent.com/nothings/stb/9f755b604db3492df2cbeb39bf84b81e3e3932e3/stb_truetype.h" "$T/stb_truetype.h"
if [ ! -d "$T/liberation-fonts-ttf-$FV" ]; then
    get "https://github.com/liberationfonts/liberation-fonts/files/7261482/liberation-fonts-ttf-$FV.tar.gz" "$X/dl/liberation-fonts-ttf-$FV.tar.gz"
    tar -xzf "$X/dl/liberation-fonts-ttf-$FV.tar.gz" -C "$T"
fi
if [ ! -x "$X/dl/zig/zig-x86_64-linux-$ZIGV/zig" ]; then
    mkdir -p "$X/dl/zig"
    get "https://ziglang.org/download/$ZIGV/zig-x86_64-linux-$ZIGV.tar.xz" "$X/dl/zig/zig.tar.xz"
    tar -xJf "$X/dl/zig/zig.tar.xz" -C "$X/dl/zig"
fi
if [ ! -x "$X/dl/rcs/apple-codesign-$RCSV-x86_64-unknown-linux-musl/rcodesign" ]; then
    mkdir -p "$X/dl/rcs"
    get "https://github.com/indygreg/apple-platform-rs/releases/download/apple-codesign%2F$RCSV/apple-codesign-$RCSV-x86_64-unknown-linux-musl.tar.gz" "$X/dl/rcs/rcs.tar.gz"
    tar -xzf "$X/dl/rcs/rcs.tar.gz" -C "$X/dl/rcs"
fi
if [ ! -x "$X/dl/cmake-$CMV-linux-x86_64/bin/cmake" ]; then
    get "https://github.com/Kitware/CMake/releases/download/v$CMV/cmake-$CMV-linux-x86_64.tar.gz" "$X/dl/cmake.tar.gz"
    tar -xzf "$X/dl/cmake.tar.gz" -C "$X/dl"
fi
get "https://github.com/libsdl-org/SDL/releases/download/release-$SDLV/SDL3-$SDLV.tar.gz" "$X/dl/SDL3-$SDLV.tar.gz"
if [ ! -d "$X/SDL3.framework/Versions/A/Headers" ]; then
    mkdir -p "$X/dl/sdl3mac" "$X/dl/7z"
    get "https://github.com/libsdl-org/SDL/releases/download/release-$SDLV/SDL3-$SDLV.dmg" "$X/dl/sdl3mac/SDL3.dmg"
    ls "$X"/dl/7z/7zip_*.deb >/dev/null 2>&1 || (cd "$X/dl/7z" && apt-get download 7zip >/dev/null)
    [ -d "$X/dl/7z/root/usr/lib/7zip" ] || dpkg -x "$X"/dl/7z/7zip_*.deb "$X/dl/7z/root"
    SZ=$(find "$X/dl/7z/root/usr/lib/7zip" -type f \( -name 7z -o -name 7zz \) | head -1)     # its name varies
    "$SZ" x -y -o"$X/dl/sdl3mac/x" "$X/dl/sdl3mac/SDL3.dmg" >/dev/null || true
    fw=$(find "$X/dl/sdl3mac/x" -type d -path '*macos*' -name SDL3.framework | head -1)
    [ -n "$fw" ] && [ -f "$fw/Versions/A/SDL3" ] || { echo "SDL3.framework not found in the dmg"; exit 1; }
    mkdir -p "$X/SDL3.framework/Versions"
    cp -r "$fw/Versions/A" "$X/SDL3.framework/Versions/A"
fi
if [ ! -f "$X/sysroot/usr/include/X11/Xlib.h" ] || [ ! -f "$X/sysroot/usr/include/X11/extensions/Xfixes.h" ]; then
    mkdir -p "$X/dl/debs" "$X/sysroot"
    (cd "$X/dl/debs" && apt-get download \
        pkgconf pkgconf-bin libpkgconf3 \
        libx11-dev x11proto-dev libxext-dev libxrandr-dev libxrender-dev libxcursor-dev libxi-dev \
        libxfixes-dev libxss-dev libxau-dev libxdmcp-dev libxcb1-dev xtrans-dev \
        libx11-6 libxcb1 libxau6 libxdmcp6 libbsd0 libmd0 libxext6 libxrandr2 libxrender1 \
        libxcursor1 libxi6 libxfixes3 libxss1 \
        libasound2-dev libasound2t64 libpulse-dev libpulse0 libpipewire-0.3-dev libpipewire-0.3-0t64 \
        libspa-0.2-dev libdbus-1-dev libdbus-1-3 \
        libwayland-dev libwayland-bin wayland-protocols libwayland-client0 libwayland-cursor0 \
        libwayland-egl1 libxkbcommon-dev libxkbcommon0 libdecor-0-dev libdecor-0-0 libffi-dev libffi8 \
        libegl-dev libegl1 libglvnd0 libglvnd-dev libgl-dev libgl1 libglx-dev libglx0 \
        libgles-dev libgles2 libopengl0 >/dev/null)
    for f in "$X/dl/debs"/*.deb; do dpkg -x "$f" "$X/sysroot"; done
fi
for f in libxtst-dev libxtst6; do                       # SDL3 also wants XTest's headers
    ls "$X/dl/debs/$f"_*.deb >/dev/null 2>&1 || { (cd "$X/dl/debs" && apt-get download $f >/dev/null); dpkg -x "$X/dl/debs/$f"_*.deb "$X/sysroot"; }
done

# SDL3 for Linux: X11, Wayland, and the sound systems are loaded when it runs, so it needs none of them to start
B=$X/sdl3-linux
if [ ! -f "$B/inst/lib/libSDL3.so.0" ]; then
    Z=$X/dl/zig/zig-x86_64-linux-$ZIGV/zig S=$X/sysroot
    export ZIG_GLOBAL_CACHE_DIR=$X/zigcache ZIG_LOCAL_CACHE_DIR=$X/zigcache
    mkdir -p "$B/bin"                                  # the system's headers go last: SDL3 makes newer Wayland ones
    [ -d "$B/SDL3-$SDLV" ] || tar -xzf "$X/dl/SDL3-$SDLV.tar.gz" -C "$B"
    printf '#!/bin/sh\nexec "%s" cc -target x86_64-linux-gnu.2.28 "$@"\n' "$Z" > "$B/bin/cc"
    printf '#!/bin/sh\nexec "%s" ar "$@"\n' "$Z" > "$B/bin/ar"
    printf '#!/bin/sh\nexec "%s" ranlib "$@"\n' "$Z" > "$B/bin/ranlib"
    chmod +x "$B"/bin/*
    L=$S/usr/lib/x86_64-linux-gnu
    export LD_LIBRARY_PATH=$L PKG_CONFIG=$S/usr/bin/pkgconf PKG_CONFIG_PATH=$L/pkgconfig:$S/usr/share/pkgconfig PKG_CONFIG_SYSROOT_DIR=$S
    "$X/dl/cmake-$CMV-linux-x86_64/bin/cmake" -S "$B/SDL3-$SDLV" -B "$B/build" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER="$B/bin/cc" -DCMAKE_AR="$B/bin/ar" -DCMAKE_RANLIB="$B/bin/ranlib" -DCMAKE_INSTALL_PREFIX="$B/inst" -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_C_FLAGS="-idirafter $S/usr/include -idirafter $S/usr/include/x86_64-linux-gnu -fno-sanitize=all" -DCMAKE_SHARED_LINKER_FLAGS="-L$L -Wl,--allow-shlib-undefined" \
        -DCMAKE_PREFIX_PATH="$S/usr" -DCMAKE_LIBRARY_PATH="$L" -DCMAKE_INCLUDE_PATH="$S/usr/include" -DWAYLAND_SCANNER="$S/usr/bin/wayland-scanner" \
        -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_JACK=OFF -DSDL_SNDIO=OFF -DSDL_KMSDRM=OFF \
        -DSDL_LIBUDEV=OFF -DSDL_IBUS=OFF -DSDL_FCITX=OFF -DSDL_LIBURING=OFF -DSDL_HIDAPI_LIBUSB=OFF -DSDL_CAMERA=OFF > "$B/configure.log" 2>&1
    make -C "$B/build" -j12 > "$B/make.log" 2>&1
    make -C "$B/build" install > "$B/install.log" 2>&1
fi
grep -E '^-- +SDL_(X11|WAYLAND|PULSEAUDIO|PIPEWIRE|ALSA|VULKAN|OPENGL) ' "$B/configure.log" || grep -iE 'x11|wayland|pulse|pipewire|alsa' "$B/configure.log" | tail -8
ls -la "$B/inst/lib/"libSDL3.so* "$X/SDL3.framework/Versions/A"
