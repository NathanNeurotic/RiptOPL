"""The built-in Korium theme matches the original's Korium edition (test/korium-audit-remediation).

- Its cfgs draw attribute=Players, so the built-in theme must load the PLAYERS_1..4 badges.
- An app with no cover shows Korium's own cover, never inceBtion's placeholder or foliage layer.
- Per-game background art starts off, as the original's Korium sets it.
"""
from pathlib import Path
import json
import re
import zipfile

root = Path(__file__).resolve().parents[2]
read = lambda path: (root / path).read_text(encoding="utf-8")

# The vendored Korium cfgs really ask for the Players badge.
with zipfile.ZipFile(root / "third_party/korium/assets.zip") as package:
    cfgs = [package.read(n).decode("utf-8", "replace") for n in package.namelist() if n.endswith(".cfg")]
assert any(re.search(r"attribute\s*=\s*Players", cfg) for cfg in cfgs), "Korium cfgs no longer use Players"

themes = read("src/gfx/themes.cpp")
lazy_helper = themes[themes.index("static int thmIsLazyAttributeTex(unsigned int id)"):]
lazy_helper = lazy_helper[:lazy_helper.index("\n}\n") + 3]
assert "ELF_FORMAT" in lazy_helper and "VMODE_PAL" in lazy_helper, lazy_helper
assert "#ifdef BUILTIN_KORIUM" in lazy_helper and "PLAYERS_1" in lazy_helper and "PLAYERS_4" in lazy_helper, lazy_helper
get_tex = themes[themes.index("GSTEXTURE *thmGetTexture(unsigned int id)"):]
get_tex = get_tex[:get_tex.index("\n}\n") + 3]
assert "gTheme->isBuiltin" in get_tex and "thmIsLazyAttributeTex(id)" in get_tex, get_tex

textures = read("src/gfx/textures.cpp")
korium = {}
for block in re.findall(r"#ifdef BUILTIN_KORIUM\n(.*?)#(?:else|endif)", textures, re.S):
    for texture, source in re.findall(r"\{(\w+), \"[^\"]*\", (&?\w+)\}", block):
        korium[texture] = source
assert korium.get("COVERAPP_DEFAULT") == "&cover_png", korium.get("COVERAPP_DEFAULT")
assert korium.get("CASE_OVERLAY2") == "NULL", korium.get("CASE_OVERLAY2")
for player in range(1, 5):
    assert korium.get(f"PLAYERS_{player}") == f"&Players_{player}_png"

# Nothing references the two inceBtion bitmaps in a Korium build, so they are not embedded either.
assets = read("tools/assets.py")
assert 'pngs = [p for p in pngs if p not in ("coverapp", "case_overlay")]' in assets
assert "gfx/coverapp.png" not in json.loads(read("third_party/korium/UPSTREAM.json"))["files"]

settings = read("src/core/settings.cpp")
bgart = settings[settings.index("#ifdef BUILTIN_KORIUM\n    intSetting(CONFIG_OPL_ENABLE_BGART"):]
bgart = bgart[:bgart.index("#endif")]
assert "&gEnableBGArt, 0)" in bgart.split("#else")[0] and "&gEnableBGArt, 1)" in bgart.split("#else")[1]

print("PASS: built-in Korium loads its Players badges, keeps its own app cover and starts with background art off")
