#include "include/opl.h"
#include "include/texcache.h"
#include "include/texcacheint.h"
#include "include/artqueue.h"
#include "include/artworker.h"
#include "include/artindex.h"
#include "include/textures.h"
#include "include/ioman.h"
#include "include/gui.h"
#include "include/util.h"
#include "include/renderman.h"
#include "include/tar.h"
#include "include/gamesource.h"
#include "include/pad.h"        // getKeyPressed -- the SIO2 nav gate, GUI thread only
#include "include/sound.h"      // bgmSetArtPending -- the music feeder knows when covers are being read
#include "include/bdmsupport.h" // bdmModeIsSIO2 -- is this cover on the pad's bus?
#include "include/appsupport.h" // appGetArtMode -- APP rows are proxies for another device
#include "include/favsupport.h" // favGetArtMode -- so are FAV rows
#include "include/hddsupport.h" // hddGetArtArchivePath -- exact HDD tar home
#include <kernel.h>
#include <delaythread.h> // DelayThread -- must be included explicitly, it is not pulled in by kernel.h

// Cover-art loading: the art worker thread and its lifecycle, queue cancellation, the .tar art-pack lookup and the PNG load path.
// Split out of texcache.cpp, which keeps the cache entries and the per-frame lookup.

extern void *_gp;

// Art thread priority. LOWER NUMBER WINS on the EE. BGM playback/decode are 30/31 (sound.c), the
// GUI/pad thread is 31 (opl.c) or 2 in HIRES, the shared io worker is 32 (ioman.c), the music feeder's
// cushion 35 and the clock-sync and RetroAchievements network threads 40. Covers are loaded ahead all
// the time, so art stays below every other thread and only uses the time they leave.
constexpr int ART_THREAD_PRIORITY = 72;

// Teardown join budgets in MILLISECONDS -- the join sleeps via DelayThread(1000) = 1 ms, NOT via
// util.c's delay(), whose "tick" is a ~0.25 s NOP spin (the units trap that made the old
// LAUNCH_IO_DRAIN_TICKS "10 s" actually forty minutes).
// LAUNCH must outlast a MISSED cover open (~4.3 s measured, vs 53 ms for a hit -- a fixed
// driver-side timeout), or a worker parked in one is abandoned; on the keep-IOP paths that leaves
// the target reading through a half-used RPC channel. The join exits as soon as the worker stops,
// so the larger cap is only ever paid against a real miss.
constexpr int ART_JOIN_MS_LAUNCH = 6000;
constexpr int ART_JOIN_MS_TERMINAL = 1500;

ArtQueue gArtQ;
ArtWorker gArtW;
// The thread stack stays a plain file-static array: inside the object it would drag all 96 KiB into .data (the
// object has non-zero initialisers), instead of .bss.
static u8 gArtStack[ART_THREAD_STACK_SIZE] __attribute__((aligned(16)));


// .tar art packs (checklist item 45). Tries "<value>_<suffix>.png" inside ART/art.tar before the
// normal per-file lookup. Opt-in: gEnableArtTar ships 0, so with the toggle off this is a single
// predictable branch and the art path is byte-for-byte the behaviour hardware has already validated.
//
// #340 note -- what this actually costs. All of it runs on the art thread, never on the GUI/pad thread.
//   ONE-SHOT COSTS on the first request after the toggle goes on:
//     - tarFind() lazily probes up to 14 devices (mass0-7, mmce0/1, pfs0:, smb0:, nfs:, udpfs:) with one
//       open() each; mmce* and the network ones are slow. tar.c's s_inactive[] latch stops a failed
//       probe from repeating until cacheInvalidateFailMemo().
//     - a successful parse then WRITES a sidecar index (art_cache.bin, ~64 bytes per entry) next to
//       the archive. That is a genuine write on the art path, unlike official's read-only one. It is
//       non-fatal (tarParseFile ignores the result) and happens only when the archive changes, but it
//       is the thing to instrument first if a .tar-enabled build ever feels worse than a plain one.
//   DEFAULT PATH: gEnableArtTar ships 0, so none of the above is reachable unless the user opts in.
// The archive's member for a piece of art: "<value>_<suffix>.png" and then OPL Manager's name for the same piece
// (_BG_00, _SCR_00, _SCR_01 for _BG, _SCR, _SCR2, and the other way), as the loose-file lookup tries them.
static TarEntryBase *artTarFindPiece(const char *value, const char *suffix, int exact)
{
    char prefix[64], artPath[72], alias[72];
    TarEntryBase *entry;

    // texArtAlias wants an ART path; the "ART/" it keeps is dropped again below
    int hasAlias = snprintf(artPath, sizeof(artPath), "ART/%s_%s", value, suffix) < (int)sizeof(artPath) &&
                   texArtAlias(artPath, alias, sizeof(alias));

    if (snprintf(prefix, sizeof(prefix), "%s_%s.png", value, suffix) >= (int)sizeof(prefix))
        return NULL;
    entry = exact ? tarFindExact(TAR_KIND_ART, prefix) : tarFind(TAR_KIND_ART, prefix);
    if (entry == NULL && hasAlias && snprintf(prefix, sizeof(prefix), "%s.png", alias + 4) < (int)sizeof(prefix))
        entry = exact ? tarFindExact(TAR_KIND_ART, prefix) : tarFind(TAR_KIND_ART, prefix);
    if (entry == NULL)
        LOG("ART TAR: '%s_%s' not in the archive index\n", value, suffix);
    return entry;
}

