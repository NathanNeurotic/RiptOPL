#ifndef __TEX_CACHE_H
#define __TEX_CACHE_H

#include "include/iosupport.h"

/// A single cache entry...
typedef struct
{
    GSTEXTURE texture;

    // NULL not queued, otherwise queue request record
    void *qr;

    // frame counter the icon was used the last time - oldest get rewritten first in case new icon is requested and cache is full. negative numbers mean
    // slot is free and can be used right now. While the picture is loading: the last frame that asked for it (cacheTickArt)
    int lastUsed;
    int rank; // how soon that frame needed it (ART_RANK_*)

    int UID;

    // The value this slot was loaded FOR (a game's startup id, or a VCD's filename). The cache is
    // otherwise addressable only by (slot index, UID), which are handed out per request -- so a row
    // that lost its ids could not find art it already had, even sitting decoded in the very next
    // slot. Every list rebuild resets those ids, so a rebuild threw the whole viewport away and
    // re-read every visible cover off the device.
    //
    // ⚠ This field and the comment above it shipped in rebuild-129 with NO code behind them: nothing
    // in the tree ever wrote it or read it until rebuild-153. That is the fifth instance of this
    // project's recurring defect shape (data half + comment half land, code half does not), and it
    // is why the rebuild's art felt worse than master's -- master has the same reunion, keyed on a
    // malloc'd entry->value.
    //
    // Empty means "no key": set only when the value FITS, so a match is always a whole-string match
    // and two long VCD filenames sharing a prefix can never trade covers.
    //
    // ⚠ SIZED FOR THE LONGEST THING THAT IS ACTUALLY KEYED, WHICH IS NOT A STARTUP ID. At 64 this
    // silently excluded most of the VCD page: a PS2 row keys on a startup id ("SLUS_123.45", 11
    // chars) and always fitted, but a PS1 row keys on the VCD BASENAME, which vcdsupport.h allows up
    // to VCD_NAME_MAX (256) and which in practice looks like "Final Fantasy VII (Disc 1) [SCUS-94163]".
    // Anything at or over the limit gets no key, and with no key it gets NONE of the reunion:
    // no adopting art the cache already holds, no adopting an in-flight load, and -- the expensive
    // one -- no adopting the "this file is absent" memo, so every missing PS1 cover was re-probed
    // from the device on every single list rebuild.
    //
    // That is why the VCD page stayed slow while everything else got faster: rebuild-153's reunion
    // and rebuild-155's absence memo both worked perfectly for ISO rows and were unreachable for PS1
    // ones. 128 covers real PS1 filenames with room to spare; anything longer still falls back to the
    // old behaviour, which is SLOW rather than WRONG -- an exact match or nothing, never a guess.
    char key[128];

    // Which fail generation the "absent" park (lastUsed == 0) belongs to. cacheInvalidateFailMemo()
    // bumps the global; a memo from an older generation is ignored, so "new art may have appeared"
    // (applyConfig, a list rebuild) makes rows re-probe exactly as it always claimed to.
    unsigned int failEpoch;

    // 1 when a PS1 row settled on THIS slot as its name fallback, because its disc-id art was asked for
    // and parked absent. The row's one (cacheId, UID) pair cannot hold both the id's absence memo and
    // the name slot, so without this it re-asked for the id art every frame -- and that memo is the
    // first thing any claim evicts (lastUsed 0). Each PS1 row then needed TWO slots, coverflow warming
    // fills exactly one per row, and the covers flickered between the art and the placeholder for as
    // long as the list was on screen. Like any resident cover it holds until the slot is evicted;
    // cacheClearItem zeroes it with the rest of the entry.
    unsigned char nameFallback;

    // 1 when a single-pass PS1 id+name load confirmed BOTH keys absent in this failEpoch,
    // together with the alternate key that was tested alongside `key` (so a different filename
    // or verified ID change re-probes).
    unsigned char bothAbsent;
    char altKey[128];
    // 1 when the picture is a PSBBN Art Database one (Cover Art PSBBN: ART/PSBBN/<id>): square key art with no logo
    // strip, which Cover Shape crops to the box without a logo trim (cacheIsPsbbnArt).
    unsigned char psbbn;
    short sourceMode; // the same filename can be present on one page and absent on another
} cache_entry_t;

