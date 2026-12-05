# Evil Dead Collection — Fistful of Boomstick PC port: handoff (2026-11-22, updated 2026-12-05)

For the next agent (Claude or human). This covers everything done on *Evil Dead: A Fistful of Boomstick* (FoB), plus the shared Killers' Heaven pieces it touched in *Hail to the King* (HttK). It isn't legal advice; see §9.

---

## 1. Where things are

| What | Where |
|---|---|
| FoB source repo | `killersheaven/fistful-of-boomstick-pc` (public, `main`). Author `Killers' Heaven <killersheaven@users.noreply.github.com>`. |
| HttK repo (separate project) | `killersheaven/hail-to-the-king-pc` (public). |
| Toolkit | `sp00nznet/xboxrecomp` **v0.18.0, commit 37b61d5**, plus `patches/xboxrecomp-fob.patch` (all our toolkit changes; regenerate it with `git diff` in the toolkit checkout). |
| Owner's test PC | The owner tests on their own Windows PC (NVIDIA, fullscreen 2560x1600). The game folder holds the disc image, `pc-build\` (`Launcher.exe`, the exe, `settings.ini`, optional `debug.ini`, `log.txt`, `game\`, `dumps\`) and `_recomp_extract\` (`default.xbe`, `files.json`). The Hail to the King folder there is off limits: change HttK only through its repo. |
| Technical-discoveries doc | Claude Doc "Fistful of Boomstick — Technical Notes": https://claude.ai/artifact/ER2LcnuATz6LTCeQgHAM4H. It holds status, discoveries and a dated log; updated to 2026-11-21. |
| Project docs | `claude/distribution-plan.md` (the rules for distributing freely) and this handoff. |

**Game:** the Xbox version, USA/Europe, Redump-verified XISO. NTSC, 60 Hz. XDK 5233, with D3D8, DSOUND, XMV and XPP statically linked. 4,401 functions translated plus 2 seeds; 0 failures.

---

## 2. Build

The container cross-compiles Windows exes with llvm-mingw. No path is fixed; see the README's "Paths" table for every setting.
```
# from the repo root; toolkit at 37b61d5 with the patch applied, in ./xboxrecomp (or set XBOXRECOMP)
git clone https://github.com/sp00nznet/xboxrecomp && (cd xboxrecomp && git checkout 37b61d5 && git apply ../patches/xboxrecomp-fob.patch)
XBE=/path/to/default.xbe ./regen.sh            # lift + generate src/recomp/gen (SKIP_DISASM=1: re-lift only)
cmake -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=mingw-toolchain.cmake -DLLVM_MINGW=/path/to/llvm-mingw
cmake --build build-win -j16                   # -> Launcher.exe, fistful_of_boomstick.exe (both static)
```
After the first configure, `./regen.sh` re-lifts and rebuilds `build-win` in one go. The lift needs Python 3 with `capstone`.
- **Generated code isn't committed.** `src/recomp/gen` is about 31 MB and comes from the user's XBE.
- **Splash image:** `tools/make_splash.py` writes `src/gpu/splash.rgba` (`SPLASH_STYLE=grey`, the chosen look). `game.rc` embeds it as RCDATA 102, and CMake rebuilds the `.rc` when it changes.
- **Launcher logo:** `src/launcher/logo.rgba` comes from `assets/killers-heaven-logo.png` (RCDATA 101).

**Delivering to the user's PC:**
1. Copy the exe to a **new, unique filename** under `/mnt/user-data/outputs/...`. Re-using a staged path once delivered a stale older exe.
2. `device_commit_files` with `force:true`.
3. **Always check the md5 on the PC with `device_bash`.**

**Testing in the container:** Wine 9 plus Xvfb `:7` plus llvmpipe.
- Run under `env -i HOME=/root PATH=/usr/bin:/bin DISPLAY=:7 WINEDEBUG=-all WINEPREFIX=/root/.wine64 ...`. Something in the container's environment crashes Wine otherwise.
- Set `RECOMP_AUDIO_OFF=1`: Wine has no sound device.
- **Xvfb dies from time to time.** Check `pgrep Xvfb` and restart it, or the D3D11 device silently fails.
- Speed: about 40 to 57 fps at the logos, a few fps in 3D. Reaching the level with `RECOMP_PAD_SCRIPT=@script.txt` takes 13 to 15 minutes. The user's PC is far faster, so for anything in the level, ask the user to do a run with `debug.ini` switches.