// Read and decode the selected PNG member. A read that fails is ERR_FILE_IO, never the ERR_BAD_FILE of a missing member.
static int artTarDecode(TarEntryBase *entry, const char *value, const char *suffix, GSTEXTURE *texture)
{
    void *buffer;
    int result;

    buffer = malloc(entry->rawSize);
    if (buffer == NULL) {
        LOG("ART TAR: out of memory for '%s_%s' (%u bytes)\n", value, suffix, entry->rawSize);
        return ERR_FILE_IO;
    }

    if (tarRead(TAR_KIND_ART, entry, buffer, entry->rawSize) != entry->rawSize) {
        LOG("ART TAR: short read for '%s_%s' (%u bytes expected)\n", value, suffix, entry->rawSize);
        free(buffer);
        return ERR_FILE_IO;
    }

    result = texLoadFromMemory(texture, buffer, entry->rawSize);
    if (result < 0)
        LOG("ART TAR: '%s_%s' found (%u bytes) but could not be decoded (%d)\n", value, suffix, entry->rawSize, result);
    free(buffer);
    return result;
}

static int artTarLoadImageExact(const char *value, const char *suffix, const char *exactPath, GSTEXTURE *texture)
{
    TarEntryBase *entry;

    if (tarLoadFile(TAR_KIND_ART, exactPath) < 0)
        return ERR_BAD_FILE;

    entry = artTarFindPiece(value, suffix, 1);
    return entry != NULL ? artTarDecode(entry, value, suffix, texture) : ERR_BAD_FILE;
}

static int artTarLoadImage(const char *value, const char *suffix, GSTEXTURE *texture)
{
    TarEntryBase *entry = artTarFindPiece(value, suffix, 0);
    return entry != NULL ? artTarDecode(entry, value, suffix, texture) : ERR_BAD_FILE;
}

void cacheInvalidateFailMemo(void)
{
    // First: a cover asked for again must not be looked up in the old archive index.
    tarInvalidate(TAR_KIND_ART);

    // Now has teeth. The callers that mean "new art may have appeared" (applyConfig, every list
    // rebuild) get what they always asked for: parked rows re-probe, and nothing else is disturbed.
    gArtW.failEpoch++;
    if (gArtW.failEpoch == 0) // 0 is the memset value in a fresh slot; never let a stale park match it
        gArtW.failEpoch = 1;
    gArtW.forgetFailures();
}


unsigned int cacheDebugTransientFail(void)
{
    return gArtW.transientFail;
}

unsigned int cacheDebugKeyTooLong(void)
{
    return gArtW.keyTooLong;
}

// A1 includes time parked before any I/O. Show the current phase and its
// age beside the counters so the previous PNG's duration cannot mask a stall.
static const char *volatile artStage = "-";
static volatile clock_t artStageStart;

static void setArtStage(const char *stage)
{
    artStageStart = clock();
    artStage = stage;
}

// The stage age restarts at each phase, so a slow load shows WHICH phase is slow while it runs: "png" is
// the lookup and open() (an index sweep shows here too), "read" the staged copy off the device, "dec" the
// PNG decode and "cvt" the background's 16-bit conversion. The whole load's time is still the "ms" field.
// Compared against the id the worker reports about itself (see cacheArtWorkerThread: on hardware that is
// not the value CreateThread returned).
static volatile int sArtSelfThreadId = -1;

void cacheDebugArtPhase(const char *phase)
{
    if (sArtSelfThreadId >= 0 && GetThreadId() == sArtSelfThreadId)
        setArtStage(phase);
}

