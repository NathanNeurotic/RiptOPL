"""Exercise the real explicit Refresh dispatcher without a console or device I/O."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "src/ui/menuitems.cpp").read_text()
start = source.index("void itemExecRefresh(")
end = source.index("\n}", start) + 2
function = source[start:end]

harness = r'''
#include <cassert>
enum { FAV_MODE, ETH_MODE, HDD_MODE, OTHER_MODE };
enum { LIB_VIEW_PS1, LIB_VIEW_PS2, LIB_VIEW_MIXED };
enum { IO_MENU_UPDATE_DEFFERED, SFX_CONFIRM };
struct item_list_t { int mode, enabled; };
struct menu_item { void *userdata; };
static int view, indexEpoch, failEpoch, dropped, favourites, eth, vcd, hdl, dirty, queued, sounds;
static void artIndexInvalidate() { ++indexEpoch; }
static void cacheInvalidateFailMemo() { assert(indexEpoch == failEpoch + 1); ++failEpoch; }
static void cacheDropLoadedArt() { assert(failEpoch == 1); ++dropped; }
static int bgmRefreshes;
static int bgmFocusRefreshes;
static void bgmInvalidateDefault() { ++bgmRefreshes; }
static void bgmRefreshFocus() { ++bgmFocusRefreshes; }
static void checkEpoch() { assert(indexEpoch == 1 && failEpoch == 1 && dropped == 1); }
static void loadFavourites() { checkEpoch(); ++favourites; }
static void ethRequestCheckedRefresh() { checkEpoch(); ++eth; }
static int libListViewActive(item_list_t *) { return view; }
static void hddVcdInvalidateCache() { checkEpoch(); ++vcd; }
static void hddRequestHdlRescan() { checkEpoch(); ++hdl; }
static int ps1RefreshMode = -1;
static void ps1CacheForceRefresh(int mode) { checkEpoch(); ps1RefreshMode = mode; }
static void libViewMarkDirty(int) { checkEpoch(); ++dirty; }
static void ioPutRequest(int kind, int *) { assert(kind == IO_MENU_UPDATE_DEFFERED); checkEpoch(); ++queued; }
static void sfxPlay(int kind) { assert(kind == SFX_CONFIRM); ++sounds; }
''' + function + r'''
static void reset()
{
    indexEpoch = failEpoch = dropped = favourites = eth = vcd = hdl = dirty = queued = sounds = bgmRefreshes = bgmFocusRefreshes = 0;
}
int main()
{
    menu_item menu = {nullptr};
    itemExecRefresh(&menu);
    assert(!indexEpoch && !failEpoch && !dropped && !sounds);
    item_list_t list = {OTHER_MODE, 0};
    menu.userdata = &list;
    itemExecRefresh(&menu);
    assert(!indexEpoch && !failEpoch && !dropped && !sounds && !bgmRefreshes && !bgmFocusRefreshes);
    list.enabled = 1;
    for (int mode = FAV_MODE; mode <= OTHER_MODE; ++mode) {
        for (view = LIB_VIEW_PS1; view <= LIB_VIEW_MIXED; ++view) {
            reset();
            list.mode = mode;
            itemExecRefresh(&menu);
            checkEpoch();
            assert(sounds == 1 && ps1RefreshMode == mode && bgmRefreshes == 1 && bgmFocusRefreshes == 1);
            assert(favourites == (mode == FAV_MODE));
            assert(eth == (mode == ETH_MODE));
            assert(vcd == (mode == HDD_MODE && view != LIB_VIEW_PS2));
            assert(hdl == (mode == HDD_MODE && view != LIB_VIEW_PS1));
            assert(dirty == (mode >= HDD_MODE) && queued == dirty);
        }
    }
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src, exe = Path(tmp) / "refresh.cpp", Path(tmp) / "refresh"
    src.write_text(harness)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
print("PASS: explicit Refresh reopens artwork misses and drops loaded art before all source refresh paths")
