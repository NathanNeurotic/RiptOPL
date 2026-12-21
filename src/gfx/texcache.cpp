#include "include/opl.h"
#include <new>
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
#include "include/sound.h"      // BGM low-water admission: don't start art while audio reserve is critical
#include "include/bdmsupport.h" // bdmModeIsSIO2 -- is this cover on the pad's bus?
#include "include/appsupport.h" // appGetArtMode -- APP rows are proxies for another device
#include "include/favsupport.h" // favGetArtMode -- so are FAV rows
#include "include/hddsupport.h" // hddGetArtArchivePath -- exact HDD tar home
#include <stdint.h> // uintptr_t
#include <kernel.h>
#include <delaythread.h> // DelayThread -- must be included explicitly, it is not pulled in by kernel.h

void cacheClearItem(cache_entry_t *item, int freeTxt)
{
    if (freeTxt && item->texture.Mem)
        rmReleaseTexture(&item->texture);

    memset(item, 0, sizeof(cache_entry_t));
    item->texture.Mem = NULL;
    item->texture.Vram = 0;
    item->texture.Clut = NULL;
    item->texture.VramClut = 0;
    item->texture.ClutStorageMode = GS_CLUT_STORAGE_CSM1; // Default
    item->qr = NULL;
    item->lastUsed = -1;
    item->UID = 0;
}

static int cacheSameArt(const image_cache_t *a, const image_cache_t *b)
{
    const char *pa = a->prefix() != NULL ? a->prefix() : "", *pb = b->prefix() != NULL ? b->prefix() : "";
    return a->isPrefixRelative() == b->isPrefixRelative() && strcmp(pa, pb) == 0 && strcmp(a->suffix(), b->suffix()) == 0;
}

image_cache_t *cacheInitCache(int userId, const char *prefix, int isPrefixRelative, const char *suffix, int count)
{
    image_cache_t *cache;
    int i;

    // Theme-controlled counts must not wrap the allocation size or allocate no entries.
    if (suffix == NULL || count <= 0 || (size_t)count > (size_t)-1 / sizeof(cache_entry_t))
        return NULL;

    cache = (image_cache_t *)malloc(sizeof(image_cache_t));
    if (cache == NULL)
        return NULL;
    new (cache) image_cache_t();

    cache->userId_ = userId;
    cache->count_ = count;
    if (prefix != NULL) {
        cache->prefix_ = (char *)malloc(strlen(prefix) + 1);
        if (cache->prefix_ == NULL)
            goto allocation_failed;
        strcpy(cache->prefix_, prefix);
    }
    cache->isPrefixRelative_ = isPrefixRelative;
    cache->suffix_ = (char *)malloc(strlen(suffix) + 1);
    if (cache->suffix_ == NULL)
        goto allocation_failed;
    strcpy(cache->suffix_, suffix);
    cache->nextUID_ = 1;

    cache->content_ = (cache_entry_t *)malloc((size_t)count * sizeof(cache_entry_t));
    if (cache->content_ == NULL)
        goto allocation_failed;
    for (i = 0; i < count; ++i)
        cacheClearItem(&cache->content_[i], 0);

    if (userId >= 0) { // game art: cacheRehomeLoaded may fill it from a cache of the theme load before
        cache->generation_ = image_cache_t::sGeneration_;
        for (const image_cache_t *c = image_cache_t::sLive_; c != NULL; c = c->nextLive_)
            cache->artRank_ += c->generation_ == cache->generation_ && cacheSameArt(c, cache);
        cache->nextLive_ = image_cache_t::sLive_;
        image_cache_t::sLive_ = cache;
    }

    return cache;

allocation_failed:
    // Nothing has been queued or uploaded yet; release only the partial constructor.
    free(cache->content_);
    free(cache->suffix_);
    free(cache->prefix_);
    cache->~ImageCache();
    free(cache);
    return NULL;
}

void cacheNewGeneration(void)
{
    image_cache_t::sGeneration_++;
}

// A cache of an earlier theme load is being destroyed while the caches of the load that replaces it exist (a
// layout switch, a theme reload): move its loaded pictures, most recently drawn first, into the new load's cache
// that takes its place -- the same art at the same position (artRank_), so the Games page's covers go to the new
// Games cover cache and not to the Apps one, which holds the same art and would hide them from the page on
// screen. Rows find them by key (cacheGetTextureEx's reunion by value); their old slot numbers are reset by
// cacheRowPairsReady. A picture with no free slot to go to is left for the caller to free. Caller:
// cacheDestroyCache, once no art request references `from`.
void cacheDropCoversOnNextLoad(void)
{
    image_cache_t::sDropCoversBefore_ = image_cache_t::sGeneration_ + 1; // the caches made before the next theme load
}

void cacheDropArtOnNextLoad(void)
{
    image_cache_t::sDropArtBefore_ = image_cache_t::sGeneration_ + 1; // the caches made before the next theme load
}

void cacheDropLoadedArt(void)
{
    for (image_cache_t *c = image_cache_t::sLive_; c != NULL; c = c->nextLive_)
        for (int i = 0; i < c->count_; i++)
            if (c->content_[i].qr == NULL && c->content_[i].texture.Mem != NULL)
                cacheClearItem(&c->content_[i], 1); // GUI thread: gsKit contact is correct here
}

