"""The game launch animation is a counted loop that draws only art already in memory."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[2]


def body(path, signature):
    source = (root / path).read_text(encoding="utf-8")
    start = source.index(signature)
    brace = source.index("{", start)
    depth, end = 0, brace
    while end < len(source):
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
        if depth == 0:
            return source[start:end]
    raise AssertionError(signature)


launch = body("src/ui/guilaunch.cpp", "void Gui::playLaunchCover()")
# A fixed number of frames, with no wait on a clock, a device or a thread.
assert re.search(r"for \(int frame = 1; frame <= LAUNCH_IN \+ 1; \+\+frame\)", launch)
for waits in ("while", "clock(", "DelayThread", "WaitSema", "ioPutRequest", "cacheGetTexture"):
    assert waits not in launch, waits
assert launch.count("startFrame();") == 1 and launch.count("endFrame();") == 1
assert launch.index("if (frame < LAUNCH_IN)") < launch.index("show();") < launch.index("rmDrawRect(") < launch.index("menuRenderLaunchCover(in, gGuiScreenHeight)")
assert "guiFadeCurrentScreenToBlack" not in launch
barcode = body("src/ui/guigameid.cpp", "void GameIdBarcode::show()")
assert "GAMEID_HOLD_FRAMES + 2" in barcode and "if (frame < GAMEID_HOLD_FRAMES)" in barcode
assert barcode.index("menuRenderLaunchCover(1.0f, gGuiScreenHeight)") < barcode.index("draw();")
for sig in ("void guiRenderHandoffStep(", "void guiRenderTextScreen("):
    wait = body("src/ui/guiwait.cpp", sig)
    assert wait.index("guiLaunchFrameHeld()") < wait.index("guiStartFrame();")
# The held fade never outlives the frame that set it.
assert launch.index("holdContentFade((u8)") < launch.index("show();") < launch.index("holdContentFade(0x80);")

cover = body("src/gfx/themeelems.cpp", "GSTEXTURE *thmResidentCover(")
assert "getGameImageCached(" in cover and "getGameImageTexture" not in cover, "the launch must never ask for a load"
assert "thmGetElemForItem(menu, row, elem)->extended" in cover, "an app or PS1 row on a mixed page takes the cover the page draws for it"
draw = body("src/ui/menusys.cpp", "int menuRenderLaunchCover(float in, int end)")
assert "thmResidentCover(" in draw and "getGameImageTexture" not in draw
assert draw.count("WaitSema(menuSemaId);") == 1 and draw.count("SignalSema(menuSemaId);") == 1 and "return drawn;" in draw
assert draw.index("rmSetFade((u8)(in * 0x80)") < draw.index("rmSetFade(0x80, 0.0f);")

# Both ways into the launch transition end in it, and the launch still happens after the art worker is held.
transition = body("src/ui/guilaunch.cpp", "void Gui::playLaunchTransition()")
assert transition.count("playLaunchCover();") == 2
# A message during the start stands below the cover, and the picture is whole again before the hand-off holds it.
again = transition[transition.index("if (launchPlayed)"):transition.index("lock();")]
assert "still < 2" in again and again.index("drawLaunchPicture();") < again.index("launchFrame = guiFrameId;") < again.index("return;")
page = body("src/ui/guimodal.cpp", "static void drawMessage(")
assert page.index("onLaunchPicture(behind)") < page.index("guiDrawLaunchPage(lines)") < page.index("setuiMessageFrame(behind)")
assert page.rstrip("}\n ").endswith("rmSetFade(0x80, 0.0f);"), "the text's fade never outlives it"
opl = (root / "src/app/opl.cpp").read_text(encoding="utf-8")
for m in re.finditer(r"guiPlayLaunchTransition\(\);", opl):
    assert "cacheHoldArtStarts();" in opl[m.start() - 200:m.start()]
# The screen size comes from guiint.h, which neither file gets through another header.
for path in ("src/ui/guilaunch.cpp", "src/ui/menusys.cpp"):
    assert '#include "include/guiint.h"' in (root / path).read_text(encoding="utf-8"), path
print("PASS: the launch animation is bounded and draws only resident art")
