"""Execute the PS1 RetroGEM id memo, the id-keyed cover-art probe and the id-keyed CFG merge.

PS1 rows (POPStarter .VCD and Ember .CUE) look up ART/<RetroGEM id>_*.png first and fall back to the
row name (original #1049). CFG/<id>.cfg applies the same way: the whole file when the row has no
CFG/<name>.cfg, only the display metadata the name cfg lacks beside one; the id file is never the save
target. The ItemText caption shows the id for both cores. The id comes from
one session memo, keyed by (row name, core, source root): a disc-verified id beats the filename parse, an Ember
row resolves disc 1 the way the launch barcode does (discs.txt first), and nothing does device IO
on the render or CFG paths.
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
vcd = (ROOT / 'src/sources/vcdsupport.cpp').read_text()
vcd_h = (ROOT / 'include/vcdsupport.h').read_text()
elems = (ROOT / 'src/gfx/themeelems.cpp').read_text()
artload = (ROOT / 'src/gfx/artload.cpp').read_text()
texcache = (ROOT / 'src/gfx/texcache.cpp').read_text()
gamesource = (ROOT / 'src/sources/gamesource.cpp').read_text()
supportbase = (ROOT / 'src/sources/supportbase.cpp').read_text()
cue = (ROOT / 'src/sources/cuesupport.cpp').read_text()


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2]


cache_src = (ROOT / 'src/sources/ps1idcache.cpp').read_text().replace('#include "include/ps1idcache.h"', (ROOT / 'include/ps1idcache.h').read_text())
klass = re.search(r'class VcdSupport\n\{.*?\n\};', vcd_h, re.S).group()
row_enum = re.search(r'enum\s*\{\s*PS1_ROW_VCD.*?\};', vcd_h, re.S).group()
memo = vcd[vcd.index('constexpr int VCD_ID_PROBE_BUDGET'):vcd.index('int ps1RowIdCached(')]
memo += function(vcd, 'int ps1RowIdCached(')
extract = function(vcd, 'int vcdExtractGameId(')
skip = function(vcd, 'static int vcdSkipPopstarterPrefix(') if 'static int vcdSkipPopstarterPrefix(' in vcd else None
assert skip is not None, 'vcdExtractGameId prefix helper moved'

MEMO_HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
constexpr int VCD_ID_MAX = 16;
constexpr int RETROGEM_GAMEID_MAX = 12;
constexpr int IO_CUSTOM_SIMPLEACTION = 1, IO_OK = 0;
char gPopstarterPath[256];
unsigned int guiFrameId;
static int artBusy, bgmBusy, ioFails, ioCalls, discReads, cueReads;
static void (*queued)(void);
static void DIntr(void) {}
static void EIntr(void) {}
static int cacheHasPendingArt(void) { return artBusy; }
static int bgmDiscretionaryIoAllowed(void) { return !bgmBusy; }
static int ioPutRequest(int type, void *fn) { assert(type == IO_CUSTOM_SIMPLEACTION); ioCalls++; if (ioFails) return 1; queued = (void (*)(void))fn; return IO_OK; }
/* The disc: a VCD image's SYSTEM.CNF id, or "" when the read fails. */
static char vcdDisc[32] = "SLUS-01234";
static char cueDisc[32] = "SCES_000.02";
static char lastPath[640];
static int retrogemGetVcdGameID(const char *path, char *out, int size) { discReads++; snprintf(lastPath, sizeof(lastPath), "%s", path); snprintf(out, size, "%s", vcdDisc); return vcdDisc[0] != '\0'; }
static int retrogemGetPs1ImageGameID(const char *path, char *out, int size) { discReads++; snprintf(lastPath, sizeof(lastPath), "%s", path); snprintf(out, size, "%s", cueDisc); return cueDisc[0] != '\0'; }
/* Disc 1 per discs.txt; the real resolver is executed by test_retrogem_ember.py. */
static int cueResolveFirstDiscImage(const char *dev, const char *name, char *out, int size) { cueReads++; snprintf(out, size, "%sEMBER/games/%s/Disc 1.cue", dev, name); return 1; }
@ROWS@
@SKIP@
@EXTRACT@
@CACHE@
@CLASS@
VcdSupport gVcdSupport;
static unsigned comparisons;
static int compareNames(const char *a, const char *b) { ++comparisons; return strcmp(a,b); }
#define strcmp compareNames
@MEMO@
#undef strcmp
/* The verify-everything request the art path used to make; the memo still supports it (verifyParsedName=1). */
static void ps1RowIdRequest(const char *name, int kind, const char *root) { gVcdSupport.requestRowId(name, kind, 1, root); }
static void run(void) { void (*fn)(void) = queued; queued = NULL; assert(fn != NULL); fn(); }
static const char *cached(const char *name, int kind) { static char id[VCD_ID_MAX]; return ps1RowIdCached(name, kind, id, sizeof(id), NULL) ? id : NULL; }
static const char *cachedOn(const char *name, int kind, const char *root) { static char id[VCD_ID_MAX]; return ps1RowIdCached(name, kind, id, sizeof(id), root) ? id : NULL; }
int main(void)
{
    char id[VCD_ID_MAX];
    int calls;
    for (int i = 0; i < VCD_ID_MEMO_MAX; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "Library %d", i);
        gVcdSupport.noteScanDir(name, "mass0:/POPS");
    }
    printf("PS1 index: %u comparisons registering %d rows\n", comparisons, VCD_ID_MEMO_MAX);
    assert(comparisons < 16 * VCD_ID_MEMO_MAX && discReads == 0);
    vcdInvalidateGameIds();
    /* Free filename parse answers before any disc read: provisional, zero IO. */
    gVcdSupport.noteScanDir("SLUS_999.99.Crash", "mass0:/POPS");
    assert(!strcmp(cached("SLUS_999.99.Crash", PS1_ROW_VCD), "SLUS_999.99") && discReads == 0);
    assert(cached("Crash", PS1_ROW_VCD) == NULL);
    /* Lightspan rows (CosmicScale's PSBBN names) parse for free too; a near miss does not. */
    assert(vcdExtractGameId("LSP99016.101.Science is Elementary 1", id, sizeof(id)) == 12 && !strcmp(id, "LSP99016.101"));
    assert(vcdExtractGameId("XX.lsp99016.101", id, sizeof(id)) == 12 && !strcmp(id, "LSP99016.101"));
    assert(!vcdExtractGameId("LSP99016.10", id, sizeof(id)) && !vcdExtractGameId("LSP99016.101x", id, sizeof(id)));
    assert(vcdExtractGameId("SLPM_862.47.Metal Gear Solid", id, sizeof(id)) == 11 && !strcmp(id, "SLPM_862.47"));
    /* The caption keeps its zero-IO contract for well-named rows; metadata still verifies them. */
    vcdRequestDisplayId("SLUS_999.99.Crash", PS1_ROW_VCD, "mass0:");
    assert(ioCalls == 0);
    ps1RowIdRequest("SLUS_999.99.Crash", PS1_ROW_VCD, "mass0:");
    assert(ioCalls == 1);
    ps1RowIdRequest("SLUS_999.99.Crash", PS1_ROW_VCD, "mass0:"); /* queued: deduped */
    assert(ioCalls == 1);
    run();
    assert(!strcmp(lastPath, "mass0:/POPS/SLUS_999.99.Crash.VCD"));
    /* The disc beats the name, canonicalized to the caption's one shape. */
    assert(!strcmp(cached("SLUS_999.99.Crash", PS1_ROW_VCD), "SLUS_012.34"));
    assert(ps1RowIdCached("SLUS_999.99.Crash", PS1_ROW_VCD, id, sizeof(id), "mass0:") && !strcmp(id, "SLUS_012.34"));
    ps1RowIdRequest("SLUS_999.99.Crash", PS1_ROW_VCD, "mass0:"); /* resolved: never read again */
    assert(ioCalls == 1);

    /* Kinds never cross: an Ember folder named like a VCD has its own entry, resolved from disc 1. */
    gVcdSupport.noteScanDir("SLUS_999.99.Crash", "mass0:/", PS1_ROW_CUE);
    assert(!strcmp(cached("SLUS_999.99.Crash", PS1_ROW_CUE), "SLUS_999.99"));
    ps1RowIdRequest("SLUS_999.99.Crash", PS1_ROW_CUE, "mass0:");
    run();
    assert(cueReads == 1 && !strcmp(lastPath, "mass0:/EMBER/games/SLUS_999.99.Crash/Disc 1.cue"));
    assert(!strcmp(cached("SLUS_999.99.Crash", PS1_ROW_CUE), "SCES_000.02"));
    assert(!strcmp(cached("SLUS_999.99.Crash", PS1_ROW_VCD), "SLUS_012.34"));
    assert(!ps1RowIdCached("Never", PS1_ROW_VCD, id, sizeof(id), "mass0:"));

    /* The caption asks for an Ember row's own (CUE) entry: a folder without an id in its name is
       read from disc 1 once, and a well-named folder costs nothing. */
    gVcdSupport.noteScanDir("Ape Escape (USA)", "mass0:/", PS1_ROW_CUE);
    assert(cached("Ape Escape (USA)", PS1_ROW_CUE) == NULL);
    calls = ioCalls;
    vcdRequestDisplayId("SLUS_999.99.Crash", PS1_ROW_CUE, "mass0:");
    assert(ioCalls == calls);
    vcdRequestDisplayId("Ape Escape (USA)", PS1_ROW_CUE, "mass0:");
    assert(ioCalls == calls + 1);
    run();
    assert(!strcmp(cached("Ape Escape (USA)", PS1_ROW_CUE), "SCES_000.02"));
    assert(cached("Ape Escape (USA)", PS1_ROW_VCD) == NULL);

    /* Busy art/BGM IO defers (no read), throttled by frame, then resolves. */
    gVcdSupport.noteScanDir("Spyro", "pfs0:/", PS1_ROW_VCD);
    artBusy = 1;
    int reads = discReads;
    ps1RowIdRequest("Spyro", PS1_ROW_VCD, "pfs0:");
    run();
    assert(discReads == reads);
    ps1RowIdRequest("Spyro", PS1_ROW_VCD, "pfs0:");
    assert(queued == NULL); /* inside the backoff window */
    artBusy = 0;
    guiFrameId += 91;
    ps1RowIdRequest("Spyro", PS1_ROW_VCD, "pfs0:");
    run();
    assert(!strcmp(lastPath, "pfs0:/Spyro.VCD")); /* dir with a trailing slash: no double separator */

    /* A disc with no id retries a bounded number of times, then is absent for the session. */
    vcdDisc[0] = '\0';
    gVcdSupport.noteScanDir("Junk", "mass0:/POPS");
    for (int i = 0; i < 10; i++) {
        guiFrameId += 200;
        ps1RowIdRequest("Junk", PS1_ROW_VCD, "mass0:");
        if (queued)
            run();
    }
    assert(cached("Junk", PS1_ROW_VCD) == NULL);
    reads = discReads;
    guiFrameId += 200;
    ps1RowIdRequest("Junk", PS1_ROW_VCD, "mass0:");
    assert(queued == NULL && discReads == reads);

    /* The same name on another card gets its own read and answer. */
    strcpy(vcdDisc, "SCUS_944.26");
    gVcdSupport.noteScanDir("Junk", "mmce0:/POPS");
    ps1RowIdRequest("Junk", PS1_ROW_VCD, "mmce0:");
    run();
    assert(!strcmp(lastPath, "mmce0:/POPS/Junk.VCD") && !strcmp(cachedOn("Junk", PS1_ROW_VCD, "mmce0:"), "SCUS_944.26"));

    /* Same-named rows on two cards keep independent ids and queued reads. */
    gVcdSupport.noteScanDir("Shared", "mmce0:/POPS");
    gVcdSupport.noteScanDir("Shared", "mmce1:/POPS");
    strcpy(vcdDisc, "SLUS-00001");
    ps1RowIdRequest("Shared", PS1_ROW_VCD, "mmce0:");
    run();
    assert(!strcmp(lastPath, "mmce0:/POPS/Shared.VCD"));
    assert(!strcmp(cachedOn("Shared", PS1_ROW_VCD, "mmce0:"), "SLUS_000.01"));
    strcpy(vcdDisc, "SLUS-00002");
    ps1RowIdRequest("Shared", PS1_ROW_VCD, "mmce1:");
    run();
    assert(!strcmp(lastPath, "mmce1:/POPS/Shared.VCD"));
    assert(!strcmp(cachedOn("Shared", PS1_ROW_VCD, "mmce1:"), "SLUS_000.02"));
    assert(!strcmp(cachedOn("Shared", PS1_ROW_VCD, "mmce0:"), "SLUS_000.01"));
    assert(cachedOn("Shared", PS1_ROW_VCD, NULL) == NULL); /* ambiguous without a root */

    /* A rootless compatibility request still resolves when the name is unique. */
    gVcdSupport.noteScanDir("Legacy", "mass0:/POPS");
    strcpy(vcdDisc, "SCUS_944.26");
    ps1RowIdRequest("Legacy", PS1_ROW_VCD, NULL);
    run();
    assert(!strcmp(lastPath, "mass0:/POPS/Legacy.VCD"));
    assert(!strcmp(cached("Legacy", PS1_ROW_VCD), "SCUS_944.26"));

    /* The HDD's scratch and data-home mounts are the same source for this key. */
    gVcdSupport.noteScanDir("HDD Shared", "pfs1:/");
    strcpy(vcdDisc, "SCUS_944.26");
    ps1RowIdRequest("HDD Shared", PS1_ROW_VCD, "pfs0:");
    run();
    assert(!strcmp(lastPath, "pfs1:/HDD Shared.VCD"));
    assert(!strcmp(cachedOn("HDD Shared", PS1_ROW_VCD, "pfs0:"), "SCUS_944.26"));

    /* A second card scanned after queueing cannot strand the selected entry. */
    gVcdSupport.noteScanDir("Race", "mass0:/POPS");
    strcpy(vcdDisc, "SLUS-00003");
    ps1RowIdRequest("Race", PS1_ROW_VCD, NULL);
    gVcdSupport.noteScanDir("Race", "mmce1:/POPS");
    run();
    assert(!strcmp(lastPath, "mass0:/POPS/Race.VCD"));
    assert(!strcmp(cachedOn("Race", PS1_ROW_VCD, "mass0:"), "SLUS_000.03"));
    ps1RowIdRequest("Race", PS1_ROW_VCD, "mass0:"); /* resolved, not stuck queued */
    assert(queued == NULL);

    /* A failed enqueue throttles instead of spinning. */
    ioFails = 1;
    gVcdSupport.noteScanDir("Retry", "mass0:/POPS");
    calls = ioCalls;
    ps1RowIdRequest("Retry", PS1_ROW_VCD, "mass0:");
    ps1RowIdRequest("Retry", PS1_ROW_VCD, "mass0:");
    assert(ioCalls == calls + 1);
    ioFails = 0;

    /* Unscanned rows never touch a device; invalidation forgets everything. */
    ps1RowIdRequest("Unscanned", PS1_ROW_CUE, "mass0:");
    assert(queued == NULL);
    vcdInvalidateGameIds();
    assert(cached("Junk", PS1_ROW_VCD) == NULL);

    /* The scan settles ids against the cache file (PS1 games.bin): the disc is read once, ever. */
    {
        char path[128];
        snprintf(path, sizeof(path), "/tmp/ps1games-%d.bin", (int)getpid());
        unlink(path);
        snprintf(vcdDisc, sizeof(vcdDisc), "%s", "SLES-00500");
        int reads = discReads;
        ps1_id_cache_t *c = ps1CacheOpen(path);
        gVcdSupport.noteScanDir("Ridge Racer", "mass0:/POPS");
        gVcdSupport.noteScanDir("SLUS_000.07.Named", "mass0:/POPS");
        gVcdSupport.settleRowId(c, "0:Ridge Racer", "Ridge Racer", PS1_ROW_VCD, "mass0:/POPS", 0);
        gVcdSupport.settleRowId(c, "0:SLUS_000.07.Named", "SLUS_000.07.Named", PS1_ROW_VCD, "mass0:/POPS", 0);
        assert(discReads == reads + 1); /* the named row reads nothing, as a PS2 file name */
        assert(!strcmp(cached("Ridge Racer", PS1_ROW_VCD), "SLES_005.00"));
        assert(ps1CacheClose(c) == 0);
        /* Next session: the memo is empty, the file answers, no disc read. */
        vcdInvalidateGameIds();
        snprintf(vcdDisc, sizeof(vcdDisc), "%s", "WRONG-99999");
        c = ps1CacheOpen(path);
        gVcdSupport.noteScanDir("Ridge Racer", "mass0:/POPS");
        gVcdSupport.settleRowId(c, "0:Ridge Racer", "Ridge Racer", PS1_ROW_VCD, "mass0:/POPS", 0);
        assert(discReads == reads + 1);
        assert(!strcmp(cached("Ridge Racer", PS1_ROW_VCD), "SLES_005.00"));
        /* A disc with no id is read on three scans (a busy device looks the same), then never again. */
        vcdDisc[0] = '\0';
        for (int scan = 0; scan < 3; scan++) {
            if (scan) {
                assert(ps1CacheClose(c) == 0);
                vcdInvalidateGameIds();
                c = ps1CacheOpen(path);
            }
            int before = discReads;
            gVcdSupport.noteScanDir("Demo", "mass0:/POPS");
            gVcdSupport.settleRowId(c, "0:Demo", "Demo", PS1_ROW_VCD, "mass0:/POPS", 0);
            assert(discReads == before + 1);
        }
        assert(ps1CacheClose(c) == 0);
        int afterDemo = discReads;
        vcdInvalidateGameIds();
        c = ps1CacheOpen(path);
        gVcdSupport.noteScanDir("Demo", "mass0:/POPS");
        gVcdSupport.settleRowId(c, "0:Demo", "Demo", PS1_ROW_VCD, "mass0:/POPS", 0);
        assert(discReads == afterDemo && cached("Demo", PS1_ROW_VCD) == NULL);
        /* An Ember row keeps its image kind even when its name carries the id. */
        gVcdSupport.noteScanDir("SCES_000.02.Name", "mass0:/", PS1_ROW_CUE);
        gVcdSupport.settleRowId(c, "SCES_000.02.Name", "SCES_000.02.Name", PS1_ROW_CUE, "mass0:/", 3);
        int image = 0;
        assert(ps1CacheLookup(c, "SCES_000.02.Name", NULL, &image, NULL, 0) && image == 3);
        assert(discReads == afterDemo);
        ps1CacheDiscard(c);
        unlink(path);
    }

    /* A long first scan keeps what it reads: it saves as it goes (ps1CacheSave), and a scan stopped part way keeps
       every record, the ones it did not reach included (ps1CacheCloseKeep). No disc is read twice. */
    {
        char path[128];
        snprintf(path, sizeof(path), "/tmp/ps1save-%d.bin", (int)getpid());
        unlink(path);
        vcdInvalidateGameIds();
        snprintf(vcdDisc, sizeof(vcdDisc), "%s", "SLES-00500");
        int reads = discReads;
        ps1_id_cache_t *c = ps1CacheOpen(path);
        gVcdSupport.noteScanDir("Alpha", "mass0:/POPS");
        assert(gVcdSupport.settleRowId(c, "0:Alpha", "Alpha", PS1_ROW_VCD, "mass0:/POPS", 0, 0) == VcdSupport::PS1_SETTLE_DEFERRED);
        assert(discReads == reads);
        gVcdSupport.settleRowId(c, "0:Alpha", "Alpha", PS1_ROW_VCD, "mass0:/POPS", 0);
        gVcdSupport.noteScanDir("Beta", "mass0:/POPS");
        gVcdSupport.settleRowId(c, "0:Beta", "Beta", PS1_ROW_VCD, "mass0:/POPS", 0);
        assert(discReads == reads + 2);
        assert(ps1CacheSave(c) == 0 && ps1CacheSave(c) == 0);
        ps1CacheDiscard(c); /* a power-off: nothing after the save is written */
        /* The next scan knows both, and is stopped before it reaches Beta: Beta's record stays. */
        vcdInvalidateGameIds();
        c = ps1CacheOpen(path);
        gVcdSupport.noteScanDir("Alpha", "mass0:/POPS");
        gVcdSupport.settleRowId(c, "0:Alpha", "Alpha", PS1_ROW_VCD, "mass0:/POPS", 0);
        assert(discReads == reads + 2);
        assert(ps1CacheCloseKeep(c) == 0);
        vcdInvalidateGameIds();
        c = ps1CacheOpen(path);
        gVcdSupport.noteScanDir("Beta", "mass0:/POPS");
        gVcdSupport.settleRowId(c, "0:Beta", "Beta", PS1_ROW_VCD, "mass0:/POPS", 0);
        assert(discReads == reads + 2 && !strcmp(cached("Beta", PS1_ROW_VCD), "SLES_005.00"));
        /* A scan that finished drops the row that is gone (Alpha was not seen this time). */
        assert(ps1CacheClose(c) == 0);
        c = ps1CacheOpen(path);
        assert(!ps1CacheLookup(c, "0:Alpha", NULL, NULL, NULL, 0) && ps1CacheLookup(c, "0:Beta", NULL, NULL, NULL, 0));
        ps1CacheDiscard(c);
        unlink(path);
    }
    puts("PASS: PS1 id memo -- kinds, disc-first, discs.txt disc 1, dedup, deferral, absence, re-point, saved progress");
    return 0;
}
'''

ART_HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct { int unused; } GSTEXTURE;
typedef struct item_list item_list_t;
struct item_list { int unused; };
enum { FREE, LOADING, READY, ABSENT };
constexpr int SLOTS = 4, EPOCH = 5;
constexpr int CACHE_ID_PS1_BOTH_ABSENT = -3;
struct entry { char key[32]; int state, uid, nameFallback; };
static entry slots[SLOTS];
static GSTEXTURE tex[SLOTS];
static int nextUid = 100, claims;
static int haveId, haveName;
static const char *ID = "SLUS_012.34", *NAME = "Crash";
struct image_cache_t {
    int slotKeyedOther(int i, const char *value) const { return i >= 0 && i < SLOTS && strcmp(slots[i].key, value) != 0; }
    int holdsFallback(int i, int uid, const char *value) const
    {
        return i >= 0 && i < SLOTS && slots[i].uid == uid && slots[i].nameFallback && !strcmp(slots[i].key, value);
    }
    void markFallback(int i, int uid)
    {
        if (i >= 0 && i < SLOTS && slots[i].uid == uid)
            slots[i].nameFallback = 1;
    }
    GSTEXTURE *residentByValue(const char *value)
    {
        for (int i = 0; i < SLOTS; i++)
            if (slots[i].state == READY && !strcmp(slots[i].key, value))
                return &tex[i];
        return NULL;
    }
    int adoptFallback(const char *name, int *cacheId, int *uid, GSTEXTURE **t)
    {
        *t = NULL;
        if (*cacheId >= 0 && *cacheId < SLOTS && slots[*cacheId].uid == *uid)
            return 0;
        for (int i = 0; i < SLOTS; i++) {
            if (!slots[i].nameFallback || strcmp(slots[i].key, name) != 0)
                continue;
            if (slots[i].state == ABSENT) {
                *cacheId = CACHE_ID_PS1_BOTH_ABSENT, *uid = EPOCH;
                return 1;
            }
            if (slots[i].state == FREE)
                return 0;
            *cacheId = i, *uid = slots[i].uid;
            if (slots[i].state == READY)
                *t = &tex[i];
            return 1;
        }
        return 0;
    }
};
static int cacheAbsenceIsCurrent(int uid) { return uid == EPOCH; }
/* texcache.cpp's contract: fast path by (id, UID), a parked -2 honoured for this fail epoch,
   reunion by value (loading adopts, absent parks, ready returns), else claim a slot and queue. */
static GSTEXTURE *cacheGetTextureEx(image_cache_t *, item_list_t *, int *cacheId, int *uid, char *value, int)
{
    if (*cacheId == -2) {
        if (*uid == EPOCH)
            return NULL;
        *cacheId = -1;
    } else if (*cacheId != -1) {
        entry *e = &slots[*cacheId];
        if (e->uid == *uid) {
            if (e->state == LOADING)
                return NULL;
            if (e->state == ABSENT) {
                *cacheId = -2, *uid = EPOCH;
                return NULL;
            }
            return &tex[*cacheId];
        }
        *cacheId = -1;
    }
    for (int i = 0; i < SLOTS; i++) {
        if (strcmp(slots[i].key, value) != 0)
            continue;
        if (slots[i].state == ABSENT) {
            *cacheId = -2, *uid = EPOCH;
            return NULL;
        }
        *cacheId = i, *uid = slots[i].uid;
        return slots[i].state == READY ? &tex[i] : NULL;
    }
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].state != FREE)
            continue;
        snprintf(slots[i].key, sizeof(slots[i].key), "%s", value);
        slots[i].state = LOADING, slots[i].uid = nextUid++;
        *cacheId = i, *uid = slots[i].uid;
        claims++;
        return NULL;
    }
    assert(!"cache exhausted: the probe is thrashing");
    return NULL;
}
static void work(void)
{
    for (int i = 0; i < SLOTS; i++)
        if (slots[i].state == LOADING)
            slots[i].state = (!strcmp(slots[i].key, ID) ? haveId : haveName) ? READY : ABSENT;
}
@ART@
static GSTEXTURE *frames(int *cid, int *uid, int n)
{
    image_cache_t cache;
    item_list_t list;
    char id[16], name[16];
    GSTEXTURE *t = NULL;
    strcpy(id, ID);
    strcpy(name, NAME);
    for (int i = 0; i < n; i++) {
        t = cacheGetTextureIdOrName(&cache, &list, cid, uid, id, name, 0);
        work();
    }
    return t;
}
static void reset(int id, int name) { memset(slots, 0, sizeof(slots)); haveId = id, haveName = name, claims = 0; }
int main(void)
{
    int cid = -1, uid = 0;
    reset(1, 1); /* id art exists: it wins, one read */
    assert(frames(&cid, &uid, 5) == &tex[cid] && !strcmp(slots[cid].key, ID) && claims == 1);
    reset(0, 1), cid = -1; /* no id art: the name fallback draws, and stays drawn without re-reads */
    assert(frames(&cid, &uid, 8) == &tex[cid] && !strcmp(slots[cid].key, NAME) && claims == 2);
    /* ...even once the id's absence memo is evicted (parked memos go first on a full cache): the row
       stays on its name slot instead of re-reading the id and flashing the placeholder meanwhile */
    for (int i = 0; i < SLOTS; i++)
        if (slots[i].state == ABSENT)
            memset(&slots[i], 0, sizeof(slots[i]));
    assert(frames(&cid, &uid, 8) == &tex[cid] && !strcmp(slots[cid].key, NAME) && claims == 2);
    /* a list rebuild re-seats the row with no slot: it takes its settled name fallback back, no id re-read */
    for (int i = 0; i < SLOTS; i++)
        if (slots[i].state == ABSENT)
            memset(&slots[i], 0, sizeof(slots[i]));
    cid = -1, uid = -1;
    assert(frames(&cid, &uid, 8) == &tex[cid] && !strcmp(slots[cid].key, NAME) && claims == 2);
    reset(0, 0), cid = -1; /* neither: both parked, nothing re-queued */
    assert(frames(&cid, &uid, 8) == NULL && claims == 2 && cid == CACHE_ID_PS1_BOTH_ABSENT);
    for (int i = 0; i < SLOTS; i++) /* both memos evicted: the row's own park still holds */
        memset(&slots[i], 0, sizeof(slots[i]));
    assert(frames(&cid, &uid, 8) == NULL && claims == 2);
    reset(1, 1), cid = -1; /* name art already resident (an old row): the id still takes over */
    strcpy(slots[0].key, NAME), slots[0].state = READY, slots[0].uid = 1, cid = 0, uid = 1;
    assert(frames(&cid, &uid, 5) == &tex[cid] && !strcmp(slots[cid].key, ID));
    puts("PASS: id-keyed cover art with a stable name fallback");
    return 0;
}
'''

with tempfile.TemporaryDirectory() as directory:
    folder = Path(directory)
    for label, source in (
        ('memo', MEMO_HARNESS.replace('@ROWS@', row_enum).replace('@SKIP@', skip).replace('@EXTRACT@', extract)
                 .replace('@CACHE@', '#include <unistd.h>\n' + cache_src).replace('@CLASS@', klass).replace('@MEMO@', memo)),
        ('art', ART_HARNESS.replace('@ART@', function(texcache, 'GSTEXTURE *cacheGetTextureIdOrName('))),
    ):
        cfile = folder / (label + '.cpp')
        cfile.write_text(source)
        subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                        '-Wno-unused-parameter', '-Wno-unused-variable', str(cfile), '-o', str(folder / label)], check=True)
        subprocess.run([str(folder / label)], check=True, timeout=15)

# Slot ownership is judged by the stored key (artload), not the UID.
assert 'strcmp(content_[i].key, value) != 0' in function(artload, 'int ImageCache::slotKeyedOther(')
# Only PS1 rows on device pages take the id path; favourites/apps match art against fav identities.
art_id = function(gamesource, 'int GameSource::ps1ArtId(')
assert 'FAV_MODE' in art_id and 'APP_MODE' in art_id and 'cueIsCueEntry(row)' in art_id and '".VCD"' in art_id
assert 'ps1RowIdRequest(' not in art_id and 'ps1RowIdCached(' in art_id  # browsing reads the memo only
consumer = function(elems, 'GSTEXTURE *getGameImageTextureEx(')
assert consumer.index('ps1ArtId(') < consumer.index('cacheGetTextureIdOrName(') < consumer.rindex('cacheGetTextureEx(')
# Ember rows are noted with their device root; the scan stays string-only.
fill = function(cue, 'cueFillGameListUnsorted(') if 'cueFillGameListUnsorted(' in cue else cue
assert 'gVcdSupport.noteScanDir(entries[i].name, devPrefix, PS1_ROW_CUE);' in fill
assert 'cueReadDiscList(' in function(cue, 'int cueResolveFirstDiscImage(')
# The caption reads the row's own core entry; the old VCD-only caption reader is gone.
caption = function(elems, 'void drawItemText(')
assert 'ps1RowKind(' in caption and 'ps1RowIdCached(startup, ember ? PS1_ROW_CUE : PS1_ROW_VCD' in caption
assert 'gsOf(support)->rowPrefix(support, item->item.id)' in caption, 'PS1 caption must resolve source-specific memo root, including favourites'
assert 'vcdDisplayIdCached' not in vcd + vcd_h + elems

# CFG/<id>.cfg: executed against a fake config set. Zero disc IO (cached id only), never written.
meta = supportbase[supportbase.index('    if (isPs1) {\n        char idKey'):supportbase.index('    // Get game size if not already set')]
assert 'ps1RowIdCached(' in meta and 'ps1RowIdRequest(' not in meta and 'retrogem' not in meta
assert 'configWrite' not in meta and 'configFree(byId)' in meta

CFG_HARNESS = r"""
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <map>
#include <string>
constexpr int VCD_ID_MAX = 16;
enum { PS1_ROW_VCD = 0, PS1_ROW_CUE };
struct config_value_t { char key[48]; char val[256]; config_value_t *next; };
static std::map<std::string, std::map<std::string, std::string>> disk;
static int writes;
struct config_set_t {
    std::string file; std::map<std::string, std::string> kv; bool mod = false; config_value_t *head = nullptr;
    bool modified() const { return mod; }
    void clearModified() { mod = false; }
    const config_value_t *entries()
    {
        static config_value_t pool[16];
        int n = 0;
        head = nullptr;
        for (auto &e : kv) {
            snprintf(pool[n].key, 48, "%s", e.first.c_str());
            snprintf(pool[n].val, 256, "%s", e.second.c_str());
            pool[n].next = head, head = &pool[n++];
        }
        return head;
    }
};
static config_set_t sets[4];
static int used;
static config_set_t *configAlloc(int, void *, const char *f) { config_set_t *c = &sets[used++]; *c = config_set_t(); c->file = f; return c; }
static int sbCfgIndexMissing(const char *) { return 0; } /* the CFG folder index is off outside a list pass */
static int configRead(config_set_t *c) { auto it = disk.find(c->file); if (it == disk.end()) return 0; c->kv = it->second; return 1; }
static void configFree(config_set_t *) {}
static int configGetStr(config_set_t *c, const char *k, const char **v) { auto it = c->kv.find(k); if (it == c->kv.end()) return 0; *v = it->second.c_str(); return 1; }
static int configSetStr(config_set_t *c, const char *k, const char *v) { c->kv[k] = v; if (k[0] != '#') c->mod = true; return 1; }
static const char *rowId = "SLUS_012.34";
static int ps1RowIdCached(const char *, int, char *out, int size, const char *root) { if (!rowId || !root) return 0; snprintf(out, size, "%s", rowId); return 1; }
struct game_t { char name[64]; };
static config_set_t *populate(const char *name, int isVcd, int dirty)
{
    game_t g, *game = &g;
    snprintf(g.name, sizeof(g.name), "%s", name);
    const char *prefix = "mass0:/", *sep = "/", *cfgKey = game->name;
    const int isPs1 = 1;
    char path[256];
    used = 0;
    snprintf(path, sizeof(path), "%sCFG%s%s.cfg", prefix, sep, cfgKey);
    config_set_t *config = configAlloc(0, NULL, path);
    int configLoaded = configRead(config);
    if (dirty)
        config->mod = true;
@META@
    return config;
}
static const char *get(config_set_t *c, const char *k) { const char *v = NULL; return configGetStr(c, k, &v) ? v : NULL; }
int main(void)
{
    disk["mass0:/CFG/SLUS_012.34.cfg"] = {{"Title", "Crash Bandicoot"}, {"Description", "A bandicoot."}, {"Genre", "Platform"},
                                          {"$EmberTiming", "2"}, {"#Size", "9"}};
    /* No name cfg (Ember and VCD alike): the id file applies whole, runtime keys excepted, unmodified. */
    for (int vcd = 0; vcd < 2; vcd++) {
        config_set_t *c = populate("Crash (USA)", vcd, 0);
        assert(!strcmp(get(c, "Title"), "Crash Bandicoot") && !strcmp(get(c, "Genre"), "Platform"));
        assert(!strcmp(get(c, "$EmberTiming"), "2") && get(c, "#Size") == NULL);
        assert(!c->modified() && c->file == "mass0:/CFG/Crash (USA).cfg"); /* the save target is the name cfg */
    }
    /* Beside a name cfg: its own values win, missing metadata fills in, settings never cross. */
    disk["mass0:/CFG/Crash (USA).cfg"] = {{"Title", "My Crash"}, {"Description", ""}, {"$VMC_0", "card"}};
    config_set_t *c = populate("Crash (USA)", 0, 0);
    assert(!strcmp(get(c, "Title"), "My Crash") && !strcmp(get(c, "Description"), "A bandicoot."));
    assert(!strcmp(get(c, "Genre"), "Platform") && get(c, "$EmberTiming") == NULL && !strcmp(get(c, "$VMC_0"), "card"));
    assert(!c->modified());
    /* A pending edit stays pending. */
    assert(populate("Crash (USA)", 0, 1)->modified());
    /* No id, or a row already named by its id: nothing else is read. */
    rowId = NULL;
    assert(get(populate("Crash (USA)", 0, 0), "Genre") == NULL);
    rowId = "Crash (USA)";
    assert(get(populate("Crash (USA)", 0, 0), "Genre") == NULL && used == 1);
    puts("PASS: CFG/<id>.cfg -- whole without a name cfg, metadata-only beside one, never the save target");
    return 0;
}
"""
with tempfile.TemporaryDirectory() as directory:
    cfile = Path(directory) / 'cfg.cpp'
    cfile.write_text(CFG_HARNESS.replace('@META@', meta))
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-unused-parameter',
                    '-Wno-unused-variable', '-Wno-unused-but-set-variable', str(cfile), '-o', str(Path(directory) / 'cfg')], check=True)
    subprocess.run([str(Path(directory) / 'cfg')], check=True, timeout=15)
print('PASS: art/CFG consumers -- PS1-only id path, key-owned slots, both-core caption, id-keyed CFG merge')