int cacheIsPsbbnArt(const GSTEXTURE *txt)
{
    if (txt == NULL)
        return 0;
    for (const image_cache_t *c = image_cache_t::sLive_; c != NULL; c = c->nextLive_) {
        uintptr_t at = (uintptr_t)txt, first = (uintptr_t)c->content_, end = (uintptr_t)(c->content_ + c->count_);
        if (at >= first && at < end) {
            const cache_entry_t *e = &c->content_[(at - first) / sizeof(cache_entry_t)];
            return &e->texture == txt && e->psbbn;
        }
    }
    return 0;
}

void cacheRehomeLoaded(image_cache_t *from)
{
    if (from->userId_ < 0 || from->generation_ == image_cache_t::sGeneration_)
        return;
    if (from->generation_ < image_cache_t::sDropCoversBefore_ && from->suffix() != NULL && strcmp(from->suffix(), "COV") == 0)
        return; // Cover Art changed: these came from the other folder
    if (from->generation_ < image_cache_t::sDropArtBefore_)
        return; // Apps Art Source changed: these may have come from the other device

    image_cache_t *to = image_cache_t::sLive_;
    while (to != NULL && (to->generation_ != image_cache_t::sGeneration_ || to->artRank_ != from->artRank_ || !cacheSameArt(from, to)))
        to = to->nextLive_;
    if (to == NULL)
        return;

    int last = 0x7fffffff; // the newest stamp not yet offered; each pass offers the slots stamped just below it
    for (;;) {
        int stamp = 0;
        for (int i = 0; i < from->count_; i++) {
            const cache_entry_t *e = &from->content_[i];
            if (e->qr == NULL && e->texture.Mem != NULL && e->key[0] != '\0' && e->lastUsed < last && e->lastUsed > stamp)
                stamp = e->lastUsed;
        }
        if (stamp == 0)
            return;
        last = stamp;

        for (int i = 0; i < from->count_; i++) {
            cache_entry_t *e = &from->content_[i];
            if (e->qr != NULL || e->texture.Mem == NULL || e->key[0] == '\0' || e->lastUsed != stamp)
                continue;
            cache_entry_t *room = NULL;
            int j;
            for (j = 0; j < to->count_; j++) {
                cache_entry_t *t = &to->content_[j];
                if (t->sourceMode == e->sourceMode && t->key[0] != '\0' && strcmp(t->key, e->key) == 0)
                    break; // it has this one already
                if (room == NULL && t->qr == NULL && t->texture.Mem == NULL && t->lastUsed < 0)
                    room = t;
            }
            if (j < to->count_ || room == NULL)
                continue;
            rmUnloadTexture(&e->texture); // the texture manager knows a texture by its address
            *room = *e;
            room->UID = to->nextUID_++;
            cacheClearItem(e, 0); // moved: the pixels are room's now
        }
    }
}

void cacheDestroyCache(image_cache_t *cache)
{
    int i, ms = ART_FOREGROUND_DRAIN_MS;

    if (cache == NULL)
        return;

    for (image_cache_t **link = &image_cache_t::sLive_; *link != NULL; link = &(*link)->nextLive_)
        if (*link == cache) {
            *link = cache->nextLive_;
            break;
        }

    // Belt and braces on top of the drain the CALLER should have done. The dangerous caller is
    // exactly one: endMutableImage via thmFree, i.e. a theme switch. The others destroy a fresh
    // clone no request can ever have referenced.
    //
    // What a stray request would do if we just freed: dereference req->cache->suffix_ and ->prefix,
    // and req->entry -- a pointer INTO the content[] array below. Worse, a cancellation early-out
    // would then call cacheClearItem on whatever bytes now occupy the freed slot, i.e. free() a
    // garbage pointer. Harmless while art shared the io worker; a live use-after-free with a worker
    // running concurrently.
    if (cache->activeRequests_ > 0) {
        if (gArtQ.current() && gArtQ.current()->cache == cache)
            gArtQ.current()->abortRequested = 1;
        cacheWakeArtWorker();

        while (cache->activeRequests_ > 0 && ms-- > 0)
            DelayThread(1000);
    }

    // LEAK RATHER THAN FREE. If the wait expired something still holds a pointer into this cache. A
    // few KB of EE RAM on a path that only runs on a theme switch is cheap; a use-after-free in the
    // art path is the entire class of bug this change exists to close.
    if (cache->activeRequests_ > 0) {
        LOG("cacheDestroyCache: %d art request(s) still reference this cache -- leaking it\n",
            cache->activeRequests_);
        return;
    }

    cacheRehomeLoaded(cache);

    for (i = 0; i < cache->count_; ++i) {
        cacheClearItem(&cache->content_[i], 1); // GUI thread: gsKit contact is correct here
    }

    free(cache->prefix_);
    free(cache->suffix_);
    free(cache->content_);
    free(cache);
}

// Does this cover ride SIO2 -- the CONTROLLER'S OWN BUS? MX4SIO today; MMCE joins it the moment
// checklist item 1 lands, which is why MMCE_MODE is already tested here.
//
// Resolved on the GUI THREAD at enqueue, never on the worker: answering it reaches into the
// support's private device data, and a background rescan rewrites that underneath. One byte copied
// into the request is immune to that.
//
// FAV and APP rows are PROXIES -- their art lives on whatever device the underlying entry came from,
// not on the proxy tab -- so resolve through to the real mode first.
int cacheRequestIsSIO2(item_list_t *list, const char *value)
{
    int mode;

    if (list == NULL)
        return 0;

    mode = list->mode;

    if (mode == FAV_MODE && value != NULL) {
        int src = favGetArtMode(value);
        if (src >= 0)
            mode = src;
    }
    if (mode == APP_MODE && value != NULL) {
        int src = appGetArtMode(value);
        if (src >= 0)
            mode = src;
    }

    if (isMmceMode(mode))
        return 1;

    return bdmModeIsSIO2(mode);
}

