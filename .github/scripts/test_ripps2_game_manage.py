"""Hide Game and Delete everything, ported from RIPPS2 (akilluminati47/RIPPS2, build 114), group D.

1. hidden.txt: one list per device in its prefix, "0|1<tab>name"; bare names are PS2 games and '#'
   lines are comments. Hiding and showing again round-trip through the file, an empty list removes
   it (on BDM it is left empty: removing goes by path), and a list that cannot be written changes
   nothing in memory. On BDM the file is written and cut through a handle the device is checked
   behind, so a stick swapped in before the IOP serves the open keeps its own list. The handle is
   asked which volume it is on, so does one mounted while bdm's thread was held off, before the
   EE heard the old one go.
2. Rows (menusys.cpp): a device row, a Favourites/All Games row (by its source), a folder row and an
   app.
3. Delete everything: the CFG, art (any letter case, PNG/JPG/JPEG, OPL Manager names) and cheats of
   the game go; another game's files and VMC saves stay; a second copy on the page keeps them all.
4. Wiring: hidden rows leave the page build and the All Games gather; the delete asks twice; a
   changed list rebuilds its page and Favourites.
5. The menu thread never waits for the list's lock and never reads or writes hidden.txt: Hide Game, Show
   Game Again, Delete everything and Manage Hidden Games' Save are jobs on the I/O worker, waited for
   drawing frames with Cancel live; the game menu reads the row's hide state the worker published.
"""
import re
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
header = (root / 'include/gamemanage.h').read_text()
header = header.replace('#include "include/iosupport.h"\n', '')
vmc_alloc = (root / 'modules/vmc/genvmc/vmc_alloc.h').read_text()  # BDM_IOCTL_TRUNCATE, as the driver answers it
source = (root / 'src/sources/gamemanage.cpp').read_text()
body = source[source.index('int gShowHidden;'):]
menu = (root / 'src/ui/menusys.cpp').read_text()
rows = menu[menu.index('static int hiddenRowSource('):menu.index('// Rebuilds the pages a hidden game could be on')]
jobs = menu[menu.index('// Rebuilds the pages a hidden game could be on'):menu.index('// Whether the selected row offers Hide Game')]
collector = menu[menu.rindex('typedef struct', 0, menu.index('} hidden_manager_row_t;')):menu.index('class HiddenGamesScreen')]

