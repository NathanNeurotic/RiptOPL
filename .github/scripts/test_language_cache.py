#!/usr/bin/env python3
"""Exercise the actual language cache with a host filesystem and mocked MC RPCs."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "src/core/lang.cpp").read_text()
start = source.index("static int lngCacheHasRoom(")
end = source.index("int lngGetGuiValue(void)", start)
cache = source[start:end]

harness = r"""
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

enum { MC_WAIT = 0, sceMcTypePS2 = 2, MC_FORMATTED = 1 };
static int clusters = 1000, cardResult = 0, lastPort = -1, queries = 0;
static int mcGetInfo(int port, int slot, int *type, int *space, int *format)
{
    assert(slot == 0);
    lastPort = port;
    queries++;
    *type = sceMcTypePS2;
    *space = clusters;
    *format = MC_FORMATTED;
    return 0;
}
static int mcSync(int mode, void *, int *result)
{
    assert(mode == MC_WAIT);
    *result = cardResult;
    return 1;
}
static void DelayThread(int) {}
enum { LNG_CACHE_FAILED = 0, LNG_CACHE_OK, LNG_CACHE_FONT_MISSING };
struct language_t { const char *filePath; const char *name; unsigned char sourcePriority; };
static language_t languages[] = {{"server/lang_Test.lng", "Test", 0}};
static int nLanguages = 1;
static char gBootDir[256] = "mass0:BOOT";
static const char *home = "mc0:OPL";
static const char *configGetHomePath() { return home; }
namespace host {
struct Ui { void lock() {} void unlock() {} };
static Ui &ui() { static Ui u; return u; }
}
static int syncs = 0, syncResult = 0;
static int syncPfs(const char *) { syncs++; return syncResult; }
static int failWrite = 0;
static int cacheWrite(int fd, const void *data, size_t size)
{
    if (failWrite == 2) {
        failWrite = 1;
        return write(fd, data, size > 7 ? 7 : size);
    }
    if (failWrite == 1) {
        errno = ENOSPC;
        return -1;
    }
    // Also prove that short positive writes are handled.
    return write(fd, data, size > 11 ? 11 : size);
}
#define write cacheWrite
""" + cache + r"""
#undef write
static void put(const char *path, const char *data)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0);
    assert(write(fd, data, strlen(data)) == (ssize_t)strlen(data));
    assert(close(fd) == 0);
}
static void same(const char *path, const char *data)
{
    int fd = open(path, O_RDONLY);
    assert(fd >= 0);
    assert(lngCacheMatches(fd, data, strlen(data)));
    close(fd);
}
int main()
{
    assert(mkdir("mc0:OPL", 0700) == 0);
    assert(mkdir("mc1:OPL", 0700) == 0);
    assert(mkdir("mass0:BOOT", 0700) == 0);
    const char *data = "a language file long enough for a partial write";
    put("source.lng", data);
    const char *mc = "mc0:OPL/";
    const char *other = "mass0:BOOT/";

    // Correct port, rounded clusters and a reserve that is not spent.
    clusters = 66;
    assert(!lngCacheHasRoom("mc1:OPL/", 1));
    assert(lastPort == 1);
    clusters = 67;
    assert(lngCacheHasRoom(mc, 1024));
    assert(!lngCacheHasRoom(mc, 1025));
    cardResult = -2;
    assert(!lngCacheHasRoom(mc, 1));
    cardResult = 0;

    clusters = 0;
    assert(lngCopyFile("source.lng", mc, "lang_Test.lng", 1024) == 0);
    assert(access("mc0:OPL/lang_Test.lng", F_OK) != 0);

    // A different existing file is never overwritten or removed, regardless of space.
    put("mc0:OPL/lang_Test.lng", "user-owned");
    assert(lngCopyFile("source.lng", mc, "lang_Test.lng", 1024) == 0);
    same("mc0:OPL/lang_Test.lng", "user-owned");
    put("mc0:OPL/lang_Test.lng", data);
    int oldQueries = queries;
    assert(lngCopyFile("source.lng", mc, "lang_Test.lng", 1024) == 1);
    assert(queries == oldQueries);

    // Case-insensitive names protect user data on cards as well as FAT.
    clusters = 1000;
    put("mc0:OPL/LANG_OTHER.LNG", "original");
    assert(lngCopyFile("source.lng", mc, "lang_Other.lng", 1024) == 0);
    same("mc0:OPL/LANG_OTHER.LNG", "original");
    assert(access("mc0:OPL/lang_Other.lng", F_OK) != 0);

    // Failure after a partial new write cleans up only the newly created file.
    failWrite = 2;
    assert(lngCopyFile("source.lng", mc, "lang_Partial.lng", 1024) == 0);
    assert(access("mc0:OPL/lang_Partial.lng", F_OK) != 0);
    same("mc0:OPL/lang_Test.lng", data);
    failWrite = 0;
    assert(lngCopyFile("source.lng", other, "lang_Test.lng", 1024) == 1);
    same("mass0:BOOT/lang_Test.lng", data);
    // On the internal drive a copy counts only once PFS has it on the disk.
    syncs = 0;
    syncResult = -5;
    assert(lngCopyFile("source.lng", other, "lang_Sync.lng", 1024) == 0 && syncs == 1);
    assert(access("mass0:BOOT/lang_Sync.lng", F_OK) != 0);
    syncResult = 0;
    assert(lngCopyFile("source.lng", mc, "font_Test.ttf", 1) == 0);
    assert(lngCopyFile("missing.ttf", mc, "font_Test.ttf", 1024) == -1);
    assert(access("mc0:OPL/font_Test.ttf", F_OK) != 0);

    // The full-card fallback is limited to a boot-scanned directory.
    assert(mkdir("server", 0700) == 0);
    put("server/lang_Test.lng", "new translation");
    home = "mc1:OPL";
    clusters = 0;
    // Boot already has a different user-owned file; don't replace it.
    assert(lngKeepLocalCopy(1, 1) == LNG_CACHE_FAILED);
    same("mass0:BOOT/lang_Test.lng", data);
    assert(unlink("mass0:BOOT/lang_Test.lng") == 0);
    assert(lngKeepLocalCopy(1, 1) == LNG_CACHE_OK);
    same("mass0:BOOT/lang_Test.lng", "new translation");
    assert(access("mc1:OPL/lang_Test.lng", F_OK) != 0);
    // A supplied oversized font should report partial success, not fail the language.
    int font = open("server/font_Test.ttf", O_WRONLY | O_CREAT, 0600);
    assert(font >= 0 && ftruncate(font, 1024 * 1024 + 1) == 0);
    close(font);
    assert(lngLocalCopyHasFont(1));
    assert(lngKeepLocalCopy(1, 0) == LNG_CACHE_OK);
    assert(lngKeepLocalCopy(1, 1) == LNG_CACHE_FONT_MISSING);
    assert(access("mass0:BOOT/font_Test.ttf", F_OK) != 0);
    assert(lngNeedsLocalCopy(1));
    languages[0].sourcePriority = 2;
    assert(!lngNeedsLocalCopy(1));
    assert(lngKeepLocalCopy(1, 1) == LNG_CACHE_OK);

    char path[] = "mc1:/OPL/lang_Test.lng";
    lngCacheNormalize(path);
    assert(!strcmp(path, "mc1:OPL/lang_Test.lng"));
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    p = Path(directory)
    (p / "cache.cpp").write_text(harness)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    str(p / "cache.cpp"), "-o", str(p / "cache")], check=True)
    subprocess.run([str(p / "cache")], cwd=p, check=True)