// WHICH .tar archive serves this row -- resolved here, on the GUI thread at enqueue, under the same
// rule and for the same reason as cacheRequestIsSIO2 directly above. FAV and APP rows are PROXIES,
// so answering it means reading the FAV store / the app list, and the HDD answer reads the HDD
// prefix; all three live in support-private state (now the source objects) that the prio-30 IO
// worker rewrites during a list rebuild. The worker asking them itself
// is a race, which is what this function exists to prevent.
//
// Returns 1 and fills path when one specific archive must be used, -1 when the row's source has an
// archive home that is currently unavailable (probe NOTHING rather than falling through to the
// generic sweep, which would serve another device's art), and 0 for the ordinary sweep.
static int cacheResolveArtArchive(item_list_t *list, const char *value, char *path, int pathSize)
{
    int mode;

    if (list == NULL)
        return 0;

    // A support that owns its archive answers for itself (HDD does).
    if (gsOf(list)->hasArtArchivePath())
        return gsOf(list)->artArchivePath(list, path, pathSize);

    mode = list->mode;

    if (mode == FAV_MODE && value != NULL) {
        int src = favGetArtMode(value);
        if (src >= 0)
            mode = src;
    }
    int appArtChosen = 0;
    if (mode == APP_MODE && value != NULL) {
        int src = appGetArtMode(value, &appArtChosen);
        if (src >= 0)
            mode = src;
    }

    if (mode == HDD_MODE)
        return hddGetArtArchivePath(list, path, pathSize);

    // Apps Art Source (#585): the generic sweep serves the first device that has an archive, which may not be the
    // chosen one. App pictures are then read as files from the chosen device only.
    if (appArtChosen)
        return -1;

    return 0;
}

// A generic ART index is only safe for a BDM lookahead when its archive device is the device that
// owns the row. Resolve the device root on the GUI thread while the support object is stable, and
// carry only the root through the request. The cache's prefix is "ART", so it cannot answer this
// question on the worker.
static size_t cacheResolveArtSourcePrefix(item_list_t *list, char *out, size_t outSize)
{
    char *source;
    const char *colon;
    size_t length;

    if (list == NULL || list->mode < BDM_MODE || list->mode > BDM_MODE_LAST || out == NULL || outSize < 2)
        return 0;

    source = gsOf(list)->prefix(list);
    if (source == NULL)
        return 0;
    colon = strchr(source, ':');
    if (colon == NULL)
        return 0;
    length = (size_t)(colon - source + 1);
    if (length >= outSize)
        return 0;
    memcpy(out, source, length);
    out[length] = '\0';
    return length;
}

// Abort every background still queued or loading for a game other than `value`. Scans EVERY slot:
// initMutableImage floors each per-game art cache at 2, so the `cache->count_ == 1` guard this used to
// sit behind made it dead code, and an abandoned background kept its decode running in front of the
// next cover (#772). Marking it aborted rather than dropping it keeps one owner for the request: the
// worker releases it on its own terms, whether it is still queued or already inside the read.
void cacheAbortOtherBackgrounds(image_cache_t *cache, const char *value)
{
    int i;

    DIntr();
    for (i = 0; i < cache->count_; i++) {
        cache_entry_t *entry = &cache->content_[i];
        if (entry->qr != NULL && entry->key[0] != '\0' && strcmp(entry->key, value) != 0)
            ((load_image_request_t *)entry->qr)->abortRequested = 1;
    }
    EIntr();
}

void cacheUpdateSelectedFocus(item_list_t *list, const char *name, int isPriority)
{
    if (isPriority && isPriority != ART_REQUEST_LOOKAHEAD)
        gArtW.updateFocus(list, name);
}

unsigned int cacheArtFocusEpoch(void)
{
    return gArtW.focusEpoch;
}

void cacheParkAbsent(int *cacheId, int *uid)
{
    *cacheId = -2;
    *uid = (int)gArtW.failEpoch;
}

bool ImageCache::isKnownAbsent(int cacheId, int uid) const
{
    if (cacheId == -2)
        return cacheAbsenceIsCurrent(uid);
    if (cacheId == CACHE_ID_PS1_BOTH_ABSENT)
        return cacheAbsenceEpochIsCurrent(uid);
    if (cacheId < 0 || cacheId >= count_)
        return false;
    const cache_entry_t *entry = &content_[cacheId];
    return entry->UID == uid && entry->qr == NULL && entry->lastUsed == 0 &&
           entry->failEpoch == gArtW.failEpoch && !entry->tarDeferred;
}

static bool cacheCanRetryDeferredArt(const cache_entry_t *entry, bool lookahead)
{
    if (!entry->tarDeferred)
        return false;
    // A visible request gets the normal foreground TAR lookup. A speculative request retries only
    // after its own source can safely use the completed generic index (or TAR has been disabled).
    return !lookahead || !gEnableArtTar || tarCanUseForLookahead(TAR_KIND_ART, entry->tarSourcePrefix);
}

