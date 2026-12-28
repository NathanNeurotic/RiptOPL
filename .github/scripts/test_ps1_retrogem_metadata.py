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
hdd = (ROOT / 'src/sources/hddsupport.cpp').read_text()
menusys = (ROOT / 'src/ui/menusys.cpp').read_text()
cfgtitle = (ROOT / 'src/ui/cfgtitle.cpp').read_text()


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2]


klass = re.search(r'class VcdSupport\n\{.*?\n\};', vcd_h, re.S).group()
row_enum = re.search(r'enum\s*\{\s*PS1_ROW_VCD.*?\};', vcd_h, re.S).group()
memo = vcd[vcd.index('constexpr int VCD_ID_MEMO_MAX'):vcd.index('int ps1RowIdCached(')]
memo += function(vcd, 'int ps1RowIdCached(')
memo += '\n' + function(vcd, 'bool ps1RowIdResolve(')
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
constexpr int RETROGEM_GAMEID_MAX = 13;
constexpr int IO_CUSTOM_SIMPLEACTION = 1, IO_OK = 0;
char gPopstarterPath[256];
unsigned int guiFrameId;
static int artBusy, bgmBusy, ioFails, ioCalls, discReads, cueReads, refreshEvents;
namespace host {
struct TestUi {
    void ps1IdResolved(const char *, int, const char *id) { assert(id && *id); ++refreshEvents; }
};
static TestUi &ui() { static TestUi instance; return instance; }
}
static void (*queued)(void);
static void DIntr(void) {}
static void EIntr(void) {}
static int cacheHasPendingArt(void) { return artBusy; }
static unsigned int focusEpoch = 1;
static int focusQueriesUntilChange;
static unsigned int cacheArtFocusEpoch(void) {
    if (focusQueriesUntilChange > 0 && --focusQueriesUntilChange == 0)
        ++focusEpoch;
    return focusEpoch;
}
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
static int mountCalls, unmountCalls, mountBusy;
static char lastMount[64];
static char gOPLPart[64];
static const char *gHDDPrefix;
constexpr int FIO_MT_RDONLY = 1;
static int fileXioMount(const char *slot, const char *partition, int flags) {
    assert(!strcmp(slot, "pfs1:") && flags == FIO_MT_RDONLY);
    ++mountCalls;
    snprintf(lastMount, sizeof(lastMount), "%s", partition);
    return mountBusy ? -1 : 0;
}
static int fileXioUmount(const char *slot) {
    assert(!strcmp(slot, "pfs1:"));
    ++unmountCalls;
    return 0;
}
@ROWS@
@SKIP@
@EXTRACT@
@PPLABEL@
@HDDREAD@
@CLASS@
VcdSupport gVcdSupport;
void ps1RowIdRequest(const char *, int, const char *, bool foreground = false);
static unsigned comparisons;
static int compareNames(const char *a, const char *b) { ++comparisons; return strcmp(a,b); }
#define strcmp compareNames
@MEMO@
#undef strcmp
static void run(void) { void (*fn)(void) = queued; queued = NULL; assert(fn != NULL); fn(); }
static const char *cached(const char *name, int kind) { static char id[VCD_ID_MAX]; return ps1RowIdCached(name, kind, id, sizeof(id), NULL) ? id : NULL; }
static const char *cachedOn(const char *name, int kind, const char *root) { static char id[VCD_ID_MAX]; return ps1RowIdCached(name, kind, id, sizeof(id), root) ? id : NULL; }
int main(void)
{
    char id[VCD_ID_MAX];
    int calls;
    /* Free filename parse answers before any disc read: provisional, zero IO. */
    gVcdSupport.noteScanDir("SLUS_999.99.Crash", "mass0:/POPS");
    assert(!strcmp(cached("SLUS_999.99.Crash", PS1_ROW_VCD), "SLUS_999.99") && discReads == 0);
    assert(cached("Crash", PS1_ROW_VCD) == NULL);
    /* Lightspan rows (CosmicScale's PSBBN names) parse for free too; a near miss does not. */
    assert(vcdExtractGameId("LSP99016.101.Science is Elementary 1", id, sizeof(id)) == 12 && !strcmp(id, "LSP99016.101"));
    assert(vcdExtractGameId("XX.lsp99016.101", id, sizeof(id)) == 12 && !strcmp(id, "LSP99016.101"));
    assert(!vcdExtractGameId("LSP99016.10", id, sizeof(id)) && !vcdExtractGameId("LSP99016.101x", id, sizeof(id)));
    assert(vcdExtractGameId("SLPM_862.47.Metal Gear Solid", id, sizeof(id)) == 11 && !strcmp(id, "SLPM_862.47"));
    /* Hyphenated prefix and bracketed/parenthesized serials parse with zero IO. */
    assert(vcdExtractGameId("SLUS-00551.Crash Bandicoot", id, sizeof(id)) == 11 && !strcmp(id, "SLUS_005.51"));
    assert(vcdExtractGameId("Final Fantasy VII (Disc 1) [SCUS-94163]", id, sizeof(id)) == 11 && !strcmp(id, "SCUS_941.63"));
    assert(vcdExtractGameId("Metal Gear Solid (SLUS_005.94)", id, sizeof(id)) == 11 && !strcmp(id, "SLUS_005.94"));
    /* The caption keeps its zero-IO contract for well-named rows; metadata still verifies them. */
    vcdRequestDisplayId("SLUS_999.99.Crash", PS1_ROW_VCD, "mass0:");
    assert(ioCalls == 0);
    ps1RowIdRequest("SLUS_999.99.Crash", PS1_ROW_VCD, "mass0:");
    assert(ioCalls == 1);
    ps1RowIdRequest("SLUS_999.99.Crash", PS1_ROW_VCD, "mass0:"); /* queued: deduped */
    assert(ioCalls == 1);
    run();
    assert(!strcmp(lastPath, "mass0:/POPS/SLUS_999.99.Crash.VCD") && refreshEvents == 1);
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
    assert(gVcdSupport.rowIdCached("Never", PS1_ROW_VCD, id, sizeof(id), "mass0:", true) == -2);
    assert(gVcdSupport.rowIdCached("SLUS_999.99.Crash", PS1_ROW_VCD, id, sizeof(id), "mass0:", true) == 1);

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
    assert(gVcdSupport.rowIdCached("Junk", PS1_ROW_VCD, id, sizeof(id), "mass0:", true) == 0);
    for (int i = 0; i < 10; i++) {
        guiFrameId += 200;
        ps1RowIdRequest("Junk", PS1_ROW_VCD, "mass0:");
        if (queued)
            run();
    }
    assert(cached("Junk", PS1_ROW_VCD) == NULL);
    assert(gVcdSupport.rowIdCached("Junk", PS1_ROW_VCD, id, sizeof(id), "mass0:", true) == -1);
    reads = discReads;
    guiFrameId += 200;
    ps1RowIdRequest("Junk", PS1_ROW_VCD, "mass0:");
    assert(queued == NULL && discReads == reads);
    assert(!gVcdSupport.requestRowId("Junk", PS1_ROW_VCD, 1, "mass0:", true, "mass0:/POPS"));
    assert(queued == NULL && discReads == reads); // selected recovery must not rearm terminal absence
    assert(!ps1RowIdResolve("Junk", PS1_ROW_VCD, "mass0:", "mass0:/POPS") && discReads == reads);

    // A USB hotplug can discard the memo while the UDPFS row and its numbered directory remain valid.
    assert(!ps1RowIdCached("Remote", PS1_ROW_VCD, id, sizeof(id), "udpfs:/share/"));
    assert(ps1RowIdResolve("Remote", PS1_ROW_VCD, "udpfs:/share/", "udpfs:/share/POPS3"));
    assert(discReads == reads + 1 && !strcmp(lastPath, "udpfs:/share/POPS3/Remote.VCD"));
    assert(ps1RowIdResolve("Remote", PS1_ROW_VCD, "udpfs:/share/", "udpfs:/share/POPS3"));
    assert(discReads == reads + 1);
    strcpy(vcdDisc, "SCUS_944.26");
    guiFrameId += 120;
    const int beforeResolve = refreshEvents;
    assert(!ps1RowIdResolve("Remote", PS1_ROW_VCD, "udpfs:/share/", "udpfs:/share/POPS3"));
    assert(refreshEvents == beforeResolve + 1);
    assert(!ps1RowIdResolve("Remote", PS1_ROW_VCD, "udpfs:/share/", "udpfs:/share/POPS3"));
    assert(refreshEvents == beforeResolve + 1);
    assert(discReads == reads + 2);
    assert(!strcmp(cachedOn("Remote", PS1_ROW_VCD, "udpfs:/share/"), "SCUS_944.26"));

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
    puts("PASS: PS1 id memo -- kinds, disc-first, discs.txt disc 1, dedup, deferral, absence, re-point");
    // Selected unknown ID must not starve behind unrelated art. Promote a queued caption request.
    gVcdSupport.noteScanDir("Priority", "mass0:/POPS");
    artBusy = 1; bgmBusy = 0;
    snprintf(vcdDisc, sizeof(vcdDisc), "%s", "SLUS-01234");
    vcdRequestDisplayId("Priority", PS1_ROW_VCD, "mass0:");
    ps1RowIdRequest("Priority", PS1_ROW_VCD, "mass0:", true);
    int beforePriority = discReads;
    run();
    assert(discReads == beforePriority + 1);
    // A selected row replaces a different queued row without queuing a second thunk.
    gVcdSupport.noteScanDir("Old", "mass0:/POPS");
    gVcdSupport.noteScanDir("New", "mass0:/POPS");
    ps1RowIdRequest("Old", PS1_ROW_VCD, "mass0:", true);
    int beforeReplace = ioCalls;
    ++focusEpoch;
    ps1RowIdRequest("New", PS1_ROW_VCD, "mass0:", true);
    assert(ioCalls == beforeReplace);
    run();
    assert(!strcmp(lastPath, "mass0:/POPS/New.VCD"));
    // An old foreground dependency must not bypass artwork after the selection changes.
    ps1RowIdRequest("Old", PS1_ROW_VCD, "mass0:", true);
    ++focusEpoch;
    beforePriority = discReads;
    run();
    assert(discReads == beforePriority);
    artBusy = 0;
    guiFrameId += 91;
    ps1RowIdRequest("Old", PS1_ROW_VCD, "mass0:", true);
    run();
    assert(discReads == beforePriority + 1 && !strcmp(lastPath, "mass0:/POPS/Old.VCD"));

    // A scroll can leave no art queued by the time the worker gets the old selection.
    gVcdSupport.noteScanDir("Left", "mass0:/POPS");
    ps1RowIdRequest("Left", PS1_ROW_VCD, "mass0:", true);
    ++focusEpoch;
    beforePriority = discReads;
    run();
    assert(discReads == beforePriority);
    ps1RowIdRequest("Left", PS1_ROW_VCD, "mass0:", true);
    run();
    assert(discReads == beforePriority + 1);

    // Saturate the scan memo. Ordinary scans and speculative requests cannot evict it.
    vcdInvalidateGameIds();
    comparisons = 0; /* count actual string comparisons during registration */
    for (int i = 0; i < VCD_ID_MEMO_MAX; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "Library %d", i);
        gVcdSupport.noteScanDir(name, "mass0:/POPS");
    }
    printf("PS1 index: %u comparisons registering %d rows\n", comparisons, VCD_ID_MEMO_MAX);
    assert(comparisons < 16 * VCD_ID_MEMO_MAX);
    gVcdSupport.noteScanDir("Overflow", "mmce1:/POPS9");
    assert(gVcdSupport.rowIdCached("Overflow", PS1_ROW_VCD, id, sizeof(id), "mmce1:", true) == -2);
    calls = ioCalls;
    reads = discReads;
    assert(!gVcdSupport.requestRowId("Overflow", PS1_ROW_VCD, 1, "mmce1:", false, "mmce1:/POPS9"));
    assert(ioCalls == calls && discReads == reads);
    // Recovery shares the queue, dedupes per selected row, honors BGM and reads the exact folder.
    bgmBusy = 1;
    assert(gVcdSupport.requestRowId("Overflow", PS1_ROW_VCD, 1, "mmce1:", true, "mmce1:/POPS9"));
    assert(gVcdSupport.requestRowId("Overflow", PS1_ROW_VCD, 1, "mmce1:", true, "mmce1:/POPS9"));
    assert(ioCalls == calls + 1);
    run();
    assert(discReads == reads);
    assert(gVcdSupport.rowIdCached("Overflow", PS1_ROW_VCD, id, sizeof(id), "mmce1:", true) == 0);
    assert(gVcdSupport.rowIdCached("Library 0", PS1_ROW_VCD, id, sizeof(id), "mass0:", true) == -2);
    assert(gVcdSupport.rowIdCached("Library 1", PS1_ROW_VCD, id, sizeof(id), "mass0:", true) == 0);
    bgmBusy = 0;
    guiFrameId += 91;
    assert(gVcdSupport.requestRowId("Overflow", PS1_ROW_VCD, 1, "mmce1:", true, "mmce1:/POPS9"));
    run();
    assert(discReads == reads + 1 && !strcmp(lastPath, "mmce1:/POPS9/Overflow.VCD"));
    assert(!strcmp(cachedOn("Overflow", PS1_ROW_VCD, "mmce1:"), "SLUS_012.34"));
    // Evicted rows are themselves eligible for recovery, without growing the memo.
    assert(gVcdSupport.requestRowId("Library 0", PS1_ROW_VCD, 1, "mass0:", true, "mass0:/POPS"));
    run();
    assert(!strcmp(lastPath, "mass0:/POPS/Library 0.VCD"));
    assert(gVcdSupport.rowIdCached("Library 1", PS1_ROW_VCD, id, sizeof(id), "mass0:", true) == -2);
    // A superseded recovery must not evict or probe an unrelated game.
    assert(gVcdSupport.requestRowId("Abandoned", PS1_ROW_CUE, 1, "udpfs:", true, "udpfs:/"));
    ++focusEpoch;
    reads = discReads;
    run();
    assert(discReads == reads);
    assert(gVcdSupport.rowIdCached("Abandoned", PS1_ROW_CUE, id, sizeof(id), "udpfs:", true) == -2);
    assert(gVcdSupport.requestRowId("Abandoned", PS1_ROW_CUE, 1, "udpfs:", true, "udpfs:/"));
    run();
    assert(!strcmp(lastPath, "udpfs:/EMBER/games/Abandoned/Disc 1.cue"));
    assert(gVcdSupport.requestRowId("Abandoned", PS1_ROW_VCD, 1, "mass0:", true, "mass0:/POPS"));
    reads = discReads;
    focusQueriesUntilChange = 2; // focus changes after publishing the recovery memo
    run();
    assert(discReads == reads);
    assert(gVcdSupport.requestRowId("Abandoned", PS1_ROW_VCD, 1, "mass0:", true));
    run();
    assert(discReads == reads + 1 && !strcmp(lastPath, "mass0:/POPS/Abandoned.VCD"));

    // APA identities are partitions, not a shared pfs scratch slot. Execute the
    // production mount helper rather than substituting the entire resolver.
    assert(gVcdSupport.requestRowId("Shared APA", PS1_ROW_VCD, 1, "hdd0:__.POPS1", true, "hdd0:__.POPS1"));
    run();
    assert(!strcmp(lastMount, "hdd0:__.POPS1") && !strcmp(lastPath, "pfs1:/Shared APA.VCD"));
    assert(mountCalls == 1 && unmountCalls == 1);
    assert(gVcdSupport.rowIdCached("Shared APA", PS1_ROW_VCD, id, sizeof(id), "hdd0:__.POPS2", true) == -2);
    assert(gVcdSupport.requestRowId("Shared APA", PS1_ROW_VCD, 1, "hdd0:__.POPS2", true, "hdd0:__.POPS2"));
    run();
    assert(!strcmp(lastMount, "hdd0:__.POPS2") && !strcmp(lastPath, "pfs1:/Shared APA.VCD"));
    assert(mountCalls == 2 && unmountCalls == 2);
    assert(cachedOn("Shared APA", PS1_ROW_VCD, "hdd0:__.POPS1") != NULL);

    // A busy scratch mount must never be unmounted or read through.
    mountBusy = 1;
    reads = discReads;
    assert(!hddReadPs1RowId("hdd0:__.POPS3", "Other", PS1_ROW_VCD, id, sizeof(id)));
    assert(mountCalls == 3 && unmountCalls == 2 && discReads == reads);
    mountBusy = 0;
    // A valid partition label supplies the normalized canonical serial without touching the disc.
    assert(hddReadPs1RowId("hdd0:PP.SLUS-01234.POPS.Game", "Game", PS1_ROW_VCD, id, sizeof(id)));
    assert(!strcmp(id, "SLUS_012.34") && mountCalls == 3 && discReads == reads);
    assert(hddReadPs1RowId("hdd0:PP.slus-00551.POPS.Game", "Game", PS1_ROW_VCD, id, sizeof(id)));
    assert(!strcmp(id, "SLUS_005.51") && mountCalls == 3 && discReads == reads);
    assert(hddReadPs1RowId("hdd0:PP.SLUS-00551.01.POPS.Game", "Game", PS1_ROW_VCD, id, sizeof(id)));
    assert(!strcmp(id, "SLUS_005.51") && mountCalls == 3 && discReads == reads);
    assert(hddReadPs1RowId("hdd0:PP.SLUS_005.51.POPS.Game", "Game", PS1_ROW_VCD, id, sizeof(id)));
    assert(!strcmp(id, "SLUS_005.51") && mountCalls == 3 && discReads == reads);
    // Existing data home stays mounted, even on a read failure.
    strcpy(gOPLPart, "hdd0:__.EMBER");
    gHDDPrefix = "pfs0:/";
    assert(hddReadPs1RowId(gOPLPart, "Ember Game", PS1_ROW_CUE, id, sizeof(id)));
    assert(!strcmp(lastPath, "pfs0:/EMBER/games/Ember Game/Disc 1.cue"));
    assert(mountCalls == 3 && unmountCalls == 2);
    vcdDisc[0] = '\0';
    assert(!hddReadPs1RowId("hdd0:__.POPS4", "Unreadable", PS1_ROW_VCD, id, sizeof(id)));
    assert(mountCalls == 4 && unmountCalls == 3);
    strcpy(vcdDisc, "SLUS-01234");
    gHDDPrefix = NULL;
    // Equal names on different sources are ambiguous until one source is removed.
    vcdInvalidateGameIds();
    gVcdSupport.noteScanDir("Shared", "mass3:/POPS");
    gVcdSupport.noteScanDir("Shared", "mmce0:/POPS");
    gVcdSupport.noteScanDir("Network", "udpfs:/POPS");
    assert(gVcdSupport.resolveRowId("Shared", PS1_ROW_VCD, id, sizeof(id), "mass3:"));
    assert(gVcdSupport.resolveRowId("Shared", PS1_ROW_VCD, id, sizeof(id), "mmce0:"));
    assert(!cached("Shared", PS1_ROW_VCD));
    assert(gVcdSupport.requestRowId("Network", PS1_ROW_VCD, 1, "udpfs:", true));
    reads = discReads;
    vcdInvalidateBdmGameIds();
    assert(!cachedOn("Shared", PS1_ROW_VCD, "mass3:"));
    assert(cachedOn("Shared", PS1_ROW_VCD, "mmce0:"));
    assert(cached("Shared", PS1_ROW_VCD));
    run();
    assert(discReads == reads + 1 && cachedOn("Network", PS1_ROW_VCD, "udpfs:"));
    vcdInvalidateGameIds();
    assert(!cached("Shared", PS1_ROW_VCD) && !cached("Network", PS1_ROW_VCD));
    // No independent 512-row allowance for a second source family.
    for (int i = 0; i < VCD_ID_MEMO_MAX; ++i) {
        char key[32];
        snprintf(key, sizeof(key), "Network%d", i);
        gVcdSupport.noteScanDir(key, "udpfs:/POPS");
    }
    gVcdSupport.noteScanDir("Extra", "mass0:/POPS");
    assert(gVcdSupport.rowIdCached("Extra", PS1_ROW_VCD, id, sizeof(id), "mass0:", true) == -2);
    assert(gVcdSupport.requestRowId("Extra", PS1_ROW_VCD, 1, "mass0:", true, "mass0:/POPS"));
    run();
    assert(cachedOn("Extra", PS1_ROW_VCD, "mass0:"));
    vcdInvalidateBdmGameIds();
    assert(!cachedOn("Extra", PS1_ROW_VCD, "mass0:"));
    // Pending recovery cannot resurrect an old-media path after invalidation.
    assert(gVcdSupport.requestRowId("Removed", PS1_ROW_VCD, 1, "mass0:", true, "mass0:/POPS"));
    reads = discReads;
    vcdInvalidateBdmGameIds();
    run();
    assert(discReads == reads);
    assert(gVcdSupport.rowIdCached("Removed", PS1_ROW_VCD, id, sizeof(id), "mass0:", true) == -2);
    // BGM that never refills past its resume mark delays a selected ID once, not forever.
    vcdInvalidateGameIds();
    gVcdSupport.noteScanDir("Starved", "mass0:/POPS");
    ++focusEpoch;
    bgmBusy = 1;
    reads = discReads;
    assert(gVcdSupport.requestRowId("Starved", PS1_ROW_VCD, 1, "mass0:", true));
    run();
    assert(discReads == reads);
    guiFrameId += 91;
    assert(gVcdSupport.requestRowId("Starved", PS1_ROW_VCD, 1, "mass0:", true));
    run();
    assert(discReads == reads + 1 && !strcmp(lastPath, "mass0:/POPS/Starved.VCD"));
    // Background requests still wait for BGM.
    gVcdSupport.noteScanDir("Lookahead", "mass0:/POPS");
    reads = discReads;
    assert(gVcdSupport.requestRowId("Lookahead", PS1_ROW_VCD, 1, "mass0:", false));
    run();
    assert(discReads == reads);
    // Selecting a background-deferred row caps its remaining wait to the foreground 15-frame delay.
    bgmBusy = 0;
    assert(gVcdSupport.requestRowId("Lookahead", PS1_ROW_VCD, 1, "mass0:", true));
    guiFrameId += 16;
    assert(gVcdSupport.requestRowId("Lookahead", PS1_ROW_VCD, 1, "mass0:", true));
    run();
    assert(discReads == reads + 1 && !strcmp(lastPath, "mass0:/POPS/Lookahead.VCD"));
    // Read-failure backoff (120 frames) must not be shortened by foreground requests.
    gVcdSupport.noteScanDir("Flaky", "mass0:/POPS");
    vcdDisc[0] = '\0';
    reads = discReads;
    assert(gVcdSupport.requestRowId("Flaky", PS1_ROW_VCD, 1, "mass0:", true));
    run();
    assert(discReads == reads + 1);
    guiFrameId += 30;
    assert(gVcdSupport.requestRowId("Flaky", PS1_ROW_VCD, 1, "mass0:", true));
    assert(queued == NULL && discReads == reads + 1);
    strcpy(vcdDisc, "SLUS-01234");
    guiFrameId += 95;
    assert(gVcdSupport.requestRowId("Flaky", PS1_ROW_VCD, 1, "mass0:", true));
    run();
    assert(discReads == reads + 2 && !strcmp(cachedOn("Flaky", PS1_ROW_VCD, "mass0:"), "SLUS_012.34"));
    // POPS partition label parser must require a leading serial, not a bracketed suffix.
    assert(vcdPopsPartitionTitleOffset("PP.SLUS_005.51.POPS.Game") == 20);
    assert(vcdPopsPartitionTitleOffset("PP.LSP1_234.56.POPS.Game") == 20);
    assert(vcdPopsPartitionTitleOffset("PP.LSP12345.678.POPS.Game") == 21);
    assert(vcdPopsPartitionTitleOffset("PP.NOT_A_PS1ID.POPS.[SLUS-00551]") == 0);
    puts("PASS: bounded selected-row recovery, exact numbered directories, APA identity, and invalidation");
    return 0;
}
'''

ART_HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct { int unused; } GSTEXTURE;
typedef struct item_list item_list_t;
struct item_list { short mode = 0; };
enum { FREE, LOADING, READY, ABSENT };
enum { ETH_MODE = 10, UDPFS_MODE = 11, MMCE_MODE = 12, MMCE_MODE1 = 13 };
constexpr int SLOTS = 4, EPOCH = 5;
constexpr int CACHE_ID_PS1_BOTH_ABSENT = -3;
struct entry { char key[32]; char alt[32]; int state, uid, nameFallback, bothAbsent, primaryIsName; };
static entry slots[SLOTS];
static GSTEXTURE tex[SLOTS];
static int nextUid = 100, claims, artStyle;
static int haveId, haveName;
static const char *ID = "SLUS_012.34", *NAME = "Crash";
static int cachePs1ArtStyle(int) { return artStyle; }
struct image_cache_t {
    int slotKeyedOther(int i, const char *value) const
    {
        if (i < 0 || i >= SLOTS)
            return 0;
        if (strlen(value) >= sizeof(slots[i].key))
            return slots[i].key[0] != '\0';
        return strcmp(slots[i].key, value) != 0;
    }
    int holdsFallback(int i, int uid, const char *value) const
    {
        return i >= 0 && i < SLOTS && slots[i].uid == uid && slots[i].nameFallback && !strcmp(slots[i].key, value);
    }
    void markFallback(int i, int uid)
    {
        if (i >= 0 && i < SLOTS && slots[i].uid == uid)
            slots[i].nameFallback = 1;
    }
    int isBothAbsent(int i, int uid, const char *id, const char *name) const
    {
        if (i < 0 || i >= SLOTS || slots[i].uid != uid || slots[i].state != ABSENT || !slots[i].bothAbsent ||
            !id || !id[0] || !name || !name[0] || !slots[i].key[0] || !slots[i].alt[0])
            return 0;
        return (!strcmp(slots[i].key, id) && !strcmp(slots[i].alt, name)) ||
               (!strcmp(slots[i].key, name) && !strcmp(slots[i].alt, id));
    }
    int hasBothAbsent(short, const char *id, const char *name) const
    {
        if (!id || !id[0] || !name || !name[0])
            return 0;
        for (int i = 0; i < SLOTS; i++) {
            if (slots[i].state != ABSENT || !slots[i].bothAbsent || !slots[i].key[0] || !slots[i].alt[0])
                continue;
            if ((!strcmp(slots[i].key, id) && !strcmp(slots[i].alt, name)) ||
                (!strcmp(slots[i].key, name) && !strcmp(slots[i].alt, id)))
                return 1;
        }
        return 0;
    }
    GSTEXTURE *residentByValue(short, const char *value)
    {
        for (int i = 0; i < SLOTS; i++)
            if (slots[i].state == READY && !strcmp(slots[i].key, value))
                return &tex[i];
        return NULL;
    }
    int adoptFallback(short, const char *name, int *cacheId, int *uid, GSTEXTURE **t)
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
static char gAbsentIds[256][16];
static unsigned gAbsentNext;
static int cacheBothAbsentUid(const char *id) {
    for (int i = 0; i < 256; i++) if (gAbsentIds[i][0] && !strcmp(gAbsentIds[i], id)) return (EPOCH << 16) | i;
    int slot = (int)(gAbsentNext++ % 256); snprintf(gAbsentIds[slot], sizeof(gAbsentIds[slot]), "%s", id);
    return (EPOCH << 16) | slot;
}
static int cacheAbsenceEpochIsCurrent(int uid) { return ((unsigned)uid >> 16) == (unsigned)EPOCH; }
static int cacheBothAbsentIsCurrent(int uid, const char *id) {
    unsigned slot = (unsigned)uid & 0xFFFF;
    return cacheAbsenceEpochIsCurrent(uid) && slot < 256 && id[0] && !strcmp(gAbsentIds[slot], id);
}
/* texcache.cpp's contract: fast path by (id, UID), a parked -2 honoured for this fail epoch,
   reunion by value (loading adopts, absent parks, ready returns), else claim a slot and queue. */
static GSTEXTURE *cacheGetTextureEx(image_cache_t *, item_list_t *list, int *cacheId, int *uid, char *value, int rank, bool = false, char *altValue = NULL, bool primaryIsName = false)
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
        snprintf(slots[i].alt, sizeof(slots[i].alt), "%s", altValue ? altValue : "");
        slots[i].primaryIsName = primaryIsName ? 1 : 0;
        slots[i].bothAbsent = 0;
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
    for (int i = 0; i < SLOTS; i++) {
        if (slots[i].state != LOADING)
            continue;
        const bool ok1 = !strcmp(slots[i].key, ID) ? haveId != 0 : haveName != 0;
        if (ok1) {
            slots[i].state = READY;
            if (slots[i].alt[0]) {
                slots[i].nameFallback = slots[i].primaryIsName;
                artStyle = slots[i].primaryIsName ? 2 : 1;
                slots[i].alt[0] = '\0';
            }
            continue;
        }
        if (slots[i].alt[0]) {
            const bool ok2 = !strcmp(slots[i].alt, ID) ? haveId != 0 : haveName != 0;
            if (ok2) {
                memcpy(slots[i].key, slots[i].alt, sizeof(slots[i].key));
                slots[i].alt[0] = '\0';
                slots[i].nameFallback = slots[i].primaryIsName ? 0 : 1;
                artStyle = slots[i].nameFallback ? 2 : 1;
                slots[i].state = READY;
                continue;
            }
            slots[i].bothAbsent = (slots[i].key[0] && slots[i].alt[0]) ? 1 : 0;
        }
        slots[i].state = ABSENT;
    }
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
static void reset(int id, int name) { memset(slots, 0, sizeof(slots)); haveId = id, haveName = name, claims = 0, artStyle = 0; }
int main(void)
{
    int cid = -1, uid = 0;
    reset(1, 1); /* id art exists: it wins, one read */
    assert(frames(&cid, &uid, 5) == &tex[cid] && !strcmp(slots[cid].key, ID) && claims == 1);
    reset(0, 1), cid = -1; /* no id art: single-pass fallback loads name in ONE slot claim, stays drawn */
    assert(frames(&cid, &uid, 8) == &tex[cid] && !strcmp(slots[cid].key, NAME) && claims == 1);
    /* ...even once any absence memo is evicted: the row stays on its name slot without re-reading */
    for (int i = 0; i < SLOTS; i++)
        if (slots[i].state == ABSENT)
            memset(&slots[i], 0, sizeof(slots[i]));
    assert(frames(&cid, &uid, 8) == &tex[cid] && !strcmp(slots[cid].key, NAME) && claims == 1);
    /* a list rebuild re-seats the row with no slot: it takes its settled name fallback back, no id re-read */
    for (int i = 0; i < SLOTS; i++)
        if (slots[i].state == ABSENT)
            memset(&slots[i], 0, sizeof(slots[i]));
    cid = -1, uid = -1;
    assert(frames(&cid, &uid, 8) == &tex[cid] && !strcmp(slots[cid].key, NAME) && claims == 1);
    reset(0, 0), cid = -1; /* neither: both parked in ONE slot claim, nothing re-queued */
    assert(frames(&cid, &uid, 8) == NULL && claims == 1 && cid == CACHE_ID_PS1_BOTH_ABSENT);
    for (int i = 0; i < SLOTS; i++) /* both memos evicted: the row's own park still holds */
        memset(&slots[i], 0, sizeof(slots[i]));
    assert(frames(&cid, &uid, 8) == NULL && claims == 1);
    reset(1, 1), cid = -1; /* name art already resident (an old row): the id still takes over */
    strcpy(slots[0].key, NAME), slots[0].state = READY, slots[0].uid = 1, cid = 0, uid = 1;
    assert(frames(&cid, &uid, 5) == &tex[cid] && !strcmp(slots[cid].key, ID));
    /* GameID keeps priority on unindexed devices even after a prior filename hit (artStyle == 2) */
    reset(1, 0), cid = -1, uid = 0, artStyle = 2;
    strcpy(slots[0].key, NAME), slots[0].state = ABSENT, slots[0].uid = 1;
    {
        image_cache_t cache;
        item_list_t list;
        list.mode = MMCE_MODE;
        char idBuf[16], nameBuf[16];
        strcpy(idBuf, ID);
        strcpy(nameBuf, NAME);
        GSTEXTURE *t = NULL;
        for (int f = 0; f < 6; f++) {
            t = cacheGetTextureIdOrName(&cache, &list, &cid, &uid, idBuf, nameBuf, 0);
            work();
        }
        assert(t == &tex[cid] && !strcmp(slots[cid].key, ID) && !slots[cid].nameFallback);
    }
    reset(1, 1), cid = -1, uid = 0, artStyle = 2;
    {
        image_cache_t cache;
        item_list_t list;
        list.mode = MMCE_MODE;
        char idBuf[16], nameBuf[16];
        strcpy(idBuf, ID);
        strcpy(nameBuf, NAME);
        GSTEXTURE *t = NULL;
        for (int f = 0; f < 6; f++) {
            t = cacheGetTextureIdOrName(&cache, &list, &cid, &uid, idBuf, nameBuf, 0);
            work();
        }
        assert(t == &tex[cid] && !strcmp(slots[cid].key, ID) && !slots[cid].nameFallback);
    }
    puts("PASS: id-keyed cover art with a stable name fallback");
    return 0;
}
'''

