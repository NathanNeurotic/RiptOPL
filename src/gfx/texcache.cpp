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
#include "include/bdmsupport.h" // bdmModeIsSIO2 -- is this cover on the pad's bus?
#include "include/appsupport.h" // appGetArtMode -- APP rows are proxies for another device
#include "include/favsupport.h" // favGetArtMode -- so are FAV rows
#include "include/hddsupport.h" // hddGetArtArchivePath -- exact HDD tar home
#include <stdint.h> // uintptr_t
#include <delaythread.h>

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

// Does this cover ride SIO2 -- the CONTROLLER'S OWN BUS?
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

    return isMmceMode(mode) ? ART_BUS_MMCE : bdmModeIsSIO2(mode) ? ART_BUS_MX4SIO : ART_BUS_OTHER;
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

void cacheUpdateSelectedFocus(item_list_t *list, const char *name)
{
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
    return entry->UID == uid && entry->qr == NULL && entry->lastUsed == 0 && entry->failEpoch == gArtW.failEpoch;
}

// This frame wants the slot's picture, loaded or still loading. Its first word on how soon counts; drawing the same
// picture again can only make it sooner.
static void cacheWanted(cache_entry_t *entry, int rank)
{
    if (entry->lastUsed != guiFrameId || rank < entry->rank)
        entry->rank = rank;
    entry->lastUsed = guiFrameId;
}

