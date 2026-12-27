#ifndef __ARTQUEUE_H
#define __ARTQUEUE_H

#include "texcache.h"

// Tagged, not anonymous, because the record now carries its OWN queue link: art no longer rides an
// ioman request node, it rides this one.
typedef struct load_image_request
{
    struct load_image_request *next;
    image_cache_t *cache;
    cache_entry_t *entry;
    item_list_t *list;
    // Fail generation CURRENT WHEN THIS PROBE WAS ISSUED. An "absent" park is stamped with this and
    // not with the live global, deliberately: if cacheInvalidateFailMemo() fires while the read is
    // in flight, someone is telling us new art may have appeared and our answer may predate it, so
    // the memo lands stale and the row probes again. Wrong in the cheap direction.
    unsigned int failEpoch;
    // Read by textures.cpp (texSetLoadAbortFlag) between the 64 KB pieces of a file and while it unpacks. Lets a
    // cancel end a load that is ALREADY RUNNING, but not the read() it is in: for the pad on an MMCE card's bus (#340),
    // not starting the read is the only way, which is what the check in pop() is for.
    volatile int abortRequested;
    // Resolved on the GUI THREAD at enqueue: does this cover ride SIO2, the controller's own bus (ART_BUS_...)?
    // Not resolvable on the worker -- answering it reads the support's private device data, which a
    // background rescan rewrites underneath. One byte, copied in, is immune.
    unsigned char sio2;
    // Which .tar archive this cover must come from, resolved on the GUI THREAD at enqueue for
    // exactly the same reason sio2 is. Answering it reaches into support-private state -- the FAV
    // store, the app list, the HDD prefix -- that the prio-30 IO worker rewrites during a list
    // rebuild, so the
    // art worker must never ask the question itself.
    //   1 = read artArchivePath and nothing else   0 = ordinary multi-device sweep
    //  -1 = this row's source has no archive home; probe no archive at all
    signed char artArchive;
    // 1 once the picture was loaded from ART/PSBBN (Cover Art PSBBN), published into entry->psbbn
    unsigned char psbbn;
    // 1 when `value` is the filename fallback and `altValue` is the PS1 disc ID (unindexed devices
    // that already proved filename-keyed PS1 art).
    unsigned char primaryIsName;
    // Trails value in the SAME allocation (NULL unless artArchive == 1), so a request costs nothing
    // extra on the common path.
    char *artArchivePath;
    // Optional second key tried in the same worker job on ERR_BAD_FILE (PS1 Both mode).
    char *altValue;
    char *value;
} load_image_request_t;

// The art requests waiting for the worker: one list, from which it always takes the one the screen needs soonest.
// At most one request per cache slot can wait, so walking the list is a few dozen steps.
//
// Guarded by DIntr()/EIntr() brackets, not a semaphore: the GUI thread must never wait for a lock the lowest
// thread in the system holds. The device read, the PNG decode and every free() happen outside a bracket.
// RULE FOR CALLERS: never call these with interrupts already disabled; EIntr() enables unconditionally.
class ArtQueue
{
public:
    constexpr ArtQueue() = default;
    ArtQueue(const ArtQueue &) = delete;
    ArtQueue &operator=(const ArtQueue &) = delete;

    void push(load_image_request_t *req);
    // Called ONLY by the worker: the request whose slot has the lowest rank (cache_entry_t::rank), of equal ones
    // the one asked for first. NULL when there is none it may start now.
    load_image_request_t *pop();
    // Take out the requests drop() picks (NULL = all), as a chain the caller frees with interrupts enabled.
    load_image_request_t *detach(bool (*drop)(const load_image_request_t *));
    // The worker's exit path for a request it popped.
    void release();
    // Forget everything (worker restart). The queue must be quiescent.
    void reset();

    load_image_request_t *current() const { return current_; }
    int queued() const { return queued_; }
    // 1 while the worker owns a request, not only while it reads the device: cacheHasPendingArt() must stay true
    // across a cancellation too, or a background rescan slips in while art is still churning.
    int active() const { return current_ != NULL; }
    void setNavActive(bool held) { navActive_ = held ? 1 : 0; }
    // From here on pop() starts nothing, while every queued request stays valid (the menu's last
    // frames may still reference them). Launch/exit hold until reset(); Check for Updates lets go
    // with resumeStarts() when it returns to the menu.
    void holdStarts() { holdStarts_ = 1; }
    void resumeStarts() { holdStarts_ = 0; }
    bool holding() const { return holdStarts_ != 0; }

private:
    load_image_request_t *head_ = NULL; // newest first
    load_image_request_t *volatile current_ = NULL;
    volatile int queued_ = 0;
    volatile int navActive_ = 0;
    volatile int holdStarts_ = 0;
};

#endif
