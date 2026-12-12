// PS1 disc-id reads that a list scan leaves for later (see include/ps1settle.h).
//
// Threads: the scan (ps1SettleScanBegin / ps1SettleDefer) and the slice both run on the
// I/O worker, so the row list itself needs no lock. The GUI thread only reads the pending count and queues a
// slice (ps1SettleSchedule).
//
// A rescan replaces pending rows. Never commit a batch across a BDM generation change.
#include "include/opl.h"
#include "include/bdmsupport.h"
#include "include/sound.h"
#include "include/ps1settle.h"
#include "include/ps1idcache.h"
#include "include/vcdsupport.h"
#include "include/ioman.h"
#include "include/texcache.h" // cacheInvalidateFailMemo: a row that now has an id may have ID-named art
#include "include/diaglog.h"
#include "include/gui.h" // guiInactiveFrames: a slice stops when the user presses something

#include <stdlib.h>
#include <string.h>
#include <time.h>

namespace
{

// One folder's cache file and the root its rows resolve against (a POPS folder, or the device root for Ember).
struct SettleRoot
{
    SettleRoot *next;
    int refs;
    unsigned int generation;
    char *cachePath;
    char *sourceRoot;
};

struct SettleRow
{
    SettleRow *next;
    SettleRoot *root;
    unsigned char kind;
    unsigned char image;
    unsigned short nameAt; // name = text + nameAt; the name is a suffix of the key
    char text[];
};

SettleRoot *gRoots = NULL;
SettleRow *gHead = NULL;
SettleRow *gTail = NULL;
unsigned int gScanGeneration;

volatile int gPending = 0;
volatile int gSliceQueued = 0;
int gIdleAtQueue = 0;

// Totals of one background run (from the first deferred row to the last one read), for DIAG.TXT.
int gRunRead = 0, gRunIds = 0, gRunSlices = 0;
clock_t gRunStart = 0, gLastArtKick = 0;

char *dupText(const char *s)
{
    size_t n = strlen(s) + 1;
    char *d = (char *)malloc(n);
    if (d != NULL)
        memcpy(d, s, n);
    return d;
}

SettleRoot *rootFor(const char *cachePath, const char *sourceRoot)
{
    for (SettleRoot *r = gRoots; r != NULL; r = r->next)
        if (!strcmp(r->cachePath, cachePath) && !strcmp(r->sourceRoot, sourceRoot))
            return r;
    SettleRoot *r = (SettleRoot *)calloc(1, sizeof(SettleRoot));
    if (r == NULL)
        return NULL;
    r->cachePath = dupText(cachePath);
    r->sourceRoot = dupText(sourceRoot);
    if (r->cachePath == NULL || r->sourceRoot == NULL) {
        free(r->cachePath);
        free(r->sourceRoot);
        free(r);
        return NULL;
    }
    r->generation = gScanGeneration;
    r->next = gRoots;
    gRoots = r;
    return r;
}

void releaseRoot(SettleRoot *root)
{
    if (root == NULL || --root->refs > 0)
        return;
    for (SettleRoot **at = &gRoots; *at != NULL; at = &(*at)->next)
        if (*at == root) {
            *at = root->next;
            break;
        }
    free(root->cachePath);
    free(root->sourceRoot);
    free(root);
}

void freeRow(SettleRow *row)
{
    releaseRoot(row->root);
    free(row);
    if (gPending > 0)
        gPending--;
}

// Unlink every row of cachePath's folder: its scan is listing them again.
void dropRows(const char *cachePath)
{
    SettleRow *prev = NULL, *row = gHead;
    while (row != NULL) {
        SettleRow *next = row->next;
        if (!strcmp(row->root->cachePath, cachePath)) {
            if (prev == NULL)
                gHead = next;
            else
                prev->next = next;
            if (gTail == row)
                gTail = prev;
            freeRow(row);
        } else
            prev = row;
        row = next;
    }
}

bool settleDeviceChanged(const SettleRoot *root)
{
    return !strncmp(root->cachePath, "mass", 4) && root->generation != bdmGetGeneration();
}

void finishBatch(ps1_id_cache_t *cache, const SettleRoot *root)
{
    if (cache == NULL)
        return;
    if (settleDeviceChanged(root))
        ps1CacheDiscard(cache);
    else if (ps1CacheCloseKeep(cache) != 0)
        LOG("[PS1] could not write %s\n", root->cachePath);
}

void settleSlice(void)
{
    const clock_t start = clock();
    const clock_t limit = (clock_t)PS1_SETTLE_SLICE_MS * (CLOCKS_PER_SEC / 1000);
    ps1_id_cache_t *cache = NULL;
    const SettleRoot *cacheRoot = NULL;
    int ids = 0;
    // A press resets the GUI's idle count. Stop at the next row then: the menu wants the device (MMCE and MX4SIO
    // share SIO2 with the pads, and a cover read waits for the device), and the next idle stretch carries on.
    // Input may already have arrived while the request was waiting to run.
    const int idleAtStart = guiInactiveFrames;
    if (idleAtStart < gIdleAtQueue) {
        gSliceQueued = 0;
        return;
    }

    gRunSlices++;
    while (gHead != NULL && !ioAbortRequested() && guiInactiveFrames >= idleAtStart && clock() - start < limit) {
        if (ioHasForegroundRequests() || cacheHasPendingArt() || !bgmDiscretionaryIoAllowed())
            break;
        if (settleDeviceChanged(gHead->root)) {
            finishBatch(cache, cacheRoot);
            cache = NULL;
            cacheRoot = NULL;
            SettleRow *stale = gHead;
            gHead = stale->next;
            if (!gHead)
                gTail = NULL;
            freeRow(stale);
            continue;
        }
        SettleRow *row = gHead;
        gHead = row->next;
        if (gHead == NULL)
            gTail = NULL;
        // Rows come in scan order, so one cache file serves a run of them: read it once, write it once.
        if (cache == NULL || cacheRoot == NULL || cacheRoot != row->root) {
            finishBatch(cache, cacheRoot);
            cache = ps1CacheOpen(row->root->cachePath);
            cacheRoot = row->root;
        }
        // The disc read finds the row's folder through the id memo, which a BDM hotplug clears for the mass devices
        // (vcdInvalidateGameIdsUnder): note it again, as the scan did (string work only).
        gVcdSupport.noteScanDir(row->text + row->nameAt, row->root->sourceRoot, row->kind);
        const int r = gVcdSupport.settleRowId(cache, row->text, row->text + row->nameAt, row->kind, row->root->sourceRoot, row->image, 1);
        if (r >= VcdSupport::PS1_SETTLE_READ_NONE)
            gRunRead++;
        if (r == VcdSupport::PS1_SETTLE_READ_ID) {
            gRunIds++;
            ids++;
        }
        // The root outlives this row while the cache it names is open: release it only after the next switch.
        if (cacheRoot == row->root && row->root->refs == 1) {
            finishBatch(cache, cacheRoot);
            cache = NULL;
            cacheRoot = NULL;
        }
        freeRow(row);
    }
    finishBatch(cache, cacheRoot);

    // A row whose art was looked for by name, and missed, keeps that answer until the art memo is opened again.
    // Its id may name art that exists: open the question, at most every two seconds and once at the end.
    const clock_t now = clock();
    if (gRunIds > 0 && (gHead == NULL || (ids > 0 && now - gLastArtKick >= 2 * CLOCKS_PER_SEC))) {
        cacheInvalidateFailMemo();
        gLastArtKick = now;
    }
    if (gHead == NULL && gRunSlices > 0) {
        diagLog("ps1 ids: %d discs read while idle (%d with an id), %d slices, %d s", gRunRead, gRunIds, gRunSlices,
                (int)((now - gRunStart) / CLOCKS_PER_SEC));
        gRunRead = gRunIds = gRunSlices = 0;
    }
    gSliceQueued = 0;
}

} // namespace

