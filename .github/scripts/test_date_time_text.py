#!/usr/bin/env python3
"""DateTimeText theme element (RiptOPL issue 718 item 5): main-menu clock, off by default.

Checks the source keeps the promises: opt-in setting (default 0), appended element id, no per-frame
clock read, no network in the draw, shared zone helper, label appended at the END of _base.yml.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(p):
    return (ROOT / p).read_text(encoding="utf-8")


fails = []


def check(cond, msg):
    if not cond:
        fails.append(msg)


themeint = read("include/themeint.h")
themes = read("src/gfx/themes.cpp")
elems = read("src/gfx/themeelems.cpp")
settings = read("src/core/settings.cpp")
gs = read("src/ui/guisettings.cpp")
cfg = read("misc/conf_theme_OPL.cfg")
base = read("lng/tmpl/_base.yml")

enum = themeint[themeint.index("ELEM_TYPE_ATTRIBUTE_TEXT = 0"):themeint.index("ELEM_TYPE_COUNT")]
ids = re.findall(r"ELEM_TYPE_\w+", enum)
check(ids[-2:] == ["ELEM_TYPE_DATE_TIME_TEXT", "ELEM_TYPE_TEMPERATURE_TEXT"], "DateTimeText then TemperatureText must be appended last so earlier element ids keep their values")
names = themes[themes.index("elementsType[ELEM_TYPE_COUNT]"):]
names = names[: names.index("};")]
check(re.findall(r'"(\w+)"', names)[-2:] == ["DateTimeText", "TemperatureText"], "elementsType must end with \"DateTimeText\", \"TemperatureText\"")

check(re.search(r"intSetting\(CONFIG_OPL_SHOW_CLOCK, &gShowClock, 0\)", settings), "Clock on Main Menu must default to off")

m = re.search(r"static void drawDateTimeText\(.*?\n}\n", elems, re.S)
check(m is not None, "drawDateTimeText missing")
if m:
    body = m.group(0)
    check("gShowClock" in body, "the clock must draw only when the setting is on")
    check("thmClockFormat(" in body, "the draw must use the shared, rate-limited reading")
m = re.search(r"static int thmClockRead\(.*?\n}\n", elems, re.S)
check(m is not None, "thmClockRead missing")
if m:
    body = m.group(0)
    check("2 * CLOCKS_PER_SEC" in body and "CLOCKS_PER_SEC / 4" in body,
          "the clock must be read at most every 2 s (1/4 s with seconds), not every frame")
    check("sClockSource(" in body and "sceCdReadClock" not in body, "the read must use the shared zone helper")
    check(not re.search(r"net|http|sntp|socket", body, re.I), "no network access from the read")
check(re.search(r"intSetting\(CONFIG_OPL_SHOW_TEMPERATURE, &gShowTemperature, 0\)", settings), "Console Temperature must default to off")

m = re.search(r"int guiClockLocalNow\(int t\[6\]\)\n\{.*?\n}\n", gs, re.S)
check(m is not None and "guiClockLocalOffset()" in m.group(0) and "clk.stat" in m.group(0),
      "guiClockLocalNow must check the read status and use the Date and Time zone")

check("thmSetClockSource(&guiClockLocalNow)" in read("src/ui/gui.cpp"), "guiInit must hand the zone-aware clock to the theme")
check(re.search(r"^main13:\n\ttype=DateTimeText\n", cfg, re.M), "built-in theme should place the clock")
tail = base[base.rindex("NEUTRINO_SMB_PORT_CONFIRM"):]
check("label: SHOW_CLOCK" in tail and "label: HINT_SHOW_CLOCK" in tail, "new labels must be appended at the end of _base.yml")

m = re.search(r"elementsType\[ELEM_TYPE_DATE_TIME_TEXT\], type\)\) \{\n\s*elem = initBasic\([^;]*ELEM_TYPE_DATE_TIME_TEXT,", themes)
check(m is not None, "DateTimeText must keep its own element type: its data is not a mutable_text_t")
check("type == ELEM_TYPE_DATE_TIME_TEXT" in elems and "(const date_time_text_t *)elem->extended" in elems,
      "text layout must read DateTimeText's own data")
check("elem->type != ELEM_TYPE_DATE_TIME_TEXT && elem->type != ELEM_TYPE_TEMPERATURE_TEXT &&" in elems,
      "the wrap check must not read DateTimeText's data as a mutable_text_t")

if fails:
    for f in fails:
        print("FAIL:", f)
    sys.exit(1)
print("DateTimeText checks passed")
