"""Exercise the real overlay and held-image paths while a new selection is still loading."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]


def function(path, sig):
    source = (root / path).read_text(encoding="utf-8")
    start = source.index(sig)
    return source[start:source.index("\n}", start) + 2] + "\n"


fixture = r'''
#include <cassert>
#include <cstring>
enum { IO_CUSTOM_SIMPLEACTION = 1, IO_MENU_UPDATE_DEFFERED = 2, IO_IDLE_TITLE = 3 };
static int pending[4];
static int ioGetPending(int type) { return pending[type]; }
static int ioHasPendingRequests() { return pending[1] || pending[2] || pending[3]; }
static bool oplIsBootInProgress() { return false; }
static bool gEnableDebug;
static struct { bool active() { return false; } } gSplash;
struct Overlays {
    int busyAlpha_ = 0;
    bool blockStart = false;
    void draw();
    void drawBusy(int) {}
    void drawDebugHud() {}
    void drawArtHud() {}
    void drawAutoStart(bool blocked) { blockStart = blocked; }
};
struct GSTEXTURE { void *Mem; };
struct image_cache_t {
    int userId() { return 0; }
    const char *suffix() { return "SCR1"; }
    bool isKnownAbsent(int slot, int) { return slot == -2; }
};
struct mutable_image_t { image_cache_t *cache; int lastCacheId, lastUid, lastMode, lastItemId; };
struct item_list_t { int mode, delay; };
struct menu_item { void *userdata; };
struct menu_list { menu_item *item; };
struct submenu_item { int cache_count, *cache_id, *cache_uid, id; bool isFolder; };
static struct Theme { int gameCacheCount; } theme = {1}, *gTheme = &theme;
static int thmItemArtPairsReady(struct submenu_item *item) { return item->cache_id != nullptr; } // rows here keep their pairs
static bool gEnableArt = true, gEnableBGArt = true;
static int guiInactiveFrames, BG_HOLD_GRACE_FRAMES = 30;
static GSTEXTURE old = {&old};
static GSTEXTURE *cacheLookupTexture(image_cache_t *, int *slot, int *uid) {
    return *slot == 4 && *uid == 17 ? &old : nullptr;
}
''' + function("src/ui/guioverlay.cpp", "void Overlays::draw()") + function(
    "src/gfx/themeelems.cpp", "static GSTEXTURE *holdLastBackground(") + r'''
int main() {
    Overlays overlay;
    pending[IO_IDLE_TITLE] = 1;
    for (int i = 0; i < 200; ++i) overlay.draw();
    assert(!overlay.busyAlpha_ && overlay.blockStart);
    for (int type = 1; type <= 2; ++type) {
        pending[type] = 1; overlay.draw(); assert(overlay.busyAlpha_);
        pending[type] = 0; overlay.draw(); assert(!overlay.busyAlpha_);
    }
    pending[IO_IDLE_TITLE] = 0; overlay.draw(); assert(!overlay.blockStart);
    image_cache_t cache;
    mutable_image_t img = {&cache, -1, -1, -1, -1};
    item_list_t list = {1, 0};
    menu_item entry = {&list};
    menu_list menu = {&entry};
    int slot = 4, uid = 17;
    submenu_item row = {1, &slot, &uid, 5, false};
    for (int change = 0; change < 3; ++change) {
        slot = 4; uid = 17; row.id = 5; list.mode = 1;
        assert(holdLastBackground(&img, &menu, &row, &old, 1) == &old);
        slot = -1;
        assert(holdLastBackground(&img, &menu, &row, nullptr, 1) == &old);
        if (change == 0) ++row.id;
        if (change == 1) ++list.mode;
        if (change == 2) ++uid;
        assert(!holdLastBackground(&img, &menu, &row, nullptr, 1));
        assert(img.lastCacheId == -1 && img.lastUid == -1);
    }
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "held-art"
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Werror", "-x", "c++", "-", "-o", str(exe)],
                   input=fixture, text=True, check=True)
    subprocess.run([str(exe)], check=True)
print("PASS: no stale screenshots across rows, modes and recycled IDs. Idle reads still gate autostart.")