void ps1SettleScanBegin(const char *cachePath)
{
    gScanGeneration = bdmGetGeneration();
    dropRows(cachePath);
}

void ps1SettleDefer(const char *cachePath, const char *key, const char *name, int kind, const char *sourceRoot, int image)
{
    if (cachePath == NULL || key == NULL || name == NULL || gPending >= 4096)
        return;
    const size_t keyLen = strlen(key), nameLen = strlen(name);
    if (keyLen < nameLen || strcmp(key + keyLen - nameLen, name) != 0 || keyLen > 0xFFFF)
        return;
    SettleRoot *root = rootFor(cachePath, sourceRoot != NULL ? sourceRoot : "");
    if (root == NULL)
        return;
    SettleRow *row = (SettleRow *)malloc(sizeof(SettleRow) + keyLen + 1);
    if (row == NULL) {
        if (root->refs == 0) {
            root->refs = 1;
            releaseRoot(root);
        }
        return;
    }
    root->refs++;
    row->next = NULL;
    row->root = root;
    row->kind = (unsigned char)kind;
    row->image = (unsigned char)image;
    row->nameAt = (unsigned short)(keyLen - nameLen);
    memcpy(row->text, key, keyLen + 1);
    if (gTail == NULL)
        gHead = row;
    else
        gTail->next = row;
    gTail = row;
    if (gPending == 0 && gRunSlices == 0)
        gRunStart = clock();
    gPending++;
}

int ps1SettlePending(void)
{
    return gPending;
}

void ps1SettleSchedule(void)
{
    if (gPending <= 0 || gSliceQueued || !bgmDiscretionaryIoAllowed())
        return;
    gIdleAtQueue = guiInactiveFrames;
    gSliceQueued = 1;
    if (ioPutRequestBackground(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&settleSlice), "PS1 IDs") != IO_OK)
        gSliceQueued = 0;
}
