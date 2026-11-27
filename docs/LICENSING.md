# Licensing and what the release contains

This is not legal advice. It records how the port is put together so the licences of its parts are
respected, and why the release is a kit that builds the game on the player's PC.

## The release ships no game code and no game data

The download is this repository: the build scripts, our own source, the toolkit patch and tools.
It contains **nothing from the disc and nothing translated from it**.

| Made on the player's PC by `build.bat` | From |
| --- | --- |
| `pc-build/game/` | copied off the player's own disc image (`tools/extract_disc.py`) |
| `src/recomp/gen/` | the disc's `default.xbe`, translated to C (`tools/lift.py`) |
| `pc-build/fistful_of_boomstick.exe` | the generated C plus the runtime, compiled there |
| `pc-build/textures/` | redrawn from the disc's own `gfx/LGL.xmf` (`tools/legalpack.py`) |

The generated C is the game's program in another form, so it is never committed (`.gitignore`) and
never uploaded. `build.ps1` downloads only compilers, tools and libraries, from their official pages.

## The parts and their licences

| Part | Licence | Where it ends up |
| --- | --- | --- |
| This port's own code (`src/`, `kh-launcher/`, `tools/`, scripts) | Killers' Heaven's | the exe and `Launcher.exe` |
| xboxrecomp toolkit (sp00nznet), most of it | MIT | linked into the exe |
| xboxrecomp's APU and NV2A register code, from xemu | **LGPL-2.1-or-later** | **`xboxrecomp_lgpl.dll` only** |
| Creepster font (Font Diner) | SIL OFL 1.1 | used by `legalpack.py`, not shipped in a binary |
| Courier Prime (launcher font) | SIL OFL 1.1 | embedded in `Launcher.exe` |
| SDL2 | zlib | linked into `Launcher.exe` |
| stb_image, stb_truetype | public domain / MIT | compiled in |

## The LGPL split (handoff §9)

xemu's MCPX APU core, voice processor and DSP (`src/apu/apu_core.c`, `apu_vp.c`, `apu_dsp.c`) and
its NV2A register core (`src/nv2a/nv2a_core.c`) are LGPL. The LGPL lets other code link to them, on
condition that a user can swap in a modified build of the LGPL part. Linked statically into the exe,
that would mean shipping the game's object files for relinking, which we can't do.

So they are built as their own library, `xboxrecomp_lgpl.dll` (`libxboxrecomp_lgpl.so` elsewhere):

- The toolkit option `XBOXRECOMP_LGPL_SHARED` takes the four files out of the static `xbox_apu` and
  `xbox_nv2a` archives and builds them into `xboxrecomp_lgpl` (`xboxrecomp/src/lgpl/`, added by our
  patch). This CMakeLists turns it on; `-DFOB_LGPL_SHARED=OFF` links them in again, for testing only.
- The library and the game call each other both ways. The library's exports are automatic. What it
  calls back into (about 40 functions and 5 variables: the memory map, interrupts, the audio output,
  the graphics back end) is listed in `xboxrecomp/src/lgpl/host_exports.def.in`. The exe exports that
  list, and the library links against an import library made from it before the exe exists. A
  missing entry fails the library's link by name, so the list can't silently go stale.
- The guest CPU registers are thread-locals in the exe, which Windows can't import into a DLL. The APU
  reaches them through `xbr_guest_reg()` (`xboxrecomp/src/kernel/guest_reg_access.c`, MIT) instead;
  the change to `apu_core.c` is a block of `#define`s behind `XBOXRECOMP_LGPL_SHARED`.
- Anyone can rebuild the DLL from the toolkit source and drop it in `pc-build`; the exe doesn't
  change. The source is the toolkit at the commit `build.ps1` names, plus `patches/xboxrecomp-fob.patch`.

On Linux the library is `xboxrecomp_lgpl.so`. It doesn't link its own copy of the toolkit's
`platform` layer (the Win32 stand-ins for threads, events and critical sections keep their own
handle tables, and two copies would disagree). Those functions resolve against the program, which
exports them, and the program finds the library beside itself (`RUNPATH $ORIGIN`).

Tested: the DLL build boots to the same point as the static build under Wine, with the APU's
interrupt reaching the game's DirectSound service routine through the DLL (`[APU] interrupt
delivered to 0x00131B29 -> claimed`); the Linux `.so` build does the same, and `build.sh` ran
end to end from a disc image. The Release exe is the same size as before (about 14 MB);
the DLL is about 135 KB.

Since the kit builds on the player's PC, nothing is distributed in binary form today, and the source
is all there. The split matters for any build that is ever handed out ready-made, for example on a
console.
