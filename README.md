# Evil Dead: A Fistful of Boomstick — native PC port

**A Killers' Heaven project.** Unofficial recompilation (c) 2026 Killers' Heaven.

This is a static recompilation of the Xbox version (2003; USA/Europe, NTSC 60 Hz, Redump-verified XISO).
It uses [xboxrecomp](https://github.com/sp00nznet/xboxrecomp) v0.18.0 (commit 37b61d5) plus the patch in `patches/`.
No game data is included; you need your own disc.

## Status (v0.4.0, 2026-11-30)
- The game boots through the logos, movies and menus into gameplay with sound and input.
- The Direct3D 11 renderer runs at a locked 60 fps.
  - It ports the NV2A register combiners to an HLSL uber-shader.
  - It caches textures by hash and supports render-to-texture.
  - Combiner shaders are specialised per setup (v0.3.0).
- The CPU rasteriser from the toolkit is still available (`renderer = cpu`).
- The launcher (the shared Killers' Heaven launcher) sets resolution, render scale, aspect ratio, V-Sync and filtering, and rebinds the keyboard and controller.
  Its settings go to `settings.ini`.
  The widescreen option is disabled for now: the game crashes at start-up with it (v0.3.1).
- The launcher's Extras show the game's art gallery, play its movies and show its character models, all from your own disc.
- A Killers' Heaven splash screen shows at start-up.
- Troubleshooting switches go in an optional `debug.ini`, which is read before `settings.ini` and wins over it.
- Planned: PS2 version support.

## Build it from your own disc (Windows, one click)
Put your disc image (`.iso`/`.xiso`) next to this folder and run **`build.bat`**. It downloads the
build tools once, copies the game's files off your disc, translates the game's program to C and
compiles it into `pc-build\`; then start `pc-build\Launcher.exe`.
The release contains no game code or data: see [HOW-THE-RELEASE-WORKS.md](HOW-THE-RELEASE-WORKS.md)
and [docs/LICENSING.md](docs/LICENSING.md) (including why `xboxrecomp_lgpl.dll` is separate).

## Layout
- `CHANGELOG.md`: what changed in each release.
- `build.bat`, `build.ps1`: the player's one-click Windows build (see above).
- `build.sh`: the same for Linux (an early CPU-rendered build; see HOW-THE-RELEASE-WORKS.md).
- `tools/extract_disc.py`: copies the game's files off a disc image or folder and checks `default.xbe`.
- `tools/lift.py`: the lift (XBE to C), shared by `build.ps1` and `regen.sh`.
- `dist/README.txt`: the player's guide copied into `pc-build`.
- `regen.sh`: re-runs the lift pipeline and rebuilds. `SKIP_DISASM=1` only re-lifts.
  Generated code goes to `src/recomp/gen/` and is not committed.
- `config/seed_functions.json`: entry points found at runtime (the main thread start and the XPP target).
- `src/main.c`: the host entry point, the portable fault handler and the default environment.
- `src/settings.c`: reads `settings.ini` into environment switches.
- `src/recomp_manual.c`: title hooks. D3D_BlockOnTime uses the GPU semaphore.
- `src/gpu/fob_d3d11.cpp`: the Direct3D 11 backend for the NV2A pushbuffer executor.
- `src/launcher/`: this game's launcher settings (Display, Keyboard, Controller, Game pages).
- `kh-launcher/`: the shared Killers' Heaven launcher (the same look as Hail to the King's), built on SDL2.
- `src/version.h`: the version and credit strings used by the exes and their resources.
- `tools/make_splash.py`: builds `src/gpu/splash.rgba`, the start-up splash.
- `tools/legalpack.py`: makes the HD copyright screen from the player's own `gfx/LGL.xmf` (see below).
- `mingw-toolchain.cmake`: the llvm-mingw cross toolchain file.
- `patches/xboxrecomp-fob.patch`: changes to the toolkit:
  - the backend `draw_ex` and `present` hooks
  - x86-64 trapped MMIO for the APU, AC'97 and OHCI
  - oPos w=1
  - the audio-off switch
  - keyboard and controller remapping
  - the wall-clock fps counter

## Build for development (Windows exes, cross-compiled with llvm-mingw on Linux)
You need CMake 3.20+, Ninja or Make, Python 3, Git and
[llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (UCRT build).
Run these from the repository root:
```
git clone https://github.com/sp00nznet/xboxrecomp && (cd xboxrecomp && git checkout 37b61d5 && git apply ../patches/xboxrecomp-fob.patch)
XBE=/path/to/default.xbe ./regen.sh          # lift the XBE into src/recomp/gen
# SDL2 for the launcher: SDL2-devel-2.30.9-mingw from https://github.com/libsdl-org/SDL/releases
cmake -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=mingw-toolchain.cmake -DLLVM_MINGW=/path/to/llvm-mingw \
      -DSDL2_MINGW=/path/to/SDL2-2.30.9/x86_64-w64-mingw32
cmake --build build-win -j
```
Put `Launcher.exe`, `fistful_of_boomstick.exe` and `xboxrecomp_lgpl.dll` next to a `game/` folder that holds the disc files.

### HD copyright screen (optional)
`python3 tools/legalpack.py game/gfx/LGL.xmf textures` redraws the legal screen at 4x from your own
disc file, with sharp text and our credit line in red. The game loads it from `textures/` next to
the exe (named by the original picture's hash); `hd_textures = off` in `settings.ini` turns it off.
Needs Python 3 with numpy and Pillow.
After the first configure, `./regen.sh` re-lifts and rebuilds `build-win` in one step.

### Paths
Nothing in the build points at a fixed location. These settings choose the paths:

| Setting | Used by | Default |
| --- | --- | --- |
| `XBOXRECOMP_DIR` (CMake) or `XBOXRECOMP` (env) | CMake, `regen.sh` | `./xboxrecomp` |
| `LLVM_MINGW` (CMake or env) | `mingw-toolchain.cmake` | the `x86_64-w64-mingw32-*` tools on `PATH` |
| `XBE` (env) | `regen.sh` | `./game/default.xbe` |
| `BUILD_DIR` (env) | `regen.sh` | `./build-win` (skipped if not configured) |
| `JOBS`, `PYTHON` (env) | `regen.sh` | `2`, `python3` |

## Credits
Killers' Heaven: project and PC port.
Built on xboxrecomp (MIT; the APU and NV2A register code is LGPL-2.1, from xemu, and is built as its own `xboxrecomp_lgpl.dll`).
Evil Dead is a trademark of its respective owners. This is an unofficial fan project.
