#!/usr/bin/env python3
"""HD copyright screen for Fistful of Boomstick.

The game's legal screen is one 640x448 X8R8G8B8 picture (texture "legl" in
gfx/LGL.xmf on the player's disc): THQ's copyright text over a painted
background. This redraws it at 4x: the old text is painted out of the
background, the background is upscaled, and the text is set again, sharp, in
Creepster (SIL Open Font License; the closest open face to the original's
rough small capitals), with one more line in the same style:
"Unofficial recompilation (c) 2026 Killers' Heaven."

The output is named the way the game's texture replacement looks it up
(textures/<content hash>_640x448.png next to the exe), so it is made from the
player's own disc and nothing from the game is shipped.

usage: legalpack.py <LGL.xmf from the disc> <out dir> [Creepster.ttf]
"""
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

W, H, S = 640, 448, 4
OFFSET = 300                                  # the pixels follow a 300-byte header
LINES = [
    "Game and Software © 2003 THQ Inc.  Evil Dead and its related characters are",
    "trademarks of Renaissance Pictures and Bruce Campbell, and licensed exclusively",
    "to THQ Inc.",
    "Evil Dead 2 : Dead by Dawn™ and ©  2000, 2002 StudioCanal Image S.A.,",
    "f/k/a Canal + D.A.  All rights reserved. Evil Dead 2 : Dead by Dawn is a",
    "trademark of StudioCanal Image S.A.  f/k/a Canal D.A.",
    "Developed by VIS.  VIS is a trademark of VIS Entertainment plc.  THQ and the",
    "THQ logo are registered trademarks of THQ Inc. All rights reserved.",
]
CREDIT = ["Unofficial recompilation © 2026 ", "Killers’ Heaven", "."]   # the middle part in red
RED = (200, 24, 20)                           # the red of the Killers' Heaven logo, a touch lighter for the dark page
TEXT_BOX = (55, 95, 600, 350)                 # x0, y0, x1, y1 of the text block
INK = (226, 224, 216)
SMALL = 0.74                                  # small capitals, relative to capitals


def hash_bytes(b):
    """The renderer's texture hash (fob_d3d11.cpp hash_bytes)."""
    M = (1 << 64) - 1
    n = len(b)
    h = (0x9E3779B97F4A7C15 ^ n) & M
    words = np.frombuffer(b[: n - n % 8], dtype="<u8")
    for v in words.tolist():
        h = ((h ^ v) * 0x100000001B3) & M
        h ^= h >> 29
    for c in b[n - n % 8:]:
        h = ((h ^ c) * 0x100000001B3) & M
    return h


def text_mask(rgb):
    lum = rgb.mean(2)
    sat = rgb.max(2) - rgb.min(2)
    m = (lum > 120) & (sat < 80)
    x0, y0, x1, y1 = TEXT_BOX
    box = np.zeros_like(m)
    box[y0:y1, x0:x1] = True
    return m & box


def dilate(m, r):
    out = m.copy()
    for dy in range(-r, r + 1):
        for dx in range(-r, r + 1):
            out |= np.roll(np.roll(m, dy, 0), dx, 1)
    return out


def inpaint(rgb, mask):
    """Fill the masked pixels from their neighbours (grow inwards, then smooth)."""
    img = rgb.astype(np.float32)
    known = ~mask
    img[mask] = 0
    nb = [(-1, 0), (1, 0), (0, -1), (0, 1), (-1, -1), (1, 1), (-1, 1), (1, -1)]
    while not known.all():
        acc = np.zeros_like(img)
        cnt = np.zeros(known.shape, np.float32)
        for dy, dx in nb:
            k = np.roll(np.roll(known, dy, 0), dx, 1)
            acc += np.roll(np.roll(img, dy, 0), dx, 1) * k[..., None]
            cnt += k
        new = (~known) & (cnt > 0)
        img[new] = acc[new] / cnt[new][:, None]
        known |= new
    for _ in range(30):                                   # relax the filled area
        acc = sum(np.roll(np.roll(img, dy, 0), dx, 1) for dy, dx in nb[:4]) / 4
        img[mask] = acc[mask]
    return img


def line_metrics(mask):
    """(top, baseline, right edge) of each text line in the original."""
    rows = mask.sum(1)
    lines, start = [], None
    for y in range(H):
        if rows[y] > 2 and start is None:
            start = y
        elif rows[y] <= 2 and start is not None:
            lines.append((start, y - 1))
            start = None
    out = []
    for s, e in lines:
        r = rows[s:e + 1]
        base = s + max(i for i, v in enumerate(r) if v >= 0.35 * r.max())
        cols = np.where(mask[s:e + 1].any(0))[0]
        out.append((s, base, int(cols.min()), int(cols.max())))
    return out