---

## 3. Architecture (what we built on top of the toolkit)

- **`src/main.c`:** the entry point.
  - Portable fault handler.
  - Loads settings, then sets the default environment (`fob_default_env`: `RECOMP_AC97_READY`, `USB`, `TITLE_KEVENTS`, `PB_EXEC`, `VBLANK=paced`, `KEYBOARD`, `FLIP_PACING`, `WINDOW_TITLE`, **`RECOMP_CONTIG_AVOID_IMAGE=1`**).
  - Registers the D3D11 back end and shows the splash.
  - Calls `xbox_OhciInit` and `xbe_entry_point`.
- **`src/settings.c`:** reads `debug.ini` first, then `settings.ini`, both next to the exe, into environment variables. A variable already set in the environment wins.
  - Sections: `[display] [game] [audio] [keyboard] [controller] [debug]`.
  - In `[debug]`, any unknown key is upper-cased and passed through as an environment variable. So `recomp_apu_trace = 1` sets `RECOMP_APU_TRACE=1`.
- **`src/recomp_manual.c`:** the `sub_000E6FE0_enter` hook. It feeds the D3D device's semaphore address (`MEM32(0xFB8A8)+0x30`) to `nv2a_pb_set_semaphore_target`, which fixes D3D_BlockOnTime.
- **`src/gpu/fob_d3d11.cpp`** (C++17, Windows only):
  - **Window thread:** Alt+Enter or F11 toggles fullscreen, Alt+F4 quits, keys go to `xbox_InputKeySet`. Title: "Evil Dead: A Fistful of Boomstick - Killers' Heaven Recomp".
  - **Device:** D3D11, hardware first, WARP as the fallback. Shaders are compiled at run time with D3DCompile.
  - **Vertex shader:** turns surface pixels into clip space, rebuilding `clip = ndc * w`. Triangles with w < 0 are kept and the hardware clips them.
  - **Pixel shader:** an uber-shader port of `nv2a_combiner.c`, covering stage fetch modes 0 to 5, the combiners, the final combiner and the alpha test.
  - **Specialised shaders (the speed fix):** each distinct combiner set-up (`SpecKey`) gets its own shader compiled with the registers as `#define`s, built on 2 worker threads. Draws use the uber-shader until theirs is ready. GPU time per frame dropped from about 280 ms to about 15 ms on llvmpipe; on the user's PC it's 0.05 ms at 60 fps.
  - **Render targets:** kept per colour-surface VA and scaled by `FOB_RENDER_SCALE` (default 2). Depth is D24S8 per zeta VA. A texture whose address matches a surface is sampled straight from the GPU (render-to-texture).
  - **Texture cache:** hashed once per frame. Decoded with `nv2a_backend_decode_texture`, which now passes the palette for P8 textures. A failed decode is cached for that frame. **Linear textures take texel coordinates; swizzled and DXT textures take normalised ones** (`texinfo.z = pitch ? 1 : 0`).
  - **Present:** always the console's 4:3 picture, or 16:9 or stretch from settings, never derived from the surface size.
  - **Statistics every 5 s:** fps; draws, triangles and uploads per frame; ms per frame split into draw calls, textures, present and GPU timestamp; shader hits and misses.
  - **Diagnostics:** `FOB_DUMP_DIR`/`FOB_DUMP_EVERY` (BMP frames), `FOB_DRAW_LOG` (per-draw line on dumped frames: bounds, w, texcoords, d0, fog, final combiner, blend, textures), `FOB_TEX_DUMP` (every texture upload as a BMP, colour on the left, alpha on the right), `FOB_DEPTH_CLIP=0` (clamp z instead of clipping), `FOB_NO_DEPTH`, `FOB_GENERAL_SHADER=1`, `FOB_NO_SPLASH`.
  - **Splash:** `fob_d3d11_splash()` shows resource 102 for about 3 s with a fade. Any key skips it.