program = r'''
#include <assert.h>
#include <string>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <errno.h>
enum { HDD_MODE = 0, ETH_MODE, APP_MODE, FAV_MODE, HTTP_MODE, MMCE_MODE, MODE_COUNT };
enum { LIB_VIEW_ISO = 0, LIB_VIEW_PS1, LIB_VIEW_ELF, LIB_VIEW_PS1_ELF };
enum { FAV_KIND_ISO = 0, FAV_KIND_VCD, FAV_KIND_CUE, FAV_KIND_ELF };
enum { GAME_FORMAT_ISO = 1, GAME_FORMAT_FOLDER = 3 };
struct ee_sema_t { int init_count, max_count, option, attr; };
static int CreateSema(ee_sema_t *s) { (void)s; return 1; }
static int semaDepth;
static int semaBusy; /* the I/O worker holds the hidden-list lock */
namespace raii {
struct SemaLock {
    /* a wait for the lock: never while the worker holds it, which only the menu thread would see */
    explicit SemaLock(int id) { assert(id >= 0 && !semaBusy && semaDepth++ == 0); }
    ~SemaLock() { assert(--semaDepth == 0); }
};
}
static int PollSema(int) { if (semaBusy) return -1; assert(semaDepth++ == 0); return 1; }
static int SignalSema(int) { assert(--semaDepth == 0); return 1; }
static unsigned int mountStamp; /* GameSource::listStamp: which device the page was built from */
struct base_game_info_t { char name[64]; char startup[16]; int format, parts; };
struct GameSource;
#define MODE_FLAG_READ_ONLY 0x4
struct item_list_t { short mode; int enabled; GameSource *source; int flags; };
static char prefixBuf[64] = "dev/";
static base_game_info_t games[3];
static const char *names[3] = {"Alpha", "Beta", "Gamma"};
static int pageView, rowViews = 1, deletable = 1;
struct GameSource {
    bool hasPrefix() const { return true; }
    bool hasDelete() const { return deletable != 0; }
    bool hasGame() const { return true; }
    bool hasRowView() const { return rowViews != 0; }
    const char *prefix(item_list_t *l) { return l->mode == APP_MODE ? "apps/" : prefixBuf; }
    void *game(item_list_t *, int id) { return &games[id]; }
    int count(item_list_t *) { return 3; }
    const char *startup(item_list_t *, int id) { return games[id].startup; }
    const char *name(item_list_t *, int id) { return names[id]; }
    int rowView(item_list_t *, int) { return pageView; }
    unsigned int listStamp(item_list_t *) { return mountStamp; }
};
static GameSource gs;
static GameSource *gsOf(item_list_t *l) { return l->source; }
struct fav_rec_t { item_list_t *owner; int kind; char *text; };
static fav_rec_t favRecs[3];
struct FavStore { const fav_rec_t *entry(int id) const { return id >= 0 && id < 3 ? &favRecs[id] : NULL; } } gFavSupport;
static int libViewActive(int mode) { (void)mode; return pageView; }
static int folderModeSupported(int mode) { return mode == MMCE_MODE; }
static unsigned int bdmGeneration;
static unsigned int bdmGetGeneration(void) { return bdmGeneration; }
/* Which volume the BDM slot was identified as (bdmModeVolumeId), and which one massN: holds now. A handle is on the
 * volume it was opened on, which it says when asked (bdmFileVolumeId). A stick mounted while bdm's thread was held
 * off changes only the second. */
static unsigned int slotVolume = 0x80000001u, volumeNow = 0x80000001u;
static unsigned int handleVolume[1024];
static int volumeUnreadable; /* the driver cannot say which volume a handle is on */
static int volumeAsks;
static unsigned int bdmModeVolumeId(int) { return slotVolume; }
static unsigned int bdmFileVolumeId(int fd)
{
    assert(fd >= 0 && fd < 1024);
    volumeAsks++;
    return volumeUnreadable ? 0 : handleVolume[fd];
}
static int swapWhileRead;
static int seekFails; /* the driver cannot report a file's size */
static int seekFailsAt; /* the Nth SEEK_END from now cannot */
static const char *pcAppends; /* a PC writes this to the share just after its size was asked */
static const char *pcFile;
static off_t testLseek(int fd, off_t offset, int whence)
{
    if (seekFails && whence == SEEK_END)
        return -1;
    if (whence == SEEK_END && seekFailsAt > 0 && --seekFailsAt == 0)
        return -1;
    const off_t at = lseek(fd, offset, whence);
    if (whence == SEEK_END && swapWhileRead) { /* stick B takes the slot: one event for A leaving, one for B */
        bdmGeneration += 2;
        swapWhileRead = 0;
    }
    if (whence == SEEK_END && pcAppends != NULL) {
        FILE *pc = fopen(pcFile, "a");
        assert(pc != NULL);
        fputs(pcAppends, pc);
        fclose(pc);
        pcAppends = NULL;
    }
    return at;
}
#define lseek testLseek
static int failWrites; /* this many writes fail */
static const char *swapFile; /* the failed write is stick A pulled: B's own file stands there afterwards */
static ssize_t testWrite(int fd, const void *data, size_t size)
{
    if (failWrites > 0) {
        failWrites--;
        if (swapFile != NULL) {
            bdmGeneration += 2;
            unlink(swapFile); /* A's file went with A: B's is another file */
            FILE *b = fopen(swapFile, "w");
            assert(b != NULL);
            fputs("0\tOnB\n", b);
            fclose(b);
        }
        return -1;
    }
    return write(fd, data, size);
}
#define write testWrite
/* Stick B takes the slot after the last look, before the IOP serves the call that would change hidden.txt (an open
 * to write, or an unlink): one that waited its turn behind another device's read. What stands at the path then is
 * B's own file, another file than A's: this text, or none when it is "". */
static const char *swapBeforeWrite;
static int swapWriteCall = 1; /* before which of those calls */
static int swapSeen = 1;      /* 0: B came while bdm's thread was held off, so the EE has not heard yet */
static void swapNow(const char *path)
{
    if (swapBeforeWrite == NULL || strncmp(path, "mass0:/", 7) != 0 || --swapWriteCall > 0)
        return;
    volumeNow++;
    if (swapSeen) { /* one event for A leaving, one for B, which the slot is identified as then */
        bdmGeneration += 2;
        slotVolume = volumeNow;
    }
    unlink(path);
    if (swapBeforeWrite[0] != '\0') {
        FILE *b = fopen(path, "w");
        assert(b != NULL);
        fputs(swapBeforeWrite, b);
        fclose(b);
    }
    swapBeforeWrite = NULL;
    swapWriteCall = swapSeen = 1;
}
static int openFailsWith; /* the next open to write on mass fails with this FatFs code */
static int testOpen(const char *path, int flags, int mode = 0)
{
    const bool mass = !strncmp(path, "mass", 4);
    assert(!(flags & O_TRUNC) || !mass); /* nothing on a BDM device is cut by path */
    if (flags & (O_WRONLY | O_RDWR))
        swapNow(path);
    if (mass && openFailsWith && (flags & (O_WRONLY | O_RDWR))) {
        errno = openFailsWith;
        openFailsWith = 0;
        return -1;
    }
    const int fd = open(path, flags, mode);
    if (fd >= 0) {
        assert(fd < 1024);
        handleVolume[fd] = volumeNow;
    }
    if (fd < 0 && mass && errno == ENOENT)
        errno = 4; /* FatFs FR_NO_FILE: how the BDM driver says a file is not there */
    return fd;
}
static int testUnlink(const char *path)
{
    swapNow(path);
    return unlink(path);
}
#define unlink testUnlink
static int closeFailsAt; /* the Nth close from now reports a failure (FatFs could not flush the file) */
static int testClose(int fd)
{
    const int closed = close(fd);
    return closeFailsAt > 0 && --closeFailsAt == 0 ? -1 : closed;
}
#define close testClose
static int testOpens; /* every file the hidden-list code opens: the menu's own calls open none */
static void (*onOpen)(void);
#define open(...) (testOpens++, onOpen != NULL ? onOpen() : (void)0, testOpen(__VA_ARGS__))
''' + vmc_alloc + r'''
/* The BDM FAT driver's cut of an open file at its position, through the file's own handle. */
static int truncateAnswer = BDM_IOCTL_TRUNCATE; /* anything else: a driver without the cut */
static int cuts, cutMovesGeneration; /* another BDM device comes or goes while the file is cut */
static int ps2sdk_get_iop_fd(int fd) { return fd; }
static int fileXioIoctl2(int fd, int cmd, void *arg, unsigned int arglen, void *buf, unsigned int buflen)
{
    assert(cmd == BDM_IOCTL_TRUNCATE && arg == NULL && arglen == 0 && buf == NULL && buflen == 0);
    cuts++;
    if (cutMovesGeneration)
        bdmGeneration++;
    if (truncateAnswer != BDM_IOCTL_TRUNCATE)
        return truncateAnswer;
    const off_t at = lseek(fd, 0, SEEK_CUR);
    return at >= 0 && ftruncate(fd, at) == 0 ? BDM_IOCTL_TRUNCATE : -5;
}
/* What the jobs need of the menu: pages to rebuild, the I/O queue, a frame drawn while waiting. */
struct opl_io_module_t { item_list_t *support; };
static opl_io_module_t modules[MODE_COUNT];
static opl_io_module_t *oplGetModule(int mode) { return &modules[mode]; }
static int dirtyMarks, updatePuts, favReloads, gFAVStartMode = 1, gAllGames;
static void libViewMarkDirty(int) { dirtyMarks++; }
static void loadFavourites(void) { favReloads++; }
enum { IO_OK = 0, IO_ERR_IO_BLOCKED = -5, IO_MENU_UPDATE_DEFFERED = 2, IO_CUSTOM_SIMPLEACTION = 3 };
static void (*queuedJob)(void);
static int ioRefuse, cancelAtFrame, frames;
static int ioPutRequest(int type, void *data)
{
    if (ioRefuse)
        return IO_ERR_IO_BLOCKED;
    if (type == IO_CUSTOM_SIMPLEACTION) {
        assert(queuedJob == NULL);
        queuedJob = reinterpret_cast<void (*)(void)>(data);
    } else if (type == IO_MENU_UPDATE_DEFFERED) {
        updatePuts++;
    }
    return IO_OK;
}
/* The I/O worker: runs what the menu queued. */
static void runWorker(void)
{
    void (*job)(void) = queuedJob;
    queuedJob = NULL;
    if (job != NULL)
        job();
}
/* A frame the menu draws while it waits: the worker runs meanwhile, unless Cancel was pressed first. */
static int guiRenderProbeFrame(void)
{
    frames++;
    if (cancelAtFrame && frames >= cancelAtFrame)
        return 1;
    runWorker();
    return 0;
}
''' + header + body + rows + jobs + r'''
static long compares; /* names compared while the manager collects its rows */
static int testStrcmp(const char *a, const char *b) { compares++; return strcmp(a, b); }
static int growsLeft = 99; /* the row array grows this often, then there is no memory */
static void *testRealloc(void *p, size_t size) { return growsLeft-- > 0 ? realloc(p, size) : NULL; }
#define strcmp testStrcmp
#define realloc testRealloc
''' + collector + r'''
#undef strcmp
#undef realloc
static void put(const char *path, const char *text = "x") { FILE *f = fopen(path, "w"); assert(f); fputs(text, f); fclose(f); }
static int exists(const char *path) { return access(path, F_OK) == 0; }
static char *slurp(const char *path) { static char buf[512]; FILE *f = fopen(path, "r"); size_t n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0; if (f) fclose(f); buf[n] = 0; return buf; }
static int planned(const gm_delete_plan_t *p, const char *path) { for (int i = 0; i < p->count; i++) if (!strcmp(p->files[i].path, path)) return 1; return 0; }

/* A change to a game of the device the source holds now. */
static int hiddenSet(item_list_t *source, int ps1, const char *name, int hide)
{
    hidden_mount_t now = {};
    hiddenMountOf(source, &now);
    return hiddenSet(source, ps1, name, hide, &now);
}
static int hiddenApplyChanges(item_list_t *source, const hidden_entry_t *changes, int count)
{
    hidden_mount_t now = {};
    hiddenMountOf(source, &now);
    return hiddenApplyChanges(source, changes, count, &now);
}
static void hiddenJobGame(int kind, item_list_t *source, int ps1, const char *name, int hide)
{
    hidden_mount_t now = {};
    hiddenMountOf(source, &now);
    hiddenJobGame(kind, source, &now, ps1, name, hide);
}

/* What the manager does: the I/O worker reads the file fresh, then the menu copies what it read. */
static int copyFresh(item_list_t *source, hidden_entry_t *out, int maxCount, int *changed)
{
    hiddenReadFresh(source);
    return hiddenCopyEntries(source, out, maxCount, changed);
}

int main(void)
{
    item_list_t dev = {MMCE_MODE, 1, &gs, 0};
    item_list_t net = {HTTP_MODE, 1, &gs, 0};
    item_list_t fav = {FAV_MODE, 1, &gs, 0};
    item_list_t app = {APP_MODE, 1, &gs, 0};
    hiddenInit();
    mkdir("dev", 0777);

    /* 1. the file */
    FILE *f = fopen("dev/hidden.txt", "w");
    fputs("# kept by hand\n0\tAlpha\r\n1\tBeta\nGamma\n", f);
    fclose(f);
    hiddenReload(&dev);
    assert(hiddenHas(&dev, 0, "Alpha") && hiddenHas(&dev, 1, "Beta") && hiddenHas(&dev, 0, "Gamma"));
    assert(!hiddenHas(&dev, 1, "Alpha") && !hiddenHas(&dev, 0, "Beta")); /* PS2 and PS1 are separate */
    assert(hiddenHas(&net, 0, "Alpha") == 0 && hiddenSet(&net, 0, "Alpha", 1) == -1); /* no list there */
    assert(hiddenSet(&fav, 0, "Alpha", 1) == -1 && hiddenSet(&app, 0, "Alpha", 1) == -1);
    assert(hiddenSet(&dev, 0, "Gamma", 0) == 1 && !hiddenHas(&dev, 0, "Gamma"));
    assert(!strcmp(slurp("dev/hidden.txt"), "0\tAlpha\n1\tBeta\n"));
    assert(hiddenSet(&dev, 0, "Delta", 1) == 1 && !strcmp(slurp("dev/hidden.txt"), "0\tAlpha\n1\tBeta\n0\tDelta\n"));
    assert(hiddenSet(&dev, 0, "Delta", 1) == 1 && !strcmp(slurp("dev/hidden.txt"), "0\tAlpha\n1\tBeta\n0\tDelta\n"));
    assert(hiddenSet(&dev, 0, "Alpha", 0) == 1 && hiddenSet(&dev, 1, "Beta", 0) == 1 && hiddenSet(&dev, 0, "Delta", 0) == 1);
    assert(!exists("dev/hidden.txt")); /* an empty list leaves no file behind */
    hiddenReload(&dev);
    assert(!hiddenHas(&dev, 0, "Alpha"));
    snprintf(prefixBuf, sizeof(prefixBuf), "missing/");              /* a list that cannot be written */
    assert(hiddenSet(&dev, 0, "Alpha", 1) == 0 && !hiddenHas(&dev, 0, "Alpha"));
    snprintf(prefixBuf, sizeof(prefixBuf), "dev/");
    assert(hiddenSet(&dev, 0, "Alpha", 1) == 1);

    /* 1b. Batch manager API (hiddenHasPrefix, hiddenCopyEntries, hiddenApplyChanges, non-ENOENT preserve) */
    assert(hiddenHasPrefix(&dev) && !hiddenHasPrefix(&net) && !hiddenHasPrefix(&fav) && !hiddenHasPrefix(&app));
    hidden_entry_t snapshot[8];
    assert(copyFresh(&dev, snapshot, 8, NULL) == 1 && !strcmp(snapshot[0].name, "Alpha") && snapshot[0].ps1 == 0 && snapshot[0].hidden == 1);
    /* A batch whose write fails leaves the list in memory as it was (asked on the same mount, so nothing reads
     * the file in between), and the file holds what it held. */
    hidden_entry_t batch[3] = {};
    strcpy(batch[0].name, "Alpha"); batch[0].ps1 = 0; batch[0].hidden = 0;
    strcpy(batch[1].name, "Beta"); batch[1].ps1 = 1; batch[1].hidden = 1;
    strcpy(batch[2].name, "Gamma"); batch[2].ps1 = 0; batch[2].hidden = 1;
    failWrites = 1;
    assert(hiddenApplyChanges(&dev, batch, 3) == 0 && failWrites == 0);
    int readsBefore = testOpens;
    assert(hiddenHas(&dev, 0, "Alpha") && !hiddenHas(&dev, 1, "Beta") && hiddenCachedCount(&dev) == 1 && testOpens == readsBefore);
    assert(!strcmp(slurp("dev/hidden.txt"), "0\tAlpha\n"));
    /* Batch commit succeeds cleanly when writable. */
    assert(hiddenApplyChanges(&dev, batch, 2) == 1);
    assert(!hiddenHas(&dev, 0, "Alpha") && hiddenHas(&dev, 1, "Beta"));
    assert(!strcmp(slurp("dev/hidden.txt"), "1\tBeta\n"));
    /* Restore Alpha hidden, Beta visible for section 2 row tests. */
    batch[0].hidden = 1; batch[1].hidden = 0;
    assert(hiddenApplyChanges(&dev, batch, 2) == 1);
    assert(hiddenHas(&dev, 0, "Alpha") && !hiddenHas(&dev, 1, "Beta"));
    assert(hiddenCachedCount(&dev) == 1 && hiddenCachedCount(&net) == -1);

    /* 1c. A list that cannot be read is never taken for an empty one: nothing is written over it, and the
     * list already held stays. (A directory in its place opens, then fails to read.) */
    assert(rename("dev/hidden.txt", "dev/hidden.keep") == 0 && mkdir("dev/hidden.txt", 0777) == 0);
    assert(copyFresh(&dev, snapshot, 8, NULL) == -2); /* read fresh: the error is reported... */
    hiddenReload(&dev);                                  /* the read fails */
    assert(hiddenHas(&dev, 0, "Alpha"));
    hidden_entry_t one[1] = {};
    strcpy(one[0].name, "Gamma"); one[0].hidden = 1;
    assert(hiddenApplyChanges(&dev, one, 1) == 0 && hiddenSet(&dev, 0, "Gamma", 1) == 0);
    assert(rmdir("dev/hidden.txt") == 0 && rename("dev/hidden.keep", "dev/hidden.txt") == 0);
    assert(!strcmp(slurp("dev/hidden.txt"), "0\tAlpha\n"));
    hiddenReload(&dev);
    assert(hiddenHas(&dev, 0, "Alpha") && !hiddenHas(&dev, 0, "Gamma"));

    /* 1d. A full list swaps one game for another in one save: removals are applied first. */
    f = fopen("dev/hidden.txt", "w");
    for (int i = 0; i < HIDDEN_MAX; i++)
        fprintf(f, "0\tG%03d\n", i);
    fclose(f);
    hiddenReload(&dev);
    hidden_entry_t swap[2] = {};
    strcpy(swap[0].name, "A-New"); swap[0].hidden = 1;  /* sorted first, as the manager sends it */
    strcpy(swap[1].name, "G511"); swap[1].hidden = 0;
    assert(hiddenApplyChanges(&dev, swap, 2) == 1 && hiddenHas(&dev, 0, "A-New") && !hiddenHas(&dev, 0, "G511"));
    /* One more than HIDDEN_MAX in the file: readable, never written back (the extra name would be lost). */
    f = fopen("dev/hidden.txt", "a");
    fputs("0\tExtra\n", f);
    fclose(f);
    hiddenReload(&dev);
    assert(hiddenHas(&dev, 0, "G000") && hiddenSet(&dev, 0, "G000", 0) == 0 && hiddenHas(&dev, 0, "G000"));
    f = fopen("dev/hidden.txt", "w");
    fputs("0\tAlpha\n", f);
    fclose(f);
    hiddenReload(&dev);
    assert(hiddenHas(&dev, 0, "Alpha") && hiddenCachedCount(&dev) == 1);

    /* 1d2. The manager reads the file fresh: an edit made on a PC is seen, and reported so pages are rebuilt. */
    int changed = -1;
    assert(copyFresh(&dev, snapshot, 8, &changed) == 1 && changed == 0);
    f = fopen("dev/hidden.txt", "w");
    fputs("0\tAlpha\n1\tBeta\n", f);
    fclose(f);
    assert(copyFresh(&dev, snapshot, 8, &changed) == 2 && changed == 1 && hiddenHas(&dev, 1, "Beta"));
    assert(copyFresh(&dev, snapshot, 8, &changed) == 2 && changed == 0);
    /* 1d4. The copy itself never reads the device (an SMB share that stops answering must not hold the
     * menu): an edit is seen only after the worker's fresh read, and a failed fresh read is reported rather
     * than the older list offered. */
    f = fopen("dev/hidden.txt", "w");
    fputs("0\tAlpha\n1\tBeta\n0\tGamma\n", f);
    fclose(f);
    assert(hiddenCopyEntries(&dev, snapshot, 8, &changed) == 2 && changed == 0);
    assert(hiddenReadFresh(&dev) == 0 && hiddenCopyEntries(&dev, snapshot, 8, &changed) == 3 && changed == 1);
    assert(hiddenCopyEntries(&dev, snapshot, 8, &changed) == 3 && changed == 0); /* reported once */
    seekFails = 1;
    assert(hiddenReadFresh(&dev) == -2 && hiddenCopyEntries(&dev, snapshot, 8, NULL) == -2);
    seekFails = 0;
    f = fopen("dev/hidden.txt", "w");
    fputs("0\tAlpha\n1\tBeta\n", f);
    fclose(f);
    assert(copyFresh(&dev, snapshot, 8, &changed) == 2 && changed == 1);

    /* 1d3. A device other than mmce that cannot say how big the file is: the read fails (a short read could
     * not be told from the whole file), so nothing is saved over the list. */
    seekFails = 1;
    assert(copyFresh(&dev, snapshot, 8, NULL) == -2 && hiddenSet(&dev, 0, "Gamma", 1) == 0);
    seekFails = 0;
    assert(copyFresh(&dev, snapshot, 8, &changed) == 2 && strstr(slurp("dev/hidden.txt"), "Beta") != NULL);
    f = fopen("dev/hidden.txt", "w");
    fputs("0\tAlpha\n", f);
    fclose(f);
    hiddenReload(&dev);

    /* 1e. The menu's own calls never wait for the lock and never read the device: busy, the Start Menu's count
     * is the one last left and the manager's copy is refused (the SemaLock stub fails on a wait). */
    const int opensBefore = testOpens;
    semaBusy = 1;
    assert(hiddenCachedCount(&dev) == 1 && hiddenCopyEntries(&dev, snapshot, 8, NULL) == -2);
    semaBusy = 0;
    assert(hiddenCachedCount(&dev) == 1 && hiddenCopyEntries(&dev, snapshot, 8, NULL) == 1 && !strcmp(snapshot[0].name, "Alpha"));
    assert(testOpens == opensBefore);

    /* 1f. Comments of any length are skipped; a name hidden_entry_t cannot hold marks the list incomplete,
     * and the manager is told before it offers edits. */
    f = fopen("dev/hidden.txt", "w");
    fprintf(f, "#%s\n0\tAlpha\n", std::string(300, 'x').c_str());
    fclose(f);
    hiddenReload(&dev);
    assert(copyFresh(&dev, snapshot, 8, NULL) == 1 && hiddenSet(&dev, 0, "Beta", 1) == 1 && hiddenSet(&dev, 0, "Beta", 0) == 1);
    f = fopen("dev/hidden.txt", "w");
    fprintf(f, "0\tAlpha\n0\t%s\n", std::string(HIDDEN_NAME_MAX, 'n').c_str()); /* fits the line, not the entry */
    fclose(f);
    hiddenReload(&dev);
    assert(copyFresh(&dev, snapshot, 8, NULL) == -3 && hiddenSet(&dev, 0, "Alpha", 0) == 0);
    assert(hiddenSet(&dev, 0, std::string(HIDDEN_NAME_MAX, 'n').c_str(), 1) == 0); /* never stored cut short */

    /* 1g. A name listed twice is one entry: unhiding it clears both lines. */
    f = fopen("dev/hidden.txt", "w");
    fputs("0\tAlpha\n0\tAlpha\n", f);
    fclose(f);
    hiddenReload(&dev);
    assert(copyFresh(&dev, snapshot, 8, NULL) == 1);
    hidden_entry_t unhide[1] = {};
    strcpy(unhide[0].name, "Alpha");
    assert(hiddenApplyChanges(&dev, unhide, 1) == 1 && !exists("dev/hidden.txt"));
    hiddenReload(&dev);
    assert(!hiddenHas(&dev, 0, "Alpha"));

    /* 1h. Another device in the same slot whose list cannot be read: the old device's names are dropped,
     * not shown as the new one's, and nothing is written. */
    assert(hiddenSet(&dev, 0, "Alpha", 1) == 1 && hiddenHas(&dev, 0, "Alpha"));
    assert(rename("dev/hidden.txt", "dev/hidden.keep") == 0 && mkdir("dev/hidden.txt", 0777) == 0);
    mountStamp = 7;
    hiddenReload(&dev);
    assert(!hiddenHas(&dev, 0, "Alpha") && copyFresh(&dev, snapshot, 8, NULL) == -2 && hiddenCachedCount(&dev) == -1);
    assert(hiddenSet(&dev, 0, "Gamma", 1) == 0);
    assert(rmdir("dev/hidden.txt") == 0 && rename("dev/hidden.keep", "dev/hidden.txt") == 0);
    hiddenReload(&dev);
    assert(hiddenHas(&dev, 0, "Alpha") && hiddenCachedCount(&dev) == 1);
    mountStamp = 8; /* a new mount reads the file again even without a forced reload */
    assert(rename("dev/hidden.txt", "dev/hidden.keep") == 0);
    assert(!hiddenHas(&dev, 0, "Alpha"));
    assert(rename("dev/hidden.keep", "dev/hidden.txt") == 0);
    hiddenReload(&dev);
    assert(hiddenHas(&dev, 0, "Alpha"));

    /* 1i. hiddenLookup, what Hide Game asks the worker before it writes: hidden (1), not (0), or the list could
     * not be read for this mount (-1), never taken for a game that is not on it. A list whose read failed is
     * read again when asked, so a device that answers later is seen. */
    assert(hiddenLookup(&dev, 0, "Alpha") == 1 && hiddenLookup(&dev, 0, "Beta") == 0 && hiddenLookup(&dev, 1, "Alpha") == 0);
    assert(hiddenLookup(&net, 0, "Alpha") == 0); /* no list kept there */
    assert(rename("dev/hidden.txt", "dev/hidden.keep") == 0 && mkdir("dev/hidden.txt", 0777) == 0);
    mountStamp = 9; /* another mount, whose file cannot be read */
    assert(hiddenLookup(&dev, 0, "Alpha") == -1 && hiddenLookup(&dev, 0, "Beta") == -1);
    assert(rmdir("dev/hidden.txt") == 0 && rename("dev/hidden.keep", "dev/hidden.txt") == 0);
    assert(hiddenLookup(&dev, 0, "Alpha") == 1);

    /* 1j. A PC adds a game to the file while it is being read: what was read is not the whole file, so it is not
     * taken for it, and saving another change does not drop the PC's line. */
    f = fopen("dev/hidden.txt", "w");
    fputs("0\tAlpha\n", f);
    fclose(f);
    hiddenReload(&dev);
    pcFile = "dev/hidden.txt";
    pcAppends = "0\tBeta\n";
    assert(hiddenSet(&dev, 0, "Gamma", 1) == 0 && pcAppends == NULL);
    assert(!strcmp(slurp("dev/hidden.txt"), "0\tAlpha\n0\tBeta\n"));
    assert(hiddenSet(&dev, 0, "Gamma", 1) == 1 && !strcmp(slurp("dev/hidden.txt"), "0\tAlpha\n0\tBeta\n0\tGamma\n"));
    /* an empty file grows too */
    fclose(fopen("dev/hidden.txt", "w"));
    pcAppends = "0\tBeta\n";
    assert(hiddenReadFresh(&dev) == -2 && hiddenReadFresh(&dev) == 0 && hiddenHas(&dev, 0, "Beta"));

    /* 1k. A file bigger than this reads is too long, not unreadable: the device answered, and asking again
     * cannot help. The games in the part that is read are hidden, a name cut at its end is not taken for
     * one, and nothing is written over the file, on a device that cannot say how big it is either. */
    const std::string big = "0\tAlpha\n#" + std::string(HIDDEN_FILE_MAX - 16, 'x') + "\n0\tBeta2\n";
    auto putBig = [&](const char *path) {
        f = fopen(path, "w");
        assert(f != NULL && fwrite(big.data(), 1, big.size(), f) == big.size());
        fclose(f);
    };
    auto bigIsWhole = [&](const char *path) {
        struct stat st;
        return stat(path, &st) == 0 && (size_t)st.st_size == big.size();
    };
    putBig("dev/hidden.txt");
    assert(hiddenReadFresh(&dev) == 0 && hiddenCopyEntries(&dev, snapshot, 8, NULL) == -3);
    assert(hiddenHas(&dev, 0, "Alpha") && hiddenCachedCount(&dev) == 1);
    assert(hiddenSet(&dev, 0, "Gamma", 1) == 0 && hiddenApplyChanges(&dev, one, 1) == 0 && bigIsWhole("dev/hidden.txt"));
    mkdir("mmce0:", 0777);
    putBig("mmce0:/hidden.txt");
    snprintf(prefixBuf, sizeof(prefixBuf), "mmce0:/");
    seekFails = 1;
    assert(hiddenReadFresh(&dev) == 0 && hiddenCopyEntries(&dev, snapshot, 8, NULL) == -3);
    assert(hiddenHas(&dev, 0, "Alpha") && hiddenCachedCount(&dev) == 1);
    assert(hiddenSet(&dev, 0, "Gamma", 1) == 0 && bigIsWhole("mmce0:/hidden.txt"));
    seekFails = 0;
    snprintf(prefixBuf, sizeof(prefixBuf), "dev/");
    f = fopen("dev/hidden.txt", "w");
    fputs("0\tAlpha\n", f);
    fclose(f);
    hiddenReload(&dev);

    /* 1l. An edit the worker read while the manager was being left (Cancel) is still reported the next time: the
     * pages were not rebuilt for it. Once they were, it is not reported again. */
    f = fopen("dev/hidden.txt", "w");
    fputs("0\tAlpha\n1\tBeta\n", f);
    fclose(f);
    assert(hiddenReadFresh(&dev) == 0); /* ...and the manager is cancelled here */
    assert(copyFresh(&dev, snapshot, 8, &changed) == 2 && changed == 1);
    assert(copyFresh(&dev, snapshot, 8, &changed) == 2 && changed == 0);
    f = fopen("dev/hidden.txt", "w");
    fputs("0\tAlpha\n", f);
    fclose(f);
    assert(hiddenReadFresh(&dev) == 0);
    hiddenReload(&dev); /* the page is built again from the list now held */
    assert(copyFresh(&dev, snapshot, 8, &changed) == 1 && changed == 0);

    /* 1m. The device stops answering after its list was read: the pages keep the names, but Hide Game asks the
     * device again and says the list could not be read. */
    assert(rename("dev/hidden.txt", "dev/hidden.keep") == 0 && mkdir("dev/hidden.txt", 0777) == 0);
    assert(hiddenReadFresh(&dev) == -2 && hiddenHas(&dev, 0, "Alpha"));
    assert(hiddenLookup(&dev, 0, "Alpha") == -1 && hiddenLookup(&dev, 0, "Beta") == -1);
    assert(rmdir("dev/hidden.txt") == 0 && rename("dev/hidden.keep", "dev/hidden.txt") == 0);
    assert(hiddenLookup(&dev, 0, "Alpha") == 1 && hiddenLookup(&dev, 0, "Beta") == 0);
    readsBefore = testOpens;
    assert(hiddenLookup(&dev, 0, "Alpha") == 1 && testOpens == readsBefore); /* answered: not asked again */

    /* 2. rows */
    item_list_t *src;
    int ps1;
    const char *name;
    games[0].format = games[1].format = games[2].format = GAME_FORMAT_ISO;
    pageView = LIB_VIEW_ISO;
    assert(hiddenRow(&dev, 0) && !hiddenRow(&dev, 1));
    pageView = LIB_VIEW_PS1;
    assert(!hiddenRow(&dev, 0)); /* the same name in the PS1 view is another game */
    rowViews = 0;                /* no per-row view: the page's view decides */
    assert(!hiddenRow(&dev, 0));
    pageView = LIB_VIEW_ISO;
    assert(hiddenRow(&dev, 0));
    rowViews = 1;
    pageView = LIB_VIEW_PS1_ELF;
    assert(!hiddenRowSource(&dev, 0, &src, &ps1, &name)); /* an app row */
    pageView = LIB_VIEW_ISO;
    games[0].format = GAME_FORMAT_FOLDER;
    assert(!hiddenRowSource(&dev, 0, &src, &ps1, &name)); /* a folder row is never hidden */
    games[0].format = GAME_FORMAT_ISO;
    favRecs[0] = {&dev, FAV_KIND_ISO, (char *)"Alpha"};
    favRecs[1] = {&dev, FAV_KIND_CUE, (char *)"Alpha"};
    favRecs[2] = {&app, FAV_KIND_ELF, (char *)"uLE"};
    assert(hiddenRowSource(&fav, 0, &src, &ps1, &name) && src == &dev && ps1 == 0 && hiddenRow(&fav, 0));
    assert(hiddenRowSource(&fav, 1, &src, &ps1, &name) && ps1 == 1 && !hiddenRow(&fav, 1));
    assert(!hiddenRowSource(&fav, 2, &src, &ps1, &name) && !hiddenRowSource(&app, 0, &src, &ps1, &name));
    assert(!hiddenRowSource(&net, 0, &src, &ps1, &name) && !hiddenRowSource(&fav, 3, &src, &ps1, &name));
    /* 2b. What the worker publishes for the game menu: hidden or not, and whether Hide/Show may be offered. */
    int offer = -1;
    assert(hiddenRowInfo(&dev, 0, &offer) == 1 && offer == 1); /* hidden: Show Game Again */
    assert(hiddenRowInfo(&dev, 1, &offer) == 0 && offer == 1); /* not hidden: Hide Game */
    dev.flags = MODE_FLAG_READ_ONLY;
    assert(hiddenRowInfo(&dev, 0, &offer) == 1 && offer == 0); /* a read-only device offers neither */
    assert(hiddenRowInfo(&fav, 0, &offer) == 1 && offer == 0); /* nor does its game on Favourites */
    dev.flags = 0;
    assert(hiddenRowInfo(&fav, 0, &offer) == 1 && offer == 1 && hiddenRowInfo(&fav, 2, &offer) == 0 && offer == 0);
    games[0].format = GAME_FORMAT_FOLDER;
    assert(hiddenRowInfo(&dev, 0, &offer) == 0 && offer == 0); /* a folder row */
    games[0].format = GAME_FORMAT_ISO;

    /* 5. The jobs: queued by the menu, run by the worker while the menu draws frames. */
    modules[MMCE_MODE].support = &dev;
    f = fopen("dev/hidden.txt", "w");
    fputs("0\tAlpha\n", f);
    fclose(f);
    hiddenReload(&dev);
    assert(hiddenJobWait() == 1);
    hiddenJobGame(HIDDEN_JOB_LOOKUP, &dev, 0, "Alpha", 0);
    assert(hiddenJobStart() == 1 && hiddenJob.result == 1 && frames == 1);
    hiddenJobGame(HIDDEN_JOB_LOOKUP, &dev, 0, "Beta", 0);
    assert(hiddenJobStart() == 1 && hiddenJob.result == 0);
    /* a set is written by the worker, which rebuilds the pages itself */
    int marks = dirtyMarks, updates = updatePuts, favs = favReloads;
    hiddenJobGame(HIDDEN_JOB_SET, &dev, 0, "Beta", 1);
    assert(hiddenJobStart() == 1 && hiddenJob.result == 1 && !strcmp(slurp("dev/hidden.txt"), "0\tAlpha\n0\tBeta\n"));
    assert(dirtyMarks == marks + 1 && updatePuts == updates + 1 && favReloads == favs + 1);
    /* Cancel before the worker gets to it: dropped, nothing written; the slot is free once the worker passes */
    cancelAtFrame = frames + 1;
    hiddenJobGame(HIDDEN_JOB_SET, &dev, 0, "Gamma", 1);
    assert(hiddenJobStart() == 0 && hiddenJob.busy);
    cancelAtFrame = 0;
    assert(hiddenJobWait() == 1 && !hiddenJob.busy && strstr(slurp("dev/hidden.txt"), "Gamma") == NULL);
    /* a queue that refuses the job: nothing done, and the manager's copies are freed (the leak check) */
    ioRefuse = 1;
    hiddenJobGame(HIDDEN_JOB_SET, &dev, 0, "Gamma", 1);
    assert(hiddenJobStart() == -1 && !hiddenJob.busy && strstr(slurp("dev/hidden.txt"), "Gamma") == NULL);
    hiddenJob.kind = HIDDEN_JOB_APPLY;
    hiddenJob.applyCount = 1;
    hiddenJob.apply[0].changes = static_cast<hidden_entry_t *>(calloc(1, sizeof(hidden_entry_t)));
    assert(hiddenJobStart() == -1 && hiddenJob.apply[0].changes == NULL);
    ioRefuse = 0;
    /* Delete everything: the name leaves the list; only a name that was on it rebuilds the pages */
    hiddenJobGame(HIDDEN_JOB_FORGET, &dev, 0, "Beta", 0);
    assert(hiddenJobStart() == 1 && hiddenJob.result == 1 && !strcmp(slurp("dev/hidden.txt"), "0\tAlpha\n"));
    marks = dirtyMarks;
    hiddenJobGame(HIDDEN_JOB_FORGET, &dev, 0, "Beta", 0);
    assert(hiddenJobStart() == 1 && hiddenJob.result == 0 && dirtyMarks == marks);
    /* 5b. Hide, Show Again and Delete everything's clean-up work for the device the row came from and for no
     * other: a stick swapped before the worker's turn answers at the same path. */
    mkdir("mass0:", 0777);
    snprintf(prefixBuf, sizeof(prefixBuf), "mass0:/");
    bdmGeneration = mountStamp = 4; /* stick A, its page built since it was connected */
    put("mass0:/hidden.txt", "0\tAlpha\n0\tBeta\n");
    hidden_mount_t onA = {}, onB = {};
    assert(hiddenMountOf(&dev, &onA) && !hiddenMountOf(&app, &onB));
    auto job = [&](int kind, const hidden_mount_t *mount, const char *game, int hide) {
        hiddenJobGame(kind, &dev, mount, 0, game, hide);
        assert(hiddenJobStart() == 1);
        return hiddenJob.result;
    };
    assert(job(HIDDEN_JOB_LOOKUP, &onA, "Alpha", 0) == 1 && job(HIDDEN_JOB_SET, &onA, "Gamma", 1) == 1);
    assert(job(HIDDEN_JOB_SET, &onA, "Beta", 0) == 1 && job(HIDDEN_JOB_FORGET, &onA, "Gamma", 0) == 1);
    assert(!strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n"));
    auto refused = [&](const hidden_mount_t *mount) {
        marks = dirtyMarks;
        assert(job(HIDDEN_JOB_LOOKUP, mount, "Alpha", 0) == HIDDEN_DEVICE_CHANGED);
        assert(job(HIDDEN_JOB_SET, mount, "Gamma", 1) == HIDDEN_DEVICE_CHANGED);
        assert(job(HIDDEN_JOB_SET, mount, "Alpha", 0) == HIDDEN_DEVICE_CHANGED);
        assert(job(HIDDEN_JOB_FORGET, mount, "Alpha", 0) == HIDDEN_DEVICE_CHANGED);
        assert(!strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n") && dirtyMarks == marks);
    };
    bdmGeneration = 6; /* B took the slot: the page still shows A's games, B has an Alpha of its own */
    refused(&onA);
    assert(hiddenMountOf(&dev, &onB));
    refused(&onB); /* a row of A's picked after the swap, before B's list was read */
    mountStamp = 6; /* B's list is on the page */
    refused(&onA);
    assert(hiddenMountOf(&dev, &onB) && job(HIDDEN_JOB_SET, &onB, "Gamma", 1) == 1);
    assert(!strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n0\tGamma\n"));
    assert(job(HIDDEN_JOB_SET, &onB, "Gamma", 0) == 1);
    mountStamp = 0xFFFFFFFFu; /* whose rows these are is not known */
    assert(hiddenMountOf(&dev, &onB));
    refused(&onB);
    /* 5c. The swap comes while the list is being read: the write must not follow it to the other device. */
    mountStamp = bdmGeneration;
    hiddenReload(&dev);
    assert(hiddenMountOf(&dev, &onA));
    swapWhileRead = 1;
    assert(job(HIDDEN_JOB_SET, &onA, "Gamma", 1) == HIDDEN_DEVICE_CHANGED && !swapWhileRead);
    assert(!strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n") && hiddenCachedCount(&dev) == 1);
    mountStamp = bdmGeneration;
    assert(hiddenMountOf(&dev, &onA));
    swapWhileRead = 1;
    assert(job(HIDDEN_JOB_SET, &onA, "Alpha", 0) == HIDDEN_DEVICE_CHANGED);
    assert(!strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n") && hiddenCachedCount(&dev) == 1);
    mountStamp = bdmGeneration;
    assert(hiddenMountOf(&dev, &onA));
    swapWhileRead = 1;
    assert(hiddenApplyChanges(&dev, one, 1, &onA) == HIDDEN_DEVICE_CHANGED);
    assert(!strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n") && hiddenCachedCount(&dev) == 1);
    /* 5d. A is pulled during the write: its old list is not put back into the file that stands there now. */
    mountStamp = bdmGeneration;
    assert(hiddenMountOf(&dev, &onA));
    failWrites = 1;
    swapFile = "mass0:/hidden.txt";
    assert(job(HIDDEN_JOB_SET, &onA, "Gamma", 1) == 0 && !strcmp(slurp("mass0:/hidden.txt"), "0\tOnB\n"));
    swapFile = NULL;
    /* 5g. B takes the slot after the last look, before the IOP serves the open or unlink that changes the file: B's
     * own hidden.txt stays as it was, none is made on B, and A's list in memory keeps what it held. */
    auto swapAtWrite = [&](const char *onA, const char *onB, int kind, const char *game, int hide) {
        put("mass0:/hidden.txt", onA);
        mountStamp = bdmGeneration;
        hiddenReload(&dev);
        hidden_mount_t mountA = {};
        assert(hiddenMountOf(&dev, &mountA));
        const int before = hiddenCachedCount(&dev);
        swapBeforeWrite = onB;
        hiddenJobGame(kind, &dev, &mountA, 0, game, hide);
        assert(hiddenJobStart() == 1 && swapBeforeWrite == NULL && hiddenCachedCount(&dev) == before);
        return hiddenJob.result;
    };
    assert(swapAtWrite("0\tAlpha\n", "0\tOnB\n", HIDDEN_JOB_SET, "Gamma", 1) == HIDDEN_DEVICE_CHANGED);
    assert(!strcmp(slurp("mass0:/hidden.txt"), "0\tOnB\n"));
    assert(swapAtWrite("0\tAlpha\n0\tBeta\n", "0\tOnB\n0\tBeta\n", HIDDEN_JOB_SET, "Beta", 0) == HIDDEN_DEVICE_CHANGED);
    assert(!strcmp(slurp("mass0:/hidden.txt"), "0\tOnB\n0\tBeta\n"));
    assert(swapAtWrite("0\tAlpha\n", "0\tOnB\n", HIDDEN_JOB_SET, "Alpha", 0) == HIDDEN_DEVICE_CHANGED); /* A's last one */
    assert(!strcmp(slurp("mass0:/hidden.txt"), "0\tOnB\n"));
    assert(swapAtWrite("0\tAlpha\n", "", HIDDEN_JOB_SET, "Gamma", 1) == HIDDEN_DEVICE_CHANGED && !exists("mass0:/hidden.txt"));
    put("mass0:/hidden.txt", "0\tAlpha\n");
    mountStamp = bdmGeneration;
    hiddenReload(&dev);
    hidden_mount_t mountA = {};
    assert(hiddenMountOf(&dev, &mountA));
    swapBeforeWrite = "0\tOnB\n";
    assert(hiddenApplyChanges(&dev, one, 1, &mountA) == HIDDEN_DEVICE_CHANGED && !strcmp(slurp("mass0:/hidden.txt"), "0\tOnB\n"));
    /* The file is cut through that handle: a shorter list is cut there; a driver without the cut writes a list that
     * grows, not one that shrinks, whose file gets its bytes back, as it does when another device comes or goes
     * meanwhile. An emptied list leaves the file empty: removing it would go by path. */
    auto listOnA = [&](const char *text) {
        put("mass0:/hidden.txt", text);
        mountStamp = bdmGeneration;
        hiddenReload(&dev);
        assert(hiddenMountOf(&dev, &mountA));
    };
    listOnA("0\tBeta\n0\tAlpha\n");
    truncateAnswer = 0;
    assert(job(HIDDEN_JOB_SET, &mountA, "Gamma", 1) == 1 && !strcmp(slurp("mass0:/hidden.txt"), "0\tBeta\n0\tAlpha\n0\tGamma\n"));
    assert(job(HIDDEN_JOB_SET, &mountA, "Beta", 0) == 0 && !strcmp(slurp("mass0:/hidden.txt"), "0\tBeta\n0\tAlpha\n0\tGamma\n"));
    assert(hiddenCachedCount(&dev) == 3);
    cutMovesGeneration = 1;
    assert(job(HIDDEN_JOB_SET, &mountA, "Beta", 0) == 0 && !strcmp(slurp("mass0:/hidden.txt"), "0\tBeta\n0\tAlpha\n0\tGamma\n"));
    cutMovesGeneration = 0;
    truncateAnswer = BDM_IOCTL_TRUNCATE;
    listOnA("0\tBeta\n0\tAlpha\n0\tGamma\n");
    cuts = 0;
    assert(job(HIDDEN_JOB_SET, &mountA, "Beta", 0) == 1 && !strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n0\tGamma\n") && cuts == 1);
    seekFailsAt = 2; /* the read tells the size, the write cannot: nothing is written */
    assert(job(HIDDEN_JOB_SET, &mountA, "Alpha", 0) == 0 && seekFailsAt == 0 && !strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n0\tGamma\n"));
    listOnA("0\tAlpha\n");
    openFailsWith = 1; /* FatFs FR_DISK_ERR: no answer is no proof the file is not there, even for an emptied list */
    assert(job(HIDDEN_JOB_SET, &mountA, "Alpha", 0) == 0 && !strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n"));
    listOnA("0\tAlpha\n0\tGamma\n");
    closeFailsAt = 2; /* the read's close, then the write's: what it held may not be on the stick */
    assert(job(HIDDEN_JOB_SET, &mountA, "Delta", 1) == 0 && closeFailsAt == 0 && hiddenCachedCount(&dev) == 2);
    listOnA("0\tAlpha\n0\tGamma\n");
    assert(job(HIDDEN_JOB_SET, &mountA, "Gamma", 0) == 1 && job(HIDDEN_JOB_SET, &mountA, "Alpha", 0) == 1);
    assert(exists("mass0:/hidden.txt") && !strcmp(slurp("mass0:/hidden.txt"), "") && hiddenCachedCount(&dev) == 0);
    /* No file on A: one is made for a list with a name in it, never over one that stands there by then (B came while
     * bdm's thread was held off, so its arrival has not reached the EE). */
    unlink("mass0:/hidden.txt");
    mountStamp = bdmGeneration;
    hiddenReload(&dev);
    assert(hiddenMountOf(&dev, &mountA) && hiddenCachedCount(&dev) == 0);
    assert(job(HIDDEN_JOB_SET, &mountA, "Gamma", 1) == 1 && !strcmp(slurp("mass0:/hidden.txt"), "0\tGamma\n"));
    unlink("mass0:/hidden.txt");
    swapBeforeWrite = "0\tOnB\n";
    swapWriteCall = 2;
    swapSeen = 0;
    assert(job(HIDDEN_JOB_SET, &mountA, "Gamma", 1) == 0 && swapBeforeWrite == NULL && !strcmp(slurp("mass0:/hidden.txt"), "0\tOnB\n"));
    /* bdm's thread runs at last: A's removal and B's arrival reach the EE, and the slot is identified as B. */
    auto caughtUp = [&] {
        bdmGeneration += 2;
        slotVolume = volumeNow;
    };
    caughtUp();
    /* 5h. B is mounted while bdm's thread is held off for the whole swap, so A's removal has not reached the EE and the
     * generation has not moved: the open that meets B is told apart by the volume its handle says it is on. B's own
     * list stays as it was, none is written onto B (the file made on B is left empty: no list), and A's list in memory
     * keeps what it held. An emptied list whose file is gone by the write is not taken as saved: the file it was read
     * from is not there, so nothing says which stick answers. */
    auto unseenSwap = [&](const char *listA, const char *listB, int kind, const char *game, int hide) {
        listOnA(listA);
        const int before = hiddenCachedCount(&dev);
        swapBeforeWrite = listB;
        swapSeen = 0;
        hiddenJobGame(kind, &dev, &mountA, 0, game, hide);
        assert(hiddenJobStart() == 1 && swapBeforeWrite == NULL); /* B came at the write's open */
        const int result = hiddenJob.result;
        assert(result != HIDDEN_DEVICE_CHANGED || hiddenCachedCount(&dev) == before);
        caughtUp();
        return result;
    };
    assert(unseenSwap("0\tAlpha\n", "0\tOnB\n0\tBeta\n", HIDDEN_JOB_SET, "Gamma", 1) == HIDDEN_DEVICE_CHANGED);
    assert(!strcmp(slurp("mass0:/hidden.txt"), "0\tOnB\n0\tBeta\n"));
    assert(unseenSwap("0\tAlpha\n", "0\tOnB\n", HIDDEN_JOB_SET, "Alpha", 0) == HIDDEN_DEVICE_CHANGED); /* A's last one */
    assert(!strcmp(slurp("mass0:/hidden.txt"), "0\tOnB\n"));
    assert(unseenSwap("0\tAlpha\n", "", HIDDEN_JOB_SET, "Gamma", 1) == HIDDEN_DEVICE_CHANGED);
    assert(!strcmp(slurp("mass0:/hidden.txt"), ""));
    assert(unseenSwap("0\tAlpha\n", "", HIDDEN_JOB_SET, "Alpha", 0) == HIDDEN_DEVICE_CHANGED && !exists("mass0:/hidden.txt"));
    listOnA("0\tAlpha\n");
    swapBeforeWrite = "0\tOnB\n";
    swapSeen = 0;
    assert(hiddenApplyChanges(&dev, one, 1, &mountA) == HIDDEN_DEVICE_CHANGED && !strcmp(slurp("mass0:/hidden.txt"), "0\tOnB\n"));
    caughtUp();
    /* No file on A and no names in its list: a change that leaves the list empty has nothing to write and makes no
     * file. Only a list read from a file needs that file there to be taken as saved. */
    unlink("mass0:/hidden.txt");
    mountStamp = bdmGeneration;
    hiddenReload(&dev);
    assert(hiddenMountOf(&dev, &mountA));
    hidden_entry_t showAlpha[1] = {};
    strcpy(showAlpha[0].name, "Alpha");
    assert(hiddenApplyChanges(&dev, showAlpha, 1, &mountA) == 1 && !exists("mass0:/hidden.txt"));
    /* Without a swap each write asks its handle once, then goes through it. A handle that cannot say, or a slot whose
     * volume was not known when the row was copied, writes nothing: unknown is no proof, not even against unknown. */
    listOnA("0\tAlpha\n");
    volumeAsks = 0;
    assert(job(HIDDEN_JOB_SET, &mountA, "Gamma", 1) == 1 && volumeAsks == 1 && !strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n0\tGamma\n"));
    volumeUnreadable = 1;
    assert(job(HIDDEN_JOB_SET, &mountA, "Beta", 1) == HIDDEN_DEVICE_CHANGED && !strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n0\tGamma\n"));
    slotVolume = 0;
    listOnA("0\tAlpha\n");
    assert(job(HIDDEN_JOB_SET, &mountA, "Beta", 1) == HIDDEN_DEVICE_CHANGED && !strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n"));
    volumeUnreadable = 0;
    assert(job(HIDDEN_JOB_SET, &mountA, "Beta", 1) == HIDDEN_DEVICE_CHANGED && !strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n"));
    slotVolume = volumeNow;
    /* Elsewhere no generation counts: a USB stick that comes or goes is nothing to a memory card. */
    snprintf(prefixBuf, sizeof(prefixBuf), "dev/");
    mountStamp = 0;
    assert(hiddenMountOf(&dev, &onA));
    bdmGeneration++;
    assert(job(HIDDEN_JOB_LOOKUP, &onA, "Alpha", 0) == 1);
    unlink("mass0:/hidden.txt");

    /* 5e. Manage Hidden Games opening: each list is read once, on the worker. Cancel leaves the rest unread, and
     * opening it again waits for that job and reads each list once, not twice. */
    item_list_t dev2 = {ETH_MODE, 1, &gs, 0};
    auto readLists = [&] {
        hiddenJob.kind = HIDDEN_JOB_READ;
        hiddenJob.applyCount = 0;
        hiddenJob.readCount = 2;
        hiddenJob.readSources[0] = &dev;
        hiddenJob.readSources[1] = &dev2;
        return hiddenJobStart();
    };
    readsBefore = testOpens;
    assert(readLists() == 1 && testOpens == readsBefore + 2);
    assert(hiddenCopyEntries(&dev, snapshot, 8, NULL) == 1 && hiddenCopyEntries(&dev2, snapshot, 8, NULL) == 1);
    readsBefore = testOpens;
    cancelAtFrame = frames + 1;
    assert(readLists() == 0);
    cancelAtFrame = 0;
    assert(hiddenJobWait() == 1 && testOpens == readsBefore); /* cancelled before its turn: nothing read */
    assert(readLists() == 1 && testOpens == readsBefore + 2);
    readsBefore = testOpens;
    onOpen = [] { hiddenJob.cancelled = 1; }; /* Cancel while the first list is being read */
    (void)readLists();
    onOpen = NULL;
    assert(!hiddenJob.busy && testOpens == readsBefore + 1);

    /* 5f. Its rows: a game is listed once, as its page shows it when both the page and the saved list have it;
     * the same name on another device or as a PS1 game is another game. */
    hidden_rows_t found = {};
    hiddenRowsAdd(&found, &dev, 0, "Alpha", "Alpha (shown)", "MMCE", 1);
    hiddenRowsAdd(&found, &dev, 0, "Alpha", "Alpha", "MMCE", 1); /* ...and from the saved list */
    hiddenRowsAdd(&found, &dev, 1, "Alpha", "Alpha", "MMCE", 0);
    hiddenRowsAdd(&found, &dev2, 0, "Alpha", NULL, "SMB", 0);
    hiddenRowsAdd(&found, &dev, 0, "", NULL, "MMCE", 1);
    assert(found.count == 3 && !strcmp(found.rows[0].display, "Alpha (shown)") && found.rows[0].hidden && found.rows[0].initialHidden);
    assert(found.rows[1].ps1 && !strcmp(found.rows[1].display, "[PS1] Alpha") && found.rows[2].source == &dev2 && !strcmp(found.rows[2].name, "Alpha"));
    /* A large library: each game is looked up, not compared with every one before it. */
    char many[32];
    compares = 0;
    for (int i = 0; i < 4096; i++) {
        snprintf(many, sizeof(many), "Game %04d", i);
        hiddenRowsAdd(&found, &dev, 0, many, many, "MMCE", 0);
    }
    assert(found.count == 3 + 4096 && !found.noMemory && compares < 100000);
    for (int i = 0; i < 4096; i += 97) {
        snprintf(many, sizeof(many), "Game %04d", i);
        hiddenRowsAdd(&found, &dev, 0, many, many, "MMCE", 1);
    }
    assert(found.count == 3 + 4096);
    free(found.rows);
    /* No memory for another row: what was collected stays and the list says it is not whole. */
    found = {};
    growsLeft = 1;
    for (int i = 0; i < 200; i++) {
        snprintf(many, sizeof(many), "Game %04d", i);
        hiddenRowsAdd(&found, &dev, 0, many, many, "MMCE", 0);
    }
    assert(found.count == 64 && !strcmp(found.rows[63].name, "Game 0063") && found.noMemory);
    free(found.rows);

    /* Manage Hidden Games' Save: written only to the device its rows came from, as the jobs above */
    char collected[160];
    auto fillApply = [&](unsigned int stamp, unsigned int generation, const char *game, int hide) {
        hiddenJob.kind = HIDDEN_JOB_APPLY;
        hiddenJob.applyCount = 1;
        hidden_apply_t *a = &hiddenJob.apply[0];
        a->source = &dev;
        a->changes = static_cast<hidden_entry_t *>(calloc(1, sizeof(hidden_entry_t)));
        a->count = 1;
        snprintf(a->changes[0].name, sizeof(a->changes[0].name), "%s", game);
        a->changes[0].hidden = hide;
        snprintf(a->mount.prefix, sizeof(a->mount.prefix), "%s", collected);
        a->mount.stamp = stamp;
        a->mount.generation = generation;
        a->mount.volume = strncmp(collected, "mass", 4) ? 0 : slotVolume;
        a->result = 99;
    };
    auto apply = [&](unsigned int stamp, unsigned int generation, const char *game, int hide) {
        fillApply(stamp, generation, game, hide);
        assert(hiddenJobStart() == 1 && hiddenJob.apply[0].changes == NULL);
        return hiddenJob.apply[0].result;
    };
    strcpy(collected, prefixBuf);
    marks = dirtyMarks;
    assert(apply(mountStamp, 0, "Gamma", 1) == 1 && !strcmp(slurp("dev/hidden.txt"), "0\tAlpha\n0\tGamma\n") && dirtyMarks == marks + 1);
    assert(hiddenJob.apply[0].hidden == 2); /* the count on the saved list... */
    put("dev/hidden.txt", "0\tGamma\n"); /* ...with what a PC took off it while the manager was open */
    assert(apply(mountStamp, 0, "Beta", 1) == 1 && hiddenJob.apply[0].hidden == 2);
    put("dev/hidden.txt", "0\tAlpha\n0\tGamma\n");
    hiddenReload(&dev);
    marks = dirtyMarks - 1;
    assert(apply(mountStamp + 1, 0, "Delta", 1) == -2 && dirtyMarks == marks + 1); /* rows of another mount */
    snprintf(collected, sizeof(collected), "other/");
    assert(apply(mountStamp, 0, "Delta", 1) == -2); /* rows of another prefix */
    assert(strstr(slurp("dev/hidden.txt"), "Delta") == NULL);
    strcpy(collected, prefixBuf);
    cancelAtFrame = frames + 1; /* Cancel before the worker gets to it: dropped, the copy freed */
    fillApply(mountStamp, 0, "Delta", 1);
    assert(hiddenJobStart() == 0);
    cancelAtFrame = 0;
    assert(hiddenJobWait() == 1 && hiddenJob.apply[0].changes == NULL && hiddenJob.apply[0].result == 0);
    assert(strstr(slurp("dev/hidden.txt"), "Delta") == NULL);
    fclose(fopen("mass0:/hidden.txt", "w")); /* on mass a missing file is told by FatFs codes, not ENOENT */
    snprintf(prefixBuf, sizeof(prefixBuf), "mass0:/");
    bdmGeneration = mountStamp = 4; /* the list was built in the generation the rows were collected in */
    strcpy(collected, prefixBuf);
    assert(apply(4, 4, "Alpha", 1) == 1 && !strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n"));
    bdmGeneration = 5; /* a device came or went since */
    assert(apply(4, 4, "Beta", 1) == -2);
    assert(apply(4, 5, "Beta", 1) == -2); /* rows of a list built in an older generation */
    assert(!strcmp(slurp("mass0:/hidden.txt"), "0\tAlpha\n"));
    snprintf(prefixBuf, sizeof(prefixBuf), "dev/");
    modules[MMCE_MODE].support = NULL;

    /* 3. delete everything */
    strcpy(games[0].startup, "SLUS_123.45"), games[0].parts = 2;
    strcpy(games[1].startup, "SLES_555.55"), games[1].parts = 1;
    strcpy(games[2].startup, "SCUS_999.99"), games[2].parts = 1;
    mkdir("dev/CFG", 0777), mkdir("dev/ART", 0777), mkdir("dev/CHT", 0777), mkdir("dev/VMC", 0777);
    put("dev/CFG/SLUS_123.45.cfg"), put("dev/CFG/SLES_555.55.cfg");
    put("dev/ART/SLUS_123.45_COV.png"), put("dev/ART/slus_123.45_bg_00.JPG"), put("dev/ART/SLUS_123.45_SCR.jpeg");
    put("dev/ART/SLUS_123.45_COV.txt"), put("dev/ART/SLUS_123.456_COV.png"), put("dev/ART/SLES_555.55_COV.png");
    put("dev/CHT/SLUS_123.45.CHT"), put("dev/VMC/SLUS_123.45_0.bin");
    gm_delete_plan_t plan;
    assert(gmPlanDelete(&dev, 0, &plan) && plan.parts == 2 && !plan.shared);
    assert(plan.cfg == 1 && plan.art == 3 && plan.cht == 1 && plan.count == 5);
    assert(planned(&plan, "dev/CFG/SLUS_123.45.cfg") && planned(&plan, "dev/ART/slus_123.45_bg_00.JPG") && planned(&plan, "dev/CHT/SLUS_123.45.CHT"));
    assert(!planned(&plan, "dev/ART/SLUS_123.45_COV.txt") && !planned(&plan, "dev/ART/SLUS_123.456_COV.png"));
    assert(gmDeleteExtras(&plan) == 0 && gmDeleteExtras(&plan) == 5); /* already gone: each one counts */
    assert(!exists("dev/CFG/SLUS_123.45.cfg") && !exists("dev/ART/SLUS_123.45_COV.png") && !exists("dev/CHT/SLUS_123.45.CHT"));
    assert(exists("dev/VMC/SLUS_123.45_0.bin") && exists("dev/CFG/SLES_555.55.cfg") && exists("dev/ART/SLES_555.55_COV.png"));
    strcpy(games[2].startup, "SLES_555.55");                       /* a second copy of Beta */
    assert(gmPlanDelete(&dev, 1, &plan) && plan.shared && plan.count == 0);
    games[1].format = GAME_FORMAT_FOLDER;
    assert(!gmPlanDelete(&dev, 1, &plan));
    assert(!gmPlanDelete(&fav, 2, &plan));                            /* a Favourites row: its device deletes */
    deletable = 0;
    assert(!gmPlanDelete(&dev, 2, &plan));                            /* the source has no delete */
    deletable = 1;
    dev.mode = HDD_MODE;
    assert(!gmPlanDelete(&dev, 2, &plan));                            /* no partition delete */
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='ripps2-manage-') as temp:
    src = Path(temp) / 'manage.cpp'
    src.write_text(program)
    exe = Path(temp) / 'manage.exe'
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-unused-parameter',
                    '-fsanitize=address,undefined', str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], cwd=temp, check=True)
print('ok   hidden.txt: per device, PS2/PS1 apart, round trip, empty list removed, failed write changes nothing')
print('ok   hidden.txt on BDM: written and cut through a handle checked behind its open; a stick swapped in first keeps its list')
print('ok   hidden.txt on BDM: the handle says which volume it is on; one mounted before the EE heard the old one go keeps its list')
print('ok   rows: device, Favourites/All Games by source, folders and apps never hidden; Hide/Show offered only where writable')
print('ok   jobs: lookup, set, forget and save run on the worker; Cancel drops a job not started; a refused job frees its copies')
print('ok   delete everything: CFG, art (any case) and cheats go; saves, other games and shared copies stay')

opl = (root / 'src/app/opl.cpp').read_text()
build = opl[opl.index('static void updateMenuFromGameList('):]
build = build[:build.index('\n}\n')]
assert build.index('->update(mdl->support);') < build.index('hiddenReload(mdl->support);')
assert ('const int hiddenNow = !isFolderRow && hiddenRowInfo(mdl->support, i, &offerHide);\n'
        '                if (hiddenNow && !gShowHidden)\n                    continue;') in build
assert build.index('hiddenRowInfo(mdl->support, i, &offerHide)') < build.index('gup = guiOpCreate(GUI_OP_APPEND_MENU);')
assert 'gup->submenu.hideState = offerHide ? (hiddenNow ? 2 : 1) : 0;' in build, 'the worker publishes what the game menu offers'
gui = (root / 'src/ui/gui.cpp').read_text()
assert 'result->item.hideState = item->submenu.hideState;' in gui
assert opl.count('ioInit();\n    hiddenInit();') == 2, 'both boots create the hidden-list lock'
fav = (root / 'src/sources/favsupport.cpp').read_text()
gather = fav[fav.index('static int favGatherAdd('):]
gather = gather[:gather.index('\n}\n')]
assert gather.index('hiddenHas(owner,') < gather.index('if (out == NULL)'), 'a hidden game must not be counted either'
everything = menu[menu.index('static int menuDeleteEverything('):]
everything = everything[:everything.index('\n}\n')]
assert everything.count('guiMsgBox(msg, 1, NULL) != 1') == 2, 'the delete asks twice'
assert everything.index('_STR_DELETE_GAME_LAST_CHECK') < everything.index('gs->deleteGame(support, id);') < everything.index('gmDeleteExtras(plan)')
assert 'for (part = 0; part < game.parts && !partLeft; part++)' in everything and everything.index('if (partLeft) {') < everything.index('gmDeleteExtras(plan)'), 'every part is gone before the extras go'
state = menu[menu.index('static int menuHiddenState('):menu.index('static void menuHideGame(')]
assert 'gEnableWrite' in state and 'item.hideState' in state
assert 'hiddenRowSource' not in state, 'the worker rewrites the rows outside guiLock: the menu reads only what it published'
hide = menu[menu.index('static void menuHideGame('):menu.index('static int menuDeleteEverything(')]
assert (hide.index('hiddenJobGame(HIDDEN_JOB_LOOKUP,') < hide.index('_STR_HIDDEN_LIST_UNREADABLE') < hide.index('_STR_MENU_ROW_CHANGED')
        < hide.index('_STR_HIDE_GAME_CONFIRM') < hide.index('hiddenJobGame(HIDDEN_JOB_SET,')), 'ask the worker, then confirm, then write'
run = menu[menu.index('static void hiddenJobRun('):]
run = run[:run.index('\n}\n')]
setBranch = run[run.index('HIDDEN_JOB_SET'):run.index('HIDDEN_JOB_FORGET')]
assert setBranch.index('hiddenSet(') < setBranch.index('hiddenRefresh(hiddenJob.source);'), 'a saved change rebuilds the pages'
applyBranch = run[run.index('HIDDEN_JOB_APPLY'):]
assert applyBranch.index('hiddenMountIs(') < applyBranch.index('hiddenApplyChanges(') < applyBranch.index('free(a->changes);'), 'another device is not touched'
refresh = menu[menu.index('static void hiddenRefresh('):menu.index('// ---- Hidden-list work on the I/O worker ----')]
assert 'libViewMarkDirty(source->mode);' in refresh and 'loadFavourites();' in refresh
deleteGame = menu[menu.index('static void menuDeleteGame('):]
deleteGame = deleteGame[:deleteGame.index('\n}\n')]
assert deleteGame.index('menuDeleteEverything(submenu, &row)') < deleteGame.index('_STR_DELETE_WARNING')
def last_gate(body, call):
    # the last `if (...)` whose condition makes the call: the write must stay behind it
    gates = [m.start() for m in re.finditer(r'\bif\s*\([^\n]*' + re.escape(call), body)]
    assert gates, call + ' must gate the write, not just run before it'
    return gates[-1]

# The list can be rebuilt while a dialog is up: each write checks the row is still the same game first.
assert deleteGame.index('_STR_DELETE_WARNING') < last_gate(deleteGame, 'menuRowBeginEdit(&row)') < deleteGame.index('deleteGame(support, row.id)')
assert everything.index('_STR_DELETE_GAME_LAST_CHECK') < last_gate(everything, 'menuRowBeginEdit(row)') < everything.index('gs->deleteGame(support, id);')
rename = menu[menu.index('static void menuRenameGame('):]
rename = rename[:rename.index('\n}\n')]
assert rename.index('guiShowKeyboard(') < last_gate(rename, 'menuRowBeginEdit(&row)') < rename.index('->rename(support, row.id, newName)')
assert 'selected_item' not in rename + deleteGame + everything + hide, 'the actions work from their copy of the row'
manager = menu[menu.index('static void menuShowHiddenGamesManager('):]
manager = manager[:manager.index('\n}\n')]
reading = manager.find('hiddenJob.kind = HIDDEN_JOB_READ;')
assert 0 <= manager.find('hiddenJobWait()') < reading, 'a read left by Cancel still owns the job: wait for it before filling the next'
assert reading < manager.index('hiddenJobStart()') < manager.index('while (ioHasPendingRequests())') < manager.index('hiddenCopyEntries('), 'the manager must read hidden.txt on the I/O worker and wait drawing frames before it copies'
assert re.search(r'const int readAgain = hiddenJobStart\(\);\s*if \(readAgain == 0\)\s*return;', manager), 'Cancel during the read leaves the manager'
assert 'hiddenReadFresh(' not in manager and 'ioPutRequest(IO_CUSTOM_SIMPLEACTION' not in manager, 'the menu thread must not read hidden.txt itself, nor queue a second reader'
assert manager.count('hiddenRowsAdd(') == 2 and manager.count('_STR_FM_ERR_MEMORY') == 1 and 'noMemory' in manager
# The manager's messages say what happened. A list too big names the limits, the file's size among them (a file of
# comments alone can pass it), and where to make it smaller; a checklist cut short by memory says games are missing.
base = (root / 'lng/tmpl/_base.yml').read_text(encoding='utf-8')
def lng(label):
    m = re.search(r'\n  label: ' + label + r'\n  string: "([^"]*)"', base)
    assert m, label + ' is missing from _base.yml'
    return m.group(1)
too_long = lng('HIDDEN_LIST_TOO_LONG')
assert re.findall(r'%[-+ #0-9.]*[a-zA-Z]', too_long) == ['%d', '%d', '%d'] and 'KB' in too_long and 'PC' in too_long, too_long
assert re.search(r'_l\(_STR_HIDDEN_LIST_TOO_LONG\),\s*HIDDEN_MAX,\s*HIDDEN_NAME_MAX - 1,\s*HIDDEN_FILE_MAX / 1024\)', manager), \
    'the limits come from the constants the list is read with'
no_memory = lng('HIDDEN_LIST_NO_MEMORY')
assert '%' not in no_memory and 'left out' in no_memory, no_memory
assert re.search(r'if \(noMemory\)[^\n]*\n\s*guiMsgBox\(_l\(_STR_HIDDEN_LIST_NO_MEMORY\)', manager), 'a list cut short by memory is said to be'
assert 'finalHidden += hiddenJob.apply[i].hidden;' in manager, 'the toast counts the lists as they were saved'
assert 'hiddenEntriesHave(saved, nSaved, ps1, name)' in manager and 'hiddenJobGame(' not in manager
assert manager.count('hiddenJobStart()') == 2 and manager.index('hiddenJob.kind = HIDDEN_JOB_APPLY;') < manager.rindex('hiddenJobStart()'), "the manager's save is a worker job"
assert 'hiddenJobGame(HIDDEN_JOB_FORGET, support, &mount, 0, name, 0);' in everything
# The device is noted while the I/O worker is paused and the row is known to be its game.
assert hide.index('menuRowBeginEdit(&row)') < hide.index('hiddenMountOf(source, &mount)') < hide.index('menuRowEndEdit();')
assert last_gate(everything, 'menuRowBeginEdit(row)') < everything.index('hiddenMountOf(support, &mount)') < everything.index('gs->deleteGame(support, id);')
assert hide.count('_STR_HIDDEN_DEVICE_CHANGED') == 2, 'the user is told that another device is in its place'

# 5. No menu-thread code reaches a call that waits for the list's lock or opens hidden.txt. In menusys.cpp
# only the worker's jobs and the row helpers the worker's page build calls may make them.
def strip_comments(text):
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    return re.sub(r'//[^\n]*', '', text)

def enclosing_function(text, pos):
    # the function whose body holds pos; a definition's own signature line counts as that function
    end = text.find('\n', pos)
    brace = end if text.startswith('\n{\n', end) else text.rfind('\n{\n', 0, pos)
    line = text[text.rfind('\n', 0, brace) + 1:brace]
    m = re.search(r'(\w+)\s*\(', line)
    return m.group(1) if m else line.strip()

blocking = ('hiddenHas', 'hiddenLookup', 'hiddenSet', 'hiddenApplyChanges', 'hiddenReadFresh', 'hiddenReload', 'hiddenRow',
            'hiddenRowInfo')
worker_side = {'hiddenJobRun', 'hiddenRowInfo', 'hiddenRow'}
code = strip_comments(menu)
for call in blocking:
    for m in re.finditer(r'\b' + call + r'\s*\(', code):
        fn = enclosing_function(code, m.start())
        if fn == call:
            continue  # its own definition
        assert fn in worker_side, f'{fn} (menu thread) calls {call}: hand it to the I/O worker as a job'
for path in ('src/app/opl.cpp', 'src/sources/favsupport.cpp'):
    text = strip_comments((root / path).read_text())
    for call in blocking:
        for m in re.finditer(r'\b' + call + r'\s*\(', text):
            fn = enclosing_function(text, m.start())
            assert fn in {'updateMenuFromGameList', 'favGatherAdd'}, f'{path}: {fn} calls {call} off the I/O worker'
gm = (root / 'src/sources/gamemanage.cpp').read_text()
for fn in ('int hiddenCachedCount(', 'int hiddenCopyEntries('):
    part = gm[gm.index(fn):]
    part = part[:part.index('\n}\n')]
    assert 'HiddenPollLock lock;' in part and 'SemaLock' not in part and 'hiddenLoad(' not in part, fn + ' must neither wait nor read'
print('ok   menu thread: no wait for the hidden list and no hidden.txt read or write; the jobs and row helpers only')
print('ok   wiring: hidden rows leave the page and the All Games gather; delete asks twice, parts first')