// A PS1 row's cache_id when its disc-id art AND its name art are both parked absent in the current
// fail generation (cache_uid carries that generation, as it does for -2). -2 alone cannot say it: on
// a PS1 row it may be the id's absence only, with the name still to be asked.
#define CACHE_ID_PS1_BOTH_ABSENT -3


class ImageCache;
typedef ImageCache image_cache_t;

/// One texture cache instance
class ImageCache
{
public:
    /// User specified ID, not used in any way by the cache code
    int userId() const { return userId_; }
    /// count of entries (copy of the requested cache size upon cache initialization)
    int count() const { return count_; }
    /// 1 when slot `i` holds another value than `value` (one short enough to be keyed). A row that
    /// probes two values through one slot (PS1 id art, then its name) re-finds its own by value.
    int slotKeyedOther(int i, const char *value) const;
    // True only for a confirmed absence in the current fail generation (including keyed misses).
    bool isKnownAbsent(int cacheId, int uid) const;
    /// 1 when slot `i` is still this row's (UID matches), keyed `value`, and marked as its name fallback.
    int holdsFallback(int i, int uid, const char *value) const;
    /// Mark slot `i` (if it is still the row's) as the row's name fallback.
    void markFallback(int i, int uid);
    /// 1 when slot `i` (matching UID) confirmed both PS1 keys (`id` and `name`) absent in the current fail generation.
    int isBothAbsent(int i, int uid, const char *id, const char *name) const;
    /// 1 when any slot for `mode` confirmed both `id` and `name` absent in the current fail generation.
    int hasBothAbsent(short mode, const char *id, const char *name) const;
    /// The decoded texture of any slot keyed `value`, or NULL. Never claims a slot or queues a load.
    GSTEXTURE *residentByValue(short mode, const char *value);
    /// A row that holds no live slot (a list rebuild, an ISO/VCD toggle) re-finds a slot keyed `name`
    /// that some row already settled on as its name fallback, and takes it over: 1 when it did, with
    /// *tex the art (NULL while it is still loading, or when *cacheId became CACHE_ID_PS1_BOTH_ABSENT).
    int adoptFallback(short mode, const char *name, int *cacheId, int *uid, GSTEXTURE **tex);
    /// directory prefix for this cache (if any)
    char *prefix() const { return prefix_; }
    int isPrefixRelative() const { return isPrefixRelative_; }
    char *suffix() const { return suffix_; }

    /// An art request now holds a pointer INTO this cache's content (GUI thread, at enqueue).
    void requestQueued() { activeRequests_++; }
    /// ...and the art thread released it.
    void requestFinished()
    {
        if (activeRequests_ > 0)
            activeRequests_--;
    }

private:
    friend image_cache_t *cacheInitCache(int, const char *, int, const char *, int);
    friend void cacheDestroyCache(image_cache_t *);
    friend void cacheNewGeneration(void);
    friend void cacheRehomeLoaded(image_cache_t *);
    friend void cacheDropCoversOnNextLoad(void);
    friend void cacheDropArtOnNextLoad(void);
    friend void cacheDropLoadedArt(void);
    friend int cacheIsPsbbnArt(const GSTEXTURE *);
    friend GSTEXTURE *cacheGetTextureEx(image_cache_t *, item_list_t *, int *, int *, char *, int, bool, char *, bool);
    friend GSTEXTURE *cacheLookupTexture(image_cache_t *, int *, int *);

    int userId_;
    int count_;
    char *prefix_;
    int isPrefixRelative_;
    char *suffix_;
    int nextUID_;
    /// the cache entries itself
    cache_entry_t *content_;

    /// In-flight art requests holding a pointer INTO this cache's content[]. Incremented on the GUI
    /// thread at enqueue, decremented on the art thread when the request is released.
    ///
    /// It exists because a theme switch frees caches out from under the art worker: thmFree ->
    /// endMutableImage -> cacheDestroyCache free()s content[] while a queued request still holds
    /// req->entry (a pointer INTO that array) plus req->cache->prefix and ->suffix. Before the art
    /// thread that was survivable by accident; with a worker running concurrently it is a real
    /// use-after-free, so cacheDestroyCache now waits on this and leaks rather than frees if the
    /// wait expires.
    volatile int activeRequests_;

