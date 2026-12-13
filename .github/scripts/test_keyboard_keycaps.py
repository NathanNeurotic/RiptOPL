#!/usr/bin/env python3
"""On-screen keyboard keys are drawn as readable keycaps (src/ui/diaeditors.cpp).

zackcage6 (2026-11-09): the rename / IGR-path keyboard's letters and specials could not be seen and
'.' looked like an empty space. The key grid drew bare glyphs in uiTextColor (default 0x5868B4, a dim
blue under the darkened background) with a selection box only as wide as the glyph.

This checks the source, not a console: every key of the grid goes through diaDrawKeyCap, the key
glyphs and typed text use one pass except for adjacent lines on unfiltered interlaced displays,
and the cap geometry the source declares keeps caps inside the
grid (no overlap between neighbours or rows, the last column clear of the command icons at x=436).
"""
import re
import subprocess
import tempfile
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "src/ui/diaeditors.cpp"


def fail(msg):
    print("FAIL:", msg)
    sys.exit(1)


def const(text, name):
    # The whole value must be one integer literal: take the rest of the declaration line, drop comments (block
    # comments anywhere in it, then a line comment) and a closing ";", and require nothing but digits to be left.
    # A partial read of an expression such as "10 / 2" or "10 /* c */ / 2" would give 10 and let an overlap through.
    n = re.escape(name)
    m = re.search(r"^[ \t]*(?:constexpr int {0}[ \t]*=|#define {0}(?=[ \t]))(.*)$".format(n), text, re.M)
    if not m:
        fail(f"{name} not declared")
    value = re.sub(r"/\*.*?\*/", " ", m.group(1)).split("//", 1)[0].strip()
    if value.endswith(";"):
        value = value[:-1].strip()
    if not re.fullmatch(r"\d+", value):
        fail(f"{name} not declared as a plain integer (value {value!r})")
    return int(value)



def check_caret_edits(text):
    # Compile the actual shared editing helpers, not a reimplementation.
    names = ("diaKeybNextChar", "diaKeybPrevChar", "diaInsertChar",
             "diaBackspace", "diaMaskLength")
    functions = []
    for name in names:
        match = re.search(r"static (?:int|bool) " + name + r"\(.*?\n}\n", text, re.S)
        if not match:
            fail(name + " missing")
        functions.append(match.group(0))
    program = "#include <cstring>\n#include <cassert>\n" + "\n".join(functions) + r"""
int main() {
    char title[16] = "Spyro 4";
    int len = strlen(title), caret = 5;
    assert(diaInsertChar(title, sizeof(title), len, caret, ':'));
    assert(!strcmp(title, "Spyro: 4") && caret == 6);
    assert(diaBackspace(title, len, caret));
    assert(!strcmp(title, "Spyro 4") && caret == 5);
    caret = 0;
    assert(!diaBackspace(title, len, caret));
    char full[4] = "123";
    len = 3; caret = 1;
    assert(!diaInsertChar(full, sizeof(full), len, caret, '9'));
    assert(!strcmp(full, "123") && caret == 1 && len == 3);
    char utf8[16] = "A\xc3\xa9\xe6\x97\xa5Z";
    len = strlen(utf8); caret = len;
    assert(diaMaskLength(utf8, len) == 4);
    assert(diaKeybPrevChar(utf8, caret) == 6);
    caret = diaKeybPrevChar(utf8, 6);
    assert(caret == 3 && diaKeybNextChar(utf8, caret, len) == 6);
    assert(diaBackspace(utf8, len, caret));
    assert(!strcmp(utf8, "A\xe6\x97\xa5Z") && caret == 1);
    assert(diaInsertChar(utf8, sizeof(utf8), len, caret, '!'));
    assert(!strcmp(utf8, "A!\xe6\x97\xa5Z"));
    char empty[2] = "";
    len = caret = 0;
    assert(!diaBackspace(empty, len, caret));
    assert(diaInsertChar(empty, sizeof(empty), len, caret, '1'));
    assert(!strcmp(empty, "1") && caret == 1 && len == 1);
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        src, exe = Path(tmp) / "caret.cpp", Path(tmp) / "caret"
        src.write_text(program, encoding="utf-8")
        subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)

    for editor in ("diaShowKeyb", "diaShowNumPad"):
        body = re.search(r"int " + editor + r"\(.*?\n}\n", text, re.S).group(0)
        for token in ("getKey(KEY_L1)", "getKey(KEY_R1)", "diaInsertChar(",
                      "diaBackspace(", "_STR_KEYB_MOVE_CURSOR"):
            if token not in body:
                fail(editor + " missing " + token)


def check_text_passes(text):
    renderer = (ROOT / "src/gfx/renderman.cpp").read_text(encoding="utf-8")
    gate = re.search(r"bool Renderer::unfilteredFields\(\) const\n(\{.*?\n})", renderer, re.S).group(1)
    draw = re.search(r"static void diaDrawEntryText\(.*?\n}\n", text, re.S).group(0)
    program = r"""
