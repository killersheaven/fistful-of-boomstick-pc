Evil Dead: A Fistful of Boomstick - native port (Killers' Heaven)
=================================================================
Unofficial recompilation (c) 2026 Killers' Heaven. A free fan project, not
affiliated with or endorsed by the game's publisher or the rights holders.

This folder was built on your PC from your own disc by build.bat.
Please don't share it: game\ is your disc's files, and fistful_of_boomstick.exe
is the game's own program, translated.

Start
-----
Launcher.exe            Settings (display, keyboard, controller, game), Extras
                        (art gallery, movies, models) and Play.
fistful_of_boomstick.exe  Straight into the game with the saved settings.

In the game: Alt+Enter or F11 toggles fullscreen, Alt+F4 quits.

What's here
-----------
fistful_of_boomstick.exe  the game
xboxrecomp_lgpl.dll       the Xbox sound chip (APU) and graphics register code
                          from xemu, under the LGPL (see licenses\LICENSING.md).
                          The game needs it next to the exe.
Launcher.exe              the Killers' Heaven launcher
game\                     your disc's files; the game reads them while it runs
textures\                 the HD copyright screen, redrawn from your disc
licenses\                 licences of the parts this port is built from
settings.ini              written by the launcher
debug.ini                 optional troubleshooting switches (wins over settings.ini)
log.txt                   written when you press Play: attach it to bug reports

Linux
-----
build.sh makes fistful_of_boomstick and xboxrecomp_lgpl.so instead of the
.exe and .dll, with no launcher: run ./fistful_of_boomstick from this folder
and put settings in settings.ini. It draws with the CPU, so it is slow.

Rebuilding
----------
Run build.bat (or build.sh) in the project folder again after updating the project. It
reuses the downloaded tools and the copied disc files, and keeps settings.ini.
