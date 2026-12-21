"""Pin the art queue order that issue #772 depends on.

#770 replaced "the newest priority request goes to the FRONT" with a FIFO priority tier and stopped
promoting a request that was already priority. While scrolling Coverflow, every cover passed stays
on screen as a neighbour and keeps its priority request alive, so the cover actually SELECTED ended
up behind all of them -- zack's "covers pop in late while scrolling" (#772). #773 restored the old
order; this test keeps it restored.

Also pins the BG half of the same report. The "latest selection wins" abort for per-game
backgrounds used to be guarded by `cache->count == 1`, but initMutableImage floors EVERY per-game
art cache at 2 slots, so that guard made the abort dead code: an abandoned background's decode kept
running in front of the next cover. The abort now lives in cacheAbortOtherBackgrounds, which scans
every slot, and is tested here with a real 2-slot cache.

Everything below is compiled from the production source text of src/gfx/texcache.c, not a copy.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
failures = []


def read(rel):
    return (root / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def function_text(source, where, signature):
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)(?:\s*const)?\s*\{', source, re.M)
    if match is None:
        failures.append('%s: %s...) not found' % (where, signature))
        return ''
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


texcache = read('src/gfx/texcache.cpp')
themes = read('src/gfx/themes.cpp') + read('src/gfx/themeelems.cpp') + read('src/gfx/coverflow.cpp')

# --- Lookahead adoption and foreground cache-slot recovery ----------------------------------
cache_get = function_text(texcache, 'src/gfx/texcache.cpp', 'GSTEXTURE *cacheGetTextureEx(')
if cache_get.count('gArtQ.promoteVisible(req);') != 2:
    failures.append('texcache.cpp: both pending-request adoption paths must promote visible lookahead covers')
if 'cachePruneStaleLookaheadArt();' not in cache_get:
    failures.append('texcache.cpp: foreground cache misses must reclaim stale lookahead before deferring a frame')
if 'pinnedThisFrame' not in cache_get or 'cache->count_ - pinnedThisFrame - 2' not in cache_get:
    failures.append('texcache.cpp: lookahead must reserve two slots after accounting for textures stamped this frame')
if 'currEntry->lastUsed == guiFrameId || (navHoldsCache && currEntry->lastUsed > 0)' not in texcache:
    failures.append('texcache.cpp: lookahead reserve must count textures protected during SIO2 navigation, not only this-frame pins')
if 'cacheCanWarmArtLookahead' in texcache or 'archiveMode = ART_ARCHIVE_LOOKAHEAD;' not in cache_get:
    failures.append('texcache.cpp: BDM lookahead must remain queued for source-local loose-file art while TAR is unresolved')
artload_src = read('src/gfx/artload.cpp')
if 'tarReadLookaheadFile(TAR_KIND_ART, sourcePrefix' not in artload_src or 'req->artSourcePrefix' not in artload_src:
    failures.append('artload.cpp: BDM lookahead must use a source-bound, lifetime-safe TAR read')
if 'tarCanUseForLookahead(TAR_KIND_ART, req->cache->prefix())' in artload_src:
    failures.append('artload.cpp: lookahead must never compare the TAR device with the cache folder prefix')
if 'req->tier == ART_TIER_LOOKAHEAD' not in artload_src or 'tarDeferred = true;' not in artload_src:
    failures.append('artload.cpp: skipped speculative TAR misses must remain retryable while promoted requests may fall through')
if 'unsigned char tarDeferred;' not in read('include/texcache.h') or 'cacheCanRetryDeferredArt' not in read('src/gfx/texcache.cpp'):
    failures.append('texcache.cpp: a speculative TAR miss must not become a permanent absence before the source archive is safe')
if 'tarSourcePrefix' not in read('include/texcache.h') or 'entry->tarSourcePrefix' not in read('src/gfx/texcache.cpp'):
    failures.append('texcache.cpp: deferred TAR retries must carry the BDM source root with the cache entry')
if 'tarReadLookaheadFile' not in read('include/tar.h') or 'tarCanUseForLookaheadUnlocked' not in read('src/platform/tar.cpp'):
    failures.append('tar.cpp: source check and TAR read must share an invalidation-safe lock')

settingsio = read('src/app/settingsio.cpp')
save_worker = function_text(settingsio, 'src/app/settingsio.cpp', 'static void _saveConfig(')
save_entry = function_text(settingsio, 'src/app/settingsio.cpp', 'int saveConfig(')
save_finish = function_text(settingsio, 'src/app/settingsio.cpp', 'static void finishSaveConfig(')
if 'const int types = gSaveConfigTypes;' not in save_worker or 'lscstatus' in save_worker:
    failures.append('settingsio.cpp: a late save callback must use its own immutable request mask')
if 'gSaveConfigPending' not in save_entry or 'guiHandleDeferedIO(&gSaveConfigBusy' not in save_entry:
    failures.append('settingsio.cpp: a timed-out save must remain pending independently of the GUI wait flag')
if not ('gSaveConfigPending = 0;' in save_finish and 'gSaveConfigBusy = 0;' in save_finish):
    failures.append('settingsio.cpp: save completion must release both pending and wait state')
pending_at = save_entry.find('if (gSaveConfigPending)')
types_at = save_entry.find('gSaveConfigTypes = types;')
defer_at = save_entry.find('guiHandleDeferedIO(&gSaveConfigBusy')
if pending_at < 0 or types_at < 0 or defer_at < 0 or not (pending_at < types_at < defer_at):
    failures.append('settingsio.cpp: overlapping saves must be rejected before replacing the queued mask')
if 'gSaveConfigFollowupTypes' not in settingsio or 'ioPutRequest(IO_CUSTOM_SIMPLEACTION' not in save_finish:
    failures.append('settingsio.cpp: overlapping saves must merge and queue a follow-up mask')
menusys = read('src/ui/menusys.cpp')
menu_save = function_text(menusys, 'src/ui/menusys.cpp', 'static void _menuSaveConfig(')
if 'configClone(itemConfig)' not in menu_save or 'configWrite(saveConfig)' not in menu_save:
    failures.append('menusys.cpp: per-game save must write a clone after releasing the menu lock')

# --- The cache floor that makes a `count == 1` guard dead code ---------------------------------
if not re.search(r'if \(cachePattern != NULL && cacheCount < 2\)\s*\n\s*cacheCount = 2;', themes):
    failures.append('themes.c: per-game art caches are no longer floored at 2 slots -- re-check '
                    'whether cacheAbortOtherBackgrounds still needs to scan every slot')

# --- The BG abort must be the tested helper, called for BG caches whatever their size ----------
if re.search(r'cache->count_?\s*==\s*1\s*&&\s*cache->suffix', texcache):
    failures.append('texcache.c: the BG abort is guarded by cache->count == 1 again -- BG caches '
                    'have at least 2 slots, so it would never fire')
if not re.search(r'strcmp\(cache->suffix_, "BG"\) == 0\)\s*\n\s*cacheAbortOtherBackgrounds\(cache, value\);',
                 texcache):
    failures.append('texcache.c: cacheGetTextureEx no longer calls cacheAbortOtherBackgrounds for '
                    'BG caches')

# --- Coverflow still holds a new background until its cover has had its turn -----------------
if 'coverflowCoverSettled' not in themes or \
        'texture = getGameImageCached(gameImage->cache, &item->item);' not in themes:
    failures.append('themes.c: the Coverflow background gate (coverflowCoverSettled) is gone -- a '
                    'full-screen BG read would start ahead of the carousel covers again (#772)')
if re.search(r'texture = getGameImageTextureEx\(gameImage->cache, menu->item->userdata, &item->item, 1\);\s*\n\s*\} else \{',
             themes):
    failures.append('themes.c: the per-game background is requested as a PRIORITY image again (#772)')
if 'const int isPriority = (suffix != NULL && (!strcmp(suffix, "COV") || !strncmp(suffix, "SCR", 3))) ? 1 : 0;' not in themes:
    failures.append('themeelems.cpp: drawGameImage must request only COV and SCR* with priority 1 (not ICO/LGO)')
if 'thmCoverPending(' not in themes:
    failures.append('themeelems.cpp: List mode must hold BG behind pending COV via thmCoverPending')
theme_cfg = read('misc/conf_theme_OPL.cfg')
if re.search(r'^info1[12]:\s*\n(?:[^\n]*\n){0,8}\s*default=(?:APP|ELF)\b', theme_cfg, re.M):
    failures.append('conf_theme_OPL.cfg: #Media/#Format must default to missing instead of APP/ELF')
bgm_src = read('src/core/bgm.cpp')
if 'artMayExist' not in bgm_src[bgm_src.index('void bgmFocusTick('):bgm_src.index('ioPutRequest(IO_CUSTOM_SIMPLEACTION')]:
    failures.append('bgm.cpp: bgmFocusTick must gate on artMayExist before queuing I/O when theme BGM is already playing')
artworker_src = read('src/gfx/artworker.cpp')
if 'cachePruneStaleFocusArt(focusEpoch)' not in artworker_src[artworker_src.index('void ArtWorker::updateFocus('):]:
    failures.append('artworker.cpp: ArtWorker::updateFocus must call cachePruneStaleFocusArt(focusEpoch)')

artqueue = read('src/gfx/artqueue.cpp')
functions = ''.join(function_text(artqueue, 'src/gfx/artqueue.cpp', sig) for sig in (
    'void ArtQueue::push(',
    'void ArtQueue::pushFront(',
    'void ArtQueue::promote(',
    'void ArtQueue::promoteVisible(',
    'load_image_request_t *ArtQueue::detachAll(',
    'load_image_request_t *ArtQueue::pop(',
    'bool ArtQueue::hasForegroundPending(',
)) + function_text(texcache, 'src/gfx/texcache.cpp', 'void cacheAbortOtherBackgrounds(')
# The real class declaration and tier constants, private opened up so the harness can seed and inspect the queue.
_hdr = read('include/artqueue.h')
_tiers = _hdr[_hdr.index('constexpr unsigned char ART_TIER_PRIORITY'):_hdr.index('// Tagged, not anonymous')]
class_text = _tiers + '\n#define private public\n' + _hdr[_hdr.index('class ArtQueue'):_hdr.index('#endif')] + '#undef private\n'

# Exercise the worker's actual failure path without a console decoder.
worker = read('src/gfx/artload.cpp')
errors = read('include/textures.h')
functions += errors[errors.index('constexpr int ERR_BAD_FILE'):errors.index('int texLookupInternalTexId')]
functions += '''
struct FailedSlot { int lastUsed, failEpoch, sourceMode; unsigned char tarDeferred; };
struct FailedRequest { FailedSlot *entry; int abortRequested, failEpoch, cache; const char *value; };
static struct { int transientFail, paused, running; unsigned int focusEpoch; void noteRead(int, int, const char *, bool failed) { paused += failed; } } gArtW;
static void cacheClearItem(FailedSlot *slot, int) { slot->lastUsed = -1; }
static void artReleaseRequest(FailedRequest *, int) {}
static void publishFailure(FailedRequest *req, int result, bool tarDeferred) {
''' + worker.split('texFree(&staged); // our own pixels', 1)[1].split('\n', 1)[1].split('\n    }\n    gArtW.noteRead(', 1)[0] + '''
}
'''

artload = read('src/gfx/artload.cpp')
functions += function_text(artload, 'src/gfx/artload.cpp', 'static void artPruneQueuedByFocus(')
functions += function_text(artload, 'src/gfx/artload.cpp', 'void cachePruneStaleLookaheadArt(')

HARNESS = r'''
#include <initializer_list>
#include <stdio.h>
#include <string.h>

static void DIntr(void) {}
static void EIntr(void) {}

typedef struct load_image_request {
    struct load_image_request *next;
    struct load_image_request *prev;
    unsigned int queueEpoch;
    volatile int abortRequested;
    unsigned char sio2;
    unsigned char tier;
    unsigned int focusEpoch;
    char *value;
} load_image_request_t;

typedef struct {
    void *qr;
    char key[64];
} cache_entry_t;

typedef struct {
    int count_;
    cache_entry_t *content_;
} image_cache_t;

@CLASS@
static ArtQueue gArtQ;
static int prunedLookahead = 0;
static void artFreeChain(load_image_request_t *req) { if (req != NULL) prunedLookahead++; }

@FUNCTIONS@

static int failed = 0;

static void expectOrder(const char *what, const char **want, int n)
{
    int i = 0;

    for (int lane = 0; lane < ART_QUEUE_LANES; lane++) {
        load_image_request_t *prev = NULL, *cur;
        for (cur = gArtQ.heads_[lane]; cur; cur = cur->next, i++) {
            if (i >= n || strcmp(cur->value, want[i]) != 0) {
                printf("FAIL %s: position %d is %s, expected %s\n", what, i, cur->value, i < n ? want[i] : "(end)");
                failed = 1;
                return;
            }
            if (cur->prev != prev) {
                printf("FAIL %s: prev link broken at %s\n", what, cur->value);
                failed = 1;
            }
            prev = cur;
        }
        if (gArtQ.tails_[lane] != prev) {
            printf("FAIL %s: tail pointer does not match the last request in lane %d\n", what, lane);
            failed = 1;
        }
    }
    if (i != n) {
        printf("FAIL %s: %d queued, expected %d\n", what, i, n);
        failed = 1;
    }
}

static void drain(void)
{
    while (gArtQ.pop() != NULL)
        gArtQ.current_ = NULL;
    gArtQ.active_ = 0;
}

int main(void)
{
    for (int result : {ERR_BAD_FILE, ERR_BAD_DEPTH, ERR_BAD_DIMENSION, ERR_FILE_IO, ERR_SET_JMP}) {
        FailedSlot slot = {1, 0};
        FailedRequest req = {&slot, 0, 42};
        publishFailure(&req, result, false);
        bool retry = result == ERR_FILE_IO || result == ERR_SET_JMP;
        if (slot.lastUsed != (retry ? -1 : 0) || slot.failEpoch != (retry ? 0 : 42) || gArtW.paused != retry)
            return 1;
        gArtW.paused = 0;
        req.abortRequested = 1;
        publishFailure(&req, result, false);
        if (slot.lastUsed != -1 || gArtW.paused) // a cancelled read says nothing about the picture
            return 1;
    }
    FailedSlot deferredSlot = {1, 0, 0, 0};
    FailedRequest deferredReq = {&deferredSlot, 0, 42};
    publishFailure(&deferredReq, ERR_BAD_FILE, true);
    if (deferredSlot.lastUsed != 0 || deferredSlot.failEpoch != 42 || deferredSlot.tarDeferred != 1)
        return 1; // a skipped speculative TAR lookup must be retryable, not a confirmed absence

    // 1. Scrolling Coverflow A -> B -> C -> D. Each newly selected cover is a priority request. The
    //    ones already passed stay queued (they are still on screen as neighbours). The cover the user
    //    is LOOKING AT must be read first -- under #770's FIFO tier it was read last.
    load_image_request_t a = {.value = "COV_A"}, b = {.value = "COV_B"};
    load_image_request_t c = {.value = "COV_C"}, d = {.value = "COV_D"};
    gArtQ.pushFront(&a);
    gArtQ.pushFront(&b);
    gArtQ.pushFront(&c);
    gArtQ.pushFront(&d);
    {
        const char *want[] = {"COV_D", "COV_C", "COV_B", "COV_A"};
        expectOrder("scroll A->D", want, 4);
    }
    load_image_request_t *first = gArtQ.pop();
    if (first != &d) {
        printf("FAIL scroll A->D: the selected cover (COV_D) must be read first, got %s\n", first ? first->value : "NULL");
        failed = 1;
    }
    gArtQ.current_ = NULL;
    drain();

    // 2. A neighbour already warming at the back of the queue becomes the selection: promote moves
    //    it to the front in one splice, and the tail pointer follows when it was the tail.
    load_image_request_t n1 = {.value = "NEIGHBOUR_1"}, n2 = {.value = "NEIGHBOUR_2"};
    load_image_request_t n3 = {.value = "NEIGHBOUR_3"};
    gArtQ.push(&n1);
    gArtQ.push(&n2);
    gArtQ.push(&n3);
    gArtQ.promote(&n3);
    {
        const char *want[] = {"NEIGHBOUR_3", "NEIGHBOUR_1", "NEIGHBOUR_2"};
        expectOrder("promote the tail", want, 3);
    }
    gArtQ.promote(&n1); // from the middle
    {
        const char *want[] = {"NEIGHBOUR_1", "NEIGHBOUR_3", "NEIGHBOUR_2"};
        expectOrder("promote the middle", want, 3);
    }
    gArtQ.promote(&n1); // already at the head: no-op
    {
        const char *want[] = {"NEIGHBOUR_1", "NEIGHBOUR_3", "NEIGHBOUR_2"};
        expectOrder("promote the head", want, 3);
    }
    drain();

    // 3. The request the worker is executing is never spliced back into the queue.
    load_image_request_t run = {.value = "RUNNING"}, q1 = {.value = "QUEUED"};
    gArtQ.push(&run);
    gArtQ.push(&q1);
    if (gArtQ.pop() != &run) {
        printf("FAIL running: expected RUNNING to pop first\n");
        failed = 1;
    }
    gArtQ.promote(&run);
    {
        const char *want[] = {"QUEUED"};
        expectOrder("promote the running request", want, 1);
    }
    gArtQ.current_ = NULL;
    drain();

    // 4. SIO2 defer (#340): an SIO2 head is not started while a direction is held.
    load_image_request_t sio2 = {.sio2 = 1, .value = (char *)"SIO2_COVER"};
    gArtQ.pushFront(&sio2);
    gArtQ.navActive_ = 1;
    if (gArtQ.pop() != NULL) {
        printf("FAIL sio2: an SIO2 cover must not start while a direction is held\n");
        failed = 1;
    }
    gArtQ.navActive_ = 0;
    if (gArtQ.pop() != &sio2) {
        printf("FAIL sio2: the deferred SIO2 cover must start once navigation stops\n");
        failed = 1;
    }
    gArtQ.current_ = NULL;
    drain();

    // 5. Latest background wins, in a real 2-slot cache (the floor initMutableImage applies). A
    //    background still pending for another game is aborted; the one for the game now selected, an
    //    idle slot, and a slot with no key are left alone.
    load_image_request_t oldBg = {.value = "OLD_GAME"}, newBg = {.value = "NEW_GAME"};
    cache_entry_t slots[2];
    image_cache_t bg = {2, slots};
    memset(slots, 0, sizeof(slots));
    slots[0].qr = &oldBg;
    strcpy(slots[0].key, "OLD_GAME");
    slots[1].qr = &newBg;
    strcpy(slots[1].key, "NEW_GAME");
    cacheAbortOtherBackgrounds(&bg, "NEW_GAME");
    if (!oldBg.abortRequested) {
        printf("FAIL bg: the abandoned background (slot 0 of 2) was not aborted\n");
        failed = 1;
    }
    if (newBg.abortRequested) {
        printf("FAIL bg: the selected game's own background was aborted\n");
        failed = 1;
    }
    oldBg.abortRequested = 0;
    slots[1].qr = NULL; // idle slot
    slots[0].key[0] = '\0'; // pending request with no reunion key: nothing to compare, leave it
    cacheAbortOtherBackgrounds(&bg, "NEW_GAME");
    if (oldBg.abortRequested) {
        printf("FAIL bg: a request without a key must not be aborted\n");
        failed = 1;
    }

    // 6. Five-lane priority ordering: PRIORITY > VISIBLE > BACKGROUND > SECONDARY > LOOKAHEAD,
    //    and promote() moves an item from a lower lane straight to lane 0 head.
    load_image_request_t tLook = {.tier = ART_TIER_LOOKAHEAD, .value = (char *)"LOOK"};
    load_image_request_t tSec = {.tier = ART_TIER_SECONDARY, .value = (char *)"ICO"};
    load_image_request_t tBg = {.tier = ART_TIER_BACKGROUND, .value = (char *)"BG"};
    load_image_request_t tVis = {.tier = ART_TIER_VISIBLE, .value = (char *)"VIS"};
    load_image_request_t tPri = {.tier = ART_TIER_PRIORITY, .value = (char *)"COV"};
    gArtQ.push(&tLook);
    gArtQ.push(&tSec);
    gArtQ.push(&tBg);
    gArtQ.push(&tVis);
    gArtQ.pushFront(&tPri);
    {
        const char *want[] = {"COV", "VIS", "BG", "ICO", "LOOK"};
        expectOrder("five-lane tier order", want, 5);
    }
    gArtQ.promote(&tLook);
    {
        const char *want[] = {"LOOK", "COV", "VIS", "BG", "ICO"};
        expectOrder("cross-lane promote to priority head", want, 5);
    }
    drain();

    // 7. An adopted lookahead cover moves to VISIBLE, below the selected cover but ahead of BG/secondary.
    load_image_request_t adopted = {.tier = ART_TIER_LOOKAHEAD, .value = (char *)"ADOPTED"};
    load_image_request_t visible = {.tier = ART_TIER_VISIBLE, .value = (char *)"VISIBLE"};
    load_image_request_t selected = {.tier = ART_TIER_PRIORITY, .value = (char *)"SELECTED"};
    load_image_request_t background = {.tier = ART_TIER_BACKGROUND, .value = (char *)"BACKGROUND"};
    load_image_request_t secondary = {.tier = ART_TIER_SECONDARY, .value = (char *)"SECONDARY"};
    gArtQ.push(&adopted);
    gArtQ.push(&secondary);
    gArtQ.push(&background);
    gArtQ.push(&visible);
    gArtQ.pushFront(&selected);
    gArtQ.promoteVisible(&adopted);
    {
        const char *want[] = {"SELECTED", "ADOPTED", "VISIBLE", "BACKGROUND", "SECONDARY"};
        expectOrder("adopt lookahead as visible", want, 5);
    }
    gArtQ.promoteVisible(&selected); // must not demote the selected lane
    gArtQ.promoteVisible(&visible);  // already visible: leave FIFO order alone
    {
        const char *want[] = {"SELECTED", "ADOPTED", "VISIBLE", "BACKGROUND", "SECONDARY"};
        expectOrder("visible promotion does not demote or reorder", want, 5);
    }
    drain();

    // 8. On a focus change, free only stale Lane-4 work; keep queued visible/background requests.
    load_image_request_t staleLook = {.tier = ART_TIER_LOOKAHEAD, .focusEpoch = 1, .value = (char *)"STALE_LOOK"};
    load_image_request_t currentLook = {.tier = ART_TIER_LOOKAHEAD, .focusEpoch = 2, .value = (char *)"CURRENT_LOOK"};
    load_image_request_t staleVisible = {.tier = ART_TIER_VISIBLE, .focusEpoch = 1, .value = (char *)"STALE_VISIBLE"};
    load_image_request_t staleBg = {.tier = ART_TIER_BACKGROUND, .focusEpoch = 1, .value = (char *)"STALE_BG"};
    gArtW.running = 1;
    gArtW.focusEpoch = 2;
    prunedLookahead = 0;
    gArtQ.push(&staleLook);
    gArtQ.push(&currentLook);
    gArtQ.push(&staleVisible);
    gArtQ.push(&staleBg);
    cachePruneStaleLookaheadArt();
    {
        const char *want[] = {"STALE_VISIBLE", "STALE_BG", "CURRENT_LOOK"};
        expectOrder("prune stale lookahead only", want, 3);
    }
    if (prunedLookahead != 1) {
        printf("FAIL prune stale lookahead: dropped %d requests, expected 1\n", prunedLookahead);
        failed = 1;
    }
    gArtW.running = 0;
    drain();

    // 9. hasForegroundPending() reports Lanes 0-2 (covers + BG) and ignores Lane-3 secondary (ICO/COV2)
    //    and Lane-4 lookahead; hasCoverPending() reports Lanes 0-1 only.
    load_image_request_t fgLook = {.tier = ART_TIER_LOOKAHEAD, .value = (char *)"LOOK_ONLY"};
    load_image_request_t fgSec = {.tier = ART_TIER_SECONDARY, .value = (char *)"FG_ICO"};
    load_image_request_t fgBg = {.tier = ART_TIER_BACKGROUND, .value = (char *)"FG_BG"};
    load_image_request_t fgVis = {.tier = ART_TIER_VISIBLE, .value = (char *)"FG_VIS"};
    gArtQ.push(&fgLook);
    if (gArtQ.hasForegroundPending()) {
        printf("FAIL fg: queued lookahead must not count as foreground pending\n");
        failed = 1;
    }
    if (gArtQ.pop() != &fgLook || gArtQ.hasForegroundPending()) {
        printf("FAIL fg: active lookahead must not count as foreground pending\n");
        failed = 1;
    }
    gArtQ.current_ = NULL;
    gArtQ.push(&fgSec);
    if (gArtQ.hasForegroundPending()) {
        printf("FAIL fg: queued secondary (ICO/COV2) must not count as foreground pending\n");
        failed = 1;
    }
    if (gArtQ.pop() != &fgSec || gArtQ.hasForegroundPending()) {
        printf("FAIL fg: active secondary (ICO/COV2) must not count as foreground pending\n");
        failed = 1;
    }
    gArtQ.current_ = NULL;
    gArtQ.push(&fgBg);
    if (!gArtQ.hasForegroundPending()) {
        printf("FAIL fg: queued background must count as foreground pending\n");
        failed = 1;
    }
    if (gArtQ.pop() != &fgBg || !gArtQ.hasForegroundPending()) {
        printf("FAIL fg: active background must count as foreground pending\n");
        failed = 1;
    }
    gArtQ.current_ = NULL;
    gArtQ.push(&fgVis);
    if (!gArtQ.hasForegroundPending()) {
        printf("FAIL fg: queued visible cover must count as foreground pending\n");
        failed = 1;
    }
    if (gArtQ.pop() != &fgVis || !gArtQ.hasForegroundPending()) {
        printf("FAIL fg: active visible cover must count as foreground pending\n");
        failed = 1;
    }
    gArtQ.current_ = NULL;
    load_image_request_t fgPri = {.tier = ART_TIER_PRIORITY, .value = (char *)"FG_PRI"};
    gArtQ.pushFront(&fgPri);
    if (!gArtQ.hasForegroundPending()) {
        printf("FAIL fg: queued priority cover must count as foreground pending\n");
        failed = 1;
    }
    if (gArtQ.pop() != &fgPri || !gArtQ.hasForegroundPending()) {
        printf("FAIL fg: active priority cover must count as foreground pending\n");
        failed = 1;
    }
    gArtQ.current_ = NULL;
    drain();

    // 10. #835: sustained navigation must not suspend non-SIO2 art. Selected art retains
    //    priority over lookahead, SIO2 still waits, and the explicit launch hold still wins.
    load_image_request_t usbCov = {.sio2 = 0, .tier = ART_TIER_PRIORITY, .value = (char *)"USB_COV"};
    load_image_request_t usbWarm = {.sio2 = 0, .tier = ART_TIER_LOOKAHEAD, .value = (char *)"USB_LOOK"};
    for (int f = 0; f < 60; f++)
        gArtQ.setNavActive(true);
    gArtQ.push(&usbWarm);
    gArtQ.pushFront(&usbCov);
    gArtQ.holdStarts();
    if (gArtQ.pop() != NULL) {
        printf("FAIL launch hold: no art may start during hold\n");
        failed = 1;
    }
    gArtQ.resumeStarts();
    if (gArtQ.pop() != &usbCov || gArtQ.pop() != &usbWarm) {
        printf("FAIL scroll streaming: non-SIO2 selected art and lookahead must run while held, in order\n");
        failed = 1;
    }
    gArtQ.current_ = NULL;
    drain();
    gArtQ.pushFront(&sio2);
    if (gArtQ.pop() != NULL) {
        printf("FAIL scroll streaming: SIO2 must still defer during held navigation\n");
        failed = 1;
    }
    gArtQ.setNavActive(false);
    if (gArtQ.pop() != &sio2) {
        printf("FAIL scroll streaming: SIO2 must resume after release\n");
        failed = 1;
    }
    gArtQ.current_ = NULL;
    drain();

    if (!failed)
        printf("art queue order: selected cover first, promote-to-front, SIO2 defer, 5-lane priority and device-specific scroll streaming verified\n");
    return failed;
}
'''


def compile_and_run(name, program):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / (name + '.cpp')
        exe = Path(tmp) / (name + ('.exe' if sys.platform == 'win32' else ''))
        src.write_text(program, encoding='utf-8')
        build = subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wno-unused-function', '-fpermissive', '-Wno-write-strings', '-o', str(exe), str(src)],
                               capture_output=True, text=True, check=False)
        if build.returncode != 0:
            failures.append('%s harness did not compile:\n%s' % (name, build.stderr))
            return
        run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        sys.stdout.write(run.stdout)
        if run.returncode != 0:
            failures.append('%s harness reported failures' % name)


# Drive the real admission loop. Only a launch hold delays a popped request (official
# OPL has no music wait), and navigation must still cancel a request before device I/O.
gate = worker[worker.index('setArtStage("hold");'):worker.index('cacheLoadImage(req);', worker.index('setArtStage("hold");'))]
if 'bgm' in gate.lower():
    failures.append('art worker must not wait on the music buffer before a load')
WAIT = r"""
#include <cassert>
static unsigned elapsed, hold, cancel;
static struct { bool terminate; int epoch, focusEpoch; } gArtW;
static struct { bool holding() { return elapsed < hold; } } gArtQ;
static void setArtStage(const char *) {}
static void DelayThread(unsigned us) {
    elapsed += us;
    assert(elapsed < 3000000);
    if (elapsed >= cancel) ++gArtW.focusEpoch;
}
static void check(unsigned launch, unsigned stale, unsigned expected) {
    elapsed = 0; hold = launch; cancel = stale;
    gArtW = {};
    struct Request { int epoch, focusEpoch, abortRequested; } request = {}, *req = &request;
    @GATE@
    assert(elapsed == expected && req->abortRequested == (expected == stale));
}
int main() {
    const unsigned never = ~0u;
    check(0, never, 0);
    check(1700000, never, 1700000);
    check(1700000, 50000, 50000);
}
"""

if not failures:
    compile_and_run('art_wait', WAIT.replace('@GATE@', gate))
    compile_and_run('art_queue_order', HARNESS.replace('@CLASS@', class_text).replace('@FUNCTIONS@', functions))

if failures:
    print('Art queue order checks FAILED:')
    for failure in failures:
        print(' - ' + failure)
    sys.exit(1)