#include <cassert>
#include <cstdlib>
using u64 = unsigned long long;
struct Theme { int fonts[1]; } theme, *gTheme = &theme;
enum { GS_INTERLACED = 1, GS_FIELD = 0, NUM_RM_VMODES = 4 };
struct Mode { int interlace, field, lineBlend; };
Mode rm_mode_table[] = {{0,1,0}, {1,1,0}, {1,0,1}, {1,0,0}};
int vmode_, rows, count, first;
int rmScaleY(int y) { return y * rows / 480; }
void fntRenderString(int, int x, int y, short, int, int, const char *, u64) {
    assert(x == 50);
    if (count++) assert(abs(rmScaleY(y) - first) == 1);
    else first = rmScaleY(y);
}
bool rmUnfilteredFields()
""" + gate + draw + r"""
int main() {
    for (vmode_ = -1; vmode_ <= NUM_RM_VMODES; ++vmode_)
        for (rows = 240; rows <= 1080; ++rows)
            for (int y = 1; y < 480; ++y) {
                count = 0;
                diaDrawEntryText(50, y, 0, 340, 20, "A", 0);
                assert(first == rmScaleY(y));
                if (vmode_ != 3) assert(count == 1);
                else if (rows <= 576) assert(count == 2);
            }
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        src, exe = Path(tmp) / "passes.cpp", Path(tmp) / "passes"
        src.write_text(program, encoding="utf-8")
        subprocess.run(["c++", "-std=c++17", "-Wall", "-Werror", str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


def main():
    text = SRC.read_text(encoding="utf-8")
    check_caret_edits(text)
    check_text_passes(text)

    helper = re.search(r"static void diaDrawKeyCap\(.*?\n}\n", text, re.S)
    if not helper:
        fail("diaDrawKeyCap missing")
    body = helper.group(0)
    if "uiTextColor" in body:
        fail("key glyphs must not use uiTextColor")
    if body.count("diaDrawEntryText(") != 1 or "label, colour)" not in body or "fntRenderString(" in body:
        fail("key glyph must use the shared entry text renderer in the colour it is given")

    keyb = re.search(r"int diaShowKeyb\(.*?\n}\n", text, re.S).group(0)
    if "diaDrawEntryText(50, 120, ALIGN_NONE, KEYB_TEXT_W, 20, shown + view, gTheme->textColor);" not in keyb:
        fail("typed text must use the entry text renderer in the theme text colour")
    grid = re.search(r"for \(j = 0; j < KEYB_HEIGHT; j\+\+\) \{(.*?)\n        \}\n", keyb, re.S)
    if not grid:
        fail("keyboard grid loop not found")
    g = grid.group(1)
    if "diaDrawKeyCap(" not in g or "gTheme->textColor)" not in g:
        fail("keyboard grid does not draw keycaps in the theme text colour")
    if "uiTextColor" in g or "diaDrawBoundingBox" in g:
        fail("keyboard grid still draws bare uiTextColor glyphs or the glyph-width box")

    m = re.search(r"diaDrawKeyCap\((\d+) \+ i \* KEYB_PITCH, (\d+) \+ 3 \* UI_SPACING_H \* j", g)
    if not m:
        fail("keycap position expression changed; update this test")
    x0, y0 = int(m.group(1)), int(m.group(2))
    pitch, cap_w, cap_h = const(text, "KEYB_PITCH"), const(text, "KEYB_CAP_W"), const(text, "KEYB_CAP_H")
    width, height = const(text, "KEYB_WIDTH"), const(text, "KEYB_HEIGHT")
    # UI_SPACING_H lives in include/diaint.h (RiptOPL) or src/dia.c (OPL); read it from either.
    header = ROOT / "include/diaint.h"
    spacing_src = text + (header.read_text(encoding="utf-8") if header.exists() else "")
    row_pitch = 3 * const(spacing_src, "UI_SPACING_H")

    if cap_w >= pitch:
        fail(f"caps overlap horizontally: width {cap_w} >= pitch {pitch}")
    if cap_h >= row_pitch:
        fail(f"caps overlap vertically: height {cap_h} >= row pitch {row_pitch}")
    right = x0 + (width - 1) * pitch + cap_w
    if right >= 436:
        fail(f"last column ends at {right}, into the command icons at 436")
    top, bottom = y0, y0 + (height - 1) * row_pitch + cap_h
    if top <= 138 or bottom >= 417:
        fail(f"grid {top}..{bottom} crosses the text separator (138) or the footer (417)")

    cmd = re.search(r"// Commands\n(.*?)\n        \}\n", keyb, re.S)
    if not cmd or "uiTextColor" in cmd.group(1) or "commands[i], gTheme->textColor)" not in cmd.group(1):
        fail("the command column does not draw its labels in the theme text colour")
    pad = re.search(r"int diaShowNumPad\(.*?\n}\n", text, re.S).group(0)
    if "diaDrawKeyCap(" not in pad or "u64 col = gTheme->textColor;" not in pad:
        fail("the number pad does not draw keycaps in the text colour")
    if "diaDrawEntryText(50, 120, ALIGN_NONE, 340, 20, text, gTheme->textColor);" not in pad:
        fail("number pad entry must use the entry text renderer in the theme text colour")

    print(f"PASS: keyboard and number pad keys are keycaps in the text colour, commands too; grid x {x0}..{right}, y {top}..{bottom}")


if __name__ == "__main__":
    main()