GSTEXTURE *cacheGetTextureEx(image_cache_t *cache, item_list_t *list, int *cacheId, int *UID, char *value, int isPriority, bool updateFocus, bool keepMissKey)
{
    int i, rtime;
    if (cache == NULL || list == NULL || cacheId == NULL || UID == NULL || value == NULL || value[0] == '\0')
        return NULL;

    // A priority request is the highlighted cover. Move the global focus before ANY cache fast-path
    // return so even a cover that is already resident immediately invalidates queued lookahead from
    // the selection we just left.
    const bool lookahead = isPriority == ART_REQUEST_LOOKAHEAD;
    if (lookahead)
        isPriority = 0;
    if (isPriority && updateFocus)
        gArtW.updateFocus(list, value);

    // NO memo lookup here. This function runs for EVERY art element on screen EVERY frame --
    // including covers that are already loaded and rendering -- and the memo check costs a
    // snprintf + hash + strcmp. Placed here it taxed every cached frame (dozens of format-string
    // calls per frame on a 294 MHz CPU); the fast path below must stay a couple of integer
    // compares, exactly what the hardware-validated builds did. The memo is consulted at the
    // ENQUEUE decision instead -- the only place it saves anything real (an IO attempt).

    // A PS1 serial can change after disc verification. Keep its misses associated with a
    // real keyed slot instead of a row-wide -2 sentinel, and reject slots for the old key.
    if (keepMissKey && (*cacheId < -1 || cache->slotKeyedOther(*cacheId, value)))
        *cacheId = -1;

    if (*cacheId == -2) {
        // Parked as absent. Honour it only while it belongs to the CURRENT fail generation, so
        // cacheInvalidateFailMemo() can genuinely re-open the question (the epoch rides in *UID,
        // which is meaningless in the -2 state).
        if ((unsigned int)*UID == gArtW.failEpoch)
            return NULL;
        *cacheId = -1;
    } else if (*cacheId != -1) {
        // Bounds check, which this path never had: a row keeps its cache_id across a theme switch,
        // and the new theme's cache can be SMALLER. content[*cacheId] was then an out-of-bounds read
        // whose UID happened not to match often enough to be noticed.
        if (*cacheId >= 0 && *cacheId < cache->count_) {
            cache_entry_t *entry = &cache->content_[*cacheId];
            if (entry->sourceMode == list->mode && entry->UID == *UID) {
                if (entry->qr) {
                    // Still loading -- but mark it as still WANTED. This stamp is the only evidence
                    // the worker has that anyone is still looking at this row (see cacheLoadImage).
                    entry->lastUsed = guiFrameId;
                    load_image_request_t *req = (load_image_request_t *)entry->qr;
                    if (req != NULL) {
                        // Any pending cover touched by THIS frame is still useful to the new
                        // selection neighborhood. Adopt it into the current generation even when
                        // it is merely a neighbour; only the highlighted cover gets queue promotion.
                        // Without this, overlapping lookahead (+2 becomes +1 after one step) kept
                        // the OLD generation and the worker discarded work the new frame still wanted.
                        req->focusEpoch = gArtW.focusEpoch;
                        if (isPriority) {
                            if (!(req->sio2 && gArtQ.navActive()))
                                gArtQ.promote(req);
                        } else if (!lookahead && req->tier == ART_TIER_LOOKAHEAD) {
                            gArtQ.promoteVisible(req);
                        }
                    }
                    return NULL;
                } else if (entry->lastUsed == 0) {
                    // A request started before cacheInvalidateFailMemo() can finish after it, parking
                    // an absent answer from the OLD generation. Honour only this generation's
                    // (original #1037); a stale one falls through and is asked again.
                    if (entry->failEpoch == gArtW.failEpoch) {
                        if (cacheCanRetryDeferredArt(entry, lookahead)) {
                            entry->tarDeferred = 0;
                            entry->failEpoch = 0;
                        } else {
                            // Keep the real slot id for a deferred TAR miss. A later visible row
                            // must be able to distinguish it from a confirmed absence.
                            if (!keepMissKey && !entry->tarDeferred) {
                                *cacheId = -2;
                                *UID = (int)gArtW.failEpoch;
                            }
                            return NULL;
                        }
                    }
                } else {
                    entry->lastUsed = guiFrameId;
                    return &entry->texture;
                }
            }
        }

        *cacheId = -1;
    }

    // REUNION BY VALUE. The ids above are handed out per REQUEST, so anything that renumbers rows --
    // every list rebuild, every device rescan that lands while the user browses, an L3 ISO/VCD
    // toggle -- makes every row forget art this cache is still holding, decoded, one slot away. The
    // row then re-requests it and pays the device again.
    //
    // Cheap enough to run on every miss: it is a strcmp against at most `count` slots (typically 6
    // to 32) and ONLY on the path that was already about to claim a slot and malloc a request. The
    // fast path -- a row whose ids still match -- returns above without touching this.
    //
    // The in-flight case matters as much as the ready one: without it, a rebuild that lands while a
    // cover is loading orphans that request and immediately queues a SECOND read of the same file.
    {
        size_t keyLen = strlen(value);
        if (keyLen > 0 && keyLen < sizeof(cache->content_[0].key)) {
            for (i = 0; i < cache->count_; i++) {
                cache_entry_t *entry = &cache->content_[i];

                if (entry->sourceMode != list->mode || entry->key[0] == '\0' || strcmp(entry->key, value) != 0)
                    continue;

                if (entry->qr) { // already being loaded FOR US -- adopt it, do not queue a duplicate
                    *cacheId = i;
                    *UID = entry->UID;
                    entry->lastUsed = guiFrameId;
                    load_image_request_t *req = (load_image_request_t *)entry->qr;
                    if (req != NULL) {
                        // Any pending cover touched by THIS frame is still useful to the new
                        // selection neighborhood. Adopt it into the current generation even when
                        // it is merely a neighbour; only the highlighted cover gets queue promotion.
                        // Without this, overlapping lookahead (+2 becomes +1 after one step) kept
                        // the OLD generation and the worker discarded work the new frame still wanted.
                        req->focusEpoch = gArtW.focusEpoch;
                        if (isPriority) {
                            if (!(req->sio2 && gArtQ.navActive()))
                                gArtQ.promote(req);
                        } else if (!lookahead && req->tier == ART_TIER_LOOKAHEAD) {
                            gArtQ.promoteVisible(req);
                        }
                    }
                    return NULL;
                }

                if (entry->lastUsed == 0) { // known absent, from this generation
                    if (entry->failEpoch == gArtW.failEpoch) {
                        if (cacheCanRetryDeferredArt(entry, lookahead)) {
                            entry->tarDeferred = 0;
                            entry->failEpoch = 0;
                            break; // visible, or now-safe lookahead: re-probe through the normal queue
                        }
                        *cacheId = (keepMissKey || entry->tarDeferred) ? i : -2;
                        *UID = (keepMissKey || entry->tarDeferred) ? entry->UID : (int)gArtW.failEpoch;
                        return NULL;
                    }
                    break; // stale memo: fall through and re-probe
                }

                if (entry->texture.Mem != NULL) {
                    *cacheId = i;
                    *UID = entry->UID;
                    entry->lastUsed = guiFrameId;
                    return &entry->texture;
                }

                break;
            }
        }
    }

    if (gArtW.mustPause(cache, list->mode, value))
        return NULL;

    // Which bus this cover lives on decides whether it may be asked for mid-scroll. Resolved HERE,
    // on the GUI thread -- see cacheRequestIsSIO2 for why it cannot be done on the worker.
    int isSio2 = cacheRequestIsSIO2(list, value);

    // THE IDLE GATE IS FOR SIO2 ONLY (MMCE and MX4SIO). master gates exactly the same way, on
    // MMCE_MODE alone; the rebuild applied it to every device, and that is most of the "pop-in"
    // feel -- on USB, HDD and the network transports nothing was even ASKED FOR until the user had
    // been still for several frames, so art could not start arriving until after they stopped.
    //
    // The floor's original justification is gone, and it went with rebuild-152. It read: "the IO
    // worker is priority 30 and the GUI/pad thread is 31, so the worker PREEMPTS rendering and
    // input; the PNG decode is tens of ms of pure CPU and during it the menu stops sampling the
    // pad." True while art rode the IO worker. Art now has its own thread at priority 64 -- BELOW
    // the GUI -- so a decode cannot preempt rendering or input by construction. The lurch that
    // motivated the floor is not reachable from this path any more.
    //
    // What remains true is bus contention, which priority does not fix: an MX4SIO cover and the pad
    // share SIO2, and an MMCE cover shares the card bus. Those keep the gate, and artPop keeps
    // refusing to START one while a direction is held.
    if (isSio2) {
        int artDelay = list->delay;
        if (artDelay < ART_MIN_SETTLE_FRAMES)
            artDelay = ART_MIN_SETTLE_FRAMES;
        if (guiInactiveFrames < artDelay)
            return NULL;
    } else if (list->delay > 0 && guiInactiveFrames < list->delay) {
        return NULL;
    }

    // LATEST SELECTION WINS on the background cache. A background queued or loading for a selection
    // the user has already left holds its slot until it finishes, so the cover for where they ARE
    // waits behind somebody else's scenery -- seconds, on the evidence above. The stale-stamp
    // cancellation in cacheLoadImage cannot help, because the row it belongs to may still be on
    // screen and still stamping.
    if (!lookahead && cache->suffix_ != NULL && strcmp(cache->suffix_, "BG") == 0)
        cacheAbortOtherBackgrounds(cache, value);

    cache_entry_t *currEntry, *oldestEntry = NULL;
    rtime = guiFrameId;

    // WHILE A DIRECTION IS HELD, CLAIM ONLY SLOTS THAT COST NOTHING TO TAKE -- free ones and ones
    // parked as absent. Never evict a decoded texture mid-scroll on SIO2/MMCE where bus contention
    // with pad polling exists. USB, HDD, and SMB stream-evict smoothly without holding.
    int navHoldsCache = isSio2 && gArtQ.navActive();
    // Speculative lookahead may fill the cache up to two free slots, as the warming from October to
    // 9 December could (issue 835). A fixed cap of six in flight, counted with the visible covers still
    // loading, left about one cover of lead per side in a fast scroll. Lookahead sits in Lane 4, so the
    // queue still serves selected, visible and background art first, and the art thread runs below
    // every other thread (ART_THREAD_PRIORITY), so a deep queue only uses CPU nothing else wants.
    int inFlight = 0;
    int pinnedThisFrame = 0;

    for (i = 0; i < cache->count_; i++) {
        currEntry = &cache->content_[i];
        if (currEntry->qr) {
            inFlight++;
            continue;
        }
        // Count every slot the foreground cannot claim, including older decoded textures
        // protected while SIO2 navigation is held. The lookahead reserve must be real capacity.
        if (currEntry->lastUsed == guiFrameId || (navHoldsCache && currEntry->lastUsed > 0))
            pinnedThisFrame++;
        if (navHoldsCache && currEntry->lastUsed > 0)
            continue; // holds a decoded image; leave it alone until the scroll stops
        if (currEntry->lastUsed < rtime) {
            oldestEntry = currEntry;
            rtime = currEntry->lastUsed;
            *cacheId = i;
        }
    }

    // Keep two genuinely claimable slots beyond requests and textures stamped this frame.
    int lookaheadLimit = cache->count_ - pinnedThisFrame - 2;
    if (lookaheadLimit < 0)
        lookaheadLimit = 0;
    if (lookahead && inFlight >= lookaheadLimit) {
        *cacheId = -1;
        return NULL;
    }

    // A focus change keeps old Lane-4 requests briefly so this frame can adopt overlapping covers.
    // If a foreground miss still has no claimable slot, reclaim only stale lookahead and retry.
    // Current-focus lookahead, queued visible art, and textures stamped this frame remain protected.
    if (!lookahead && oldestEntry == NULL && gArtQ.queued() > 0) {
        cachePruneStaleLookaheadArt();
        inFlight = 0;
        oldestEntry = NULL;
        rtime = guiFrameId;
        *cacheId = -1;
        for (i = 0; i < cache->count_; i++) {
            currEntry = &cache->content_[i];
            if (currEntry->qr) {
                inFlight++;
                continue;
            }
            if (navHoldsCache && currEntry->lastUsed > 0)
                continue;
            if (currEntry->lastUsed < rtime) {
                oldestEntry = currEntry;
                rtime = currEntry->lastUsed;
                *cacheId = i;
            }
        }
    }

    // BACKPRESSURE, lock-free (see gArtQ.queued() above). Art is the one request type that is
    // free to drop: the slot is never claimed, and the next frame simply asks again. The bounded
    // lookahead gate leaves two slots outside speculative work; if a focus change still leaves
    // stale Lane-4 requests blocking a foreground miss, the retry above reclaims only those stale
    // requests. Refusing a request resets the row's cacheId and retries the claim next frame.
    // gArtW.running is part of the gate: if the worker never started, nothing would ever clear qr and
    // the slot would be dead for the session. Better to draw no art than to poison the cache.
    if (oldestEntry && gArtW.running) {
        // Resolve the archive HERE, while support-private state is stable -- see cacheResolveArtArchive.
        char archivePath[256];
        char sourcePrefix[ART_TAR_SOURCE_PREFIX_MAX];
        int archiveMode = ART_ARCHIVE_GENERIC;
        size_t archiveLen = 0;
        size_t sourcePrefixLen = 0;
        size_t valueLen = strlen(value);

        if (gEnableArtTar) {
            archiveMode = cacheResolveArtArchive(list, value, archivePath, sizeof(archivePath));
            if (archiveMode == ART_ARCHIVE_EXACT) {
                archiveLen = strlen(archivePath);
                // "Use this archive" with nothing to use means the home is unreachable, not that the
                // generic sweep is appropriate -- that fallback would serve another device's art.
                if (archiveLen == 0)
                    archiveMode = ART_ARCHIVE_DISABLED;
            }
            // Preserve local-file lookahead when TAR is unresolved or belongs to another device.
            // The worker rechecks the completed generic index immediately before any TAR lookup.
            if (lookahead && archiveMode == ART_ARCHIVE_GENERIC &&
                list->mode >= BDM_MODE && list->mode <= BDM_MODE_LAST) {
                archiveMode = ART_ARCHIVE_LOOKAHEAD;
                sourcePrefixLen = cacheResolveArtSourcePrefix(list, sourcePrefix, sizeof(sourcePrefix));
            }
        }

        load_image_request_t *req = static_cast<load_image_request_t *>(malloc(sizeof(load_image_request_t) + valueLen + 1 +
                                                                                 (archiveLen ? archiveLen + 1 : 0) +
                                                                                 (sourcePrefixLen ? sourcePrefixLen + 1 : 0)));
        if (!req) {
            *cacheId = -1; // nothing cleared yet at this point, so the slot is untouched
            return NULL;
        }
        req->cache = cache;
        req->entry = oldestEntry;
        req->list = list;
        req->value = (char *)req + sizeof(load_image_request_t);
        strcpy(req->value, value);
        req->artArchive = (signed char)archiveMode;
        if (archiveLen) {
            req->artArchivePath = req->value + valueLen + 1;
            strcpy(req->artArchivePath, archivePath);
        } else {
            req->artArchivePath = NULL;
        }
        if (sourcePrefixLen) {
            req->artSourcePrefix = req->value + valueLen + 1 + (archiveLen ? archiveLen + 1 : 0);
            strcpy(req->artSourcePrefix, sourcePrefix);
        } else {
            req->artSourcePrefix = NULL;
        }
        req->cacheUID = cache->nextUID_;
        req->epoch = gArtW.epoch;           // the view this cover belongs to; see cacheDropQueuedArt()
        req->failEpoch = gArtW.failEpoch;   // the generation an "absent" answer would belong to
        req->focusEpoch = gArtW.focusEpoch; // selected-game neighborhood this speculative read serves
        req->abortRequested = 0;
        req->next = NULL;
        req->prev = NULL;
        req->queueEpoch = 0;
        req->sio2 = (unsigned char)isSio2; // resolved above, on the GUI thread
        req->psbbn = 0;
        if (isPriority)
            req->tier = ART_TIER_PRIORITY;
        else if (lookahead)
            req->tier = ART_TIER_LOOKAHEAD;
        else if (cache->suffix_ != NULL && strcmp(cache->suffix_, "COV") == 0)
            req->tier = ART_TIER_VISIBLE;
        else if (cache->suffix_ != NULL && strcmp(cache->suffix_, "BG") == 0)
            req->tier = ART_TIER_BACKGROUND;
        else
            req->tier = ART_TIER_SECONDARY;

        cacheClearItem(oldestEntry, 1);
        oldestEntry->sourceMode = list->mode;
        if (sourcePrefixLen)
            memcpy(oldestEntry->tarSourcePrefix, sourcePrefix, sourcePrefixLen + 1);
        oldestEntry->qr = req;
        oldestEntry->UID = cache->nextUID_;

        // The slot's identity, and the only thing that lets a renumbered row find this art again.
        // Written only when the value FITS, so a hit is always a whole-string match; an over-long
        // value simply gets no key and behaves exactly as it did before rebuild-153.
        {
            size_t keyLen = strlen(value);
            if (keyLen < sizeof(oldestEntry->key))
                memcpy(oldestEntry->key, value, keyLen + 1);
            else
                gArtW.keyTooLong++; // HUD: rows getting none of the reunion. See cache_entry_t.key.
        }

        // BORN WANTED. cacheClearItem one line above just wrote the module's "this slot is free"
        // sentinel -- lastUsed = -1 -- and the cancellation in cacheLoadImage reads that SAME field
        // as an AGE: (u32)(guiFrameId - lastUsed). For -1 that evaluates to guiFrameId + 1, so from
        // frame 20 of every session onward a request reached the worker already counting as "20+
        // frames since anyone looked at this row" and was thrown away BEFORE it touched the device.
        // One field carrying two meanings; the cancellation added the reader and there had never
        // been a writer here to match it.
        //
        // It only bites when the queue is EMPTY, which is why it read as an idle-only fault. The IO
        // worker is priority 32 and the GUI 31, so it cannot preempt -- it runs in the vsync gap
        // inside the frame that queued the request, before the requester gets another draw pass to
        // refresh the stamp at the entry->qr branch in cacheGetTexture. Anything the worker was
        // already busy with pushes the request past that frame boundary, the requester re-stamps it,
        // and it survives. That is the whole reason art appeared during boot and device rescans and
        // then stopped the moment the menu settled.
        //
        // HARDWARE, debug HUD, sitting IDLE on a coverflow list with covers visibly on screen: 25
        // video frames apart the art total went 22269 -> 22293 -- one request per frame, forever --
        // while D stayed 59 and A stayed 0. The drop sits above both the active count and
        // gArtW.done++, so nothing counted and no device read was ever issued: 22269 requests, zero
        // loads. Coverflow's covers survived only because the draw path touches each key more than
        // once per frame; the perpetual loser was the per-game Background, which asks ONLY when
        // !cacheHasPendingArt() and therefore asks only in the exact state that guarantees a
        // same-frame drain -- and could not even park itself as "absent", because parking requires a
        // load that actually ran.
        //
        // Stamping here makes the test measure what its own comment says it measures: frames since
        // the row was last DRAWN. A row that scrolls away still stops stamping and its request still
        // dies at 20 frames, so the cancellation keeps doing its job -- it just stops shooting every
        // request the instant it is made. guiFrameId is >= 1 inside any drawn frame (guiStartFrame
        // increments before anything draws), so this can never write the 0 that means "load failed".
        oldestEntry->lastUsed = guiFrameId;

        *UID = cache->nextUID_++;

        // The cache now owns an in-flight reference. cacheDestroyCache waits on this rather than
        // freeing content[] out from under a request that still points into it -- which a theme
        // switch would otherwise do.
        cache->activeRequests_++;

        // artPush takes its own DIntr bracket and does the the queued count inside it. It cannot
        // fail: no allocation, no queue cap. Priority requests push to the head of the FIFO unless
        // an SIO2 request is being made while a direction is held (which falls back to tail to protect #340).
        if (isPriority && !(req->sio2 && gArtQ.navActive()))
            gArtQ.pushFront(req);
        else
            gArtQ.push(req);
        cacheWakeArtWorker();
    }

    return NULL;
}