- **`src/launcher/launcher.c`:** Win32 launcher with a Killers' Heaven header and logo.
  - **Display tab:** renderer GPU/CPU; window sizes **listed from the monitor's own display modes** with their aspect ratio, defaulting to the largest that fits; fullscreen; render scale; aspect; V-Sync; filter.
  - **Keyboard tab:** click a control, then press a key. Esc cancels, Delete clears.
  - **Controller tab:** sources, deadzones, swap sticks.
  - **Game tab:** widescreen (**disabled: it crashes**), 480p, sound, data folder, credits.
  - Writes `settings.ini`. Play runs the game with stdout and stderr going to `log.txt`.
  - `FOB_LAUNCHER_TAB` opens a given tab (for testing).
- **`src/version.h`:** 0.4.0. Credit string: "Unofficial recompilation (c) 2026 Killers' Heaven". "PC" was dropped deliberately so other platforms can use the same wording; don't put it back.

### Toolkit patch (`patches/xboxrecomp-fob.patch`) — main points
- **`kernel/nv2a_backend.h` and `nv2a_pb_exec.c`:**
  - `Nv2aBatchEx` and `Nv2aVertexEx`, with `draw_ex` and `present` back-end hooks.
  - The `draw_ex` path keeps triangles that cross the eye plane and drops only w = 0, NaN or inf, or triangles wholly behind the eye.
  - Texture pitch is zeroed for swizzled and DXT formats; it was a stale value from an earlier bind.
  - The palette is passed to decode.
  - `RECOMP_FFP_TRACE` added, plus a wall-clock fps counter.
- **`kernel/nv2a_vsh_interp.c`:** oPos starts at (0,0,0,1). FoB's 2D sprite program writes only xy.
- **`kernel/mmio_decode*.h` and `xbox_memory_layout.c`:** Linux x86-64 MMIO trapping for the APU, AC'97 and OHCI. The ALU-with-memory-operand instructions the decoder lacks fall back to the Windows decoder.
- **`apu/apu_core.c`:** `RECOMP_AUDIO_OFF`.
- **`apu/apu_dsp.c`:** `RECOMP_APU_BINSTATS` (level per mixbin every 5 s) and `RECOMP_APU_MIXDOWN_ALL=2` (a speaker-only downmix; not needed, since FoB uses bins 0/1 and 6/7).
- **`apu/apu_vp.c`:** `RECOMP_APU_ADPCM_TRACE`, which prints the first ADPCM block of each voice with the RAM and window copies side by side.
- **`input/keyboard.c` and `xinput_device.c`:** `RECOMP_KEYS_<control>` and `RECOMP_PAD_*` remapping from the launcher.
- **`video/fb_present.c`:** `RECOMP_WINDOW_TITLE`, used by the CPU renderer's window.
- **`kernel/kernel_path.c` and `kernel.h`:** `xbox_set_path_hook`, which lets the title rewrite a guest path before it is translated. `src/main.c` uses it for `FOB_PLAY_MOVIE` (the launcher's Extras > Movies).

---

## 4. Status (v0.4.0)

> **Update 2026-12-05: the world fix is not in this repo.** A test build made on 2026-11-23 (`fistful_of_boomstick_worldfix1.exe`, MD5 `c58872e9cf4595eea1d58f5a47674638`) draws the levels' floors and buildings, but its source was committed in a cloud workspace that was reclaimed before it was pushed. `main` and the v0.4.0 kit still have open problem 1 below. What the fix did is in §5.17, so it can be redone.

**Working on the owner's PC (RTX-class GPU, fullscreen 2560x1600):**
- **Splash, then the THQ and VIS logo movies, then the attract movie** with "Press START", then the title menu and options.
- **New game, intro movie, loading, the in-engine intro with subtitles, gameplay:** Ash moves, the shotgun fires, the HUD and pause and inventory menus work.
- **Locked 60 fps** with up to about 1,000 draws per frame.
- **Sound:** music, movie audio and dialogue have always been clean. **Sound effects were fixed on 2026-11-22** (§5.4).
- **Launcher, branding, Alt+F4, controller and keyboard** all work.
- **v0.4.0:** the launcher is the shared Killers' Heaven launcher (`kh-launcher/`, 1.1.0, identical to Hail to the King's copy). The HD copyright screen is made from the player's own `gfx/LGL.xmf` by `tools/legalpack.py`, with our credit line in red. The splash has black bars instead of white. The launcher's Extras hold the art gallery, the movies and the model viewer (discoveries 12 to 14). The release is a build-on-your-PC kit (`build.bat`/`build.sh`) and the LGPL code is in `xboxrecomp_lgpl.dll` (§9, discoveries 15 and 16).

