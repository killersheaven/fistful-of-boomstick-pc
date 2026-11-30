#!/usr/bin/env bash
# Builds Evil Dead: A Fistful of Boomstick for Linux from your own Xbox disc.
# The Linux counterpart of build.bat; see HOW-THE-RELEASE-WORKS.md.
#
#   ./build.sh [disc]        disc: an .iso/.xiso, or a folder with default.xbe
#
# XBOXRECOMP_TARBALL=<file.tar.gz> uses a toolkit archive you already have
# instead of downloading it (it must be the commit named below).
#
# It finds your disc, gets the xboxrecomp toolkit and Python packages into
# .tools/ (once), copies the game's files off the disc, translates the game's
# program to C and compiles it into pc-build/. Nothing from the game is
# downloaded or included in this project.
#
# Needs these from your distribution (Debian/Ubuntu names):
#   build-essential cmake ninja-build python3 python3-venv curl git
#   libsdl2-dev libepoxy-dev libssl-dev
#
# Linux status: the game runs on the toolkit's CPU renderer, which is far
# slower than the Windows build's Direct3D 11 renderer. There is no launcher
# yet; settings go in pc-build/settings.ini (see README.txt there).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
TOOLS="$ROOT/.tools"
OUT="$ROOT/pc-build"
BUILD="$ROOT/build/linux"
# The toolkit version this port is made for, plus our changes to it (patches/).
TOOLKIT_COMMIT=37b61d589168adee3680fabd51805ee81427bf07   # xboxrecomp v0.18.0

step() { printf '\n\033[36m== %s/6  %s\033[0m\n' "$1" "$2"; }
die()  { printf '\033[31m%s\033[0m\n' "$*" >&2; exit 1; }
mkdir -p "$TOOLS"

# ---------- 1. the disc ----------
step 1 'Finding your disc'
DISC="${1:-}"
if [ -z "$DISC" ]; then
    DISC="$(find "$ROOT" "$(dirname "$ROOT")" -maxdepth 3 -type f \
              \( -iname '*fistful*.iso' -o -iname '*fistful*.xiso' \) \
              -not -path "$TOOLS/*" 2>/dev/null | head -n 1 || true)"
    [ -n "$DISC" ] || die "No disc image found next to this folder. Run: ./build.sh /path/to/your-disc.iso"
    echo "Found $DISC"
fi
[ -e "$DISC" ] || die "Not found: $DISC"
case "$(basename "$DISC")" in [Dd]efault.xbe) DISC="$(dirname "$DISC")";; esac
DISC="$(cd "$(dirname "$DISC")" && pwd)/$(basename "$DISC")"

# ---------- 2. build tools ----------
step 2 'Checking the build tools'
for t in cc cmake ninja python3 curl; do
    command -v "$t" >/dev/null || die "$t is missing; install it from your distribution (see the top of build.sh)."
done
for p in sdl2 epoxy libcrypto; do
    pkg-config --exists "$p" 2>/dev/null || die "The $p development package is missing (see the top of build.sh)."
done
# Python packages in a private environment: capstone is the disassembler the
# recompiler uses; numpy and Pillow draw the HD copyright screen.
VENV="$TOOLS/venv"
if [ ! -x "$VENV/bin/python" ]; then
    python3 -m venv "$VENV" || die 'python3 -m venv failed; install python3-venv.'
fi
PY="$VENV/bin/python"
"$PY" -c 'import capstone, numpy, PIL' 2>/dev/null ||
    "$PY" -m pip install -q 'capstone==5.0.7' 'numpy>=1.26' 'pillow>=10'

# ---------- 3. the toolkit ----------
step 3 'Getting the xboxrecomp toolkit'
XR="$TOOLS/xboxrecomp"
PATCH="$ROOT/patches/xboxrecomp-fob.patch"
WANT="$TOOLKIT_COMMIT $(sha256sum "$PATCH" | cut -d' ' -f1)"
if [ "$(cat "$XR/.fob-patched" 2>/dev/null)" != "$WANT" ]; then
    # A fresh copy whenever the commit or our patch changes, so a patch never applies twice.
    rm -rf "$XR" "$TOOLS/xboxrecomp-src"
    mkdir -p "$TOOLS/xboxrecomp-src"
    if [ -n "${XBOXRECOMP_TARBALL:-}" ]; then
        # Offline: a .tar.gz of the toolkit at $TOOLKIT_COMMIT you fetched yourself
        # (e.g. git archive --prefix=xboxrecomp/ $TOOLKIT_COMMIT | gzip).
        tar -xzf "$XBOXRECOMP_TARBALL" -C "$TOOLS/xboxrecomp-src"
    else
        curl -fsSL "https://codeload.github.com/sp00nznet/xboxrecomp/tar.gz/$TOOLKIT_COMMIT" |
            tar -xz -C "$TOOLS/xboxrecomp-src"
    fi
    mv "$TOOLS/xboxrecomp-src/"*/ "$XR" && rmdir "$TOOLS/xboxrecomp-src"
    if command -v git >/dev/null; then
        (cd "$XR" && git apply --whitespace=nowarn "$PATCH")
    else
        (cd "$XR" && patch -p1 -s < "$PATCH")
    fi || die 'Our changes to the toolkit did not apply.'
    echo "$WANT" > "$XR/.fob-patched"
