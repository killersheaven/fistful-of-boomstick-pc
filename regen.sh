#!/bin/bash
# Re-run the xboxrecomp pipeline for Fistful of Boomstick and rebuild.
# Usage: XBOXRECOMP=/path/to/xboxrecomp XBE=/path/to/default.xbe ./regen.sh
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
XR="${XBOXRECOMP:-/home/claude/sp00nznet/xboxrecomp}"
XBE="${XBE:-$HOME/fob/game/default.xbe}"
cd "$XR"
python3 -m tools.xbe_parser "$XBE" --json "$(dirname "$XBE")/default_analysis.json" >/dev/null
if [ -z "$SKIP_DISASM" ]; then
python3 -m tools.disasm "$XBE" --seed-functions "$HERE/config/seed_functions.json"
python3 -m tools.func_id "$XBE" >/dev/null
python3 -m tools.abi_analysis "$XBE" >/dev/null
fi
rm -f "$HERE"/src/recomp/gen/recomp_0*.c
python3 -m tools.recomp "$XBE" --all --split 250 --gen-dir "$HERE/src/recomp/gen" --exclude-manual "$HERE/src/recomp_manual.c" | tail -3
ninja -C "$HERE/build" -j2