GSTEXTURE *cacheGetTextureEx(image_cache_t *cache, item_list_t *list, int *cacheId, int *UID, char *value, int rank, bool keepMissKey, char *altValue, bool primaryIsName)
{
    int i;
    if (cache == NULL || list == NULL || cacheId == NULL || UID == NULL || value == NULL || value[0] == '\0')
        return NULL;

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
                    cacheWanted(entry, rank);
                    return NULL;
                } else if (entry->lastUsed == 0) {
                    // A request started before cacheInvalidateFailMemo() can finish after it, parking
                    // an absent answer from the OLD generation. Honour only this generation's
                    // (original #1037); a stale one falls through and is asked again.
                    if (entry->failEpoch == gArtW.failEpoch) {
                        if (!keepMissKey) {
                            *cacheId = -2;
                            *UID = (int)gArtW.failEpoch;
                        }
                        return NULL;
                    }
                } else {
                    cacheWanted(entry, rank);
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
                    // An unkeyed filename fallback belongs exclusively to the
                    // requesting row. Never share its UID via a matching ID.
                    if (altValue && strlen(altValue) >= sizeof(entry->key))
                        continue;
                    *cacheId = i;
                    *UID = entry->UID;
                    cacheWanted(entry, rank);
                    return NULL;
                }

                if (entry->lastUsed == 0) { // known absent, from this generation
                    if (entry->failEpoch == gArtW.failEpoch) {
                        *cacheId = keepMissKey ? i : -2;
                        *UID = keepMissKey ? entry->UID : (int)gArtW.failEpoch;
                        return NULL;
                    }
                    break; // stale memo: fall through and re-probe
                }

                if (entry->texture.Mem != NULL) {
                    *cacheId = i;
                    *UID = entry->UID;
                    cacheWanted(entry, rank);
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

    // A cover is asked for at once, scrolling or not, unless the user set a delay. Only MMCE always waits for a quiet pad.
    int artDelay = list->delay;
    if (isSio2 == ART_BUS_MMCE && artDelay < ART_MIN_SETTLE_FRAMES)
        artDelay = ART_MIN_SETTLE_FRAMES;
    if (guiInactiveFrames < artDelay)
        return NULL;

    // The picture nobody needed for the longest time makes room; of those the last frame used, the one it needed least.
    cache_entry_t *oldestEntry = NULL;
    int taken = 0; // slots that cannot: still loading, or wanted by this frame already
    for (i = 0; i < cache->count_; i++) {
        cache_entry_t *entry = &cache->content_[i];
        if (entry->qr != NULL || entry->lastUsed == guiFrameId) {
            taken++;
        } else if (oldestEntry == NULL || entry->lastUsed < oldestEntry->lastUsed ||
                   (entry->lastUsed == oldestEntry->lastUsed && entry->rank > oldestEntry->rank)) {
            oldestEntry = entry;
            *cacheId = i;
        }
    }

    // Covers ahead of the screen leave two slots free, for what comes on screen next.
    if (rank >= ART_RANK_AHEAD && rank < ART_RANK_LAST && taken >= cache->count_ - 2) {
        *cacheId = -1;
        return NULL;
    }

    // Every slot in use: nothing is claimed, and the next frame simply asks again.
    // gArtW.running is part of the gate: if the worker never started, nothing would ever clear qr and
    // the slot would be dead for the session. Better to draw no art than to poison the cache.
    if (oldestEntry && gArtW.running) {
        // Resolve the archive HERE, while support-private state is stable -- see cacheResolveArtArchive.
        char archivePath[256];
        int archiveMode = 0;
        size_t archiveLen = 0;
        size_t valueLen = strlen(value);
        size_t altLen = (altValue != NULL && altValue[0] != '\0') ? strlen(altValue) : 0;

        if (gEnableArtTar) {
            archiveMode = cacheResolveArtArchive(list, value, archivePath, sizeof(archivePath));
            if (archiveMode == 1) {
                archiveLen = strlen(archivePath);
                // "Use this archive" with nothing to use means the home is unreachable, not that the
                // generic sweep is appropriate -- that fallback would serve another device's art.
                if (archiveLen == 0)
                    archiveMode = -1;
            }
        }

        const size_t totalBytes = sizeof(load_image_request_t) + valueLen + 1 +
                                  (archiveLen ? archiveLen + 1 : 0) + (altLen ? altLen + 1 : 0);
        load_image_request_t *req = static_cast<load_image_request_t *>(malloc(totalBytes));
        if (!req) {
            *cacheId = -1; // nothing cleared yet at this point, so the slot is untouched
            return NULL;
        }
        req->cache = cache;
        req->entry = oldestEntry;
        req->list = list;
        char *tail = (char *)req + sizeof(load_image_request_t);
        req->value = tail;
        memcpy(tail, value, valueLen + 1);
        tail += valueLen + 1;
        req->artArchive = (signed char)archiveMode;
        if (archiveLen) {
            req->artArchivePath = tail;
            memcpy(tail, archivePath, archiveLen + 1);
            tail += archiveLen + 1;
        } else {
            req->artArchivePath = NULL;
        }
        if (altLen) {
            req->altValue = tail;
            memcpy(tail, altValue, altLen + 1);
        } else {
            req->altValue = NULL;
        }
        req->primaryIsName = (altLen && primaryIsName) ? 1 : 0;
        req->failEpoch = gArtW.failEpoch; // the generation an "absent" answer would belong to
        req->abortRequested = 0;
        req->sio2 = (unsigned char)isSio2; // resolved above, on the GUI thread
        req->psbbn = 0;

        cacheClearItem(oldestEntry, 1);
        oldestEntry->sourceMode = list->mode;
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

        cacheWanted(oldestEntry, rank);

        *UID = cache->nextUID_++;

        // The cache now owns an in-flight reference. cacheDestroyCache waits on this rather than
        // freeing content[] out from under a request that still points into it -- which a theme
        // switch would otherwise do.
        cache->activeRequests_++;

        gArtQ.push(req);
        cacheWakeArtWorker();
    }

    return NULL;
}

