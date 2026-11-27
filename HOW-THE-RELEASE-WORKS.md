# How the release works

The download contains no part of the game. **Your computer builds the game from your own disc, and
the result stays with you.** The same idea as Hail to the King's release.

## Why there's no ready-made .exe

A recompilation turns the game's own program into C and compiles that into a Windows program. Code
made that way still belongs to the game's publisher, so it can't be shared. What can be shared is
everything around it: the toolkit that does the translating, the runtime that stands in for the Xbox,
and this port's renderer, launcher and fixes. So the release is a kit, and the last step happens on
your machine.

## What you need

- Windows 10 or 11, 64-bit, and about 3 GB of free space.
- Your own copy of the game as a disc image (`.iso` or `.xiso`: a Redump dump or an extracted game
  partition both work), or a folder with the disc's files (`default.xbe` and the rest).
- An internet connection the first time, to download the build tools.

## What `build.bat` does, step by step

1. **Finds your disc.** It looks for an `.iso` or `.xiso` with "Fistful" in its name in the project
   folder or the folder above it. If there isn't one, it asks you to pick one (or a `default.xbe` in a
   folder of the disc's files).
2. **Gets the build tools, once**, from their official pages, into a hidden `.tools` folder in the
   project (about 600 MB unpacked). Nothing is installed on your system; deleting the folder removes
   them all.
   - llvm-mingw (the C compiler), CMake and Ninja (run the compile), Python (runs the translator)
   - SDL2 (the launcher's window), MinGit (applies our changes to the toolkit)
   - capstone, numpy and Pillow for Python, checked against their published checksums
3. **Gets the xboxrecomp toolkit** at the exact version this port is made for and applies this
   port's changes (`patches/xboxrecomp-fob.patch`).
4. **Copies the game's files off your disc** into `pc-build\game` (about 1.1 GB) and checks that
   `default.xbe` is the release this port was made for.
5. **Translates the program to C**: about 4,400 functions, into `src\recomp\gen` (a few minutes).
6. **Compiles and packages** the game into `pc-build`, and redraws the HD copyright screen from your
   disc's own picture.

| In `pc-build` | |
|---|---|
| `Launcher.exe` | Start here: settings and Play |
| `fistful_of_boomstick.exe`, `xboxrecomp_lgpl.dll` | The game (the DLL is the sound and graphics register code from xemu, see `docs/LICENSING.md`) |
| `game\` | Your disc's files |
| `textures\` | The HD copyright screen |
| `README.txt`, `licenses\` | Player's guide and licences |
| `settings.ini`, `log.txt` | Made when you use the launcher and play |

The first build takes 15–30 minutes, mostly compiling. Running `build.bat` again reuses the tools
and the copied files.

## Linux

`./build.sh` does the same six steps on Linux. It finds a disc image next to the project the same
way, or takes one as its argument (`./build.sh ~/games/fistful.iso`).

- Install these from your distribution first (Debian/Ubuntu names): `build-essential cmake
  ninja-build python3 python3-venv curl git libsdl2-dev libepoxy-dev libssl-dev`.
- The Python packages go into a private environment in `.tools/venv`. Nothing else is installed.
- The result is `pc-build/fistful_of_boomstick` with `xboxrecomp_lgpl.so` beside it. Run it from
  that folder.
- **Early:** on Linux the game uses the toolkit's CPU renderer, which is much slower than the
  Windows build's Direct3D 11 renderer. There's no launcher yet, so settings go in
  `pc-build/settings.ini` by hand.

## Keeping things private

- Nothing is uploaded anywhere. The only network use is downloading the tools in step 2.
- Please don't share `pc-build`, `src\recomp\gen` or `build`. They contain the game's files and its
  code, translated or not.

## Updating to a new version

Unzip the new release over the old project folder and run `build.bat` again. Your `settings.ini`
in `pc-build` is kept.
