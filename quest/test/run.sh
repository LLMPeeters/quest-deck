#!/bin/sh
# Builds and runs the measuring test on the PC. Needs g++ and the OpenXR headers from QUEST_DECK_TOOLS.
set -e
TOOLS=${QUEST_DECK_TOOLS:-D:/quest-deck-tools}
HERE=$(cd "$(dirname "$0")" && pwd -W)
OUT=$TOOLS/out/test
mkdir -p "$OUT"
g++ -std=c++20 -O2 -Wall -Wextra -Wno-missing-field-initializers -static \
    -I"$TOOLS/openxr/prefab/modules/headers/include" \
    "$HERE/measure_test.cpp" "$HERE/../src/measure.cpp" "$HERE/../src/calibrate.cpp" -o "$OUT/measure_test.exe"
"$OUT/measure_test.exe" "$@"