with tempfile.TemporaryDirectory() as directory:
    folder = Path(directory)
    for label, source in (
        ('memo', MEMO_HARNESS.replace('@ROWS@', row_enum).replace('@SKIP@', skip).replace('@EXTRACT@', extract)
                 .replace('@PPLABEL@', function(vcd, 'int vcdPopsPartitionTitleOffset('))
                 .replace('@HDDREAD@', function(hdd, 'int hddReadPs1RowId('))
                 .replace('@CLASS@', klass).replace('@MEMO@', memo)),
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
assert art_id.index('gVcdSupport.rowIdCached(') < art_id.index('gVcdSupport.requestRowId(')
assert 'selected && known == 0' in art_id
assert 'ps1IdRoot(itemList, id' in art_id
assert 'vcdBuildPopsDir(scanRoot, row->vcdFolder, dir, sizeof(dir))' in art_id
assert 'hddPs1IdPartition(itemList, id, buf, bufSize)' in function(gamesource, 'const char *GameSource::ps1IdRoot(')
assert 'selected && requestId && known == -2' in art_id
assert 'if (requestId && (known == 0 || (!idOnly && known > 0)))' in art_id and 'vcdRequestDisplayId(' not in art_id
consumer = function(elems, 'GSTEXTURE *getGameImageTextureEx(')
assert 'const bool selected = rank == ART_RANK_SELECTED;' in consumer
assert 'selected || (rank < ART_RANK_AHEAD && !cacheHasPendingArt() && (idOnly || list->mode != UDPFS_MODE))' in consumer
assert 'sizeof(id), requestId, idOnly, selected)' in consumer
assert consumer.index('ps1ArtId(') < consumer.index('cacheGetTextureIdOrName(') < consumer.rindex('cacheGetTextureEx(')
assert consumer.index('gPs1ArtNaming != PS1_ART_NAME') < consumer.index('ps1ArtId(')
assert consumer.index('if (selected)\n            cacheUpdateSelectedFocus(list, startup);') < consumer.index('ps1ArtId(')
assert 'return cacheGetTextureEx(cache, list, cacheId, cacheUid, id, rank, true);' in consumer
assert 'cache->slotKeyedOther(*cacheId, value)' in function(texcache, 'GSTEXTURE *cacheGetTextureEx(')
assert 'if (state > 0)' in consumer
# On selection, keep the live filename thumbnail without adding a read while the ID is pending.
assert 'return cacheLookupTexture(cache, cacheId, cacheUid);' in consumer.split('selected && state == 0', 1)[1]
assert 'if (state < 0)' in consumer and 'cacheParkAbsent(cacheId, cacheUid);' in consumer
assert '*cacheId = -1;' in consumer
# Ember rows are noted with their device root; the scan stays string-only.
fill = function(cue, 'cueFillGameListUnsorted(') if 'cueFillGameListUnsorted(' in cue else cue
assert 'gVcdSupport.noteScanDir(entries[i].name, devPrefix, PS1_ROW_CUE);' in fill
assert 'cueReadDiscListWithImage(' in function(cue, 'int cueResolveFirstDiscImage(')
# The caption reads the row's own core entry; the old VCD-only caption reader is gone.
caption = function(elems, 'void drawItemText(')
assert 'ps1RowKind(' in caption and 'ps1RowIdCached(startup, ember ? PS1_ROW_CUE : PS1_ROW_VCD' in caption
assert 'gsOf(support)->ps1IdRoot(support, item->item.id' in caption, 'PS1 caption must resolve source-specific memo root, including favourites'
assert 'vcdDisplayIdCached' not in vcd + vcd_h + elems

# HDD APA memo key contract: art, CFG, Info, and CFG titles all key the memo by APA partition while keeping PFS for CFG IO.
hdd_cfg = function(hdd, 'config_set_t *HddSource::config(')
assert 'hddPs1IdPartition(itemList, id, partition, sizeof(partition))' in hdd_cfg
assert 'sbPopulateConfigIn(g, gHDDPrefix, "/", NULL, memoRoot)' in hdd_cfg
caption_request = menusys[menusys.index('if (elems->needsVcdDisplayId'):]
caption_request = caption_request[:caption_request.index('// A content fade')]
assert 'ps1ArtId(list, id, name' in caption_request and 'ps1IdRoot(list, id' in caption_request
assert 'noteScanDir' not in function(vcd, 'static int vcdScanOpenDir(')
assert 'gsOf(list)->ps1IdRoot(list, configId, partition, sizeof(partition))' in function(menusys, 'static void menuResolveInfoSizeRequest(')
assert 'gsOf(list)->ps1IdRoot(list, configId, partition, sizeof(partition))' in function(menusys, 'static void menuQueueInfoSize(')
read_title_cfg = function(cfgtitle, 'static config_set_t *readListTitleConfig(')
assert 'gsOf(support)->ps1IdRoot(support, id, memoBuf, sizeof(memoBuf))' in read_title_cfg
assert 'const char *idRoot = memoRoot != NULL ? memoRoot : root;' in read_title_cfg
assert 'snprintf(path, sizeof(path), "%sCFG%s%s.cfg", prefix, sep, idKey)' in read_title_cfg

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
#define CONFIG_ITEM_PS1_CFG_ID "#Ps1CfgId"
enum { PS1_ROW_VCD = 0, PS1_ROW_CUE };
struct config_value_t { char key[48]; char val[256]; config_value_t *next; };
static std::map<std::string, std::map<std::string, std::string>> disk;
static int writes;
struct config_set_t {
    std::string file; std::map<std::string, std::string> kv; bool mod = false; config_value_t *head = nullptr;
    bool modified() const { return mod; }
    bool missing = false;
    bool readMissing() const { return missing; }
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
static const char *failPath = NULL;
static int configRead(config_set_t *c) {
    c->missing = false;
    if (failPath && c->file == failPath) return 0;
    auto it = disk.find(c->file);
    if (it == disk.end()) { c->missing = true; return 0; }
    c->kv = it->second;
    return 1;
}
static void configRemoveKey(config_set_t *c, const char *key) { c->kv.erase(key); }
static void configFree(config_set_t *) {}
static int configGetStr(config_set_t *c, const char *k, const char **v) { auto it = c->kv.find(k); if (it == c->kv.end()) return 0; *v = it->second.c_str(); return 1; }
static int configSetStr(config_set_t *c, const char *k, const char *v) { c->kv[k] = v; if (k[0] != '#') c->mod = true; return 1; }
static const char *rowId = "SLUS_012.34";
static const char *expectedRoot = "mass0:/";
static int ps1RowIdCached(const char *, int, char *out, int size, const char *root) { if (!rowId || !root || strcmp(root, expectedRoot)) return 0; snprintf(out, size, "%s", rowId); return 1; }
struct game_t { char name[64]; };
static config_set_t *populate(const char *name, int isVcd, int dirty, const char *ps1Root = "mass0:/")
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
    bool nameReliable = configLoaded || config->readMissing();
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
    expectedRoot = "nfs1:/";
    config_set_t *split = populate("Crash (USA)", 0, 0, expectedRoot);
    assert(!strcmp(get(split, "Title"), "Crash Bandicoot") && split->file == "mass0:/CFG/Crash (USA).cfg");
    expectedRoot = "mass0:/";
    /* Beside a name cfg: its own values win, missing metadata fills in, settings never cross. */
    disk["mass0:/CFG/Crash (USA).cfg"] = {{"Title", "My Crash"}, {"Description", ""}, {"$VMC_0", "card"}};
    config_set_t *c = populate("Crash (USA)", 0, 0);
    assert(!strcmp(get(c, "Title"), "My Crash") && !strcmp(get(c, "Description"), "A bandicoot."));
    assert(!strcmp(get(c, "Genre"), "Platform") && get(c, "$EmberTiming") == NULL && !strcmp(get(c, "$VMC_0"), "card"));
    assert(!c->modified() && !strcmp(get(c, CONFIG_ITEM_PS1_CFG_ID), "SLUS_012.34"));
    /* A pending edit stays pending. */
    assert(populate("Crash (USA)", 0, 1)->modified());
    /* No id, or a row already named by its id: nothing else is read. */
    failPath = "mass0:/CFG/SLUS_012.34.cfg";
    c = populate("Crash (USA)", 0, 0);
    assert(get(c, CONFIG_ITEM_PS1_CFG_ID) == NULL);
    failPath = "mass0:/CFG/Crash (USA).cfg";
    c = populate("Crash (USA)", 0, 0);
    assert(get(c, CONFIG_ITEM_PS1_CFG_ID) == NULL);
    assert(get(c, "$EmberTiming") == NULL && get(c, "Genre") != NULL);
    failPath = NULL;
    rowId = "SLUS_777.77";
    c = populate("Crash (USA)", 0, 0);
    assert(!strcmp(get(c, CONFIG_ITEM_PS1_CFG_ID), "SLUS_777.77"));
    rowId = NULL;
    c = populate("Crash (USA)", 0, 0);
    assert(get(c, "Genre") == NULL && !strcmp(get(c, CONFIG_ITEM_PS1_CFG_ID), ""));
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
