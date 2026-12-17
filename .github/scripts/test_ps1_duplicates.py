"""Interface > PS1 Duplicates (from RIPPS2 build 126): a PS1 game kept both as a POPSTARTER VCD and
as an Ember image shows once, as the one picked; Both (the default) keeps both rows.

Compiles ps1FillGameList with its twin filter from the production source over fake VCD and Ember
halves, then checks the setting's wiring: config key, default, settings row and list rebuild.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
CPP = (root / "src/sources/cuesupport.cpp").exists()


def read(c_path, cpp_path):
    return (root / (cpp_path if CPP else c_path)).read_text(encoding="utf-8")


def function(source, signature):
    start = source.index(signature)
    depth = 0
    for index in range(source.index("{", start), len(source)):
        depth += {"{": 1, "}": -1}.get(source[index], 0)
        if depth == 0:
            return source[start:index + 1]
    raise AssertionError(signature)


cue = read("src/cuesupport.c", "src/sources/cuesupport.cpp")
pieces = "\n".join(function(cue, sig) for sig in (
    "int cueIsCueEntry(", "static const char *ps1TwinKey(", "int ps1DropTwins(", "int ps1FillGameList("))
program = r'''
#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
typedef struct { char name[64]; char extension[8]; int ember; } base_game_info_t;
#define CUE_ROW_EXTENSION ".CUE"
enum { PS1_DUP_BOTH = 0, PS1_DUP_EMBER, PS1_DUP_POPSTARTER };
static int gPs1Duplicates, gAutosort, ps1ScanIncomplete;
#define LOG(...) ((void)0)
static int ps1RowCmp(const void *a, const void *b) { (void)a; (void)b; return 0; }
static void *memalign(int a, size_t n) { (void)a; return malloc(n); }
static const char *vcdNames[] = {"SLUS_005.94.Crash Bandicoot", "Spyro the Dragon", "Only VCD", "XX.SCUS_944.26.Ape Escape", "SLES_123.45-Medievil", "SLUS_00X.94.Weird", NULL};
static const char *cueNames[] = {"crash bandicoot", "Spyro the Dragon", "Only Ember", "Ape Escape", "MediEvil", "Weird", "SPYRO THE DRAGON", NULL};
static int half(const char **names, int ember, base_game_info_t **out) {
    int n = 0;
    while (names[n]) n++;
    *out = (base_game_info_t *)calloc(n, sizeof(**out));
    for (int i = 0; i < n; i++) { snprintf((*out)[i].name, sizeof((*out)[i].name), "%s", names[i]); (*out)[i].ember = ember; snprintf((*out)[i].extension, sizeof((*out)[i].extension), "%s", ember ? ".CUE" : ".VCD"); }
    return n;
}
static const char *vcdFrom, *cueFrom; /* the roots each half was read from */
static int vcdFillGameList(const char *p, base_game_info_t **out, int) { vcdFrom = p; return half(vcdNames, 0, out); }
static int cueFillGameListUnsorted(const char *p, base_game_info_t **out) { cueFrom = p; return half(cueNames, 1, out); }
int ps1FillGameList(const char *devPrefix, base_game_info_t **outGames, int previousCount, const char *cuePrefix = NULL, int knownPops = -1); // as cuesupport.h
static int has(base_game_info_t *rows, int n, const char *name, int ember) {
    for (int i = 0; i < n; i++)
        if (!strcmp(rows[i].name, name) && rows[i].ember == ember) return 1;
    return 0;
}
static int failAllocation;
static void *testCalloc(size_t n, size_t size) {
    if (failAllocation && --failAllocation == 0) return NULL;
    return calloc(n, size);
}
#define calloc testCalloc
''' + pieces + r'''
#undef calloc
int main(void) {
    base_game_info_t *rows = NULL;
    gPs1Duplicates = PS1_DUP_BOTH;
    int n = 0;
    assert((n = ps1FillGameList("mass0:/", &rows, n)) == 13);
    assert(!strcmp(vcdFrom, "mass0:/") && !strcmp(cueFrom, "mass0:/"));
    /* ETH's SMB Ember Share: the Ember half from smb1:, POPSTARTER's from the Share. */
    assert((n = ps1FillGameList("smb0:PS2\\", &rows, n, "smb1:")) == 13);
    assert(!strcmp(vcdFrom, "smb0:PS2\\") && !strcmp(cueFrom, "smb1:"));
    gPs1Duplicates = PS1_DUP_EMBER;
    for (int allocation = 1; allocation <= 2; ++allocation) {
        failAllocation = allocation;
        assert((n = ps1FillGameList("mass0:/", &rows, n)) == 13 && ps1ScanIncomplete);
    }
    assert((n = ps1FillGameList("mass0:/", &rows, n)) == 9 && !ps1ScanIncomplete);
    assert(has(rows, n, "Ape Escape", 1) && has(rows, n, "MediEvil", 1) && !has(rows, n, "XX.SCUS_944.26.Ape Escape", 0));
    assert(has(rows, n, "crash bandicoot", 1) && has(rows, n, "Spyro the Dragon", 1) && has(rows, n, "SPYRO THE DRAGON", 1));
    assert(has(rows, n, "Only VCD", 0) && has(rows, n, "Only Ember", 1));
    assert(!has(rows, n, "SLUS_005.94.Crash Bandicoot", 0));
    /* Not a disc ID ("00X" is not three digits): the name is kept whole, so no twin. */
    assert(has(rows, n, "SLUS_00X.94.Weird", 0) && has(rows, n, "Weird", 1));
    gPs1Duplicates = PS1_DUP_POPSTARTER;
    assert((n = ps1FillGameList("mass0:/", &rows, n)) == 8);
    assert(has(rows, n, "XX.SCUS_944.26.Ape Escape", 0) && has(rows, n, "SLES_123.45-Medievil", 0) && !has(rows, n, "MediEvil", 1));
    assert(has(rows, n, "SLUS_005.94.Crash Bandicoot", 0) && has(rows, n, "Spyro the Dragon", 0));
    /* Every Ember copy of a VCD goes, not only the first. */
    assert(!has(rows, n, "Spyro the Dragon", 1) && !has(rows, n, "SPYRO THE DRAGON", 1));
    assert(has(rows, n, "Only VCD", 0) && has(rows, n, "Only Ember", 1));
    assert(!has(rows, n, "crash bandicoot", 1));
    assert(has(rows, n, "SLUS_00X.94.Weird", 0) && has(rows, n, "Weird", 1));
    free(rows);

    /* The HDD list keeps each row's partition in a parallel array: it moves with its row. */
    base_game_info_t hdd[3] = {{"SLUS_005.94.Crash Bandicoot", ".VCD", 0}, {"Only VCD", ".VCD", 0}, {"Crash Bandicoot", ".CUE", 1}};
    char parts[3][33] = {"__.POPS", "__.POPS1", "__.EMBER"};
    failAllocation = 1;
    assert(ps1DropTwins(hdd, parts, sizeof(parts[0]), 2, 1, PS1_DUP_EMBER) == -1);
    assert(!strcmp(hdd[0].name, "SLUS_005.94.Crash Bandicoot") && !strcmp(parts[0], "__.POPS"));
    assert(ps1DropTwins(hdd, parts, sizeof(parts[0]), 2, 1, PS1_DUP_EMBER) == 2);
    assert(!strcmp(hdd[0].name, "Only VCD") && !strcmp(parts[0], "__.POPS1"));
    assert(!strcmp(hdd[1].name, "Crash Bandicoot") && !strcmp(parts[1], "__.EMBER"));
    assert(cueIsCueEntry(&hdd[1]) && hdd[1].ember == 1);
    // Large mixed libraries, many-to-many twins, stable order and parallel metadata.
    const int halfCount = 2048;
    const int total = 2 * halfCount;
    auto *large = (base_game_info_t *)calloc(total, sizeof(base_game_info_t));
    auto *original = (base_game_info_t *)calloc(total, sizeof(base_game_info_t));
    auto *tags = (int *)calloc(total, sizeof(int));
    assert(large && original && tags);
    for (int i = 0; i < halfCount; i++) {
        snprintf(original[i].name, sizeof(original[i].name), "XX.SLUS_005.94.Title%04d", i / 2);
        snprintf(original[halfCount + i].name, sizeof(original[i].name), "title%04d", 512 + i / 2);
    }
    for (int prefer = PS1_DUP_BOTH; prefer <= PS1_DUP_POPSTARTER; prefer++) {
        memcpy(large, original, total * sizeof(*large));
        for (int i = 0; i < total; i++) tags[i] = i;
        int count = ps1DropTwins(large, tags, sizeof(*tags), halfCount, halfCount, prefer);
        int out = 0;
        for (int i = 0; i < total; i++) {
            bool drop = (prefer == PS1_DUP_EMBER && i >= 1024 && i < halfCount) ||
                        (prefer == PS1_DUP_POPSTARTER && i >= halfCount && i < halfCount + 1024);
            if (drop) continue;
            assert(out < count && tags[out] == i);
            assert(!strcmp(large[out].name, original[i].name));
            out++;
        }
        assert(out == count);
    }
    free(tags);
    free(original);
    free(large);
    puts("PASS: PS1 Duplicates keeps both, the Ember twin or the VCD twin; a POPSTARTER prefix, a real disc ID and case are ignored");
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix="ps1dup-") as tmp:
    src, exe = Path(tmp) / "t.cpp", Path(tmp) / "t"
    src.write_text(program, encoding="utf-8")
    subprocess.run(["c++", "-std=gnu++17", "-Wall", "-Werror", "-x", "c++", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

if CPP:  # one settings table loads and saves every key
    table = (root / "src/core/settings.cpp").read_text(encoding="utf-8")
    assert "intSetting(CONFIG_OPL_PS1_DUPLICATES, &gPs1Duplicates, PS1_DUP_BOTH)" in table, "saved, default Both"
else:
    opl = read("src/opl.c", "src/app/opl.cpp")
    assert "CONFIG_OPL_PS1_DUPLICATES, &gPs1Duplicates" in opl and "CONFIG_OPL_PS1_DUPLICATES, gPs1Duplicates" in opl
    assert re.search(r"gPs1Duplicates = PS1_DUP_BOTH;", opl), "default keeps both rows"
assert '"ps1_duplicates"' in (root / "include/config.h").read_text(encoding="utf-8")
gui = read("src/gui.c", "src/ui/guisettings.cpp")
assert "diaGetInt(ui, UICFG_PS1_DUPLICATES, &gPs1Duplicates)" in gui
assert "previousPs1Dup != gPs1Duplicates" in gui, "a change rebuilds the lists"
assert re.search(r"if \(previousPs1Dup != gPs1Duplicates\)\s*hddVcdInvalidateCache\(\);", gui), "and rescans the cached HDD list"
hdd = read("src/hddsupport.c", "src/sources/hddsupport.cpp")
assert "int ps1Duplicates = gPs1Duplicates;" in hdd, "HDD reads the setting once per build"
assert "ps1DropTwins(newGames, newParts, sizeof(*newParts), vcdRows, total - vcdRows, ps1Duplicates)" in hdd, "HDD honours it"
base = (root / ("lng/tmpl/_base.yml" if CPP else "lng_tmpl/_base.yml")).read_text(encoding="utf-8")
for label in ("PS1_DUPLICATES", "HINT_PS1_DUPLICATES", "PS1_DUPLICATES_BOTH"):
    assert "label: " + label + "\n" in base, label
print("PASS: PS1 Duplicates is saved, defaults to Both, and rebuilds the lists when changed")


# Exercise the production filesystem cache with real files and a counted fake scanner.
cache = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <utime.h>
typedef unsigned int u32;
typedef struct { char name[161], startup[161], extension[5]; unsigned char parts, media, format, vcdFolder; u32 sizeMB; } base_game_info_t;
enum { GAME_FORMAT_ISO = 2, CUE_IMAGE_CUE = 1, CUE_IMAGE_EXE, CUE_IMAGE_BIN, CUE_IMAGE_PENDING, PS1_ROW_CUE = 1 };
#define POPS_FOLDER "POPS"
static int gVcdFirstDiscOnly, gAutosort, gVcdHideGameId, gPs1Duplicates, gGameListCache = 1;
static int ps1ScanIncomplete, scans, incomplete, scanCount = 2, failScan, flipFilter;
void ps1CacheFiltersChanged(void);
static void *memalign(int, size_t n) { return malloc(n); }
// On the console close() answers the IOP's own descriptor (2 or more) when it worked.
static int consoleClose(int fd) { return close(fd) < 0 ? -1 : 2; }
#define close consoleClose
static int cueIsCueEntry(const base_game_info_t *r) { return !strcmp(r->extension, ".CUE"); }
static int cueNameLaunchable(const char *name) { return *name && !strpbrk(name, ":/\\"); }
static struct {
    int notes;
    char vcdDir[256];
    void noteScanDir(const char *, const char *dir, int kind = 0) {
        notes++;
        if (!kind) snprintf(vcdDir, sizeof(vcdDir), "%s", dir);
    }
} gVcdSupport;
static int scan(base_game_info_t **out, int emberOnly) {
    scans++;
    ps1ScanIncomplete = incomplete;
    if (flipFilter) {
        gVcdFirstDiscOnly = !gVcdFirstDiscOnly;
        ps1CacheFiltersChanged();
        gVcdFirstDiscOnly = !gVcdFirstDiscOnly;
        ps1CacheFiltersChanged();
    }
    if (failScan) return -1;
    free(*out);
    *out = scanCount ? (base_game_info_t *)calloc(scanCount, sizeof(**out)) : NULL;
    for (int i = 0; i < scanCount; i++) {
        base_game_info_t &row = (*out)[i];
        snprintf(row.name, sizeof(row.name), "Title%d", i);
        strcpy(row.startup, row.name);
        strcpy(row.extension, i || emberOnly ? ".CUE" : ".VCD");
        row.parts = 1;
        row.format = GAME_FORMAT_ISO;
        row.media = i || emberOnly ? CUE_IMAGE_PENDING : 0;
        row.vcdFolder = i || emberOnly ? 0 : 3;
    }
    return scanCount;
}
static int cueFillGameList(const char *, base_game_info_t **out) { return scan(out, 1); }
static int ps1FillGameList(const char *, base_game_info_t **out, int, const char *, int) { return scan(out, 0); }
''' + cue[cue.index('// Filesystem counterpart'):] + r'''
int main(int argc, char **argv) {
    assert(argc == 2);
    char root[256], path[256], want[256];
    snprintf(root, sizeof(root), "%s/", argv[1]);
    snprintf(path, sizeof(path), "%s/ps1games.bin", argv[1]);
    snprintf(want, sizeof(want), "%s/POPS2", argv[1]);
    base_game_info_t *rows = NULL;
    assert(ps1ReadCachedList(root, &rows, 0, 0, 0, 0, 0, NULL, -1) == 2 && scans == 1);
    free(rows); rows = NULL;
    // New session/page: no scanner calls; reconstructed metadata and folder identity.
    assert(ps1ReadCachedList(root, &rows, 0, 1, 0, 0, 0, NULL, -1) == 2 && scans == 1);
    assert(rows[0].vcdFolder == 3 && rows[1].media == CUE_IMAGE_PENDING);
    assert(gVcdSupport.notes == 2 && !strcmp(gVcdSupport.vcdDir, want));
    assert(!ps1ScanIncomplete);
    // Subsequent refresh uses the scanner and replaces the cache.
    scanCount = 1;
    assert(ps1ReadCachedList(root, &rows, 2, 1, 0, 0, 0, NULL, -1) == 1 && scans == 2);
    free(rows); rows = NULL;
    // Incomplete scan never replaces the complete cache.
    incomplete = 1;
    scanCount = 2;
    assert(ps1ReadCachedList(root, &rows, 0, 1, 0, 0, 0, NULL, -1) == 2 && scans == 3);
    free(rows); rows = NULL;
    incomplete = 0;
    assert(ps1ReadCachedList(root, &rows, 0, 2, 0, 0, 0, NULL, -1) == 1 && scans == 3);
    free(rows); rows = NULL;
    // Read-only and split-share scans cannot replace the saved cache.
    assert(ps1ReadCachedList(root, &rows, 0, 2, 0, 1, 0, NULL, -1) == 2 && scans == 4);
    free(rows); rows = NULL;
    assert(ps1ReadCachedList(root, &rows, 0, 3, 0, 0, 0, "smb1:", -1) == 2 && scans == 5);
    free(rows); rows = NULL;
    assert(ps1ReadCachedList(root, &rows, 0, 4, 0, 0, 0, NULL, -1) == 1 && scans == 5);
    free(rows); rows = NULL;
    // A different filter signature must force a real scan.
    gVcdFirstDiscOnly = 1;
    assert(ps1ReadCachedList(root, &rows, 0, 5, 0, 0, 0, NULL, -1) == 2 && scans == 6);
    free(rows); rows = NULL;
    // Truncated file and wrong core are not accepted.
    FILE *file = fopen(path, "wb"); assert(file); fputs("bad", file); fclose(file);
    assert(ps1ReadCachedList(root, &rows, 0, 6, 0, 0, 0, NULL, -1) == 2 && scans == 7);
    free(rows); rows = NULL;
    assert(ps1ReadCachedList(root, &rows, 0, 7, 0, 0, 1, NULL, -1) == 2 && scans == 8);
    assert(cueIsCueEntry(&rows[0]));
    free(rows); rows = NULL;
    gGameListCache = 0;
    assert(ps1ReadCachedList(root, &rows, 0, 8, 0, 0, 0, NULL, -1) == 2 && scans == 9);
    free(rows); rows = NULL;
    gGameListCache = 1;
    scanCount = 0;
    assert(ps1ReadCachedList(root, &rows, 0, 7, 0, 0, 1, NULL, -1) == 0 && scans == 10);
    assert(fopen(path, "rb") == NULL);
    // A disconnected first attempt must not consume the saved-list opportunity.
    scanCount = 2;
    assert(ps1ReadCachedList(root, &rows, 0, 9, 0, 0, 0, NULL, -1) == 2 && scans == 11);
    free(rows); rows = NULL;
    failScan = 1;
    assert(ps1ReadCachedList(root, &rows, 0, 10, -1, 0, 0, NULL, -1) == -1 && scans == 12);
    failScan = 0;
    assert(ps1ReadCachedList(root, &rows, 0, 10, 0, 0, 0, NULL, -1) == 2 && scans == 12);
    assert(ps1ReadCachedList(root, &rows, 2, 10, 0, 0, 0, NULL, -1) == 2 && scans == 13);
    // Mark the existing snapshot, then prove an identical scan does not rewrite it.
    struct utimbuf stamp = {123456789, 123456789};
    struct stat st;
    assert(utime(path, &stamp) == 0);
    assert(ps1ReadCachedList(root, &rows, 2, 10, 0, 0, 0, NULL, -1) == 2 && scans == 14);
    assert(stat(path, &st) == 0 && st.st_mtime == stamp.modtime);

    // Corrupt an ordinary character without changing the file size or header.
    // The checksum must reject it and a complete fallback scan must repair it.
    file = fopen(path, "r+b"); assert(file);
    assert(fseek(file, sizeof(Ps1CacheHeader), SEEK_SET) == 0);
    assert(fputc('X', file) != EOF); assert(fclose(file) == 0);
    free(rows); rows = NULL;
    assert(ps1ReadCachedList(root, &rows, 0, 11, 0, 0, 0, NULL, -1) == 2 && scans == 15);
    assert(!strcmp(rows[0].name, "Title0"));
    free(rows); rows = NULL;
    assert(ps1ReadCachedList(root, &rows, 0, 12, 0, 0, 0, NULL, -1) == 2 && scans == 15);
    free(rows); rows = NULL;
    // SELECT while offline retires first-read eligibility, unlike an automatic retry.
    ps1CacheForceRefresh(13);
    failScan = 1;
    assert(ps1ReadCachedList(root, &rows, 0, 13, -1, 0, 0, NULL, -1) == -1 && scans == 16);
    failScan = 0; scanCount = 1;
    assert(ps1ReadCachedList(root, &rows, 0, 13, 0, 0, 0, NULL, -1) == 1 && scans == 17);
    free(rows); rows = NULL;
    // An ABA filter change during enumeration cannot overwrite the valid snapshot.
    flipFilter = 1; scanCount = 2;
    assert(ps1ReadCachedList(root, &rows, 0, 13, 0, 0, 0, NULL, -1) == 2 && scans == 18);
    flipFilter = 0;
    free(rows); rows = NULL;
    assert(ps1ReadCachedList(root, &rows, 0, 14, 0, 0, 0, NULL, -1) == 1 && scans == 18);
    free(rows); rows = NULL;
    // Force a live scan over a damaged body with the original header still intact.
    file = fopen(path, "r+b"); assert(file);
    assert(fseek(file, sizeof(Ps1CacheHeader), SEEK_SET) == 0);
    assert(fputc('X', file) != EOF); assert(fclose(file) == 0);
    scanCount = 1;
    ps1CacheForceRefresh(15);
    assert(ps1ReadCachedList(root, &rows, 0, 15, 0, 0, 0, NULL, -1) == 1 && scans == 19);
    free(rows); rows = NULL;
    assert(ps1ReadCachedList(root, &rows, 0, 16, 0, 0, 0, NULL, -1) == 1 && scans == 19);
    assert(!strcmp(rows[0].name, "Title0"));
    free(rows);
    puts("PASS: PS1 cache first read, explicit offline refresh, filter generation, read-only, corruption, unchanged writes and reconnect");
}
'''
with tempfile.TemporaryDirectory(prefix="ps1cache-") as tmp:
    src, exe = Path(tmp) / "cache.cpp", Path(tmp) / "cache"
    src.write_text(cache, encoding="utf-8")
    subprocess.run(["c++", "-std=gnu++17", "-Wall", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe), tmp], check=True)
