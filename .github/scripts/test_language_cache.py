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
assert "(langID != previousID || guiLanguagePickAccepted) && lngNeedsLocalCopy(langID)" in gui
assert "guiMsgBox(_l(_STR_LANG_CACHE_ASK), 1, NULL)" in gui
assert "_STR_LANG_CACHE_FAILED" in gui and "_STR_LANG_CACHE_FONT_MISSING" in gui
assert "lngCacheDir(gBootDir, dir, sizeof(dir))" in source
print("Language cache space, overwrite and failure checks passed")