    /// The game art caches alive now (userId >= 0), newest first, and the theme load each was made for. A
    /// theme reload builds the new theme's caches before the old theme's are destroyed, so a destroyed cache
    /// hands its loaded pictures to the new load's cache that takes its place (cacheRehomeLoaded) instead of
    /// freeing them. artRank_: how many caches of the same art (folder and suffix) its load made before it; a
    /// theme makes its Games cover cache before its Apps one in every layout.
    image_cache_t *nextLive_;
    unsigned int generation_;
    int artRank_;
    inline static image_cache_t *sLive_ = nullptr;
    inline static unsigned int sGeneration_ = 0;
    // cacheDropCoversOnNextLoad: the covers of caches made before this generation are not carried over.
    inline static unsigned int sDropCoversBefore_ = 0;
    // cacheDropArtOnNextLoad: nothing loaded by caches made before this generation is carried over.
    inline static unsigned int sDropArtBefore_ = 0;
};

/** Initializes the cache subsystem.
 */
void cacheInit();

/** Stops the art worker and releases its queue. Returns 1 if the worker joined, 0 if it was
 * ABANDONED (still inside a device read after the budget). forceStop picks the longer budget.
 *
 * Abandoning is deliberate: a thread parked inside fileXio must never be TerminateThread'd -- that
 * leaves the shared IOP RPC channel half-used and every later fileXio call from any thread is
 * undefined. Every caller is on its way to an IOP reset or a power-off, so a leaked thread cannot
 * outlive the handoff.
 *
 * Signature changed from `void cacheEnd()` when the art thread landed. Safe: it had ZERO callers.
 */
int cacheEnd(int forceStop);

/** Once per video frame, from the GUI thread, right after the screen is drawn: drops the requests this frame
 * did not ask for, notes a held direction for ArtQueue::pop(), and re-wakes the worker if a queue is sitting
 * with nothing running. Never blocks.
 */
void cacheTickArt(void);

/** Initializes a single cache
 */
image_cache_t *cacheInitCache(int userId, const char *prefix, int isPrefixRelative, const char *suffix, int count);

/** Destroys a given cache (unallocates all memory stored there, disconnects the pixmaps from the usage points).
 */
void cacheDestroyCache(image_cache_t *cache);

/** A theme load starts making its caches: the caches made from now on belong to it. When a cache of an earlier
 * load is destroyed, its loaded pictures move to this load's cache of the same art (same folder and suffix,
 * made in the same order),
 * so a layout switch or a theme reload does not read every cover from the device again. GUI lock or pre-GUI.
 */
void cacheNewGeneration(void);

/** A game row's (slot, UID) pairs, one per cache of the theme on screen, made ready for that theme: `count`
 * pairs (theme_t::gameCacheCount) made for load `generation` (theme_t::artGeneration). Pairs from another load
 * are reset to -1, and grown when that load has more caches -- a view switch reloads the theme without
 * rebuilding the rows, and Grid brings more caches than List (#211). GUI thread, inside the frame lock, like
 * the readers. Returns 0 when the pairs cannot be made (no memory): the row then draws without art.
 */
int cacheRowPairsReady(int **ids, int **uids, int *capacity, unsigned int *rowGeneration, int count, unsigned int generation);

// How soon the screen needs a picture: the art worker reads the one with the lowest rank next. Every frame asks for
// all it shows, and for the covers next to it, each with its rank of that frame; what a frame does not ask for is
// dropped (cacheTickArt). So a scroll needs no cancelling and no promoting: the next frame says it all.
constexpr int ART_RANK_SELECTED = 0;     // the selected game's cover, the info page's screenshots
constexpr int ART_RANK_VISIBLE = 1;      // + its distance from the selected one
constexpr int ART_RANK_BACKGROUND = 100; // the selected game's background
constexpr int ART_RANK_ICON = 200;       // disc icons, logos and other small pictures of what is on screen
constexpr int ART_RANK_AHEAD = 300;      // + its place in the queue of covers not on screen yet; keeps two slots free
constexpr int ART_RANK_LAST = 1000;      // only when there is nothing else to read

