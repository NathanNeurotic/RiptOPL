"""PNG artwork discovery, retaining RIPPS2 case-insensitive names and OPL Manager aliases.
JPEG-only artwork is ignored, including archive members.
"""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
tex = (root / 'src/gfx/textures.cpp').read_text()


def function(source, signature):
    pos = source.index(signature)
    start = source.index('{', pos)
    depth = 0
    for i in range(start, len(source)):
        if source[i] == '{':
            depth += 1
        elif source[i] == '}':
            depth -= 1
            if depth == 0:
                return source[pos:i + 1]
    raise AssertionError('unterminated ' + signature)


with tempfile.TemporaryDirectory(prefix='ripps2-art-') as temp:
    t = Path(temp)
    (t / 'include').mkdir()
    for h in ('artindex.h', 'artindexint.h'):
        shutil.copy(root / 'include' / h, t / 'include' / h)
    (t / 'include/opl.h').write_text('')
    (t / 'include/ioman.h').write_text('#define LOG(...) ((void)0)\n')
    (t / 'kernel.h').write_text(r'''
#include <dirent.h>
#include <time.h>
static inline int GetThreadId(void) { return 7; }
static inline void DIntr(void) {}
static inline void EIntr(void) {}
extern int sweeps, readsCount, abortAfterReads, clockCalls;
extern volatile int abortFlag;
extern bool invalidateDuringSweep, slowSweep;
void artIndexInvalidate();
static inline clock_t artTestClock(void) {
    if (!slowSweep)
        return (clock_t)0;
    return (++clockCalls == 1) ? (clock_t)0 : (clock_t)(2000ULL * CLOCKS_PER_SEC / 1000ULL);
}
static inline DIR *artTestOpen(const char *path) {
    ++sweeps;
    readsCount = 0;
    const char *colon = strchr(path, ':'); /* massN: and pfs0: all read the one folder here */
    return opendir(colon != NULL ? colon + 1 : path);
}
static inline dirent *artTestRead(DIR *dir) {
    ++readsCount;
    if (invalidateDuringSweep) {
        invalidateDuringSweep = false;
        artIndexInvalidate();
    }
    if (abortAfterReads > 0 && readsCount >= abortAfterReads) {
        abortFlag = 1;
    }
    return readdir(dir);
}
#define clock artTestClock
#define opendir artTestOpen
#define readdir artTestRead
''')
    art = t / 'ART'
    art.mkdir()
    for name in ('Slus_123.45_cov.PNG', 'SLUS_111.11_COV.jpg', 'SLUS_999.99_COV.jpg', 'SLUS_999.99_COV.png', 'SLES_500.00_BG_00.jpeg',
                 'SCUS_111.11_COV.txt', 'SCUS_222.22_COV.png.bak', 'readme.txt', 'Slus_123.45_Bgm.OGG'):
        (art / name).write_text('x')
    slow = t / 'SLOW'
    slow.mkdir()
    for idx in range(70):
        (slow / f'GAME_{idx:03d}_COV.png').write_text('x')
    (t / 'main.cpp').write_text(r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "include/artindex.h"
int sweeps, readsCount, abortAfterReads, clockCalls;
volatile int abortFlag;
bool invalidateDuringSweep, slowSweep;
int main(void) {
    char out[256];
    const char *absentBgm = "ART/SLUS_000.00_BGM.ogg";
    artIndexSetOwnerThread(7);
    assert(artIndexMayExistCached(absentBgm) == 1 && sweeps == 0);
    assert(artIndexFindPicture("ART/SLUS_123.45_COV", out, sizeof(out)) == 1 && !strcmp(out, "ART/Slus_123.45_cov.PNG"));
    assert(artIndexFindPicture("ART/SLUS_999.99_COV", out, sizeof(out)) == 1 && !strcmp(out, "ART/SLUS_999.99_COV.png"));
    assert(artIndexFindPicture("ART/sles_500.00_bg_00", out, sizeof(out)) == 0);
    assert(artIndexFindPicture("ART/SLUS_111.11_COV", out, sizeof(out)) == 0);
    assert(artIndexFindPicture("ART/SCUS_111.11_COV", out, sizeof(out)) == 0);  /* not a picture */
    assert(artIndexFindPicture("ART/SCUS_222.22_COV", out, sizeof(out)) == 0);  /* .png.bak is not .png */
    assert(artIndexFindPicture("ART/SLUS_000.00_COV", out, sizeof(out)) == 0);  /* absent, from RAM */
    assert(artIndexMayExist("ART/slus_999.99_cov.JPG") == 1);                   /* the hash index still answers */
    assert(artIndexFindPicture("smb0:ART/SLUS_123.45_COV", out, sizeof(out)) == -1);
    assert(artIndexFindPicture("udpfs:ART/SLUS_123.45_COV", out, sizeof(out)) == -1);
    const int mmceBefore = sweeps;  /* MMCE: never listed over SIO2, every probe opens the file */
    assert(artIndexFindPicture("mmce0:ART/SLUS_123.45_COV", out, sizeof(out)) == -1);
    assert(artIndexMayExist("mmce1:/ART/SLUS_000.00_COV.png") == 1 && sweeps == mmceBefore);
    assert(artIndexFindPicture("NOPE/SLUS_123.45_COV", out, sizeof(out)) == -1); /* cannot list: don't know */
    artIndexSetOwnerThread(8);
    assert(artIndexFindPicture("ART/SLUS_123.45_COV", out, sizeof(out)) == -1); /* wrong thread */
    const int before = sweeps;
    assert(artIndexMayExistCached("ART/SLUS_123.45_BGM.ogg") == 1);
    assert(artIndexMayExistCached(absentBgm) == 0 && sweeps == before);
    artIndexInvalidate();
    assert(artIndexMayExistCached(absentBgm) == 1 && sweeps == before);
    artIndexSetOwnerThread(7);
    invalidateDuringSweep = true;
    assert(artIndexMayExist(absentBgm) == 1 && sweeps == before + 1);
    assert(artIndexMayExistCached(absentBgm) == 1 && sweeps == before + 1);
    assert(artIndexMayExist(absentBgm) == 0 && sweeps == before + 2);
    const int massBefore = sweeps;
    assert(artIndexMayExist("mass0:ART/SLUS_123.45_COV.png") == 1 && sweeps == massBefore + 1);
    assert(artIndexMayExist("mass0:ART/SLUS_000.00_COV.png") == 0 && sweeps == massBefore + 1);
    assert(artIndexMayExistCached("mass0:ART/SLUS_000.00_BGM.ogg") == 0 && sweeps == massBefore + 1);
    assert(artIndexFindPicture("mass0:ART/SLUS_123.45_COV", out, sizeof(out)) == -1);
    /* A BDM hotplug drops the BDM listings and keeps every other device's. */
    assert(artIndexMayExistCached(absentBgm) == 0);
    artIndexInvalidateDevice("mass");
    assert(artIndexMayExistCached("mass0:ART/SLUS_000.00_BGM.ogg") == 1);
    assert(artIndexMayExistCached(absentBgm) == 0);
    const int afterScoped = sweeps;
    assert(artIndexMayExist("mass0:ART/SLUS_000.00_COV.png") == 0 && sweeps == afterScoped + 1);
    assert(artIndexMayExist(absentBgm) == 0 && sweeps == afterScoped + 1);

    /* Abort flag stops a sweep early without counting a failure or keeping an unusable slot. */
    unsigned int failedBefore = 0;
    artIndexDebug(nullptr, nullptr, &failedBefore);
    artIndexSetAbortFlag(&abortFlag);
    abortAfterReads = 2;
    const int abortSweeps = sweeps;
    assert(artIndexMayExist("SLOW/MISSING.png") == 1 && sweeps == abortSweeps + 1 && readsCount == 2);
    unsigned int failedAfterAbort = 0;
    artIndexDebug(nullptr, nullptr, &failedAfterAbort);
    assert(failedAfterAbort == failedBefore);
    abortAfterReads = 0;
    abortFlag = 0;
    artIndexSetAbortFlag(nullptr);

    /* However long it takes, a listing is finished. It reads what one missing name reads, plus a call per file, so a
       folder that is slow to list is one where every missing picture costs seconds. */
    slowSweep = true;
    const int slowSweeps = sweeps;
    assert(artIndexMayExist("mass0:SLOW/MISSING.png") == 0 && sweeps == slowSweeps + 1);
    assert(artIndexMayExist("mass0:SLOW/OTHER.png") == 0 && artIndexMayExist("mass0:SLOW/GAME_001_COV.png") == 1);
    assert(artIndexMayExist("SLOW/MISSING.png") == 0 && sweeps == slowSweeps + 2);
    unsigned int failedSlow = 0;
    artIndexDebug(nullptr, nullptr, &failedSlow);
    assert(failedSlow == failedBefore);
    slowSweep = false;

    /* A folder listed after a hotplug takes a slot the hotplug emptied, not another device's listing. */
    const char *const bdm[] = {"mass0:ART/NO.png", "mass1:ART/NO.png", "mass2:ART/NO.png", "mass3:ART/NO.png",
                               "mass4:ART/NO.png", "mass5:ART/NO.png", "mass6:ART/NO.png"};
    const char *const hdd = "pfs0:ART/NO.png";
    artIndexInvalidate();
    assert(artIndexMayExist(hdd) == 0);
    for (const char *path : bdm)
        assert(artIndexMayExist(path) == 0);
    int held = 0;
    artIndexDebug(&held, nullptr, nullptr);
    assert(held == 8); /* every slot is taken, the HDD's first */
    artIndexInvalidateDevice("mass");
    assert(artIndexMayExist(bdm[0]) == 0);
    int listed = sweeps;
    assert(artIndexMayExist(hdd) == 0 && sweeps == listed);
    /* The same for a slot an aborted sweep left empty. */
    for (int i = 1; i < 6; i++)
        assert(artIndexMayExist(bdm[i]) == 0);
    artIndexSetAbortFlag(&abortFlag);
    abortAfterReads = 2;
    assert(artIndexMayExist("mass6:SLOW/NO.png") == 1);
    abortAfterReads = 0;
    abortFlag = 0;
    artIndexSetAbortFlag(nullptr);
    assert(artIndexMayExist(bdm[6]) == 0);
    listed = sweeps;
    assert(artIndexMayExist(hdd) == 0 && sweeps == listed);
    /* With no empty slot the next in turn is replaced. */
    assert(artIndexMayExist("mass7:ART/NO.png") == 0 && sweeps == listed + 1);
    for (const char *path : bdm)
        assert(artIndexMayExist(path) == 0 && sweeps == listed + 1);
    assert(artIndexMayExist(hdd) == 0 && sweeps == listed + 2);

    /* MMCE is never listed, but what the card itself said is not there is remembered, name by name. */
    artIndexInvalidate();
    const char *const gone = "mmce0:/ART/SLUS_000.00_BG.png";
    const auto asks = [](const char *path) { return artIndexMayExist(path) == 1 && artIndexMayExistCached(path) == 1; };
    const auto known = [](const char *path) { return artIndexMayExist(path) == 0 && artIndexMayExistCached(path) == 0; };
    assert(asks(gone));
    artIndexNoteAbsent(gone);
    assert(known(gone) && known("mmce0:/ART/slus_000.00_bg.PNG"));      /* the card ignores letter case */
    assert(asks("mmce1:/ART/SLUS_000.00_BG.png") && asks("mmce0:/ART/SLUS_000.00_COV.png"));
    artIndexInvalidateDevice("mass");
    assert(known(gone));                                                /* a USB hotplug says nothing about the card */
    artIndexInvalidateDevice("mmce");
    assert(asks(gone));                                                 /* a card came back: ask it again */
    artIndexNoteAbsent(gone);
    artIndexInvalidate();
    assert(asks(gone));                                                 /* Refresh, or a settings apply */
    /* Only there: the others answer from a listing, and a share answers one open fast. */
    const char *const unkept[] = {"smb0:ART/NO.png", "udpfs:ART/NO.png", "NOPE/NO.png", nullptr};
    for (const char *path : unkept) {
        artIndexNoteAbsent(path);
        assert(asks(path));
    }
    /* More names than it holds: the older ones are asked for again, and a name never noted is never "absent". */
    char name[64];
    int remembered = 0;
    const int unlisted = sweeps;
    for (int i = 0; i < 6000; i++) {
        snprintf(name, sizeof(name), "mmce0:/ART/GAME_%04d_COV.png", i);
        artIndexNoteAbsent(name);
        assert(known(name));
    }
    for (int i = 0; i < 6000; i++) {
        snprintf(name, sizeof(name), "mmce0:/ART/GAME_%04d_COV.png", i);
        remembered += known(name);
        snprintf(name, sizeof(name), "mmce0:/ART/OTHER_%04d_COV.png", i);
        assert(asks(name));
    }
    assert(remembered >= 1500 && remembered < 6000 && sweeps == unlisted);
    artIndexNoteAbsent(gone);
    artIndexSetOwnerThread(8);
    assert(artIndexMayExist(gone) == 1 && artIndexMayExistCached(gone) == 0); /* a theme load always looks */

    /* Paused mass* sweep resumes in place via pumpPending instead of restarting from entry 0,
       and hasValidDir tracks completion. */
    artIndexSetOwnerThread(7);
    artIndexInvalidate();
    artIndexSetAbortFlag(&abortFlag);
    abortAfterReads = 2;
    const int resumeSweeps = sweeps;
    assert(artIndexHasValidDir("mass0:SLOW") == 0);
    assert(artIndexMayExist("mass0:SLOW/MISSING.png") == 1 && sweeps == resumeSweeps + 1);
    assert(artIndexHasPending() == 1 && artIndexHasValidDir("mass0:SLOW") == 0);
    abortAfterReads = 0;
    abortFlag = 0;
    artIndexSetAbortFlag(nullptr);
    while (artIndexPumpPending(16))
        ;
    assert(artIndexHasPending() == 0 && artIndexHasValidDir("mass0:SLOW") == 1 && sweeps == resumeSweeps + 1);
    assert(artIndexMayExistCached("mass0:SLOW/MISSING.png") == 0);
    assert(artIndexMayExistCached("mass0:SLOW/GAME_001_COV.png") == 1);

    /* Hard abort stops pumpPending mid-batch and discards pending state cleanly. */
    artIndexInvalidate();
    volatile int hardAbort = 0;
    artIndexSetHardAbortFlag(&hardAbort);
    artIndexSetAbortFlag(&abortFlag);
    abortAfterReads = 2;
    assert(artIndexMayExist("mass0:SLOW/MISSING.png") == 1);
    assert(artIndexHasPending() == 1 && artIndexPendingBusy() == 1);
    abortAfterReads = 0;
    abortFlag = 0;
    hardAbort = 1;
    assert(artIndexPumpPending(64) == 0);
    assert(artIndexHasPending() == 0 && artIndexPendingBusy() == 0 && artIndexHasValidDir("mass0:SLOW") == 0);
    hardAbort = 0;
    artIndexSetHardAbortFlag(nullptr);

    /* Requesting discard from another caller clears pending work on next pump/abort so pendingBusy drops to 0. */
    abortAfterReads = 2;
    assert(artIndexMayExist("mass0:SLOW/MISSING.png") == 1);
    assert(artIndexHasPending() == 1 && artIndexPendingBusy() == 1);
    abortAfterReads = 0;
    abortFlag = 0;
    artIndexRequestDiscardPending();
    assert(artIndexCancelPendingRequested() == 1);
    assert(artIndexPumpPending(64) == 0);
    assert(artIndexHasPending() == 0 && artIndexPendingBusy() == 0 && artIndexCancelPendingRequested() == 0);
    artIndexSetAbortFlag(nullptr);
    return 0;
}
''')
    exe = t / 'artindex.exe'
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-I', str(t), str(t / 'main.cpp'),
                    str(root / 'src/gfx/artindex.cpp'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], cwd=temp, check=True)
    # The real lookup on the real index, over one ART folder: what missing covers cost on a listed device.
    (t / 'cold.cpp').write_text(r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "include/artindex.h"
#define ERR_BAD_FILE -1
#define ERR_LOAD_ABORTED -8
int sweeps, readsCount, abortAfterReads, clockCalls;
volatile int abortFlag;
bool invalidateDuringSweep, slowSweep;
struct GSTEXTURE {};
static int opens;
static bool texLoadAbortRequested() { return abortFlag != 0; }
static int texLoad(GSTEXTURE *, const char *path) {
    ++opens;
    FILE *file = fopen(strchr(path, ':') + 1, "r");
    if (file == NULL)
        return ERR_BAD_FILE;
    fclose(file);
    return 0;
}
''' + function(tex, 'static int texFindArt(') + r'''
static int ask(const char *stem) { return texFindArt(nullptr, stem, !strncmp(stem, "mass", 4) || !strncmp(stem, "mmce", 4)); }
static int cost() { const int both = opens * 100 + sweeps; opens = sweeps = 0; return both; }
int main(void) {
    char stem[64];
    artIndexSetOwnerThread(7);
    artIndexSetAbortFlag(&abortFlag);
    /* A cover that is there is read at once, however cold the folder. */
    assert(ask("mass0:ART/SLUS_999.99_COV") == 0 && cost() == 100);
    /* The first that is not there costs its own open and the one listing. No later one touches the device. */
    assert(ask("mass0:ART/SLUS_000.00_COV") == ERR_BAD_FILE && cost() == 101);
    for (int i = 1; i < 60; i++) {
        snprintf(stem, sizeof(stem), "mass0:ART/SLUS_000.%02d_%s", i, i & 1 ? "COV" : "ICO");
        assert(ask(stem) == ERR_BAD_FILE);
    }
    assert(cost() == 0);
    assert(ask("mass0:ART/SLUS_999.99_COV") == 0 && cost() == 100);
    /* An icon can be the first to find out, and each device has its own folder. */
    assert(ask("mass1:ART/SLUS_000.00_ICO") == ERR_BAD_FILE && cost() == 101);
    assert(ask("mass1:ART/SLUS_000.01_COV") == ERR_BAD_FILE && cost() == 0);
    /* A scroll abort pauses the mass* listing and resumes it on the next miss without calling opendir again. */
    artIndexInvalidateDevice("mass");
    abortAfterReads = 2;
    assert(ask("mass0:ART/SLUS_000.00_COV") == ERR_BAD_FILE && cost() == 101);
    abortAfterReads = 0;
    abortFlag = 0;
    assert(ask("mass0:ART/SLUS_000.01_COV") == ERR_BAD_FILE && cost() == 100);
    assert(ask("mass0:ART/SLUS_000.02_COV") == ERR_BAD_FILE && cost() == 0);
    /* A cold BG/COV on mass* opens directly with zero extra I/O, and schedules background indexing. */
    artIndexInvalidateDevice("mass");
    assert(ask("mass0:ART/SLUS_999.99_COV") == 0 && cost() == 100);
    assert(artIndexHasPending() == 1 && artIndexHasValidDir("mass0:ART") == 0);
    while (artIndexPumpPending(32)) {}
    assert(artIndexHasPending() == 0 && artIndexHasValidDir("mass0:ART") == 1 && cost() == 1);
    assert(ask("mass0:ART/SLUS_000.00_COV") == ERR_BAD_FILE && cost() == 0);
    /* MMCE is never listed. */
    assert(ask("mmce0:/ART/SLUS_000.00_COV") == ERR_BAD_FILE && cost() == 100);
    assert(ask("mmce0:/ART/SLUS_000.00_COV") == ERR_BAD_FILE && cost() == 0);
    return 0;
}
''')
    exe = t / 'cold.exe'
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-I', str(t), str(t / 'cold.cpp'),
                    str(root / 'src/gfx/artindex.cpp'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], cwd=temp, check=True)
