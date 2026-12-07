"""The per-game GSM shortcut must reach the effective loader's supported video settings."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[2]
menu = (root / "src/ui/menusys.cpp").read_text()
game = (root / "src/ui/guigame.cpp").read_text()
branch = menu.split("} else if (menuID == GAME_GSM_SETTINGS) {", 1)[1]
branch = branch.split("} else if (menuID == GAME_VMC_SETTINGS)", 1)[0]
assert re.search(r"if \(gameMenuCoreIsNeutrino\(\)\)\s+guiGameShowCompatConfig\(", branch)
assert re.search(r"else\s+guiGameShowGSConfig\(0\);", branch)
assert "_STR_NEUTRINO_SETTING_NA" not in branch
assert "diaSetEnabled(diaCompatConfig, COMPAT_NEUTRINO_VIDEO, neutrino);" in game
assert "diaSetEnabled(diaCompatConfig, COMPAT_NEUTRINO_GSMCOMP, neutrino && neutrinoVideo != 0);" in game
print("PASS: GSM shortcut uses Neutrino compatibility controls or the OPL GSM page")
