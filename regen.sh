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

# The lift itself is tools/lift.py, shared with the Windows build (build.ps1).
"$PY" "$HERE/tools/lift.py" "$XR" "$XBE" "$HERE/src/recomp/gen" ${SKIP_DISASM:+--skip-analysis}

if [ -f "$BUILD_DIR/CMakeCache.txt" ]; then
    cmake --build "$BUILD_DIR" -j"${JOBS:-2}"
else
    echo "regen.sh: no build tree at '$BUILD_DIR'; configure one (see README.md) and run cmake --build"
fi
