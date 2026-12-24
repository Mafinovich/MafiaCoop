#!/bin/sh
# Decompile functions of Game.exe from Git Bash: tools/scripts/decompile.sh <out name in ghidra/> <hex address>...
root="$(cd "$(dirname "$0")/../.." && pwd)"
export JAVA_HOME="$(cygpath -w "$root/tools/jdk25")"
out="$(cygpath -w "$root/ghidra/$1")"; shift
"$root/tools/ghidra_12.2_PUBLIC/support/analyzeHeadless.bat" "$(cygpath -w "$root/ghidra")" MafiaGame -process Game.exe \
    -noanalysis -readOnly -scriptPath "$(cygpath -w "$root/tools/scripts")" -postScript Decompile.java "$out" "$@" \
    2>&1 | grep -iE "error|exception"