**Open problems, in priority order:**
1. **Level 3D: the ground is black and the walls are flat grey (untextured-looking).**
   - The buildings were mostly invisible until the memory fix (§5.4). After it, walls, roofs, window frames and light cones draw.
   - The ground vertices carry `d0 ≈ 0.19` with alpha from 0 to 1. The world programs pass the vertex colour through (`mov oD0, v2; mov oT0, v7`); there's no lighting maths in the shader.
   - The user's last run (`debug.ini`: `fob_tex_dump`, `draw_log=1`, `fob_depth_clip=0`) saved **175 textures to `pc-build\dumps\tex`** and a draw log in `log.txt`. **This is the next thing to analyse:**
     - Find the ground and wall draws in the draw log (the ground draws look like `216 v x -373440..107690 ... T0 81680E00 fmt 0F 128x128`).
     - Check their textures in the dump: are the DXT5 (0x0F) decodes right? Is the alpha correct?
     - Check the blend state. The ground draws use blend 1 with src/dst 302/303, i.e. SRC_ALPHA/INV_SRC_ALPHA, with alpha 0 to 1 from the vertices. That may be what fades the ground to black.
   - Suspects: the vertex-colour attribute format or order (D3DCOLOR is BGRA); DXT5 alpha; blending; the per-frame texture hash missing in-place updates; the gamma ramp the game might set (not modelled).
   - Not the cause: fixed-function lighting (the level uses vertex programs, so `RECOMP_FFP_FLIP_NORMALS` did nothing).
2. **The attract demo freezes or goes black.** Leaving the attract movie running until it ends moves on to an in-engine demo, which hangs or is black.
3. **Widescreen crashes at start-up**, at the first read of `GFX\FONTS.XMF`. The launcher option is greyed out.
4. **One 128x128 texture of format 0x2E** (a swizzled depth format, probably a shadow map) can't be decoded. It's minor.
5. **The in-engine intro can't be skipped.** It may be how the game works.
6. **Planned:**
   - Keyboard glyphs: swap the game's button-prompt icons for keycaps of the current bindings when playing on keyboard. Generate them at run time, our own art.
   - The collection launcher (§8).
   - PS2 version support.

---

## 5. Discoveries (most aren't documented anywhere else)

1. **NTSC 60 Hz.** The "50 fps at the logos" reading was a broken meter. The toolkit's fps counter used `clock()`, which is CPU time. The wall clock shows 60.00 with flip pacing.
2. **The slowness was the pixel shader, not the CPU.**
   - With a null renderer, the game logic runs at more than 220 fps.
   - The NV2A uber-shader indexes registers dynamically, which forces scratch memory.
   - Specialising a shader per combiner set-up gave about 20x on llvmpipe; real GPUs now spend about 0.05 ms.
3. **Movies:** XMV frames are YUY2 (fmt 0x24) 640x480 linear textures, drawn into an off-screen RT that is then drawn onto the 1280x480 (2x horizontal AA) back buffer.
   - Working the picture's shape out from the surface's AA state made the movies stretch and squish. The fix: always show 4:3.
   - Text over the movies was invisible because DXT text was sampled with texel coordinates. Pitch only applies to linear formats.
