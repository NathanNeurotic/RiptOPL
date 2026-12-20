#ifndef __ARTINDEXINT_H
#define __ARTINDEXINT_H

#include <dirent.h>

// ArtIndex (src/gfx/artindex.cpp): the in-RAM listing of an art directory, so "this cover does
// not exist" can be answered without asking the device. See artindex.h for the design rule (an
// uncertain answer is always "go and look") and why the whole module exists. One instance,
// gArtIndex; the artIndex* functions in artindex.h are thin forwarders to it.

class ArtIndex
{
public:
    // Register the ONE thread allowed to touch the index (the art worker). Every other caller of
    // mayExist gets 1 = "go and look", which is the pre-index behaviour.
    void setOwnerThread(int threadId) { ownerThread_ = threadId; }
    void setAbortFlag(volatile int *abortRequested) { abortFlag_ = abortRequested; }
    void setHardAbortFlag(volatile int *hardAbort) { hardAbortFlag_ = hardAbort; }
    void discardPending();
    void requestDiscardPending() { cancelPending_ = 1; }
    int cancelPendingRequested() const { return cancelPending_ ? 1 : 0; }
    int pendingBusy() const { return (pending_.active || pumping_) ? 1 : 0; }
    int hasPending() const { return pending_.active ? 1 : 0; }
    int pumpPending(int maxEntries);
    int hasValidDir(const char *dir);
    void scheduleDir(const char *fullPath);
    // 1 = this file may exist, probe it normally; 0 = definitely NOT there, skip the open.
    int mayExist(const char *fullPath);
    int mayExistCached(const char *fullPath);
    // The device said fullPath is not there (its open, not a listing). Kept for MMCE only; any thread.
    void noteAbsent(const char *fullPath);
    // A picture by its path WITHOUT extension, in any letter case, as .png.
    // 1 = found, its real path (as the device lists it) in out; 0 = definitely none; -1 = don't know.
    int findPicture(const char *stemPath, char *out, int outSize);
    // Drop every cached listing and every noted absence; safe from any thread (marks the slots unusable,
    // frees nothing).
    void invalidate();
    // Drop only the listings whose directory starts with prefix ("mass" = every BDM device), or the noted
    // absences ("mmce"); safe from any thread. NULL or "" drops everything, as invalidate().
    void invalidateDevice(const char *prefix);
    // Debug HUD: directories currently held, probes answered "absent", sweeps that failed.
    void debug(int *dirsHeld, unsigned int *absentAnswered, unsigned int *sweepsFailed);

private:
    // Directories held at once. A new one fills an empty slot, or else replaces the next in turn (build()).
    // Three was too few: Favourites, All Games and APPS show rows from every device, and each device
    // brings its ART/ folder plus the POPS folder the VCD fallback probes. With four devices that is
    // eight folders, so three slots evicted on nearly every cover and re-listed a whole ART folder each
    // time -- on the one I/O channel the music and the settings save also use. Slots are trimmed to
    // their folder's size (build()).
    static constexpr int kSlots = 8;
    // Refuse to hold a directory larger than this. Not a memory limit so much as a sanity limit:
    // a sweep that big is itself slow enough to be the wrong trade, and a caller is better served
    // by the ordinary probe path. 16384 entries (~64 KiB temporary, trimmed to actual count)
    // covers multi-thousand-game libraries with multiple art types per title.
    static constexpr int kMaxHashes = 16384;
    static constexpr int kMaxEntries = 4096; // name-bearing indexes also allocate Pic records
    static constexpr int kDirMax = 192;
    // Bytes of picture names kept per directory (RIPPS2 build 115). Past it the slot keeps no names and
    // findPicture answers "don't know"; the hash index is unaffected.
    static constexpr int kNamesMax = 128 * 1024;
    // Names an MMCE card said are not there (noteAbsent), in sets of kAbsentWays; a full set gives up its
    // oldest, which costs that name one more open. 16 KiB, for about 200 games with no art at all.
    static constexpr int kAbsentSets = 512;
    static constexpr int kAbsentWays = 4;

