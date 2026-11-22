#!/bin/bash
# Re-run the xboxrecomp pipeline for Fistful of Boomstick and rebuild.
#
# Usage: XBE=/path/to/default.xbe ./regen.sh
#
# Environment:
#   XBE          the game's default.xbe (required unless ./game/default.xbe exists)
#   XBOXRECOMP   patched xboxrecomp checkout (default: ./xboxrecomp)
#   BUILD_DIR    configured CMake build tree to rebuild afterwards
#                (default: ./build-win; skipped if it does not exist)
#   SKIP_DISASM  set to 1 to re-lift only, without re-running the analysis
#   JOBS         parallel build jobs (default: 2)
#   PYTHON       interpreter to use (default: python3)
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
XR="${XBOXRECOMP:-$HERE/xboxrecomp}"
XBE="${XBE:-$HERE/game/default.xbe}"
BUILD_DIR="${BUILD_DIR:-$HERE/build-win}"
PY="${PYTHON:-python3}"

if [ ! -d "$XR/tools" ]; then
    echo "regen.sh: xboxrecomp not found at '$XR' (set XBOXRECOMP)" >&2
    exit 1
fi
if [ ! -f "$XBE" ]; then
    echo "regen.sh: XBE not found at '$XBE' (set XBE=/path/to/default.xbe)" >&2
    exit 1
fi
XBE="$(cd "$(dirname "$XBE")" && pwd)/$(basename "$XBE")"

cd "$XR"
"$PY" -m tools.xbe_parser "$XBE" --json "$(dirname "$XBE")/default_analysis.json" >/dev/null
if [ -z "$SKIP_DISASM" ]; then
"$PY" -m tools.disasm "$XBE" --seed-functions "$HERE/config/seed_functions.json"
"$PY" -m tools.func_id "$XBE" >/dev/null
"$PY" -m tools.abi_analysis "$XBE" >/dev/null
fi
mkdir -p "$HERE/src/recomp/gen"
rm -f "$HERE"/src/recomp/gen/recomp_0*.c
"$PY" -m tools.recomp "$XBE" --all --split 250 --gen-dir "$HERE/src/recomp/gen" --exclude-manual "$HERE/src/recomp_manual.c" | tail -3

if [ -f "$BUILD_DIR/CMakeCache.txt" ]; then
    cmake --build "$BUILD_DIR" -j"${JOBS:-2}"
else
    echo "regen.sh: no build tree at '$BUILD_DIR'; configure one (see README.md) and run cmake --build"
fi