4. **Sound effects were garbage (white noise, about 30% clipped, DC offset) because of memory aliasing.**
   - The game makes a **31 MB contiguous pool first**. Without `RECOMP_CONTIG_AVOID_IMAGE`, the toolkit placed it at physical 0x01000000, **overlapping the end of the XBE's .data/BSS** (which runs to 0x01665798).
   - The level sound banks (`*.sbk`, Xbox ADPCM, mostly 16 kHz, 36-byte mono blocks) are loaded into BSS at about 0x013E9xxx. The APU resolved those physical numbers to the contiguous window, read zeros, and the ADPCM decoder turned the zeros into noise.
   - The menu was silent before New Game because the front-end bank isn't playing in the overlap.
   - The fix: `RECOMP_CONTIG_AVOID_IMAGE=1`. The pool now sits at 0x81666000. The same fix brought the level's buildings back, because vertex data was in the overlap too.
5. **The streamed voices** (music, movie audio, dialogue; fmt A981E0E6 and similar) were always clean. The effects are non-stream ADPCM (fmt A000E041) at a rate of about 3, meaning 16 kHz played at 48 kHz.
6. **The mixbins FoB uses:** 0/1 (front), 2 (centre, a little), 6/7 (3D crosstalk) and 10 (reverb send, a little). The toolkit's "sum every bin" default is fine for this game.
7. **The level uses vertex programs, not the fixed-function pipeline.**
   - Ash's program is skinned: 3 bones via `a0`-relative constants `c[a0.x+96..98]`.
   - Characters are lit by 2 directional lights plus ambient (c135 to c139).
   - World geometry passes the vertex colour straight through (`oD0 = v2`).
   - A projected "light pool" program uses c146 to c149 and `rcp` (a texgen emulated in the shader).
