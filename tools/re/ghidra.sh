#!/bin/sh
# Ghidra headless helper (ChaosBumps Engine RE; GPL-2.0-or-later).
# Ghidra 12.2 + Temurin JDK 25 live unpacked in .tmp/ghidra (local only, not in git).
# GAME picks the program: gb (default: HorrorLand's .tmp/work/hl/setup/gb.exe) or ci (Chaos Island's
# .tmp/work/ci/setup/CIsland.exe) or mu (Mutant's .tmp/work/mu/SETUP/goose2.exe); each has its own Ghidra project and tools/re/ghidra/GAME_names.txt.
#   [GAME=ci] tools/re/ghidra.sh import            import + auto-analyse the program (once)
#   [GAME=ci] tools/re/ghidra.sh annotate [AUTO_START AUTO_END]   apply GAME_names.txt (saved in project);
#                                        range: methods reading ECX become __thiscall
#   [GAME=ci] tools/re/ghidra.sh dec START END OUT [EXTRA_ENTRY...]   decompile a range to C
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
G="$ROOT/.tmp/ghidra"
JDK="$G/jdk-25.0.5.1+2"   # Ghidra 12.2 needs JDK 25+
export JAVA_HOME="$(cygpath -w "$JDK")"
export PATH="$JDK/bin:$PATH"
AH="$G/ghidra_12.2_PUBLIC/support/analyzeHeadless.bat"
mkdir -p "$G/proj"
# Ghidra rejects project paths with a '.'-led folder (".tmp"): use the 8.3 short path.
PROJ="$(cygpath -d "$G/proj")"
GAME=${GAME:-gb}
case "$GAME" in
  gb) EXE="$ROOT/.tmp/work/hl/setup/gb.exe" ;;
  ci) EXE="$ROOT/.tmp/work/ci/setup/CIsland.exe" ;;
  mu) EXE="$ROOT/.tmp/work/mu/SETUP/goose2.exe" ;;
  *) echo "GAME must be gb, ci, or mu"; exit 1 ;;
esac
PROG=$(basename "$EXE")
NAMES="$ROOT/tools/re/ghidra/${GAME}_names.txt"
case "$1" in
  import)
    cmd //c "$(cygpath -w "$AH")" "$PROJ" "$GAME" -import "$(cygpath -w "$EXE")" -overwrite
    ;;
  annotate)
    shift
    cmd //c "$(cygpath -w "$AH")" "$PROJ" "$GAME" -process "$PROG" -noanalysis \
      -scriptPath "$(cygpath -w "$ROOT/tools/re/ghidra")" -postScript Annotate.java \
      "$(cygpath -w "$NAMES")" "$@"
    ;;
  dec)
    shift
    out="$(cygpath -w "$(realpath -m "$3")")"; s="$1"; e="$2"; shift 3
    cmd //c "$(cygpath -w "$AH")" "$PROJ" "$GAME" -process "$PROG" -noanalysis -readOnly \
      -scriptPath "$(cygpath -w "$ROOT/tools/re/ghidra")" -postScript DecompileRange.java "$s" "$e" "$out" "$@"
    ;;
  *) sed -n '2,10p' "$0"; exit 1 ;;
esac
