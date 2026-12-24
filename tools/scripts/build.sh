#!/bin/sh
# Release build from Git Bash, errors only: tools/scripts/build.sh
root="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$root" || exit 1
"/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe" \
    --build --preset release > build/last_build.log 2>&1
code=$?
grep -E "error|\.asi$" build/last_build.log | sort -u | head -30
exit $code
