"""Regression: L3 must trigger a fresh source scan at the library root.

A BDM slot that already loaded its ISO list has an unchanged device generation.
folderReset() marks dirty only when exiting a subfolder, so a root-level L3
view switch can otherwise commit PS1 and clear the submenu without ever
calling the Ember/POPS scanner. Ported from the original's test of the same name. This harness compiles the actual toggle handler
and checks success, queue rejection, and stage rejection.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
opl = (ROOT / "src/ui/menuitems.cpp").read_text(encoding="utf-8").replace("\r\n", "\n")
bdm = (ROOT / "src/sources/bdmsupport.cpp").read_text(encoding="utf-8").replace("\r\n", "\n")
folder = (ROOT / "src/sources/folderbrowse.cpp").read_text(encoding="utf-8").replace("\r\n", "\n")


def function_text(source, signature):
    match = re.search(r"^" + re.escape(signature) + r"[^;{]*\)\s*\{", source, re.M)
    if match is None:
        raise AssertionError(signature + " definition missing")
    brace = source.index("{", match.start())
    depth = 0
    for i in range(brace, len(source)):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[match.start():i + 1]
    raise AssertionError(signature + " definition unterminated")


toggle = function_text(opl, "void itemStepView(") + "\n" + function_text(opl, "void itemExecToggleView(")
tap = function_text((ROOT / "src/ui/menusys.cpp").read_text(encoding="utf-8"), "static void menuL3Tap(")
assert "else if (thmCanCycleView())" in tap, "hold tip must not replace the filter toast"
reset = function_text(folder, "void FolderBrowse::resetToRoot(")
needs = function_text(bdm, "int BdmSource::needsUpdate(")

# The real root reset deliberately does not force an update; the L3 path must.
assert "if (sub_[mode][0] != '\\0' || levels_[mode] != 0)" in reset
libview = (ROOT / "src/ui/libview.cpp").read_text(encoding="utf-8")
stage = function_text(libview, "int libViewStageAdvance(")
assert "libDirty[mode] = 1;" in stage
assert "libViewMarkDirty(support->mode);" not in toggle
# The mode-dirty escape must stay ABOVE the otherwise-skipping generation gate.
assert needs.index("bdmModeMountedRoot(itemList->mode) && host::library().consumeDirty(itemList->mode)") < needs.index("pDeviceData->bdmDeviceTick == BdmGeneration")

HARNESS = r"""
#include <stdio.h>
#include <string.h>
#define IO_OK 0
#define IO_MENU_UPDATE_DEFFERED 7
#define SFX_CONFIRM 1
#define FAV_MODE 25
#define APP_MODE 26
#define LIB_VIEW_ISO 0
#define LIB_VIEW_PS1 1
#define LIB_VIEW_ELF 2
#define LIB_VIEW_ALL 3
#define LIB_VIEW_PS1_ELF 4
#define LIB_VIEW_MIXED 5
#define LIB_VIEW_RECENT 6
#define LIB_VIEW_FAVS 7
static int gAllGames;
#define _STR_VIEW_PS1 10
#define _STR_VIEW_ELF 11
#define _STR_VIEW_ALL 12
#define _STR_VIEW_PS2 13
#define _STR_VIEW_PS1_ELF 14
#define _STR_VIEW_APPS 15
#define _STR_VIEW_MIXED 16
#define _STR_VIEW_RECENT 19
#define _STR_VIEW_FAVORITES 20
#define _STR_VIEW_ALL_GAMES 21
#define _STR_VCD_ON 17
#define _STR_VCD_OFF 18
typedef struct { short mode; } item_list_t;
struct menu_item { void *userdata; };
static int queueReject, stageReject, folderDepth;
static int dirty, queues, scans, warnings;
static int staged, pending;
static char sequence[64];
static void record(char c) { size_t n = strlen(sequence); sequence[n] = c; sequence[n + 1] = 0; }
static int libViewRingUsable(int mode) { (void)mode; return 1; }
static int libViewPending(int mode) { (void)mode; return pending; }
#define L3_ICON 42
static int target = LIB_VIEW_PS1, caption;
static int ioPutRequest(int type, void *data) {
    (void)data; if (type != IO_MENU_UPDATE_DEFFERED) return -1;
    record('Q'); queues++; return queueReject ? -1 : IO_OK;
}
static void folderReset(int mode) {
    (void)mode; record('F');
    if (folderDepth) { dirty++; folderDepth = 0; }
}
static int libViewStageAdvance(int mode, int dir) {
    (void)mode; (void)dir; record('S');
    if (stageReject) return 0;
    staged = 1; pending = 1; record('D'); dirty++; return 1;
}
static void sfxPlay(int sound) { (void)sound; }
static void menuNotifyLibViewStart(int mode) { (void)mode; }
static int libViewPendingTarget(int mode) { (void)mode; return target; }
static const char *_l(int id) { caption = id; return "caption"; }
static void guiShowToast(const char *s, int icon) {
    (void)s; if (icon == L3_ICON) warnings++;
}
@TOGGLE@