print('ok   art index: real picture names and cached BGM misses from complete, current listings')
print('ok   missing covers: the first one lists the folder, every later one is answered from RAM')

alias = function(tex, 'int texArtAlias(')
with tempfile.TemporaryDirectory(prefix='ripps2-alias-') as temp:
    src = Path(temp) / 'alias.cpp'
    src.write_text(r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#define ART_PSBBN_SUFFIX "PSBBN"
#define ERR_BAD_FILE -1
#define ERR_LOAD_ABORTED -8
#define ERR_FILE_IO -9
#define LOG(...) ((void)0)
struct GSTEXTURE {};
static int findQueries, mayExistQueries, cachedQueries, opens;
static int noted;
static char notedPath[256];
static void artIndexNoteAbsent(const char *path) { ++noted; strcpy(notedPath, path); }
static void artIndexScheduleDir(const char *) {}
static int artIndexMayExistCached(const char *) { ++cachedQueries; return 1; }
static char last[256];
static int artIndexFindPicture(const char *, char *, int) { ++findQueries; return -1; }
static int artIndexMayExist(const char *) { ++mayExistQueries; return 1; }
static bool texLoadAbortRequested() { return false; }
static int texLoad(GSTEXTURE *, const char *path) {
    ++opens;
    strcpy(last, path);
    return strstr(path, "_BG.png") ? ERR_BAD_FILE : strstr(path, "_LGO.png") ? ERR_FILE_IO : 0;
}
''' + alias + function(tex, 'static int texFindArt(') + function(tex, 'int texDiscoverArt(') + r'''
static const char *a(const char *stem) { static char out[256]; return texArtAlias(stem, out, sizeof(out)) ? out : ""; }
int main(void) {
    assert(!texDiscoverArt(nullptr, "mass1:ART/ID_COV"));
    assert(opens == 1 && !strcmp(last, "mass1:ART/ID_COV.png"));
    assert(!texDiscoverArt(nullptr, "mass1:ART/ID_BG"));
    assert(opens == 3 && !strcmp(last, "mass1:ART/ID_BG_00.png"));
    assert(!texDiscoverArt(nullptr, "mass1:ART/ID_PSBBN"));
    assert(opens == 4 && !strcmp(last, "mass1:ART/PSBBN/ID.png") && findQueries == 0 && mayExistQueries == 1 && cachedQueries == 4);
    assert(!texDiscoverArt(nullptr, "mmce0:ART/ID_COV"));
    assert(findQueries == 0 && mayExistQueries == 1 && cachedQueries == 5 && opens == 5);
    assert(!texDiscoverArt(nullptr, "mass0:ART/ID_COV"));
    assert(!texDiscoverArt(nullptr, "mass3:/OPL/ART/ID_COV"));
    assert(findQueries == 0 && mayExistQueries == 1 && cachedQueries == 7 && opens == 7); // FAT/exFAT skip name lookup and check cached index first
    assert(!texDiscoverArt(nullptr, "pfs0:/ART/ID_COV"));
    assert(findQueries == 1 && mayExistQueries == 2 && opens == 8);
    /* MX4SIO (a massN: device) and MMCE have every picture name the others have, and MX4SIO's folder is listed on miss. */
    assert(!texDiscoverArt(nullptr, "mass1:ART/ID_BG") && !strcmp(last, "mass1:ART/ID_BG_00.png"));
    assert(opens == 10 && mayExistQueries == 3 && cachedQueries == 9);
    assert(!texDiscoverArt(nullptr, "mmce0:ART/ID_BG") && !strcmp(last, "mmce0:ART/ID_BG_00.png"));
    assert(opens == 12 && findQueries == 1 && mayExistQueries == 4 && cachedQueries == 11);
    /* The name that is not there is reported; the one that was found, and a busy card's failed read, are not. */
    noted = 0;
    assert(!texDiscoverArt(nullptr, "mmce0:ART/ID_BG"));
    assert(noted == 1 && !strcmp(notedPath, "mmce0:ART/ID_BG.png"));
    assert(texDiscoverArt(nullptr, "mmce0:ART/ID_LGO") == ERR_FILE_IO && noted == 1);
    /* A cold icon is list-row art like a cover: it asks the cached index and never builds it on hit. */
    assert(!texDiscoverArt(nullptr, "mass2:ART/ID_ICO"));
    assert(opens == 16 && mayExistQueries == 5 && cachedQueries == 15 && !strcmp(last, "mass2:ART/ID_ICO.png"));
    assert(!strcmp(a("mass0:ART/SLUS_123.45_BG"), "mass0:ART/SLUS_123.45_BG_00"));
    assert(!strcmp(a("mass0:ART/SLUS_123.45_BG_00"), "mass0:ART/SLUS_123.45_BG"));
    assert(!strcmp(a("pfs0:ART/SLUS_123.45_SCR"), "pfs0:ART/SLUS_123.45_SCR_00"));
    assert(!strcmp(a("pfs0:ART/SLUS_123.45_SCR2"), "pfs0:ART/SLUS_123.45_SCR_01"));
    assert(!strcmp(a("pfs0:ART/SLUS_123.45_SCR_01"), "pfs0:ART/SLUS_123.45_SCR2"));
    assert(!strcmp(a("smb0:ART\\SLUS_123.45_SCR"), "smb0:ART\\SLUS_123.45_SCR_00"));
    assert(!strcmp(a("ART/SLUS_123.45_SCR"), "ART/SLUS_123.45_SCR_00"));
    assert(!strcmp(a("mass0:ART/SLUS_123.45_COV"), ""));             /* covers have one name */
    assert(!strcmp(a("mass0:THM/mytheme/SLUS_123.45_BG"), ""));      /* theme files keep theirs */
    assert(!strcmp(a("mass0:CART/SLUS_123.45_BG"), ""));             /* CART is not ART */
    return 0;
}
''')
    exe = Path(temp) / 'alias.exe'
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('ok   OPL Manager names: _BG <-> _BG_00, _SCR <-> _SCR_00, _SCR2 <-> _SCR_01, ART folders only')

# Which failed opens mean "there is no such picture" and are remembered for the session.
with tempfile.TemporaryDirectory(prefix='ripps2-absence-') as temp:
    src = Path(temp) / 'absence.cpp'
    src.write_text(r'''
#include <assert.h>
#include <errno.h>
#include <string.h>
static unsigned int gTexStagedOpenNonEnoent;
''' + function(tex, 'static int texStagedOpenIsAbsence(') + r'''
int main(void) {
    const char *usb = "mass0:ART/ID_COV.png", *card = "mmce0:/ART/ID_COV.png", *hdd = "pfs0:ART/ID_COV.png";
    /* BDM: errno is the FatFs result. FR_NO_FILE 4, FR_NO_PATH 5, FR_INVALID_NAME 6 say the file is not there. */
    assert(texStagedOpenIsAbsence(usb, 4) && texStagedOpenIsAbsence(usb, 5) && texStagedOpenIsAbsence(usb, 6));
    assert(gTexStagedOpenNonEnoent == 0);
    /* FR_INT_ERR is 2, the number ENOENT has: a failed read of the drive, asked again. */
    assert(!texStagedOpenIsAbsence(usb, ENOENT));
    assert(!texStagedOpenIsAbsence(usb, 1) && !texStagedOpenIsAbsence(usb, 3) && !texStagedOpenIsAbsence(usb, EMFILE));
    assert(gTexStagedOpenNonEnoent == 4);
    /* 6 is ENXIO too: the volume is gone. Its return is a new BDM generation, which asks for every miss again. */
    /* Every other device: ENOENT, and only ENOENT. */
    assert(texStagedOpenIsAbsence(card, ENOENT) && texStagedOpenIsAbsence(hdd, ENOENT));
    assert(!texStagedOpenIsAbsence(card, EPERM) && !texStagedOpenIsAbsence(card, 4) && !texStagedOpenIsAbsence(hdd, EIO));
    assert(gTexStagedOpenNonEnoent == 7);
    return 0;
}
''')
    exe = Path(temp) / 'absence.exe'
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('ok   missing art: FatFs no-file codes on mass, ENOENT elsewhere; a FatFs internal error is asked again')

discover = function(tex, 'int texDiscoverArt(')
assert discover.index('texFindArt(texture, path, caseInsensitive') < discover.index('texArtAlias(path'), 'alias must come after the asked-for name'
find = function(tex, 'static int texFindArt(')
assert 'artIndexFindPicture(' in find and '"%s.png"' in find and '.jpg' not in find and '.jpeg' not in find
assert 'alignas(64) unsigned char buffer[4096]' in tex
assert 'texLoadJpg' not in tex and 'jpeglib.h' not in tex
# Theme images keep their single PNG probe.
theme_load = function(tex, 'int texDiscoverLoad(')
assert 'texFindArt(' not in theme_load and '"%s.%s", path, "png"' in theme_load, 'theme images must keep the single .png probe'
for f in ('hddsupport', 'udpfssupport', 'bdmsupport', 'ethsupport', 'mmcesupport', 'appsupport', 'httpsupport'):
    body = (root / 'src/sources' / (f + '.cpp')).read_text()
    assert 'texDiscoverArt(resultTex, path)' in body and 'texDiscoverLoad(resultTex, path, -1)' not in body, f + ' must load game art through texDiscoverArt'
artload = (root / 'src/gfx/artload.cpp').read_text()
piece = function(artload, 'static TarEntryBase *artTarFindPiece(')
assert 'texArtAlias(' in piece and '"%s_%s.png"' in piece and '"%s.png"' in piece
assert 'tarFindExact(' in piece and 'tarFind(' in piece and 'tarFindPrefix' not in piece
assert 'texLoadFromMemory(' in function(artload, 'static int artTarDecode(')
assert 'png, jpeg' not in (root / 'ps2.yaml').read_text(), 'ps2.yaml must not link libjpeg'
print('ok   PNG-only loose art and archives, OPL Manager aliases, no libjpeg')