// The id-keyed probe with the name-keyed fallback (PS1 rows: RetroGEM disc id first, row name second).
// The row has one (cacheId, UID) pair for both values. A single worker request tries both keys back-to-back
// so a miss on one key does not pay a second queue round-trip or evict another cover.
GSTEXTURE *cacheGetTextureIdOrName(image_cache_t *cache, item_list_t *list, int *cacheId, int *cacheUid, char *id, char *name, int rank)
{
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

    // Single-pass load confirmed both keys absent for this exact (id, name) pair: promote to row-wide park immediately.
    if (cache->isBothAbsent(*cacheId, *cacheUid, id, name) ||
        (*cacheId < 0 && cache->hasBothAbsent(list->mode, id, name))) {
        *cacheId = CACHE_ID_PS1_BOTH_ABSENT;
        *cacheUid = cacheBothAbsentUid(id);
        return NULL;
    }

    // Already settled on the name fallback: stay on it while it is resident, exactly as a resident
    // PS2 cover is never re-asked for.
    if (cache->holdsFallback(*cacheId, *cacheUid, name)) {
        GSTEXTURE *nameTex = cacheGetTextureEx(cache, list, cacheId, cacheUid, name, rank);
        if (*cacheId == -2) {
            *cacheId = CACHE_ID_PS1_BOTH_ABSENT;
            *cacheUid = cacheBothAbsentUid(id);
        }
        return nameTex;
    }

    // A row reborn without its slot (every list rebuild, a device rescan, an L3 ISO/VCD toggle) takes
    // over the name fallback a row already settled on.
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
            // Adopted pending work is asked for again like any other, or it would be dropped.
            if (*cacheId != -1) {
                if (adopted == NULL && *cacheId >= 0)
                    return cacheGetTextureEx(cache, list, cacheId, cacheUid, name, rank);
                return adopted;
            }
        }
    }

    // On unindexed devices (MMCE/ETH/UDPFS), if earlier PS1 covers already proved filename-keyed art,
    // probe `name` first and `id` second in the same worker job so misses do not pay 1.5 s per cover.
    const bool unindexed = list->mode == MMCE_MODE || list->mode == MMCE_MODE1 ||
                           list->mode == ETH_MODE || list->mode == UDPFS_MODE;
    const bool preferName = unindexed && cachePs1ArtStyle(list->mode) == 2 && strcmp(id, name) != 0;
    char *primary = preferName ? name : id;
    char *alt = (strcmp(id, name) != 0) ? (preferName ? id : name) : NULL;

    // If this row's slot already holds the id cover (e.g. a single id-named cover on a name-preferred
    // device), stay on it directly instead of re-probing.
    if (preferName && *cacheId >= 0 && !cache->slotKeyedOther(*cacheId, id)) {
        GSTEXTURE *idTex = cacheGetTextureEx(cache, list, cacheId, cacheUid, id, rank);
        if (idTex != NULL)
            return idTex;
    }

    if (*cacheId == -2 || cache->slotKeyedOther(*cacheId, primary))
        *cacheId = -1;
    GSTEXTURE *tex = cacheGetTextureEx(cache, list, cacheId, cacheUid, primary, rank, false, alt, preferName);
    if (tex != NULL)
        return tex;
    if (*cacheId != -2) {
        // Still loading (a re-probe after the name slot was evicted, say). Keep drawing the name
        // art the cache still holds instead of flashing the placeholder; NULL when there is none.
        return cache->residentByValue(list->mode, name);
    }

    // Primary key parked absent alone (e.g. an older single-key memo slot): fall back to `alt`.
    if (alt == NULL) {
        *cacheId = CACHE_ID_PS1_BOTH_ABSENT;
        *cacheUid = cacheBothAbsentUid(id);
        return NULL;
    }
    int parkId = *cacheId, parkUid = *cacheUid;
    *cacheId = -1;
    GSTEXTURE *altTex = cacheGetTextureEx(cache, list, cacheId, cacheUid, alt, rank);
    if (*cacheId == -1) {
        *cacheId = parkId;
        *cacheUid = parkUid;
    } else if (*cacheId == -2) {
        *cacheId = CACHE_ID_PS1_BOTH_ABSENT;
        *cacheUid = cacheBothAbsentUid(id); // the fail generation and the id that was asked
    } else if (!preferName) {
        cache->markFallback(*cacheId, *cacheUid);
    }
    return altTex;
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
    return cacheGetTextureEx(cache, list, cacheId, UID, value, ART_RANK_ICON);
}