GSTEXTURE *cacheGetTexture(image_cache_t *cache, item_list_t *list, int *cacheId, int *UID, char *value);
// The game selected now, whatever its artwork is called (game music and the PS1 disc id lookup follow it).
void cacheUpdateSelectedFocus(item_list_t *list, const char *name);
unsigned int cacheArtFocusEpoch(void);
// Does this cover come over SIO2, the controller's own bus? MX4SIO gives it back after every 16 KB, so the pad is read in
// between. MMCE keeps it for a second or more when the card does not have the picture.
enum { ART_BUS_OTHER,
       ART_BUS_MX4SIO,
       ART_BUS_MMCE };
int cacheRequestIsSIO2(item_list_t *list, const char *value);
GSTEXTURE *cacheGetTextureEx(image_cache_t *cache, item_list_t *list, int *cacheId, int *UID, char *value, int rank, bool keepMissKey = false, char *altValue = NULL, bool primaryIsName = false);
int cachePs1ArtStyle(int mode);

/** PS1 rows: probe `id` first and fall back to `name`, through the row's single (cacheId, UID) pair.
 * Once the id is parked absent and the name owns a slot, the row stays on that slot for as long as
 * it is resident instead of re-asking for the id every frame. */
GSTEXTURE *cacheGetTextureIdOrName(image_cache_t *cache, item_list_t *list, int *cacheId, int *UID, char *id, char *name, int rank);


/** Lookup only: returns this item's texture if its cache slot is still live, and never claims a
 * slot or queues a load. For drawing art already held while deliberately not requesting more.
 */
GSTEXTURE *cacheLookupTexture(image_cache_t *cache, int *cacheId, int *UID);

/** Diagnostics for the debug HUD: art requests queued, being read/decoded right now, turned away by
 * the depth cap (cumulative), and completed (cumulative). Any argument may be NULL.
 */
void cacheDebugCounters(int *queued, int *active, int *refused, int *done);
int cacheDebugDropped(void);
const char *cacheDebugStage(unsigned int *elapsedMs);

/** Debug HUD: rows whose value did not fit cache_entry_t.key, and which therefore get none of the
 * reunion or the absence memo. Should be 0; see the field comment for what a non-zero value costs. */
unsigned int cacheDebugKeyTooLong(void);

/** Debug HUD: art loads that failed transiently and were retried rather than parked as absent.
 * Non-zero means a device is misbehaving but the art is self-healing -- which is the point. */
unsigned int cacheDebugTransientFail(void);

/** Debug HUD: cost in ms of the last art load and of the last SUCCESSFUL one, plus that image's
 * decoded pixel dimensions. Separates "one load is slow" from "we ask for too many". Any argument
 * may be NULL.
 */
void cacheDebugLastLoad(int *lastMs, int *lastOkMs, int *width, int *height);

void cacheInvalidateFailMemo(void);

/** Cover Art changed: the next theme load does not carry the covers already loaded over to its caches
 * (cacheRehomeLoaded), so every cover is read again from the folder now chosen. GUI thread. */
void cacheDropCoversOnNextLoad(void);

/** Apps Art Source changed: the next theme load carries no loaded picture of any kind over (covers,
 * backgrounds, discs, logos, screenshots), so each is read again from the device now chosen. GUI thread. */
void cacheDropArtOnNextLoad(void);

/** Explicit Refresh: forget every game picture already loaded (covers, backgrounds, discs...), so a picture that was
 * removed from the device stops showing and a replaced one is read again. Slots with a load in flight are left to it.
 * Rows ask for their art again on the next frame. GUI thread.
 */
void cacheDropLoadedArt(void);

/** 1 when txt is a cover the cache loaded from ART/PSBBN (cache_entry_t::psbbn). GUI thread, as the draws. */
int cacheIsPsbbnArt(const GSTEXTURE *txt);

