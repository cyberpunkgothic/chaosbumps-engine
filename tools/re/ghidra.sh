#!/bin/sh
# Ghidra headless helper for gb.exe (ChaosBumps Engine RE; GPL-2.0-or-later).
# Ghidra 12.2 + Temurin JDK 25 live unpacked in .tmp/ghidra (local only, not in git).
#   tools/re/ghidra.sh import            import + auto-analyse .tmp/work/hl/setup/gb.exe (once)
#   tools/re/ghidra.sh annotate [AUTO_START AUTO_END]   apply tools/re/ghidra/gb_names.txt (saved in project);
#                                        range: methods reading ECX become __thiscall
#   tools/re/ghidra.sh dec START END OUT [EXTRA_ENTRY...]   decompile a range to C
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
case "$1" in
  import)
    cmd //c "$(cygpath -w "$AH")" "$PROJ" gb -import "$(cygpath -w "$ROOT/.tmp/work/hl/setup/gb.exe")" -overwrite
    ;;
  annotate)
    shift
    cmd //c "$(cygpath -w "$AH")" "$PROJ" gb -process gb.exe -noanalysis \
      -scriptPath "$(cygpath -w "$ROOT/tools/re/ghidra")" -postScript Annotate.java \
      "$(cygpath -w "$ROOT/tools/re/ghidra/gb_names.txt")" "$@"
    ;;
  dec)
    shift
    out="$(cygpath -w "$(realpath -m "$3")")"; s="$1"; e="$2"; shift 3
    cmd //c "$(cygpath -w "$AH")" "$PROJ" gb -process gb.exe -noanalysis -readOnly \
      -scriptPath "$(cygpath -w "$ROOT/tools/re/ghidra")" -postScript DecompileRange.java "$s" "$e" "$out" "$@"
    ;;
  *) sed -n '2,9p' "$0"; exit 1 ;;
esac