8. **Widescreen** (`RECOMP_VIDEO_WIDESCREEN`) crashes at the first `FONTS.XMF` read. The game probably loads different assets in 16:9; not investigated.
9. **Earlier bring-up** (see the Technical Notes doc): case-insensitive paths, TITLE_KEVENTS, the D3D_BlockOnTime semaphore hook, APU and USB traps on x86-64, `xbox_OhciInit`, oPos w = 1, the pad script hold length.
10. **XboxXBERecomp** was evaluated and rejected: no XDK 5233 signatures; useful only as a reference.
11. **The copyright (legal) screen is one picture: `gfx/LGL.xmf`.**
    - The file is an `XMF1` container holding a single texture named `legl`. Its pixels start at byte 300: 640x448, linear X8R8G8B8 (NV2A format 0x1E), stored as B, G, R, 0 with the "X" byte always zero. Nothing follows the pixels.
    - 448 lines, not 480: it is the NTSC title-safe height the game uses for full-screen 2D. The game uploads it to 0x8184CA80.
    - THQ's text is painted into the picture (rough small capitals over the same green-brown "Necronomicon" painting with occult sigils that the menus use), so there is no font or string to change; the HD screen redraws it (`tools/legalpack.py`).
    - The closest open font to the lettering is **Creepster** (Font Diner, SIL OFL). Its (c) is a small raised ring, unlike the original's capital-height circle, so legalpack.py cuts the ring out and scales it.
    - The text credits "Renaissance Pictures and Bruce Campbell" for the Evil Dead trademarks (Hail to the King's screen names only Renaissance Pictures) and StudioCanal Image S.A. "f/k/a Canal + D.A." for Evil Dead 2, both "(c) 2000, 2002".
12. **The Gallery's pictures: `gfx/dvd/GAL<g>_<nn>.xmf`, 72 of them.**
    - The game builds the name with `GFX\DVD\GAL%i_%2.2i.XMF` (string at 0x157974; the code that formats it is near 0x47C10 in `recomp_0002.c`). The main menu's Gallery (`*/Gallery/Bonus Video/Credits`) unlocks them as you play.
    - Groups 0 to 6 hold ten pictures each: concept art of the characters, Deadites, bosses, weapons and Dearborn's streets, shops and museum, often laid out as sketches pinned over a painting. Group 7 holds two pages of VIS team photos (the "Team Gallery" string).
    - Each file is 1,147,180 bytes: an `XMF1` container with one `pict` texture, pixels from byte 300, 640x448 linear X8R8G8B8. That is exactly the legal screen's layout (11).
    - The launcher's **Extras > Art gallery** shows all 72 from the player's disc (`src/launcher/launcher.c`, `gal_*`).
13. **The disc carries four movie sets and a making-of.** (Corrected 2026-12-05: an earlier version of this note said the disc had only one set; that came from a partial copy of the disc.)
    - `Default.xbe` builds movie paths from `D:\XMV\30FPS4X3%s`, `30FPS16X9`, `25FPS4X3` and `25FPS16X9` (0x157E90 and on): NTSC and PAL, 4:3 and widescreen. The USA/Europe disc has all four folders, each with `THQ`, `VIS`, `attract`, `intro`, `mid` and `outro`. Both 4:3 folders also hold `making.xmv`, a making-of video of about 429 MB. That is 26 .xmv files, about 1.7 GB, 64% of the disc.
    - So the 16:9 movies exist, and the widescreen crash (8) is not a missing-asset problem. The launcher's Movies extra doesn't list `making` yet.
    - The movies are played by the XDK's XMV decoder, which is statically linked in the XBE (the `XMV` section), so the port plays them through the game's own code. The launcher's **Extras > Movies** starts the game with `FOB_PLAY_MOVIE=<name>`: the first logo (`THQ.XMV`) is swapped for the chosen movie, and the game closes when it opens `VIS.XMV` (`src/main.c`, `fob_movie_hook`).
    - The XBE also names `\Device\Harddisk0\Partition1\devkit\xbmovie.dat`, a devkit-only movie cache.
14. **Character models: `ANM/*.XBD`, decoded.** The full byte layout is at the top of `src/launcher/xbd.c`; the main points:
    - **Files:** `ASH`, `BOSS1`, `BOSS2`, `Boss3` and `EldBoss` in `ANM`, plus the crowd bodies `ANM/Male/Male.XBD` (80 meshes), `ANM/Dog/Dog.XBD` (6) and `ANM/BigType/BigType.XBD` (8). All are `XMF1` containers with five chunks: `IXMF` (a matrix per object), `OXMF` (objects and their triangle-strip groups), `RXMF` (materials), `TXMF` (textures) and `FXMF` (raw vertices, u16 indices and pixels). The game's error strings call them "XBD character" files; the animation data after the five chunks starts with `CXBD` and `JXBD` blocks (probably the skeleton and its joints), not decoded yet.
    - **Meshes:** one triangle strip per material, stitched with repeated indices. Vertices are 44 bytes: position, 12 bytes of skinning, normal, UV. Positions are stored in the rest pose (arms out), so the models can be shown without the skeleton. Indices count from the object's first vertex in the buffer, plus the group's first vertex (D3D's base vertex index).
    - **Levels of detail:** most bodies come in threes (for example Dog's 6 meshes are two animals at 3 detail levels). `Boss3.XBD` is two meshes (a huge head and a body) that make one character with 72 bones, the most of any model. Ash has 40 bones; the crowd bodies 33 or 34.
    - **Textures:** Ash and the bosses carry their own: 8-bit palettised and swizzled (NV2A format 0x0B) for Ash, Boss 1 and Boss 2 (up to 512x512), DXT1 (0x0C) for Boss 3. The crowd bodies have none: their materials name a costume slot (1 to 4) instead.
    - **Costumes (`ANM/Costumes.cos`):** 75 body choices (`[file][LOD 0][LOD 1][LOD 2]`, file 1 = Male, 3 = Dog, 4 = BigType) and 76 named costumes, each a body plus four texture numbers that name entries in `ANM/Textures/CrowdTex.xmf` (175 DXT1 textures named `XXX1` to `X177`). File numbers 0 and 2 are never used, so the table was built for five files; a separate female body is the obvious guess for the missing one, since the female townspeople (Cheerleader, Babe, Hooker, Businesswoman) all use Male meshes.
    - **Costume names** are the developers' shorthand. Some are crude or racial (for example `Babe`, `Slob`, `BlackVillager`), so the launcher never shows them: `k_costume_labels` in `xbd.c` maps every costume to a label. Where the game or its guides name a character or enemy type, that name is used: Trisha Pettywood, Professor Eldridge, the Deadite Guardian, Slavelord and Warrior (the costumes `Guardian1`, `Slavemaster`, `Elite`), the sabre-toothed tigers. Everyone else is labelled by role or clothing. Some costumes are rarely or never seen in play (`Necromancer`, `Mayor`, `Publican`, `Cobbler`, `Farmer`), and some are duplicates (`Dog1`/`FriendlyDog`, `DeadCop`/`DeadCopLevel1`: same body, same textures).
    - **Bosses:** `BOSS1` is Nathaniel Payne (the museum, level 3), `BOSS2` is Eldridge's demon form (Civil War Dearborn, level 5) and `Boss3` is Trisha as the Deadite Queen (Evil Dearborn, level 6). The match comes from the bosses' order and the guides' descriptions (Payne fixed in the floor, Eldridge flying, the Queen's huge head), not from any name in the files.
    - **`EldBoss.XBD`** is the same 1,546-triangle Eldridge as Male's object 79, with no textures of its own, presumably kept apart for the boss fight's animations. The costume `EldridgeBoss` instead puts Eldridge's textures on Male's object 0, a body they don't fit (his bow tie lands on the hips), so it looks unused; the launcher lists it as "Eldridge, scrambled textures".
    - **PS2 heritage:** the XBE asks for `ANM\TEXTURES\CROWDTEX.PS2`, `gfx\Boss2D.PS2` and `gfx\BOSSSFX.PS2`, and names its source tree `F:\work\Hades\` (`EDG_DIB_CostumeLoad.c`): "Hades" looks like the engine's or project's codename, and the Xbox build swaps the `.PS2` names for `.xmf` files. Its level list includes a debug `Costume Test` level next to `Boss 1` to `Boss 3`.
    - The launcher's **Extras > Models** shows 78 characters from the player's disc: Ash, the three bosses and every distinct costume, under the labels above, turned by hand (`src/launcher/xbd.c`, and `mod_*` in `launcher.c`).
15. **How the LGPL code couples to the rest** (found while splitting it out, 2026-11-23). The four xemu files call about 40 toolkit functions and read 5 of its variables: the memory map, the interrupt gate, XAudio2 output, WAV capture and the D3D11 PGRAPH back end. The APU's interrupt delivery runs the game's own DirectSound service routine (at 0x00131B29 in FoB) on the guest registers, so it was the one part that touched the exe's thread-locals and needed an accessor (`xbr_guest_reg`).
16. **An intermittent boot crash also happens without the DLL.** Under Wine with only `default.xbe` in `game/`, about one run in four faults in `sub_001537D3` (in the XPP section, the USB/controller driver) reading guest address 0x7FFFFFFF with ebx = 0xFED00000 (the OHCI registers). Same address in the static and DLL builds; a timing race in the USB bring-up, not yet seen on the real PC.
17. **Each level's static world is a pre-recorded pushbuffer** (found 2026-11-23; the code for it is lost, see §4).
    - The game records the level's static geometry once, as about 1.4 MB of NV2A commands, and replays it every frame through `D3DDevice_RunPushBuffer` (0x000E3A80), which JUMPs into the block. The block holds hundreds of fixup hops.
    - The toolkit's pushbuffer walker gave up after 16 hops, so the whole block was skipped and only live draws showed: Ash, light cones, signs, the distant hills. That is the black floor and missing buildings. Following the jump into the block and back gave 1,335 world runs in the test run instead of 0, and a textured street, sidewalks and buildings.
    - The same build also fixed a method whose data straddled two kickoffs (it desynced the walker), a clear that covered only the left half of the 1280x480 back buffer, and added texture-cache eviction for the slowdown in long play.
    - It added `src/gpu/fob_soft.c` (`FOB_SOFT_D3D=1`), a CPU model of the D3D11 back end for testing on Linux, with `FOB_SOFT_DUMP=<prefix>` (dumps a BMP, a per-pixel draw-id map and a per-draw log while `<prefix>.on` exists) and `FOB_SOFT_LAZY=1` (rasterise only dumped frames).
    - A 10-minute cloud run with the world drawn kept memory flat at about 490 MB. The slowdown has not been re-tested on Windows since.

---

## 6. Test switches (`pc-build\debug.ini`, section `[debug]`)

The file currently contains `fob_depth_clip = 0`, `dump_dir`/`dump_every = 600`, `fob_tex_dump`, and `draw_log = 1`. **Clear these before handing a build to anyone else.** The user disliked thousands of BMPs, so keep `dump_every` large.

Useful switches:
- `recomp_apu_trace`, `recomp_apu_adpcm_trace`, `recomp_apu_binstats`
- `recomp_audio_wav` / `recomp_audio_wav_secs`: record exactly what the game sends to Windows.
- `recomp_apu_voice_dump = all` with `recomp_apu_voice_dump_file`: one raw int16 stereo 48 kHz file per voice.
- `recomp_ffp_trace`, `recomp_vsh_dump`
- `fob_*` (§3)

The device shell can't delete files without permission. Overwrite in place, or ask the user before deleting.

---

## 7. Working with the owner

- **Testing:** the owner tests on a Windows PC (fullscreen, about 2560x1600, NVIDIA) and is quick to run tests. Ask for focused runs: say exactly what to do and how long, then read `log.txt` and `dumps\`.
- **Wants:**
  - Killers' Heaven credit everywhere (`killersheaven` on GitHub).
  - The **grey splash style**.
  - No "PC" in credit lines.
  - Free distribution eventually, possibly after contacting the rights holders.
  - One **Evil Dead Collection** launcher for all the games in the end.
- **Hail to the King** is changed only through its own repo, on a branch, with a PR.

---

## 8. The collection plan

- **One launcher**, "The Evil Dead Collection", Killers' Heaven branded, with a game picker: Hail to the King, Fistful of Boomstick, later Regeneration and the PS2 version.
- **Shared pieces:** settings pages, bring-your-own-copy setup with SHA-1 checks, credits, packaging, and the splash (`tools/make_splash.py` exists in both repos; keep them the same).
- **Each game keeps its own engine and settings file.** Keep FoB's launcher code generic so it can become the collection launcher.

---

## 9. Distribution and legal (see `claude/distribution-plan.md`)

- **No game data ever** in a repo or release. Generated code stays out of the repo.
- **Bring your own copy:** the player supplies their own files.
- **Free, non-commercial**, with the "not affiliated" disclaimer. Trademarks only to say which game it works with.
- **Decided (2026-11-23): build on the player's PC**, like Hail to the King. `build.bat`/`build.ps1` do it; see `HOW-THE-RELEASE-WORKS.md`. Releases ship no exe.
- **LGPL: done.** The xemu-derived APU and NV2A register code is built as `xboxrecomp_lgpl.dll` (toolkit option `XBOXRECOMP_LGPL_SHARED`, in our patch). Details in `docs/LICENSING.md`.
- The DSI Recomp project (`killersheaven/ds-ignition-recomp`) is the user's working example of this process; its handoff is in the user's other project.

---

## 10. Next steps

1. **Redo the world fix** (§5.17) on `main`: follow the recorded world pushbuffer, the split-method and half-width-clear fixes, texture-cache eviction, and `fob_soft.c`. Then a long-play slowdown test on Windows.
2. **Add `making.xmv` to the Movies extra** (§5.13).
3. **The attract-demo hang.**
4. **Keyboard glyphs.**
5. **Widescreen.**
6. **Update the Technical Notes doc** with §5.2 to §5.7.
7. ~~Release packaging per §9~~: done as the `build.bat` kit (LGPL DLL, `default.xbe` SHA-1 check, disc extraction).