// The id-keyed probe with the name-keyed fallback (PS1 rows: RetroGEM disc id first, row name second).
// The row has one (cacheId, UID) pair for both values.
GSTEXTURE *cacheGetTextureIdOrName(image_cache_t *cache, item_list_t *list, int *cacheId, int *cacheUid, char *id, char *name, int isPriority)
{
    // The serial and filename are alternative artwork keys for ONE selected game.
    // Changing focus between them cancels useful requests without any cursor movement.
    if (isPriority && isPriority != ART_REQUEST_LOOKAHEAD)
        gArtW.updateFocus(list, name);

    // Both values asked and parked absent in this fail generation: nothing to ask, no slot held.
    // The memo also names the id that was asked. When disc verification replaces that id, ask
    // for the new one; the name's absence alone must not answer for it.
    bool idChanged = false;
    if (*cacheId == CACHE_ID_PS1_BOTH_ABSENT) {
        if (cacheBothAbsentIsCurrent(*cacheUid, id))
            return NULL;
        idChanged = cacheAbsenceEpochIsCurrent(*cacheUid);
        *cacheId = -1;
    }

    // Already settled on the name fallback: stay on it while it is resident, exactly as a resident
    // PS2 cover is never re-asked for. Re-asking for the id every frame needed the id's absence memo
    // to stay resident in a SECOND slot, and a parked memo (lastUsed 0) is the first thing any claim
    // evicts -- so on a full cache (coverflow warming fills it, one slot per row) every PS1 row with
    // name art re-queued its id read, drew the placeholder while it ran, and flickered back to its
    // cover when it failed, over and over. Once the slot is evicted the row asks for the id again,
    // which is when id art added since shows up.
    if (cache->holdsFallback(*cacheId, *cacheUid, name)) {
        GSTEXTURE *nameTex = cacheGetTextureEx(cache, list, cacheId, cacheUid, name, isPriority, false);
        if (*cacheId == -2) {
            *cacheId = CACHE_ID_PS1_BOTH_ABSENT;
            *cacheUid = cacheBothAbsentUid(id);
        }
        return nameTex;
    }

    // A row reborn without its slot (every list rebuild, a device rescan, an L3 ISO/VCD toggle) takes
    // over the name fallback a row already settled on. Reunion by value alone would look for the id
    // first, and the id's absence memo is gone by then (the name claim usually evicts it: lastUsed 0
    // goes first) -- so every visible PS1 cover re-read its id off the device, and on a full cache
    // that claim evicted a visible cover, after every rebuild.
    {
        GSTEXTURE *adopted;
        if (cache->adoptFallback(list->mode, name, cacheId, cacheUid, &adopted)) {
            if (*cacheId == CACHE_ID_PS1_BOTH_ABSENT) {
                // A parked name absence speaks for the id asked with it, not for a new id.
                if (idChanged)
                    *cacheId = -1;
                else
                    *cacheUid = cacheBothAbsentUid(id);
            }
            // Adopted pending work needs the same current focus generation and promotion
            // as a normal cache hit. Otherwise the worker may cancel it before reading.
            if (*cacheId != -1) {
                if (adopted == NULL && *cacheId >= 0)
                    return cacheGetTextureEx(cache, list, cacheId, cacheUid, name, isPriority, false);
                return adopted;
            }
        }
    }

    // UID alone cannot tell which value owns the slot: when another value does (or an absence is
    // parked with no value attached), let reunion-by-value find the id's own slot.
    if (*cacheId == -2 || cache->slotKeyedOther(*cacheId, id))
        *cacheId = -1;
    GSTEXTURE *idTex = cacheGetTextureEx(cache, list, cacheId, cacheUid, id, isPriority, false);
    if (idTex != NULL)
        return idTex;
    if (*cacheId != -2) {
        // The id art is still loading (a re-probe after the name slot was evicted, say). Keep drawing the name
        // art the cache still holds instead of flashing the placeholder; NULL when there is none.
        return cache->residentByValue(list->mode, name);
    }

    // The id art is parked absent for this fail generation. That memo belongs to the id value: set
    // it aside so it cannot shadow the name fallback, and restore it only when the name probe left
    // the slot untouched (a loading or resident name entry owns the slot).
    int parkId = *cacheId, parkUid = *cacheUid;
    *cacheId = -1;
    GSTEXTURE *nameTex = cacheGetTextureEx(cache, list, cacheId, cacheUid, name, isPriority, false);
    if (*cacheId == -1) {
        *cacheId = parkId;
        *cacheUid = parkUid;
    } else if (*cacheId == -2) {
        *cacheId = CACHE_ID_PS1_BOTH_ABSENT;
        *cacheUid = cacheBothAbsentUid(id); // the fail generation and the id that was asked
    } else {
        cache->markFallback(*cacheId, *cacheUid);
    }
    return nameTex;
}