/** 1 when `uid` (a parked row's cache_uid) is the current fail generation, i.e. the absence still holds. */
int cacheAbsenceIsCurrent(int uid);
/** CACHE_ID_PS1_BOTH_ABSENT's uid: the current fail generation and a table slot holding the exact disc id asked. */
int cacheBothAbsentUid(const char *id);
/** 1 when a CACHE_ID_PS1_BOTH_ABSENT uid belongs to the current fail generation, whatever its id. */
int cacheAbsenceEpochIsCurrent(int uid);
/** 1 when a CACHE_ID_PS1_BOTH_ABSENT uid is current and was parked for this disc id. */
int cacheBothAbsentIsCurrent(int uid, const char *id);
// Park a row with no usable artwork key in the current fail generation.
void cacheParkAbsent(int *cacheId, int *uid);

/** Nonzero while any cover art is queued for, or currently being, read+decoded by the IO worker.
 * menuUpdateHook uses it to keep background device rescans out of the shared queue until the art
 * the user is waiting on has arrived.
 */
int cacheHasPendingArt(void);

// NO LONGER STUBS. Both were `static inline { return 1; }` for as long as art rode the shared IO
// worker, which quietly disarmed FIVE call sites that were written expecting them to work:
//   themes.c   -- the theme-switch guard, whose "keep the current theme, retry later" branch was
//                 therefore UNREACHABLE. That is a live use-after-free: thmFree -> endMutableImage
//                 -> cacheDestroyCache frees cache->content while queued requests still hold
//                 req->entry, a pointer INTO that array, plus req->cache->prefix and ->suffix.
//   appsupport -- appUpdateItemList frees appsList/appArtLookupTable underneath appGetImage.
//   hddsupport -- a non-blocking "drop what is queued" before pfs0: remounts.
//   opl.c      -- the LWNBD preflight.
// Arming them is part of the point of giving art its own thread: with a worker running concurrently,
// those races stop being theoretical.
//
// Both return 1 when nothing is left outstanding, 0 if that took longer than ms milliseconds.
int cacheAbortMmceImageLoadsTimed(int ms);
int cacheCancelPendingImageLoadsTimed(int ms);

// STUB, and it MUST STAY ONE. themes.c calls this on the first theme load (curT == NULL), which is
// every boot -- at that point the cache is not even initialised and nothing can be queued, so the
// fork's "drain now" semantics are a genuine no-op here.
//
// ⚠ rebuild-142 made this real AND sticky for the teardown case and killed cover art on every boot,
// because that themes.c caller was never looked at. The teardown need is a DIFFERENT operation with
// a different lifetime -- it is cacheShutdownArtLoads() below. Do not merge the two again.
static inline void cacheCancelPendingImageLoads(void)
{
}

// Stop servicing queued cover art for the rest of the process. TEARDOWN ONLY.
//
// Not an optimisation -- a launch-latency fix. ioBlockOpsTimed waits for the WHOLE ioman queue to
// drain, and isIOBlocked only stops NEW requests being accepted; the worker keeps servicing
// everything already queued. So a launch pressed while covers are in flight pays for every one of
// them to be read off the game device before the IOP reset -- for a menu guiEnd() is about to
// destroy. On a slow transport (MX4SIO's SD over SIO2) that IS the wait.
//
// One-way on purpose, and that is exactly why it needs its own name: the ONLY callers are deinit()
// and deinitEx(), both of which hand off to another ELF and never return to a live menu. Anything
// that DOES return to a live menu must not call this.
void cacheShutdownArtLoads(void);

// First half of the same handoff, for the launch fade (issue #85): the worker starts no new read,
// but nothing is released, so the fade's menu frames still see valid requests. deinit()/deinitEx()
// call it before the fade and cacheShutdownArtLoads() after the last menu frame.
void cacheHoldArtStarts(void);

// Check for Updates: the same hold for a wait that returns to a live menu. The menu keeps drawing behind the
// opaque wait screen, so without it covers kept loading from the drive the update writes to, into the memory the
// download needs. cacheResumeArtStarts() lets the queued covers load again.
void cacheResumeArtStarts(void);

#endif