static void reset_case(void) {
    queueReject = stageReject = folderDepth = 0;
    dirty = queues = scans = warnings = staged = pending = 0;
    sequence[0] = 0;
}
static void consume_bdm_scan(void) {
    /* The source bdmNeedsUpdate dirty-before-cache ordering is asserted above. */
    if (dirty) { dirty = 0; scans++; }
}
int main(void) {
    item_list_t list = { 3 };
    struct menu_item menu = { &list };
    reset_case();
    itemExecToggleView(&menu);
    consume_bdm_scan();
    if (!staged || queues != 1 || scans != 1 ||
        warnings != 1 || caption != _STR_VCD_ON || strcmp(sequence, "QFSD"))
        { printf("FAIL root L3: %s scans=%d\n", sequence, scans); return 1; }

    reset_case();
    queueReject = 1;
    itemExecToggleView(&menu);
    consume_bdm_scan();
    if (staged || scans || dirty || strcmp(sequence, "Q"))
        { printf("FAIL rejected queue: %s\n", sequence); return 1; }

    reset_case();
    stageReject = 1;
    itemExecToggleView(&menu);
    consume_bdm_scan();
    if (staged || scans || dirty || strcmp(sequence, "QFS"))
        { printf("FAIL rejected stage: %s\n", sequence); return 1; }

    if (warnings) return 1;
    target = LIB_VIEW_MIXED; reset_case(); itemExecToggleView(&menu);
    if (caption != _STR_VIEW_MIXED || warnings != 1) return 1;
    target = LIB_VIEW_ISO; reset_case(); itemExecToggleView(&menu);
    if (caption != _STR_VCD_OFF || warnings != 1) return 1;
    list.mode = APP_MODE; reset_case(); itemExecToggleView(&menu);
    if (caption != _STR_VIEW_APPS || warnings != 1) return 1;
    puts("L3: root switch scans once, rejected transitions do not scan, toast names destination");
    return 0;
}
""".replace("@TOGGLE@", toggle)

with tempfile.TemporaryDirectory(prefix="opl-l3-scan-") as temp:
    src = Path(temp) / "l3_scan.cpp"
    exe = Path(temp) / "l3_scan"
    src.write_text(HARNESS, encoding="utf-8")
    build = subprocess.run(["c++", "-Wall", "-Wextra", "-Werror",
                            "-o", str(exe), str(src)], capture_output=True, text=True)
    if build.returncode:
        sys.exit("L3 harness compile FAILED:\n" + build.stderr)
    run = subprocess.run([str(exe)], capture_output=True, text=True)
    print(run.stdout, end="")
    if run.returncode:
        sys.exit("L3 harness FAILED:\n" + run.stderr)


# Exercise the production transition/dirty protocol itself, not just the UI mock.
protocol = r'''
#include <cassert>
#define MODE_COUNT 8
#define FAV_MODE 6
#define APP_MODE 7
enum { LIB_VIEW_ISO, LIB_VIEW_PS1, LIB_VIEW_ELF, LIB_VIEW_ALL, LIB_VIEW_MIXED,
       LIB_VIEW_PS1_ELF, LIB_VIEW_RECENT, LIB_VIEW_FAVS };
enum { GAME_VIEW_BOTH, GAME_VIEW_MIXED };
static int gAllGames, gDefaultGameView;
static unsigned char libDirty[MODE_COUNT], pendingView[MODE_COUNT], pendingViewValid[MODE_COUNT],
                     pendingViewReusable[MODE_COUNT], pendingViewUsesMixedRing[MODE_COUNT];
static int libViewRingUsable(int mode) { return mode >= 0 && mode < MODE_COUNT; }
static int view = LIB_VIEW_ISO;
static int libViewActive(int) { return view; }
''' + "\n".join(function_text(libview, sig) for sig in (
    "int libViewStageAdvance(", "int libViewPending(", "int libViewCanReusePending(",
    "void libViewFinishPending(", "int libViewConsumeDirty(",
    "void libViewMarkDirty(", "void libViewMarkAllDirty(")) + r'''
struct Page { int item; };
static Page allGames, *selected_item = &allGames;
static int onAllGames = 1;
static int menuIsFavPage(const Page *) { return onAllGames; }
static void itemStepView(int, int dir) { assert(libViewStageAdvance(FAV_MODE, dir)); }
''' + function_text((ROOT / "src/ui/menusys.cpp").read_text(encoding="utf-8"), "static bool menuStepAllGames(") + r'''
int main() {
    const int mode = 2;
    assert(!libViewCanReusePending(mode) && !libViewCanReusePending(-1));
    assert(libViewStageAdvance(mode, 1));
    assert(libViewCanReusePending(mode) && libViewConsumeDirty(mode));
    assert(libViewCanReusePending(mode) && !libViewConsumeDirty(mode));
    libViewFinishPending(mode);
    assert(!libViewCanReusePending(mode));
    // SELECT already queued before the L3 transition: no reuse.
    libViewMarkDirty(mode);
    assert(libViewStageAdvance(mode, 1) && !libViewCanReusePending(mode));
    assert(libViewConsumeDirty(mode));
    libViewFinishPending(mode);
    // SELECT arrives after L3 is staged: also no reuse.
    assert(libViewStageAdvance(mode, 1) && libViewCanReusePending(mode));
    libViewMarkDirty(mode);
    assert(!libViewCanReusePending(mode) && libViewConsumeDirty(mode));
    libViewFinishPending(mode);
    // Settings changes invalidate every pending page without discarding its target.
    assert(libViewStageAdvance(mode, 1) && libViewCanReusePending(mode));
    libViewMarkAllDirty();
    assert(libViewPending(mode) && !libViewCanReusePending(mode));
    for (int i = 0; i < MODE_COUNT; ++i) assert(libViewConsumeDirty(i));
    libViewFinishPending(mode);
    assert(libViewStageAdvance(mode, 1) && libViewCanReusePending(mode));
    // All Games: L3 goes round its six lists. Left and Right go through them too, and on to another page
    // only from the ends.
    const int order[] = {LIB_VIEW_ALL, LIB_VIEW_ISO, LIB_VIEW_PS1, LIB_VIEW_ELF, LIB_VIEW_FAVS, LIB_VIEW_RECENT};
    assert(!menuStepAllGames(1) && !menuStepAllGames(-1)); // All Games off: the pages, as ever
    gAllGames = 1;
    for (int i = 0; i < 6; ++i) {
        view = order[i];
        assert(libViewStageAdvance(FAV_MODE, 1) && pendingView[FAV_MODE] == order[(i + 1) % 6]);
        libViewFinishPending(FAV_MODE);
        for (int dir = -1; dir <= 1; dir += 2) {
            const int to = i + dir, moves = to >= 0 && to < 6;
            assert(menuStepAllGames(dir) == moves && libViewPending(FAV_MODE) == moves);
            assert(!moves || pendingView[FAV_MODE] == order[to]);
            assert(!moves || (menuStepAllGames(dir) && pendingView[FAV_MODE] == order[to])); // one list at a time
            libViewFinishPending(FAV_MODE);
        }
    }
    onAllGames = 0; // another page
    assert(!menuStepAllGames(1) && !menuStepAllGames(-1) && !libViewPending(FAV_MODE));
}
'''
with tempfile.TemporaryDirectory(prefix="opl-l3-dirty-") as temp:
    src, exe = Path(temp) / "protocol.cpp", Path(temp) / "protocol"
    src.write_text(protocol, encoding="utf-8")
    subprocess.run(["c++", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    print("L3: explicit refresh before/after staging and global settings changes prevent reuse; Left/Right go through the All Games lists")
