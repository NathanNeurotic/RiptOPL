#!/usr/bin/env python3
"""A tab or category move in Settings keeps its vibration on every page.

dia.cpp arms the move's pulse (sfxPlay(SFX_CURSOR)) and returns DIA_RESULT_NEXT/PREV or
DIA_RESULT_CAT_NEXT/PREV at once; the next page's first poll sends it. A page that calls
padRumbleFlush() on its way out cancels that pulse before it is ever sent, so moving off that
page gave no vibration while every other page gave one. A flush belongs only in front of a page's
own blocking apply work, inside the `!gSettingsShell.looked(...)` branch a plain move skips.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "src", "ui", "guisettings.cpp")

with open(SRC, encoding="utf-8") as f:
    text = f.read()

failures = []
for m in re.finditer(r"diaExecuteDialog\(ui, -1, 1, &(guiSettings\w+Updater)\)", text):
    tail = text[m.end():text.find("\n}\n", m.end())]  # this page's own body only
    looked = tail.find("!gSettingsShell.looked(ui, result)")
    if looked < 0:
        continue
    if "padRumbleFlush" in tail[:looked]:
        failures.append(m.group(1))

if failures:
    print("FAIL: pages flush rumble before a plain tab/category move: " + ", ".join(failures))
    sys.exit(1)

# The two pages that do blocking apply work still flush in front of it.
for page in ("guiSettingsShowInterface", "guiSettingsShowTheme"):
    start = text.find("static int %s(void)" % page)
    body = text[start:text.find("\n}\n", start)]
    branch = body.find("!gSettingsShell.looked(ui, result)) {")
    if start < 0 or branch < 0 or "padRumbleFlush();" not in body[branch:branch + 400]:
        print("FAIL: %s lost the flush in front of its apply work" % page)
        sys.exit(1)

print("PASS: Settings tab and category moves keep their vibration; apply work still flushes")
