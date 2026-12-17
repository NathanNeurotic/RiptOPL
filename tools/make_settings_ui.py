#!/usr/bin/env python3
"""Draws gfx/settings_ui.png, the picture the Settings layout cuts its rounded corners and category glyphs from
(src/ui/settingsnav.cpp, whose SETUI_* constants name the places below).

  2, 2   a filled 18 px rounded square (radius 8, 2 px center band)   fill 9-slice of every box
 24, 2   an 18 px rounded ring, 1.25 px wide (radius 8, 2 px band)  rim 9-slice of every box
  2, 24  ten 24 px glyphs, 25 px apart, white, in the order of the categories:
         Library, Devices, Network, Display, Theme & Artwork, PS2 Games, PS1 Games, Controller, Sound, System

Everything is white with the shape in the alpha channel; the code tints it. Saved as an 8-bit palette picture
(index = alpha), a quarter of the memory of a true-colour one. Needs Pillow. Run from the repository root:

    python3 tools/make_settings_ui.py
"""
import math
import os

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONT = os.path.join(ROOT, "third_party", "fonts", "ripps2_roboto.ttf")
OUT = os.path.join(ROOT, "gfx", "settings_ui.png")
SS = 8  # every shape is drawn this many times larger, then scaled down for smooth edges
W, H = 256, 64


def canvas(size):
    img = Image.new("L", (size * SS, size * SS), 0)
    return img, ImageDraw.Draw(img)


def done(img, size):
    return img.resize((size, size), Image.LANCZOS)


def s(v):
    return int(round(v * SS))


def line(d, pts, width=2.0, fill=255):
    pts = [(s(x), s(y)) for x, y in pts]
    d.line(pts, fill=fill, width=s(width), joint="curve")
    r = s(width) / 2
    for x, y in pts:  # round ends
        d.ellipse((x - r, y - r, x + r, y + r), fill=fill)


def block(d, box, radius, fill=255):
    x0, y0, x1, y1 = box
    d.rounded_rectangle((s(x0), s(y0), s(x1), s(y1)), radius=s(radius), fill=fill)


def disc(d, cx, cy, r, fill=255):
    d.ellipse((s(cx - r), s(cy - r), s(cx + r), s(cy + r)), fill=fill)


def shape(d, pts, fill=255):
    d.polygon([(s(x), s(y)) for x, y in pts], fill=fill)


def arc(d, cx, cy, r, start, end, width=2.0):
    d.arc((s(cx - r), s(cy - r), s(cx + r), s(cy + r)), start, end, fill=255, width=s(width))
    for a in (start, end):  # round ends
        x, y = cx + (r - width / 2) * math.cos(math.radians(a)), cy + (r - width / 2) * math.sin(math.radians(a))
        disc(d, x, y, width / 2)


# The glyphs are solid shapes with their detail cut out (fill=0): thin outlines turn to mush at 22 pixels on a
# television, a filled shape with a gap in it does not.

def glyph_library(d):  # three books, the last one leaning
    block(d, (4.5, 5, 8.3, 19), 1.0)
    block(d, (9.7, 5, 13.5, 19), 1.0)
    shape(d, [(14.6, 7.2), (17.9, 6.1), (21.2, 17.9), (17.9, 19.0)])
    line(d, [(5.6, 8), (7.2, 8)], 0.9, 0)
    line(d, [(10.8, 8), (12.4, 8)], 0.9, 0)


def glyph_devices(d):  # a drive
    block(d, (3.5, 6.5, 20.5, 17.5), 2.6)
    line(d, [(6.8, 12), (12.2, 12)], 1.7, 0)
    disc(d, 16.6, 12, 1.5, 0)


def glyph_network(d):  # a globe
    disc(d, 12, 12, 8.6)
    d.ellipse((s(8.3), s(3.4), s(15.7), s(20.6)), outline=0, width=s(1.3))
    line(d, [(3.4, 12), (20.6, 12)], 1.3, 0)
    d.ellipse((s(3.4), s(3.4), s(20.6), s(20.6)), outline=255, width=s(1.6))


def glyph_display(d):  # a television
    block(d, (3, 4.5, 21, 16), 2.2)
    block(d, (5, 6.5, 19, 14), 0.8, 0)
    block(d, (10.6, 16, 13.4, 18.4), 0)
    block(d, (7.5, 18, 16.5, 20), 1.0)