const char *cacheDebugStage(unsigned int *elapsedMs)
{
    if (!gArtQ.active()) {
        *elapsedMs = 0;
        return "-";
    }
    *elapsedMs = (unsigned int)(clock() - artStageStart) / 1000;
    return artStage;
}

void cacheDebugCounters(int *queued, int *active, int *refused, int *done)
{
    if (queued)
        *queued = gArtQ.queued();
    if (active)
        *active = gArtQ.active();
    if (refused)
        *refused = gArtW.refused;
    if (done)
        *done = gArtW.done;
}

// Requests released WITHOUT loading. The complement of gArtW.done: every request ends in exactly one
// of the two, so a climbing enqueue total with BOTH of these flat means a leak.
int cacheDebugDropped(void)
{
    return gArtW.dropped;
}

void cacheDebugLastLoad(int *lastMs, int *lastOkMs, int *width, int *height)
{
    if (lastMs)
        *lastMs = gArtW.lastMs;
    if (lastOkMs)
        *lastOkMs = gArtW.lastOkMs;
    if (width)
        *width = gArtW.lastWidth;
    if (height)
        *height = gArtW.lastHeight;
}

// Is any cover art queued or being read/decoded? Used by menuUpdateHook to keep background device
// rescans OUT of the shared IO queue while art is still arriving -- without it, a settle enqueues a
// batch of per-device probes that the worker serializes AHEAD of the covers the user is waiting on,
// so the art keeps falling further behind on every scroll-and-stop cycle. Lock-free: a stale read
// mis-answers one frame and self-corrects on the next.
int cacheHasPendingArt(void)
{
    return (gArtQ.queued() > 0) || (gArtQ.active() > 0);
}

int ImageCache::slotKeyedOther(int i, const char *value) const
{
    if (i < 0 || i >= count_)
        return 0;
    if (strlen(value) >= sizeof(content_[i].key))
        return content_[i].key[0] != '\0'; // too long to be stored: such a value's own slot has no key
    return strcmp(content_[i].key, value) != 0;
}

int ImageCache::holdsFallback(int i, int uid, const char *value) const
{
    if (i < 0 || i >= count_)
        return 0;

    const cache_entry_t *entry = &content_[i];
    return entry->UID == uid && entry->nameFallback && !slotKeyedOther(i, value);
}

void ImageCache::markFallback(int i, int uid)
{
    if (i >= 0 && i < count_ && content_[i].UID == uid)
        content_[i].nameFallback = 1;
}

GSTEXTURE *ImageCache::residentByValue(short mode, const char *value)
{
    int i;

    if (strlen(value) >= sizeof(content_[0].key))
        return NULL;

    for (i = 0; i < count_; i++) {
        cache_entry_t *entry = &content_[i];
        if (entry->sourceMode == mode && entry->qr == NULL && entry->lastUsed != 0 && entry->texture.Mem != NULL && strcmp(entry->key, value) == 0) {
            entry->lastUsed = guiFrameId; // still on screen: keep it away from the eviction scan
            return &entry->texture;
        }
    }

    return NULL;
}

int ImageCache::adoptFallback(short mode, const char *name, int *cacheId, int *uid, GSTEXTURE **tex)
{
    int i;

    *tex = NULL;

    // The row still owns a slot of its own (its id probe, say): that answer comes first.
    if (*cacheId >= 0 && *cacheId < count_ && content_[*cacheId].UID == *uid)
        return 0;
    if (strlen(name) >= sizeof(content_[0].key))
        return 0;

    for (i = 0; i < count_; i++) {
        cache_entry_t *entry = &content_[i];
        if (entry->sourceMode != mode || !entry->nameFallback || entry->UID == 0 || strcmp(entry->key, name) != 0)
            continue;

        if (entry->qr == NULL && entry->lastUsed == 0) {
            // The name is parked absent too. Only this generation's park answers for both values;
            // the name claim that parked it was made right after the id's absence in that same one.
            if (entry->failEpoch != gArtW.failEpoch)
                return 0;
            *cacheId = CACHE_ID_PS1_BOTH_ABSENT;
            *uid = (int)gArtW.failEpoch;
            return 1;
        }

        if (entry->qr == NULL && entry->texture.Mem == NULL)
            return 0;

        *cacheId = i;
        *uid = entry->UID;
        if (entry->qr == NULL) {
            entry->lastUsed = guiFrameId;
            *tex = &entry->texture;
        }
        return 1;
    }

    return 0;
}

