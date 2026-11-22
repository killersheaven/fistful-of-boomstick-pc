#!/usr/bin/env python3
"""Killers' Heaven splash screen, shared by the Evil Dead Collection ports.

    make_splash.py <logo.png> <out.rgba> "<game title>" [year]

Writes <u32 width><u32 height> then RGBA rows (1280x720): white, the
Killers' Heaven logo, the game's title and the credit lines. Fonts: DejaVu
(free licence), so nothing from a game is used."""
import struct, sys
from PIL import Image, ImageDraw, ImageFont

W, H = 1280, 720
logo_path, out_path, title = sys.argv[1], sys.argv[2], sys.argv[3]
year = sys.argv[4] if len(sys.argv) > 4 else "2026"
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
FONT_B = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"

img = Image.new("RGBA", (W, H), (255, 255, 255, 255))   # the logo is drawn for white
logo = Image.open(logo_path).convert("RGBA")
bbox = logo.getbbox()
if bbox:
    logo = logo.crop(bbox)
lw = 820
logo = logo.resize((lw, round(logo.height * lw / logo.width)), Image.LANCZOS)
ly = 170
img.alpha_composite(logo, ((W - lw) // 2, ly))

d = ImageDraw.Draw(img)
def centred(text, y, size, fill, bold=False):
    f = ImageFont.truetype(FONT_B if bold else FONT, size)
    w = d.textlength(text, font=f)
    d.text(((W - w) / 2, y), text, font=f, fill=fill)

y = ly + logo.height + 46
centred(title, y, 34, (20, 20, 20, 255), bold=True)
centred("Unofficial PC recompilation", y + 52, 24, (70, 70, 70, 255))
centred(f"© {year} Killers' Heaven", y + 88, 24, (70, 70, 70, 255))
centred("A free fan project, not affiliated with or endorsed by the rights holders.",
        H - 74, 17, (130, 130, 130, 255))
centred("Requires your own copy of the game.", H - 48, 17, (130, 130, 130, 255))

with open(out_path, "wb") as f:
    f.write(struct.pack("<II", W, H))
    f.write(img.tobytes())
img.convert("RGB").save(out_path.rsplit(".", 1)[0] + "_preview.png")
