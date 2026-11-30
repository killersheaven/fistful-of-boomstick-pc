# Changelog

All releases are early previews (HIGHLY WIP). Version numbers live in `src/version.h`.

## 0.4.0 (2026-11-30)
- **Build it on your own PC:** the release is now a kit. `build.bat` (Windows) or `build.sh` (Linux,
  CPU-rendered) finds your disc image, downloads the build tools, translates the game and compiles it
  into `pc-build\`. The release holds no game code or data (see HOW-THE-RELEASE-WORKS.md).
- **LGPL code in its own library:** the xemu-derived sound chip and graphics register code is built as
  `xboxrecomp_lgpl.dll` next to the game (docs/LICENSING.md).
- **New launcher:** the Evil Dead Collection's shared Killers' Heaven launcher (kh-launcher 1.1.0), the
  same as Hail to the King's: Display, Keyboard, Controller and Game pages, remapping, a Defaults button,
  and every option shows whether it works yet.
- **Extras**, all read from your own disc:
  - **Art gallery:** all 72 Gallery pictures (concept art and the VIS team pages), unlocked or not.
  - **Movies:** the six disc movies, played through the game's own movie player.
  - **Models:** a viewer for 78 characters: Ash, the three bosses and every crowd costume.
  - Read me and About.
- **HD copyright screen (optional):** `tools/legalpack.py` redraws the legal screen at 4x from your
  disc's `gfx/LGL.xmf`. `hd_textures = off` in settings.ini turns it off.
- **Splash:** black bars around the picture instead of white.
- Build paths are configurable (`LLVM_MINGW`, `SDL2_MINGW`).

## 0.3.1
- The widescreen option is disabled: the game crashes at start-up with it.

## 0.3.0
- Combiner shaders specialised per setup, movie aspect, texture fixes, launcher window list, frame dumps.

## 0.2.0
- First playable build: Direct3D 11 renderer at 60 fps, launcher, Killers' Heaven branding.