gui = (ROOT / "src/ui/guisettings.cpp").read_text()
assert "guiMsgBox(_l(_STR_LANG_CACHE_ASK), 1, NULL)" in gui
assert "_STR_LANG_CACHE_FAILED" in gui and "_STR_LANG_CACHE_FONT_MISSING" in gui
assert "lngCacheDir(gBootDir, dir, sizeof(dir))" in source

# When the Language page offers the copy: the real page over a stubbed dialog.
start = gui.index("static int guiLanguagePickPending;")
page = gui[start:gui.index("\n}\n", gui.index("static int guiSettingsShowLanguage(")) + 3]
offer = r"""
#include <assert.h>
#include <string.h>
enum { UICFG_LANG = 1, LAUNCH_OSD_DEFAULTS_BUTTON, UIID_BTN_CANCEL, UIID_BTN_OK, DIA_RESULT_INDEX, CONFIG_OPL,
       _STR_LANG_CACHE_ASK, _STR_LANG_CACHE_FONT_ASK, _STR_LANG_CACHE_FAILED, _STR_LANG_CACHE_FONT_MISSING,
       _STR_ERR_LOADING_LANGFILE, LNG_CACHE_FAILED, LNG_CACHE_OK, LNG_CACHE_FONT_MISSING, KEY_RIGHT = 100 };
#define CONFIG_OPL_LANGUAGE "language_text"
struct UIItem {};
struct config_set_t {};
static UIItem diaLanguageConfig[1];
static config_set_t opl;
static int active, picked, local, asked, copied, answer = 1; // the language in use, the page's pick
struct Shell {
    UIItem *compose(const UIItem **, int, void *, int, int, int) { return diaLanguageConfig; }
    void setActiveDialog(void *) {} void beginDialog(UIItem *) {} void endDialog() {} void markSavePending() {}
    int pageResult(int r) { return r; }
} gSettingsShell;
static int guiCancelKey() { return 1; } static int guiConfirmKey() { return 2; }
static int key; static int getKeyOn(int k) { return key == k; }
static void guiLock() {} static void guiUnlock() {}
static const char *names[] = {"English", "German", "French", NULL};
static char **lngGetGuiList() { return (char **)names; }
static const char **guiCopyNameList(const char **) { return names; } static void guiFreeNameList(const char **) {}
static int lngGetGuiValue() { return active; } static void lngHoldPick() {}
static void diaSetEnum(UIItem *, int, const char **) {} static void diaSetInt(UIItem *, int, int v) { picked = v; }
static void diaGetInt(UIItem *, int, int *v) { *v = picked; }
// What the visit does: step from the category list into the rows, step to a language (or step back), press Cross on it.
static int enter, pick = -1, confirm;
static int diaExecuteDialog(UIItem *, int, int, int (*updater)(int)) {
    key = 0; updater(0);
    if (enter) { key = enter; updater(0); }
    if (pick >= 0) { picked = pick; key = 0; updater(1); }
    if (confirm) { key = 2; updater(0); }
    return UIID_BTN_OK;
}
static void guiGameShowOSDLanguageConfig(int) {} static void menuReinitMainMenu() {}
static void applyConfig(int, int id, int) { active = id; }
static config_set_t *configGetByType(int) { return &opl; }
static void configSetStr(config_set_t *, const char *, const char *) {}
static int configGetStr(config_set_t *, const char *, const char **) { return 0; }
static int lngNeedsLocalCopy(int id) { return id > 0 && !local; }
static int lngLocalCopyHasFont(int) { return 0; }
static int lngKeepLocalCopy(int, int) { copied++; return LNG_CACHE_OK; }
static int _l(int id) { return id; }
static int guiMsgBox(int text, int, void *) { asked += text == _STR_LANG_CACHE_ASK; return answer; }
""" + page + r"""
static int visit(int in, int to, int press) {
    asked = 0; enter = in; pick = to; confirm = press; guiSettingsShowLanguage(); return asked;
}
int main() {
    // A language saved long ago and read from a server was never offered a copy: a visit to the page offers it, once.
    active = 1; answer = 0;
    assert(visit(0, -1, 0) == 0);              // only passed in the category list: no question
    assert(visit(KEY_RIGHT, -1, 0) == 1 && copied == 0);
    assert(visit(2, -1, 0) == 0);              // declined: a plain visit does not ask again
    assert(visit(2, 1, 1) == 1);               // picking it again does
    answer = 1;
    assert(visit(2, 2, 1) == 1 && active == 2 && copied == 1); // so does a new one
    local = 1;
    assert(visit(2, 1, 1) == 0 && visit(2, -1, 0) == 0);       // a language that is kept already is never asked about
    local = 0;
    assert(visit(2, 0, 1) == 0 && active == 0);                // nor is English
    return 0;
}
"""
with tempfile.TemporaryDirectory() as directory:
    p = Path(directory)
    (p / "offer.cpp").write_text(offer)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wno-unused-variable", str(p / "offer.cpp"), "-o", str(p / "offer")], check=True)
    subprocess.run([str(p / "offer")], check=True)
print("Language cache space, overwrite and failure checks passed")