int cacheRowPairsReady(int **ids, int **uids, int *capacity, unsigned int *rowGeneration, int count, unsigned int generation)
{
    if (*rowGeneration == generation && *ids != NULL && *uids != NULL && *capacity >= count)
        return 1;
    if (count <= 0 || (size_t)count > (size_t)-1 / sizeof(int))
        return 0;
    if (*ids == NULL || *uids == NULL || *capacity < count) {
        // Allocate before freeing: on failure the row keeps its old pairs, still stamped as stale, and is
        // never indexed past them.
        size_t bytes = (size_t)count * sizeof(int);
        int *newId = static_cast<int *>(malloc(bytes));
        int *newUid = newId != NULL ? static_cast<int *>(malloc(bytes)) : NULL;
        if (newId == NULL || newUid == NULL) {
            free(newId);
            return 0;
        }
        free(*ids);
        free(*uids);
        *ids = newId;
        *uids = newUid;
        *capacity = count;
    }
    // A pair from another load names a slot and UID of a cache that is gone; the new cache with the same
    // user id hands out the same small UIDs again, so keeping it could show another game's cover.
    memset(*ids, -1, (size_t)*capacity * sizeof(int));
    memset(*uids, -1, (size_t)*capacity * sizeof(int));
    *rowGeneration = generation;
    return 1;
}

GSTEXTURE *cacheGetTexture(image_cache_t *cache, item_list_t *list, int *cacheId, int *UID, char *value)
{
    return cacheGetTextureEx(cache, list, cacheId, UID, value, 0);
}