fi
echo "xboxrecomp ${TOOLKIT_COMMIT:0:7} with this port's changes"

# ---------- 4. the game's files ----------
step 4 "Copying the game's files from your disc (about 1.1 GB, first time only)"
"$PY" "$ROOT/tools/extract_disc.py" "$XR" "$DISC" "$OUT/game" || die 'Could not read the disc.'
XBE="$(find "$OUT/game" -maxdepth 1 -iname default.xbe | head -n 1)"

# ---------- 5. program -> C ----------
step 5 'Translating the program to C (a few minutes)'
"$PY" "$ROOT/tools/lift.py" "$XR" "$XBE" "$ROOT/src/recomp/gen" || die 'Translation failed.'

# ---------- 6. compile + package ----------
step 6 'Compiling (10-20 minutes the first time)'
# A build folder remembers where it was made; start over if this folder moved.
if [ -f "$BUILD/CMakeCache.txt" ] &&
   ! grep -qxF "CMAKE_CACHEFILE_DIR:INTERNAL=$BUILD" "$BUILD/CMakeCache.txt"; then
    rm -rf "$BUILD"
fi
# -w: compiler warnings are for developers (regen.sh builds show them); here
# they would only bury the progress and any real error.
cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DXBOXRECOMP_DIR="$XR" \
    -DCMAKE_C_FLAGS=-w -DCMAKE_CXX_FLAGS=-w >/dev/null ||
    die 'CMake configuration failed.'
ninja -C "$BUILD" fistful_of_boomstick || die 'Compiling failed.'

cp "$BUILD/fistful_of_boomstick" "$BUILD/xboxrecomp_lgpl.so" "$OUT/"
cp "$ROOT/dist/README.txt" "$OUT/"
mkdir -p "$OUT/licenses"
cp "$XR/LICENSE" "$OUT/licenses/xboxrecomp-LICENSE.txt"
cp "$XR/NOTICE" "$OUT/licenses/xboxrecomp-NOTICE.txt"
cp "$XR/LICENSES/LGPL-2.1.txt" "$ROOT/docs/LICENSING.md" "$ROOT/tools/fonts/OFL-Creepster.txt" "$OUT/licenses/"
# The HD copyright screen, from your disc's own gfx/LGL.xmf (optional).
LGL="$(find "$OUT/game" -iname 'LGL.xmf' | head -n 1)"
if [ -n "$LGL" ]; then
    "$PY" "$ROOT/tools/legalpack.py" "$LGL" "$OUT/textures" ||
        echo 'The HD copyright screen could not be made; the game will show the original.'
fi
printf '\n\033[32mDone. Your game is in %s - run ./fistful_of_boomstick there.\033[0m\n' "$OUT"
