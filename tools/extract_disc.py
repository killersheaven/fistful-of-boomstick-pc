#!/usr/bin/env python3
"""Copy the game's files out of the player's own Fistful of Boomstick disc.

    extract_disc.py <toolkit dir> <disc> <out dir>

<disc> is either an Xbox disc image (.iso / .xiso, a bare game partition or a
full Redump dump) or a folder that already holds the disc's files. The files
go to <out dir> (pc-build/game), which the game reads while it runs, and
default.xbe is checked against the known retail release.

The disc image reader is the toolkit's (tools/xiso); this script only adds the
checks and the progress output. Files already in <out dir> with the right size
are kept, so a second run is quick.
"""
import hashlib
import os
import shutil
import sys

# SHA-1 of default.xbe on the retail disc: Evil Dead: A Fistful of Boomstick,
# Xbox, USA/Europe (one release covers both), from a Redump-verified image.
# The port's hand-written hooks (src/recomp_manual.c, config/seed_functions.json)
# point at addresses inside this exact program.
KNOWN_XBE = {
    "cb8c9aaa60353e5ba05f5331ff5fef6d7291f9d7": "USA/Europe retail",
}


def sha1_of(path):
    h = hashlib.sha1()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def safe_component(name):
    """A name from the disc that is a single, harmless path component."""
    return name not in ("", ".", "..") and not any(c in name for c in "/\\:")


def from_image(toolkit, image, out):
    sys.path.insert(0, toolkit)
    from tools.xiso.xdvdfs import Xiso, XisoError
    try:
        iso = Xiso(image)
    except XisoError as e:
        sys.exit("extract_disc: %s" % e)
    with iso:
        entries = [(d, e) for d, e in iso.walk()]
        total = sum(e.size for _, e in entries) or 1
        done = 0
        last = -1
        for d, e in entries:
            parts = (d.split("/") if d else []) + [e.name]
            if not all(safe_component(p) for p in parts):
                print("  skipping unsafe name on the disc: %r" % "/".join(parts))
                continue
            dest = os.path.join(out, *parts)
            if not (os.path.isfile(dest) and os.path.getsize(dest) == e.size):
                iso.extract(e, dest)
            done += e.size
            pct = done * 100 // total
            if pct // 10 != last // 10:
                print("  %3d%%  (%d of %d MB)" % (pct, done >> 20, total >> 20), flush=True)
                last = pct
        print("  %d files copied from the disc image" % len(entries))


def from_folder(folder, out):
    if os.path.abspath(folder) == os.path.abspath(out):
        return
    n = 0
    for root, _, files in os.walk(folder):
        rel = os.path.relpath(root, folder)
        for name in files:
            src = os.path.join(root, name)
            dest = os.path.normpath(os.path.join(out, rel, name))
            if os.path.isfile(dest) and os.path.getsize(dest) == os.path.getsize(src):
                continue
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            shutil.copy2(src, dest)
            n += 1
    print("  %d files copied from %s" % (n, folder))


def find_xbe(out):
    for name in os.listdir(out):
        if name.lower() == "default.xbe":
            return os.path.join(out, name)
    return None


def main(argv):
    if len(argv) != 4:
        sys.exit(__doc__)
    toolkit, disc, out = argv[1:]
    os.makedirs(out, exist_ok=True)
    if os.path.isdir(disc):
        from_folder(disc, out)
    else:
        from_image(toolkit, disc, out)

    xbe = find_xbe(out)
    if not xbe:
        sys.exit("extract_disc: no default.xbe on this disc -- is it Fistful of Boomstick?")
    # The retail disc calls it "Default.xbe". The game's own file access ignores
    # case, but the host program opens game/default.xbe, which on Linux has to
    # match exactly. A rename by way of a temporary name works on both kinds of
    # file system.
    want = os.path.join(out, "default.xbe")
    if os.path.basename(xbe) != "default.xbe":
        tmp = os.path.join(out, "default.xbe.renaming")
        os.replace(xbe, tmp)
        os.replace(tmp, want)
        xbe = want
    digest = sha1_of(xbe)
    if digest in KNOWN_XBE:
        print("  default.xbe: %s (SHA-1 %s)" % (KNOWN_XBE[digest], digest))
    else:
        print("  WARNING: default.xbe is not the release this port was made for")
        print("           (SHA-1 %s). The build will go on, but the game may not run." % digest)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
