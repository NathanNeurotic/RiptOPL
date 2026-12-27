#ifndef __ARTWORKER_H
#define __ARTWORKER_H

// State of the cover-art worker thread (see src/gfx/artload.cpp): its thread and lifecycle flags, the
// selection-focus tracker and the diagnostics the debug HUD draws.
//
// The data members are deliberately public: the worker (a different thread from the GUI) and the GUI-side
// enqueue path read and write individual words lock-free, and every reader/writer pair has been reasoned
// about one field at a time (see the comment on each). Behaviour that spans fields lives in methods.

#include <kernel.h>
#include <stddef.h>
#include "iosupport.h" // item_list_t (needs the opl.h types included first)

class ImageCache;
typedef ImageCache image_cache_t;

// Matches ioman's worker stack. .bss only; it adds nothing to the ELF.
constexpr int ART_THREAD_STACK_SIZE = (96 * 1024);

class ArtWorker
{
public:
    constexpr ArtWorker() = default;
    ArtWorker(const ArtWorker &) = delete;
    ArtWorker &operator=(const ArtWorker &) = delete;

    // Wake the worker if it is running (no-op otherwise).
    void wake();
    // Record the selected game: a change starts a new focus epoch and tells the game music.
    void updateFocus(item_list_t *list, const char *value);

    // PAUSE BETWEEN READS THAT FAIL. A read that failed without proving the picture absent is asked for again (see
    // transientFail). One fault is made good at the next draw, but a picture that can never be decoded was read every
    // frame for as long as its row was on screen, and everything that waits for art to go idle (device scans, music,
    // titles, save icons) waited with it. So from the second failure in a row it waits: a second, then twice as long
    // each time up to eight. This only ever delays a request; unlike the old fail memo below it never answers one.
    void noteRead(const image_cache_t *cache, int mode, const char *value, bool failed); // art worker
    bool mustPause(const image_cache_t *cache, int mode, const char *value) const;       // GUI thread
    void forgetFailures();

    int threadId = -1;
    ee_thread_t thread = {};
    volatile int running = 0;
    volatile int terminate = 0;
    volatile int shutdownAbandoned = 0;
    // NO HASH-TABLE FAIL MEMO, and no retry budget: a load that fails parks its SLOT (lastUsed = 0 ->
    // cacheId -2 in cacheGetTexture) and is not asked again, which is the same protection one layer down
    // and without a side table to get wrong. The retry budget that used to sit on top was how the IO
    // worker got pinned (rebuild-103/105), and absence is detected correctly now (rebuild-108).
    //
    // What rebuild-153 added is only the GENERATION. The park used to survive exactly as long as the
    // row's cache_id did, so every list rebuild re-probed every missing cover -- and on hardware a MISS
    // is the expensive case, not the hit: Nathan's capture shows successful covers at 55-81 ms against
    // 1091, 2586, 2677 and 7120 ms for the ones that resolve to nothing. Re-probing those on every
    // rebuild is most of where the art throughput went (~0.7 loads/sec observed, against the >12/sec the
    // 55-81 ms hits imply).
    unsigned int failEpoch = 1;
    // Diagnostics only (drawn by the debug HUD in gui.c). gArtRefused counts requests the backpressure
    // gate turned away, gArtDone counts loads that finished -- together they say whether the pipeline is
    // moving or wedged, which is not something a still image of the menu can tell you.
    volatile int refused = 0;
    // Last art load's wall-clock cost in ms, and the last SUCCESSFUL one with its decoded dimensions.
    // Written by the IO worker, read by the GUI thread for the debug HUD -- plain ints, a torn read
    // mis-prints one frame and nothing else depends on them.
    volatile int lastMs = 0;
    volatile int lastOkMs = 0;
    volatile int lastWidth = 0;
    volatile int lastHeight = 0;
    volatile int done = 0;
    // Requests released WITHOUT loading -- cancelled, superseded, or dropped at teardown. The
    // complement of gArtDone: together they must account for every request artPop ever handed out, so a
    // climbing total with both of these flat is the signature of a request leak.
    volatile int dropped = 0;
    // Rows whose value was too long to keep as a reunion key, i.e. rows getting NONE of the cache
    // reunion or the absence memo. Must be 0 in practice; anything else names a page that is still
    // paying the device for art it has already looked at. See cache_entry_t.key.
    volatile unsigned int keyTooLong = 0;
    // Art loads that failed TRANSIENTLY (not ERR_BAD_FILE) and were re-queued rather than parked as
    // absent. Should be ~0 on a healthy device; a climbing count on SMB is the bus/share misbehaving,
    // and the covers self-heal instead of vanishing for the session. See the branch in cacheLoadImage.
    volatile unsigned int transientFail = 0;
    // Set once, at teardown, by cacheShutdownArtLoads(). See texcache.h for the full reasoning -- and in
    // particular why this is NOT wired to cacheCancelPendingImageLoads(), which themes.c calls on the
    // first theme load of every boot.
    int loadsCancelled = 0;
    // Counts the changes of the selected game, so the PS1 disc id lookup can tell whether its game is still the
    // one the user looks at (cacheArtFocusEpoch). Keep only a hash+length here: VCD basenames may exceed the
    // cache reunion key, and a collision can at worst miss one change. GUI thread writes.
    volatile unsigned int focusEpoch = 1;
    item_list_t *focusList = NULL;
    unsigned int focusHash = 0;
    size_t focusLen = 0;
    // Per-mode PS1 art naming hint observed in PS1_ART_AUTO: 0 = unknown, 1 = ID hits, 2 = Name hits.
    volatile unsigned char ps1ArtStyle[MODE_COUNT] = {};
};

#endif