def main():
    src, outdir = sys.argv[1], sys.argv[2]
    font_path = sys.argv[3] if len(sys.argv) > 3 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "fonts", "Creepster-Regular.ttf")
    data = open(src, "rb").read()
    raw = data[OFFSET:OFFSET + W * H * 4]
    if len(raw) != W * H * 4 or data[0:4] != b"XMF1":
        sys.exit("not the legal screen (gfx/LGL.xmf)")
    px = np.frombuffer(raw, np.uint8).reshape(H, W, 4)
    rgb = px[..., [2, 1, 0]].astype(np.float32)

    mask = text_mask(rgb)
    metrics = line_metrics(mask)
    if len(metrics) != len(LINES):
        sys.exit("found %d text lines, expected %d" % (len(metrics), len(LINES)))
    clean = inpaint(rgb, dilate(mask, 2))
    bg = Image.fromarray(np.clip(clean + 0.5, 0, 255).astype(np.uint8), "RGB").resize((W * S, H * S), Image.LANCZOS)

    # capital height: the tallest letters on the first line, minus the baseline
    cap = np.median([b - t for t, b, _, _ in metrics]) * S
    size = 10
    while True:
        f = ImageFont.truetype(font_path, size)
        bb = f.getbbox("E", anchor="ls")
        if bb[3] - bb[1] >= cap:
            break
        size += 1
    big = ImageFont.truetype(font_path, size)
    small = ImageFont.truetype(font_path, max(8, int(size * SMALL + 0.5)))
    # Creepster's (c) is a small raised ring; the original's is a full capital-height
    # circle on the line. Cut the ring out and scale it to that size instead.
    cap_px = big.getbbox("E", anchor="ls")
    cap_h = cap_px[3] - cap_px[1]
    tmp = Image.new("L", (size * 3, size * 3), 0)
    ImageDraw.Draw(tmp).text((size, size * 2), "©", font=big, fill=255, anchor="ls")
    ring = tmp.crop(tmp.getbbox())
    ring = ring.resize((int(ring.width * cap_h * 1.08 / ring.height + 0.5), int(cap_h * 1.08 + 0.5)), Image.LANCZOS)

    def runs(text):
        for ch in text:
            if ch.islower():
                yield ch.upper(), small
            else:
                yield ch, big

    def advance(c, f):
        return ring.width + size * 0.06 if c == "©" else f.getlength(c)

    def width(text, track):
        n = len(text)
        return sum(advance(c, f) for c, f in runs(text)) + track * (n - 1)

    def draw(img, x, base, text, track):
        d = ImageDraw.Draw(img)
        for c, f in runs(text):
            if c == "©":
                img.paste(255, (int(x + 0.5), int(base - ring.height + size * 0.02 + 0.5)), ring)
            else:
                d.text((x, base), c, font=f, fill=255, anchor="ls")
            x += advance(c, f) + track

    ink = Image.new("L", (W * S, H * S), 0)
    tracks = []
    for text, (top, base, x0, x1) in zip(LINES, metrics):
        want = (x1 + 1 - x0) * S
        track = (want - width(text, 0)) / max(1, len(text) - 1)
        if len(text) < 20:                      # short lines: use the usual spacing
            track = None
        tracks.append(track)
    usual = float(np.median([t for t in tracks if t is not None]))
    for text, (top, base, x0, x1), track in zip(LINES, metrics, tracks):
        draw(ink, x0 * S, (base + 1) * S, text, usual if track is None else track)
    pitch = float(np.median(np.diff([m[1] for m in metrics]))) * S
    cbase = (metrics[-1][1] + 1) * S + pitch * 1.45
    red = Image.new("L", (W * S, H * S), 0)
    x = (W * S - width("".join(CREDIT), usual)) / 2
    for i, part in enumerate(CREDIT):
        draw(red if i == 1 else ink, x, cbase, part, usual)
        x += width(part, usual) + usual

    both = Image.fromarray(np.maximum(np.array(ink), np.array(red)))
    shadow = both.filter(ImageFilter.GaussianBlur(S * 1.2))
    out = np.array(bg, np.float32)
    sh = np.array(shadow, np.float32)[..., None] / 255.0
    out = out * (1 - 0.55 * sh)
    a = np.array(ink, np.float32)[..., None] / 255.0
    out = out * (1 - a) + np.array(INK, np.float32) * a
    a = np.array(red, np.float32)[..., None] / 255.0
    out = out * (1 - a) + np.array(RED, np.float32) * a
    img = np.concatenate([np.clip(out + 0.5, 0, 255).astype(np.uint8), np.full((H * S, W * S, 1), 255, np.uint8)], 2)

    name = "%016X_%dx%d.png" % (hash_bytes(raw), W, H)
    os.makedirs(outdir, exist_ok=True)
    Image.fromarray(img, "RGBA").save(os.path.join(outdir, name))
    print("wrote %s (font %d px at %dx)" % (os.path.join(outdir, name), size, S))


if __name__ == "__main__":
    main()