    struct Pic
    {
        unsigned int hash; // hashName of the name WITHOUT its extension
        int name;          // offset of the real name in Dir::names
    };

    struct Dir
    {
        char dir[kDirMax];
        unsigned int *hashes; // sorted, `count` of them
        int count;
        Pic *pics; // the .png/.jpg/.jpeg entries, sorted by hash, `picCount` of them; NULL = names not kept
        int picCount;
        char *names; // the pictures' names as the device lists them (PFS minds letter case)
        int valid;   // 0 = this slot answers "don't know" for everything
    };

    struct PendingBuild
    {
        char dir[kDirMax];
        DIR *d;
        unsigned int *hashes;
        int count;
        int capacity;
        unsigned int generation;
        volatile bool active;
    };

    // Devices whose folders are never listed (SMB, UDPFS, MMCE): every probe is a direct open.
    static bool notIndexed(const char *path);
    static unsigned long long hashPath(const char *path);
    bool knownAbsent(const char *fullPath) const;
    // FNV-1a over the UPPERCASED name (case folding is not cosmetic -- see the .cpp).
    static unsigned int hashName(const char *s, size_t n = (size_t)-1);
    static int pictureExt(const char *name);
    static int picCmp(const void *a, const void *b);
    static void release(Dir *slot);
    static int hashCmp(const void *a, const void *b);
    static bool contains(const Dir &slot, unsigned int hash);
    // Split a full path into its directory and its basename.
    static int splitPath(const char *fullPath, char *dirOut, int dirMax, const char **baseOut);
    void clearPendingFields();
    // Sweep one directory into a fresh slot; the slot may come back invalid (still worth keeping,
    // so a directory that cannot be indexed is not re-swept on every probe).
    Dir *allocSlot(const char *dir);
    Dir *finalizeHashOnly(Dir *slot, const char *dir, DIR *d, unsigned int *hashes, int n, int capacity, unsigned int generation, int readError, int overflowed);
    Dir *build(const char *dir);
    Dir *cachedSlotFor(const char *dir);
    Dir *slotFor(const char *dir);

    Dir slots_[kSlots] = {};
    PendingBuild pending_ = {};
    int next_ = 0;                                             // the slot to replace when none is empty; see build()
    unsigned long long absent_[kAbsentSets][kAbsentWays] = {}; // hashPath of each name; 0 = free
    unsigned char absentNext_[kAbsentSets] = {};               // the entry of each set to replace next
    unsigned int absentAnswered_ = 0;
    // Sweeps that could not list their directory. THE FIELD THAT WOULD HAVE CAUGHT THIS MODULE
    // BEING INERT: on its first hardware run the HUD read IX0/0 -- no directories held, no
    // absences answered -- which is indistinguishable from "no art has been requested yet". A
    // failure count separates "not used" from "tried and could not".
    unsigned int sweepFailed_ = 0;
    // Probes rejected because they did not come from the owner thread. Folded into the HUD next to
    // the failed-sweep count: "inert" and "not yet used" must never read the same.
    unsigned int wrongThread_ = 0;

    // SINGLE-OWNER-THREAD CONFINEMENT, and it is not decoration. texDiscoverLoad has callers on
    // TWO threads (the art worker and the theme loader); without this, two threads could take the
    // same round-robin slot and both free and reassign its buffer -- a double free. Any caller but
    // the owner gets 1 = "go and look" from mayExist(). The cached-only lookup can read a
    // published hash array from another thread with dispatch disabled.
    int ownerThread_ = -1;

    // Bumped by invalidate(), callable from ANY thread. A reader samples it before and after its
    // search and gives up if it moved -- an invalidation mid-search can only downgrade the answer
    // to "go and look", never leave a stale "absent" behind (the direction that would hide art
    // that exists).
    volatile unsigned int gen_ = 0;
    volatile int *abortFlag_ = nullptr;
    volatile int *hardAbortFlag_ = nullptr;
    volatile int cancelPending_ = 0;
    volatile int pumping_ = 0;
};

extern ArtIndex gArtIndex;

#endif
