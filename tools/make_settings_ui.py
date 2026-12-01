#!/usr/bin/env python3
"""Draws gfx/settings_ui.png, the picture the Settings layout cuts its rounded corners and category glyphs from
(src/ui/settingsnav.cpp, whose SETUI_* constants name the places below).

  2, 2   a filled 16 px circle      the corners of every box, and the switch's knob
 22, 2   a 16 px ring, 1 px wide    the corners of a box's rim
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


def line(d, pts, width=1.7):
    pts = [(s(x), s(y)) for x, y in pts]
    d.line(pts, fill=255, width=s(width), joint="curve")
    r = s(width) / 2
    for x, y in pts:  # round ends
        d.ellipse((x - r, y - r, x + r, y + r), fill=255)


def rrect(d, box, radius, width=1.7):
    x0, y0, x1, y1 = box
    d.rounded_rectangle((s(x0), s(y0), s(x1), s(y1)), radius=s(radius), outline=255, width=s(width))


def circle(d, cx, cy, r, width=1.7, fill=False):
    box = (s(cx - r), s(cy - r), s(cx + r), s(cy + r))
    if fill:
        d.ellipse(box, fill=255)
    else:
        d.ellipse(box, outline=255, width=s(width))


def arc(d, cx, cy, r, start, end, width=1.7):
    d.arc((s(cx - r), s(cy - r), s(cx + r), s(cy + r)), start, end, fill=255, width=s(width))


def glyph_library(d):
    line(d, [(6, 6), (6, 18)])
    line(d, [(10, 6), (10, 18)])
    line(d, [(13.5, 7.5), (17.5, 18)])


def glyph_devices(d):
    rrect(d, (4.5, 7, 19.5, 17), 2.5)
    line(d, [(8, 12), (12.5, 12)])
    circle(d, 16, 12, 1.1, fill=True)


def glyph_network(d):
    circle(d, 12, 12, 7.2)
    d.ellipse((s(8.8), s(4.8), s(15.2), s(19.2)), outline=255, width=s(1.5))
    line(d, [(5, 12), (19, 12)], 1.5)


def glyph_display(d):
    rrect(d, (4, 5.5, 20, 15.5), 2)
    line(d, [(12, 15.5), (12, 18.5)])
    line(d, [(8.5, 18.5), (15.5, 18.5)])


def glyph_theme(d):  # a framed picture
    rrect(d, (4.5, 5.5, 19.5, 18.5), 2.5)
    circle(d, 9, 10, 1.3, fill=True)
    line(d, [(6.5, 16.5), (10.5, 13), (13, 15), (15.5, 12), (17.5, 14.5)], 1.5)


def glyph_text(text):
    def draw(d):
        font = ImageFont.truetype(FONT, s(10.5))
        box = d.textbbox((0, 0), text, font=font, stroke_width=s(0.25))
        d.text((s(12) - (box[0] + box[2]) / 2, s(12) - (box[1] + box[3]) / 2), text, font=font, fill=255,
               stroke_width=s(0.25), stroke_fill=255)
    return draw


def glyph_controller(d):
    rrect(d, (3.5, 7.5, 20.5, 16.5), 4.5)
    line(d, [(7, 12), (10, 12)], 1.5)
    line(d, [(8.5, 10.5), (8.5, 13.5)], 1.5)
    circle(d, 14.6, 13.1, 1.0, fill=True)
    circle(d, 17, 10.9, 1.0, fill=True)


def glyph_sound(d):
    pts = [(4.5, 10), (7.5, 10), (11.5, 6.5), (11.5, 17.5), (7.5, 14), (4.5, 14)]
    d.polygon([(s(x), s(y)) for x, y in pts], fill=255)
    line(d, pts + [pts[0]], 1.2)
    arc(d, 11.5, 12, 4, -50, 50, 1.6)
    arc(d, 11.5, 12, 7.5, -45, 45, 1.6)


def glyph_system(d):  # a gear
    for i in range(8):
        a = math.radians(i * 45)
        line(d, [(12 + 5 * math.cos(a), 12 + 5 * math.sin(a)), (12 + 7.4 * math.cos(a), 12 + 7.4 * math.sin(a))], 2.6)
    circle(d, 12, 12, 5.6, 2.2)
    circle(d, 12, 12, 1.2, fill=True)


GLYPHS = [glyph_library, glyph_devices, glyph_network, glyph_display, glyph_theme, glyph_text("PS2"),
          glyph_text("PS1"), glyph_controller, glyph_sound, glyph_system]


def main():
    alpha = Image.new("L", (W, H), 0)

    img, d = canvas(16)
    d.ellipse((0, 0, 16 * SS - 1, 16 * SS - 1), fill=255)
    alpha.paste(done(img, 16), (2, 2))

    img, d = canvas(16)
    d.ellipse((0, 0, 16 * SS - 1, 16 * SS - 1), outline=255, width=SS)
    alpha.paste(done(img, 16), (22, 2))

    for i, draw in enumerate(GLYPHS):
        img, d = canvas(24)
        draw(d)
        alpha.paste(done(img, 24), (2 + 25 * i, 24))

    out = Image.frombytes("P", (W, H), alpha.tobytes())
    # 128, not 255: a texture's colour is multiplied by the drawing colour with 128 as one, so a box's
    # round corners come out the same colour as its plain middle.
    out.putpalette([128, 128, 128] * 256)
    out.save(OUT, transparency=bytes(range(256)), optimize=True)
    print("wrote", os.path.relpath(OUT, ROOT), os.path.getsize(OUT), "bytes")


if __name__ == "__main__":
    main()
