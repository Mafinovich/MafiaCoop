#!/bin/sh
# Disassembly of Game.exe with Visual Studio's dumpbin, nothing to install: tools/scripts/dis.sh <from> <to> (hex)
root="$(cd "$(dirname "$0")/../.." && pwd)"
bin="$(ls -d "/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Tools/MSVC/"*/bin/Hostx64/x86/dumpbin.exe | tail -1)"
MSYS2_ARG_CONV_EXCL='*' "$bin" /disasm:nobytes "/range:0x$1,0x$2" "$(cygpath -w "$root/MafiaDev/Game.exe")" | grep -E "^  00"