int cacheAbsenceIsCurrent(int uid)
{
    return (unsigned int)uid == gArtW.failEpoch;
}

// CACHE_ID_PS1_BOTH_ABSENT packs the fail generation's low 16 bits with a slot in a small table
// that holds the exact disc id that was asked. A stale generation needs 65536 invalidations to wrap
// around. A slot reused by another id only costs that row one more probe: an id is never answered
// by a different id's absence. GUI thread only, as cacheGetTextureIdOrName.
constexpr int CACHE_BOTH_ABSENT_IDS = 256;
constexpr int CACHE_BOTH_ABSENT_ID_MAX = 16;
static char gBothAbsentIds[CACHE_BOTH_ABSENT_IDS][CACHE_BOTH_ABSENT_ID_MAX];
static unsigned int gBothAbsentNext;

int cacheBothAbsentUid(const char *id)
{
    if (id == NULL)
        id = "";
    int slot = -1;
    for (int i = 0; i < CACHE_BOTH_ABSENT_IDS; ++i) {
        if (!strncmp(gBothAbsentIds[i], id, CACHE_BOTH_ABSENT_ID_MAX - 1) && gBothAbsentIds[i][0] != '\0') {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        slot = (int)(gBothAbsentNext++ % CACHE_BOTH_ABSENT_IDS);
        snprintf(gBothAbsentIds[slot], CACHE_BOTH_ABSENT_ID_MAX, "%s", id);
    }
    return (int)(((gArtW.failEpoch & 0xFFFFu) << 16) | (unsigned int)slot);
}

int cacheAbsenceEpochIsCurrent(int uid)
{
    return (((unsigned int)uid >> 16) & 0xFFFFu) == (gArtW.failEpoch & 0xFFFFu);
}

int cacheBothAbsentIsCurrent(int uid, const char *id)
{
    const unsigned int slot = (unsigned int)uid & 0xFFFFu;
    // An id longer than a slot holds is never treated as answered.
    return cacheAbsenceEpochIsCurrent(uid) && id != NULL && id[0] != '\0' && slot < CACHE_BOTH_ABSENT_IDS &&
           strlen(id) < CACHE_BOTH_ABSENT_ID_MAX && !strcmp(gBothAbsentIds[slot], id);
}

// LOOKUP ONLY: hand back this item's texture if its slot is still live, and never claim a slot,
// never queue a load, never touch the fail memo. For a caller that wants to keep DRAWING art it
// already has while deliberately not asking for more -- without this, "don't request" also means
// "don't draw", and a row that already had its thumbnail would drop back to the placeholder.
GSTEXTURE *cacheLookupTexture(image_cache_t *cache, int *cacheId, int *UID)
{
    if (cache == NULL || cacheId == NULL || UID == NULL)
        return NULL;

    if (*cacheId < 0 || *cacheId >= cache->count())
        return NULL;

    cache_entry_t *entry = &cache->content_[*cacheId];
    if (entry->UID != *UID || entry->qr != NULL || entry->lastUsed == 0 || entry->texture.Mem == NULL)
        return NULL;

    entry->lastUsed = guiFrameId; // still on screen: keep it away from the eviction scan
    return &entry->texture;
}

void cacheWakeArtWorker(void)
{
    bgmSetArtPending(cacheHasPendingArt());
    gArtW.wake();
}

// Free a chain the caller has already detached, so nothing else can reach it. Releases each
// request's cache SLOT so the row still on screen can claim it again next frame: a slot left with
// qr set is invisible to BOTH the read path and the eviction scan for the rest of the session,
// which is a failure this file has now recorded twice.
//
// freeTxt is 0 on purpose -- see the GS/VRAM note in cacheLoadImage.
static void artFreeChain(load_image_request_t *chain)
{
    while (chain) {
        load_image_request_t *next = chain->next;

        if (chain->entry->qr == chain)
            cacheClearItem(chain->entry, 0);
        chain->cache->requestFinished();

        gArtW.dropped++;
        free(chain);
        chain = next;
    }
}

// The worker's single exit path for a request it popped. The slot is let go first: the GUI thread reads
// entry->qr on every frame and must never find a freed request there.
static void artReleaseRequest(load_image_request_t *req, int completed)
{
    if (req->entry->qr == req)
        req->entry->qr = NULL;

    gArtQ.release();
    bgmSetArtPending(cacheHasPendingArt());

    req->cache->requestFinished();

    if (completed)
        gArtW.done++;
    else
        gArtW.dropped++;

    free(req);
}

void cacheHoldArtStarts(void)
{
    gArtQ.holdStarts();
    cacheWakeArtWorker();
}

void cacheResumeArtStarts(void)
{
    gArtQ.resumeStarts();
    cacheWakeArtWorker(); // covers queued during the hold start loading again
}

// The frame just drawn did not ask for it: nobody is waiting for this picture any more.
static bool artUnwanted(const load_image_request_t *req)
{
    return req->entry->lastUsed != guiFrameId;
}

static bool artOnPadBus(const load_image_request_t *req)
{
    return req->sio2 != 0;
}

// Drops the waiting requests drop() picks (NULL = all) and asks the one being read to stop if it is one of them.
// It cannot be taken from the worker, which may be inside a device read. Returns 1 while such a read runs.
static int artDrop(bool (*drop)(const load_image_request_t *))
{
    artFreeChain(gArtQ.detach(drop));

    DIntr();
    load_image_request_t *cur = gArtQ.current();
    const int reading = cur != NULL && (drop == NULL || drop(cur));
    if (reading)
        cur->abortRequested = 1;
    EIntr();
    return reading;
}

// The same, then wait up to ms milliseconds for that read to end. DelayThread and not a spin: it puts THIS thread
// to sleep, which is what lets the art thread, the lowest of all, run at all. Returns 1 when nothing is left.
static int artCancel(bool (*drop)(const load_image_request_t *), int ms)
{
    if (!gArtW.running)
        return 1;

    artIndexRequestDiscardPending();
    cacheWakeArtWorker(); // a sleeping worker has to let go of a half-read folder index
    while (artDrop(drop) || artIndexHasPending()) {
        if (ms-- <= 0)
            return 0;
        DelayThread(1000);
    }
    bgmSetArtPending(cacheHasPendingArt());
    return 1;
}

void cacheShutdownArtLoads(void)
{
    gArtW.loadsCancelled = 1;
    artCancel(NULL, 0);
}

int cacheCancelPendingImageLoadsTimed(int ms)
{
    return artCancel(NULL, ms);
}

// The same for the covers on the pad's bus only (MMCE and MX4SIO).
int cacheAbortMmceImageLoadsTimed(int ms)
{
    return artCancel(artOnPadBus, ms);
}

// Runs on the ART THREAD, never on the GUI thread and no longer on the ioman worker. The request
// arrives already unlinked and already counted ACTIVE by pop(), so every exit below goes through
// artReleaseRequest exactly once.
static void cacheLoadImage(load_image_request_t *req)
{
    tarApplyInvalidate(TAR_KIND_ART); // only this thread uses the art index; with Art TAR off too, to free it

    // Cancelled before it started. The slot is given back, not parked as absent: a request that was never read says
    // NOTHING about whether the file exists. freeTxt 0: the slot holds no texture while it is loading, and
    // rmReleaseTexture must never run off the GUI thread -- see the GS/VRAM note below.
    if (gArtW.loadsCancelled || gArtQ.holding() || req->abortRequested) {
        cacheClearItem(req->entry, 0);
        artReleaseRequest(req, 0);
        return;
    }

    item_list_t *handler = req->list;

    // ---- from here the request owns a device read + PNG decode ----
    //
    // STAGED TEXTURE. The decode lands in a GSTEXTURE this THREAD owns, and only a finished image is
    // copied into the cache entry. Two things fall out of that and both are load-bearing:
    //
    //  1. GS/VRAM IS NEVER TOUCHED OFF THE GUI THREAD. cacheClearItem(item, 1) calls rmReleaseTexture
    //     -> gsKit_TexManager_free, which mutates gsKit's VRAM allocator list while the GUI thread
    //     may be inside gsKit_TexManager_bind on that same list. Today that call is REACHABLE from
    //     the io worker and is saved only by an accident: the enqueue cleared the entry with
    //     freeTxt=1 on the GUI thread first, so texture.Mem is NULL and the branch is skipped.
    //     Staging makes it unreachable BY CONSTRUCTION -- the entry stays all-zeros for the whole
    //     in-flight window, so the worker passes freeTxt=0 everywhere and cannot reach gsKit even if
    //     a later edit gets it wrong.
    //  2. A cancelled load frees its own pixels with plain texFree() and leaves the entry alone.
    //
    // The entry is exclusively ours for this window: while qr is set, cacheGetTexture returns NULL,
    // cacheLookupTexture returns NULL, and the eviction scan skips the slot. Nothing on the GUI
    // thread can read entry->texture until qr clears.
    GSTEXTURE staged;
    memset(&staged, 0, sizeof(staged));
    staged.ClutStorageMode = GS_CLUT_STORAGE_CSM1;

    int result = ERR_BAD_FILE;

    // Time the load itself -- open, read off the device, decode -- with nothing else in the window.
    // This is the number that separates the two remaining explanations for slow art, which no amount
    // of reading the source can settle: if ONE cover costs a few hundred ms then the pipeline is
    // fine and the wait is the number of images we ask for, and if it costs seconds then the cost is
    // inside a single read on that device and the queue was never the story.
    clock_t loadStart = clock();

    const char *artSuffix = req->cache->suffix();
    const bool isBg = artSuffix != NULL && strcmp(artSuffix, "BG") == 0;

    setArtStage("png");
    texSetLoadAbortFlag(&req->abortRequested);
    artIndexSetAbortFlag(&req->abortRequested);

    // Cover Art PSBBN: the game's square PSBBN Art Database picture first (ART/PSBBN/<id>), ahead of an archive's
    // cover; a game with none there gets its Normal cover below. The source builds "<folder>/<id>_PSBBN" and
    // texDiscoverArt reads it as "<folder>/PSBBN/<id>". Only a picture that is NOT THERE (ERR_BAD_FILE) falls back:
    // a read fault or an abort ends the load with that result, so the cover is asked for again as any failed read is,
    // instead of the Normal lookup's absence parking it as missing.
    int fallBack = 1;
    if (gCoverArt == COVER_ART_PSBBN && req->cache->isPrefixRelative() && artSuffix != NULL && !strcmp(artSuffix, "COV")) {
        static char psbbnSuffix[] = ART_PSBBN_SUFFIX;
        result = gsOf(handler)->image(handler, req->cache->prefix(), 1, req->value, psbbnSuffix, &staged, GS_PSM_CT24);
        req->psbbn = result >= 0;
        fallBack = result == ERR_BAD_FILE && !req->abortRequested;
    }

    // The archive decision was made on the GUI thread at enqueue (cacheResolveArtArchive). Nothing
    // here may re-derive it: every input to that answer is support-private state a list rebuild
    // rewrites underneath this thread.
    if (fallBack && result < 0 && !req->abortRequested && gEnableArtTar) {
        setArtStage("tar");
        if (req->artArchive < 0)
            result = ERR_BAD_FILE; // source has a home we cannot reach -- never fall back to another device's archive
        else if (req->artArchive > 0 && req->artArchivePath != NULL)
            result = artTarLoadImageExact(req->value, req->cache->suffix(), req->artArchivePath, &staged);
        else
            result = artTarLoadImage(req->value, req->cache->suffix(), &staged);
    }

    // Fall through to the per-file lookup whenever the archive is off, absent, or lacks this key.
    if (fallBack && result < 0 && !req->abortRequested) {
        const int archive = result;
        setArtStage("png");
        result = gsOf(handler)->image(handler, req->cache->prefix(), req->cache->isPrefixRelative(), req->value, req->cache->suffix(), &staged, GS_PSM_CT24);
        if (result == ERR_BAD_FILE)
            result = archive; // no loose copy either: a member that could not be read is not absent
    }

    artIndexSetAbortFlag(NULL);
    texSetLoadAbortFlag(NULL);

    // ABANDONED WHILE WE WERE IN THE READ. cacheEnd() gave up waiting for this thread and deinit has
    // carried on without us -- devices are being unmounted, supports torn down, the theme freed.
    //
    // gArtW.shutdownAbandoned was SET by cacheEnd and read by nobody: another flag with no consumer.
    // The cache this request points into is protected (cacheDestroyCache leaks any cache with
    // activeRequests outstanding, which is exactly this one), but nothing protects the rest, and
    // there is no reason whatsoever to publish a cover into a menu that no longer exists. Take the
    // only safe action available: drop everything on the floor and let the thread die.
    //
    // Deliberately NOT artReleaseRequest: that walks req->cache to decrement activeRequests, and
    // leaving that count non-zero is what keeps the leak-instead-of-free branch armed.
    if (gArtW.shutdownAbandoned) {
        texFree(&staged);
        gArtQ.release();
        bgmSetArtPending(cacheHasPendingArt());
        gArtW.dropped++;
        free(req);
        gArtW.terminate = 1;
        return;
    }

    if (result >= 0) {
        setArtStage("cvt");
        texPrepareArtForDisplay(&staged, isBg);
    }

    // clock() is microseconds here; the elapsed form is single-wrap safe.
    gArtW.lastMs = (int)((clock() - loadStart) / 1000);
    if (result >= 0) {
        gArtW.lastOkMs = gArtW.lastMs;
        gArtW.lastWidth = (int)staged.Width;
        gArtW.lastHeight = (int)staged.Height;
    }

    // PUBLISH. The order IS the handoff protocol: fill the entry first, clear qr LAST. qr going NULL
    // is what tells the GUI thread the slot is readable, so every store it must see has to precede
    // that one. Single-core EE, so a context switch is a full sync and ordering the stores is all
    // that is required -- there is no barrier to add.
    //
    if (result >= 0) {
        req->entry->texture = staged;
        req->entry->psbbn = req->psbbn;
        req->entry->lastUsed = guiFrameId;
    } else {
        texFree(&staged); // our own pixels, never the entry's -- no gsKit contact on this thread

        // ABORTED IS NOT ABSENT. texLoad honours abortRequested mid-read and returns a plain
        // failure, so parking the row here would memo "this game has no background" purely because
        // the user moved on -- and with the fail generation that memo now OUTLIVES a list rebuild.
        // Clear the slot instead: no memo, no key, and the row re-requests when it is next drawn.
        if (req->abortRequested) {
            cacheClearItem(req->entry, 0);
            artReleaseRequest(req, 0);
            return;
        }

        // A rejected PNG size or depth cannot improve on the next draw.
        // Retry read, allocation and ambiguous decoder errors (#388), with noteRead's pause between tries.
        if (result != ERR_BAD_FILE && result != ERR_BAD_DEPTH && result != ERR_BAD_DIMENSION) {
            gArtW.transientFail++;
            gArtW.noteRead(req->cache, req->entry->sourceMode, req->value, true);
            cacheClearItem(req->entry, 0);
            artReleaseRequest(req, 0);
            return;
        }

        req->entry->lastUsed = 0;
        req->entry->failEpoch = req->failEpoch;
    }
    gArtW.noteRead(req->cache, req->entry->sourceMode, req->value, false);
    req->entry->qr = NULL;

    artReleaseRequest(req, 1);
}

// The art worker. Wake, drain, sleep -- the same shape as the io worker and the fork's, and it
// leans on the same EE kernel guarantee both do: a WakeupThread landing while this thread is still
// running accumulates, so the next SleepThread returns immediately. cacheTickArt() is a
// belt-and-braces net on top of that.
static void cacheArtWorkerThread(void *arg)
{
    (void)arg;

    // CLAIM THE ART INDEX FROM INSIDE THE THREAD, using the id this thread actually reports.
    //
    // It was previously registered as cacheInit's gArtW.threadId -- the value CreateThread returned --
    // and the index then compared that against GetThreadId() on every probe. Hardware says those two
    // did not match: the HUD read IX0/0/0, dirs AND absences AND failed-sweeps all zero, meaning the
    // owner check rejected every call and the sweep was never even attempted. Registering the id the
    // thread reports about ITSELF cannot disagree with the id it reports later, so the whole question
    // of whether those two id spaces are the same stops mattering.
    artIndexSetOwnerThread(GetThreadId());
    artIndexSetHardAbortFlag(&gArtW.loadsCancelled);
    sArtSelfThreadId = GetThreadId();

    while (!gArtW.terminate) {
        if (gArtW.loadsCancelled || gArtQ.holding() || artIndexCancelPendingRequested()) {
            artIndexAbortPending();
        } else if (gArtQ.queued() == 0 && artIndexPumpPending()) {
            RotateThreadReadyQueue(ART_THREAD_PRIORITY);
            continue;
        }

        SleepThread();

        if (gArtW.terminate)
            break;

        if (gArtW.loadsCancelled || gArtQ.holding() || artIndexCancelPendingRequested()) {
            artIndexAbortPending();
            if (gArtW.loadsCancelled || gArtQ.holding())
                continue;
        }

        for (;;) {
            load_image_request_t *req = gArtQ.pop();

            if (!req)
                break; // nothing it may start now

            cacheLoadImage(req);

            // Yield the ready queue so other threads (such as BGM I/O) can process between loads.
            RotateThreadReadyQueue(ART_THREAD_PRIORITY);

            if (gArtW.terminate)
                break;
        }
    }

    artIndexInvalidate(); // no folder stays open: Ember and some apps go on with the drivers as they are
    artIndexAbortPending();
    gArtW.running = 0;
    ExitDeleteThread();
}

void cacheInit()
{
    // No ioRegisterHandler any more. Art has left the shared queue entirely, and that IS the change:
    // the deferred menu rebuild (IO_MENU_UPDATE_DEFFERED) and the config save
    // (IO_CUSTOM_SIMPLEACTION) no longer queue BEHIND a page's worth of covers on one FIFO whose
    // worker holds gProcSemaId across the whole batch. Reported from hardware as everything feeling
    // "pop-in like": the list could not become correct until the device had served art for a view
    // the user had already left.
    if (gArtW.running)
        return;

    gArtW.terminate = 0;
    gArtW.shutdownAbandoned = 0;
    gArtQ.reset();
    gArtW.focusEpoch = 1;
    gArtW.focusList = NULL;
    gArtW.focusHash = 0;
    gArtW.focusLen = 0;

    gArtW.thread.attr = 0;
    gArtW.thread.option = 0;
    gArtW.thread.stack_size = ART_THREAD_STACK_SIZE;
    gArtW.thread.gp_reg = &_gp;
    gArtW.thread.func = reinterpret_cast<void *>(&cacheArtWorkerThread);
    gArtW.thread.stack = gArtStack;
    gArtW.thread.initial_priority = ART_THREAD_PRIORITY;

    gArtW.threadId = CreateThread(&gArtW.thread);
    if (gArtW.threadId < 0) {
        gArtW.threadId = -1;
        return; // gArtW.running stays 0 -> the enqueue refuses to claim slots, see cacheGetTexture
    }

    if (StartThread(gArtW.threadId, NULL) < 0) {
        DeleteThread(gArtW.threadId);
        gArtW.threadId = -1;
        return;
    }

    gArtW.running = 1;
}

// Once per video frame, from the GUI thread, right after the screen is drawn. Never blocks.
void cacheTickArt(void)
{
    // (1) Drop what this frame did not ask for: a cover scrolled out of reach, or art of a page that is gone. This is
    // the only cancelling a scroll or a page change needs.
    artDrop(artUnwanted);

    // (2) Note a held direction: pop() starts no cover from an MMCE card then. GUI thread only -- getKeyPressed is
    // libpad, and every libpad call in this codebase is GUI-thread-only. getKeyPressed and not
    // getKey: getKey would CONSUME the menu repeat before navigation ever sees it.
    gArtQ.setNavActive(getKeyPressed(KEY_LEFT) || getKeyPressed(KEY_RIGHT) ||
                       getKeyPressed(KEY_UP) || getKeyPressed(KEY_DOWN) ||
                       getKeyPressed(KEY_L1) || getKeyPressed(KEY_R1));

    // (3) Lost-wakeup net. Work queued and nothing running means the worker is asleep and a wakeup
    // went missing -- one WakeupThread per frame costs nothing and makes the whole class of "art
    // silently stopped forever" impossible. It also re-arms the queue the instant a held direction
    // is released, without waiting for the next enqueue.
    bgmSetArtPending(cacheHasPendingArt());
    if (gArtW.running && gArtQ.queued() > 0 && gArtQ.active() == 0)
        cacheWakeArtWorker();
}

int cacheEnd(int forceStop)
{
    int ms = forceStop ? ART_JOIN_MS_TERMINAL : ART_JOIN_MS_LAUNCH;

    if (!gArtW.running)
        return 1;

    cacheShutdownArtLoads(); // idempotent: latch, abort the in-flight one, drop the queue, wake
    gArtW.terminate = 1;
    cacheWakeArtWorker();

    while (gArtW.running && ms-- > 0)
        DelayThread(1000);

    if (gArtW.running) {
        // ABANDON, never TerminateThread. Killing a thread parked inside fileXio leaves the shared
        // IOP RPC channel half-used, and every later fileXio call from ANY thread is then undefined.
        //
        // ⚠ NOT free on the keep-IOP paths: they do not reset the IOP, so the target inherits that
        // half-used channel on the device it is about to read. Getting here is an anomaly worth
        // reading in the log, not the routine case.
        gArtW.shutdownAbandoned = 1;
        LOG("cacheEnd: art worker still running after %d ms -- abandoned, not terminated\n",
            forceStop ? ART_JOIN_MS_TERMINAL : ART_JOIN_MS_LAUNCH);
        return 0;
    }

    gArtW.threadId = -1;
    return 1;
}