def glyph_theme(d):  # a framed picture
    block(d, (3.5, 5, 20.5, 19), 2.6)
    disc(d, 8.6, 9.6, 1.7, 0)
    shape(d, [(5.5, 17), (10.2, 12.2), (12.6, 14.6), (15.8, 10.8), (18.5, 14), (18.5, 17)], 0)


def glyph_text(text):
    def draw(d):
        font = ImageFont.truetype(FONT, s(11))
        box = d.textbbox((0, 0), text, font=font, stroke_width=s(0.4))
        d.text((s(12) - (box[0] + box[2]) / 2, s(12) - (box[1] + box[3]) / 2), text, font=font, fill=255,
               stroke_width=s(0.4), stroke_fill=255)
    return draw


def glyph_controller(d):  # a pad with its two grips
    block(d, (2.6, 7, 21.4, 15.6), 4.3)
    disc(d, 6.2, 15.2, 3.5)
    disc(d, 17.8, 15.2, 3.5)
    line(d, [(5.6, 11.2), (9.2, 11.2)], 1.5, 0)
    line(d, [(7.4, 9.4), (7.4, 13)], 1.5, 0)
    disc(d, 15.2, 12.3, 1.2, 0)
    disc(d, 18.0, 10.0, 1.2, 0)


def glyph_sound(d):  # a speaker and two waves
    shape(d, [(3.5, 9.5), (7.2, 9.5), (12, 5.2), (12, 18.8), (7.2, 14.5), (3.5, 14.5)])
    line(d, [(3.9, 9.9), (7.3, 9.9), (11.6, 6), (11.6, 18), (7.3, 14.1), (3.9, 14.1), (3.9, 9.9)], 0.8)
    arc(d, 12.2, 12, 4.6, -48, 48, 1.9)
    arc(d, 12.2, 12, 8.6, -44, 44, 1.9)


def glyph_system(d):  # a gear
    for i in range(8):
        a = math.radians(i * 45 + 22.5)
        c, n = math.cos(a), math.sin(a)
        shape(d, [(12 + 4 * c - 2.1 * n, 12 + 4 * n + 2.1 * c), (12 + 9.2 * c - 1.5 * n, 12 + 9.2 * n + 1.5 * c),
                  (12 + 9.2 * c + 1.5 * n, 12 + 9.2 * n - 1.5 * c), (12 + 4 * c + 2.1 * n, 12 + 4 * n - 2.1 * c)])
    disc(d, 12, 12, 6.9)
    disc(d, 12, 12, 2.9, 0)


GLYPHS = [glyph_library, glyph_devices, glyph_network, glyph_display, glyph_theme, glyph_text("PS2"),
          glyph_text("PS1"), glyph_controller, glyph_sound, glyph_system]


def main():
    alpha = Image.new("L", (W, H), 0)

    img, d = canvas(18)
    d.rounded_rectangle((0, 0, 18 * SS - 1, 18 * SS - 1), radius=8 * SS, fill=255)
    alpha.paste(img.resize((18, 18), Image.BOX), (2, 2))

    img, d = canvas(18)
    d.rounded_rectangle((0, 0, 18 * SS - 1, 18 * SS - 1), radius=8 * SS, outline=255, width=s(1.25))
    alpha.paste(img.resize((18, 18), Image.BOX), (24, 2))

    for i, draw in enumerate(GLYPHS):
        img, d = canvas(24)
        draw(d)
        alpha.paste(done(img, 24), (2 + 25 * i, 24))

    out = Image.frombytes("P", (W, H), alpha.tobytes())
    # 128, not 255: a texture's colour is multiplied by the drawing colour with 128 as one, so a box's
    # round corners come out the same colour as its plain middle.
    out.putpalette([128, 128, 128] * 256)
    # Omit 255 from tRNS so texPrepareClut assigns full PS2 GS opacity 0x80 instead of 255 >> 1 = 0x7F.
    out.save(OUT, transparency=bytes(range(255)), optimize=True)
    print("wrote", os.path.relpath(OUT, ROOT), os.path.getsize(OUT), "bytes")


if __name__ == "__main__":
    main()
