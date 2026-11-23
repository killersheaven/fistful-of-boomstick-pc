#!/usr/bin/env python3
"""Translate the game's program (default.xbe) to C with the xboxrecomp toolkit.

    lift.py <toolkit dir> <default.xbe> <gen dir> [--skip-analysis]

This is the lift half of the build: regen.sh (Linux, for development) and
build.ps1 (the player's one-click Windows build) both call it, so the two
can't drift apart. The steps are the toolkit's own tools, in order:

  1. xbe_parser   reads the XBE's headers and sections
  2. disasm       finds the functions, starting from config/seed_functions.json
                  (entry points found at run time that static analysis misses)
  3. func_id      identifies the statically linked XDK library functions
  4. abi_analysis works out each function's calling convention
  5. recomp       writes every function out as C, 250 functions per file,
                  leaving out the ones src/recomp_manual.c implements by hand

--skip-analysis re-runs step 5 only (steps 2-4 keep their results inside the
toolkit's folder). The output never leaves the player's machine: it is the
game's own code, translated.
"""
import glob
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def run(toolkit, *args, quiet=True):
    cmd = [sys.executable, "-m"] + list(args)
    print("  " + " ".join(os.path.basename(a) if os.path.isabs(a) else a for a in args[:2]), flush=True)
    r = subprocess.run(cmd, cwd=toolkit,
                       stdout=subprocess.PIPE if quiet else None,
                       stderr=subprocess.STDOUT if quiet else None,
                       text=True)
    if r.returncode != 0:
        if quiet and r.stdout:
            sys.stdout.write(r.stdout[-4000:])
        sys.exit("lift: %s failed (exit %d)" % (args[0], r.returncode))
    return r.stdout or ""


def main(argv):
    args = [a for a in argv[1:] if not a.startswith("--")]
    skip = "--skip-analysis" in argv
    if len(args) != 3:
        sys.exit(__doc__)
    toolkit, xbe, gen = (os.path.abspath(a) for a in args)
    if not os.path.isdir(os.path.join(toolkit, "tools")):
        sys.exit("lift: xboxrecomp not found at %s" % toolkit)
    if not os.path.isfile(xbe):
        sys.exit("lift: no XBE at %s" % xbe)

    run(toolkit, "tools.xbe_parser", xbe, "--json",
        os.path.join(os.path.dirname(xbe), "default_analysis.json"))
    if not skip:
        run(toolkit, "tools.disasm", xbe, "--seed-functions",
            os.path.join(HERE, "config", "seed_functions.json"))
        run(toolkit, "tools.func_id", xbe)
        run(toolkit, "tools.abi_analysis", xbe)

    os.makedirs(gen, exist_ok=True)
    for old in glob.glob(os.path.join(gen, "recomp_0*.c")):
        os.remove(old)          # the split can change; stale chunks would link twice
    out = run(toolkit, "tools.recomp", xbe, "--all", "--split", "250", "--gen-dir", gen,
              "--exclude-manual", os.path.join(HERE, "src", "recomp_manual.c"))
    print("\n".join("  " + l for l in out.strip().splitlines()[-3:]))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
