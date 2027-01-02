"""RA: check game support reaches every launch path that can carry telemetry.

Ported from the original's test_ra_udpfs_check. Neutrino and UDPFS launches carry the RA kit's ORBIT
agent (sbNeutrinoPrepareRA), so the check must hash their games instead of refusing; a PS2 favourite
is checked on its source device; POPStarter rows get the RA entries, Ember rows do not.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
menusys = (ROOT / "src/ui/menusys.cpp").read_text(encoding="utf-8")
ranet = (ROOT / "src/sources/ranet.cpp").read_text(encoding="utf-8")
base = (ROOT / "lng/tmpl/_base.yml").read_text(encoding="utf-8")


def body(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}\n", start) + 3]


check = body(menusys, "static void menuCheckSelectedGameSupportLocked(")
assert "UDPFS_MODE" not in check and "_STR_RA_NA_UDPFS" not in check, "UDPFS games are still refused"
assert "gameMenuCoreIsNeutrino" not in check and "_STR_RA_NA_NEUTRINO" not in check, "Neutrino games are still refused"
generic = check.index("gsOf(support)->hasGame() && gsOf(support)->hasPrefix()")
assert "sbHashGameDeferred(prefix, g->name, g->extension, g->startup, g->format)" in check[generic:]
fav = check.index("gFavSupport.sourceItem(gid, &sourceView, &gid)")
assert fav < check.index("if (rowView == LIB_VIEW_PS1)"), "a favourite must resolve before the device branches"
for udpfs_leg in ("src/sources/udpfssupport.cpp", "src/sources/bdmlaunch.cpp"):
    assert "sbNeutrinoPrepareRA(" in (ROOT / udpfs_leg).read_text(encoding="utf-8"), udpfs_leg
print("PASS: the support check hashes Neutrino, UDPFS and favourite games")

vcd_menu = body(menusys, "void menuInitVcdMenu(int isEmber, int readOnly)")
ra = vcd_menu.index("#ifdef RETROACHIEVEMENTS")
assert "if (!isEmber)" in vcd_menu[ra:] and "GAME_RA_CHECK" in vcd_menu[ra:] and "GAME_RA_ACHIEVEMENTS" in vcd_menu[ra:]
app = body(menusys, "void menuHandleInputAppMenu()")
for action in ("menuCheckSelectedGameSupport();", "sbTestPCLinkDeferred();", "menuOpenSelectedVcdAchievements();"):
    assert action in app, action
print("PASS: POPStarter rows have the RA entries; Ember rows do not")

# A list that reached memory but could not be saved is not plain success: the launch reads the file.
ask = body(ranet, "int Ranet::askPc(")
assert "_STR_RA_WL_NOT_SAVED" in ask and "- label: RA_WL_NOT_SAVED" in base
print("PASS: an unsaved watch list is reported")

# The trophy on a cover: drawn from a picture that has to be loaded with the theme's others.
themes = (ROOT / "src/gfx/themes.cpp").read_text(encoding="utf-8")
assert "thmLoadResource(&newT->textures[RA_MARK], RA_MARK," in body(themes, "static int thmLoad(")
print("PASS: the trophy's picture is loaded")

# Game patches menu offers UDPFS Files (which already runs RaPatchLaunch on the OPL core) plus local sources.
import os, subprocess, tempfile
bdm_h = (ROOT / "include/bdmsupport.h").read_text(encoding="utf-8")
tracks_ra = body(bdm_h, "static inline int bdmModeTracksRA(")
patch_src = body(menusys, "static bool menuPatchSource(")
udpfs = (ROOT / "src/sources/udpfssupport.cpp").read_text(encoding="utf-8")
assert "RaPatchLaunch patch(udpfsPrefix," in body(udpfs, "static void udpfsLaunchOplCore(")
patch_prog = r'''
#include <cassert>
#include <cstdio>
enum { BDM_MODE = 0, BDM_MODE_LAST = 7, ETH_MODE = 8, HDD_MODE = 9, MMCE_MODE = 10, MMCE_MODE1 = 11, HTTP_MODE = 12, UDPFS_MODE = 13 };
static bool isMmceMode(int m) { return m == MMCE_MODE || m == MMCE_MODE1; }
static int bdmModeIsPCCF(int m) { return m == 4; }
static int bdmModeIsUDPBD(int m) { return m == 5; }
''' + tracks_ra + patch_src + r'''
int main() {
    assert(menuPatchSource(UDPFS_MODE));
    assert(menuPatchSource(HDD_MODE));
    assert(menuPatchSource(MMCE_MODE) && menuPatchSource(MMCE_MODE1));
    assert(menuPatchSource(0) && menuPatchSource(1) && menuPatchSource(2) && menuPatchSource(3));
    assert(!menuPatchSource(4) && !menuPatchSource(5)); /* PCCF and UDPBD */
    assert(!menuPatchSource(ETH_MODE) && !menuPatchSource(HTTP_MODE));
    puts("PASS: menuPatchSource covers UDPFS_MODE and tracked local sources");
}
'''
with tempfile.TemporaryDirectory(prefix="ra-patch-src-") as td:
    cpp, exe = Path(td) / "p.cpp", Path(td) / "p"
    cpp.write_text(patch_prog, encoding="utf-8")
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++11", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
