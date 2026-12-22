/*
  Copyright 2026, RiptOPL
  Licenced under Academic Free License version 3.0
  Review OpenPS2Loader README & LICENSE files for further details.
*/

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h> // strcasecmp, strncasecmp
#include <dirent.h>
#include <errno.h>
#include <kernel.h>
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>

#include "include/opl.h"
#include "include/ioman.h" // LOG
#include "include/artindex.h"
#include "include/artindexint.h"
#include "modules/vmc/genvmc/vmc_alloc.h" // BDM_IOCTL_LIST, shared with the bdmfs_fatfs fork

// See artindex.h for why this exists. Everything below is in service of one rule: an uncertain answer
// is always "go and look".

ArtIndex gArtIndex;

void artIndexSetOwnerThread(int threadId)
{
    gArtIndex.setOwnerThread(threadId);
}

void artIndexSetAbortFlag(volatile int *abortRequested)
{
    gArtIndex.setAbortFlag(abortRequested);
}

void artIndexSetHardAbortFlag(volatile int *hardAbort)
{
    gArtIndex.setHardAbortFlag(hardAbort);
}

void artIndexAbortPending(void)
{
    gArtIndex.discardPending();
}

void artIndexRequestDiscardPending(void)
{
    gArtIndex.requestDiscardPending();
}

int artIndexCancelPendingRequested(void)
{
    return gArtIndex.cancelPendingRequested();
}

int artIndexHasPending(void)
{
    return gArtIndex.hasPending();
}

int artIndexPumpPending(void)
{
    return gArtIndex.pumpPending();
}

int artIndexMayExist(const char *fullPath)
{
    return gArtIndex.mayExist(fullPath);
}

int artIndexMayExistCached(const char *fullPath)
{
    return gArtIndex.mayExistCached(fullPath);
}

void artIndexNoteAbsent(const char *fullPath)
{
    gArtIndex.noteAbsent(fullPath);
}

int artIndexFindPicture(const char *stemPath, char *out, int outSize)
{
    return gArtIndex.findPicture(stemPath, out, outSize);
}

void artIndexInvalidate(void)
{
    gArtIndex.invalidate("");
}

void artIndexInvalidateDevice(const char *prefix)
{
    gArtIndex.invalidate(prefix);
}

void artIndexIopWasReset(void)
{
    gArtIndex.iopWasReset();
}

void artIndexDebug(int *dirsHeld, unsigned int *absentAnswered, unsigned int *sweepsFailed)
{
    gArtIndex.debug(dirsHeld, absentAnswered, sweepsFailed);
}

// FNV-1a over the UPPERCASED name. Case folding is not cosmetic: FAT and exFAT are
// case-insensitive-preserving, so readdir can hand back "Slus_123.45_COV.PNG" for a path we build as
// "SLUS_123.45_COV.png". Hashing them differently would make the index answer "absent" for a file
// that exists -- the one failure this must never have.
unsigned int ArtIndex::hashName(const char *s, size_t n)
{
    unsigned int h = 2166136261u;

    while (n-- > 0 && *s) {
        unsigned char c = (unsigned char)*s++;
        if (c >= 'a' && c <= 'z')
            c = (unsigned char)(c - 'a' + 'A');
        h ^= c;
        h *= 16777619u;
    }

    return h;
}

// Where a picture's extension starts (its last '.') when it is .png in any letter case; -1 otherwise.
int ArtIndex::pictureExt(const char *name)
{
    const char *dot = strrchr(name, '.');

    if (dot == NULL || dot == name)
        return -1;
    if (strcasecmp(dot, ".png"))
        return -1;
    return (int)(dot - name);
}

// Owner thread only (see build()).
void ArtIndex::release(Dir *slot)
{
    Entry *entries;
    Pic *pics;
    char *names;

    // Detach buffers under DIntr() so GUI-thread mayExistCached() cannot observe valid == 1
    // alongside freed pointers or reordered writes.
    DIntr();
    slot->valid = 0;
    entries = slot->entries;
    pics = slot->pics;
    names = slot->names;
    slot->entries = NULL;
    slot->pics = NULL;
    slot->names = NULL;
    slot->count = slot->picCount = 0;
    EIntr();

    if (slot->fd >= 0)
        fileXioDclose(slot->fd);
    slot->fd = -1;
    slot->listing = false; // not before the folder is closed: a launch waits for it, then resets the IOP
    free(entries);
    free(pics);
    free(names);
}

// An Entry and a Pic both begin with their hash.
int ArtIndex::hashCmp(const void *a, const void *b)
{
    unsigned int x = *(const unsigned int *)a;
    unsigned int y = *(const unsigned int *)b;

    if (x < y)
        return -1;
    return (x > y) ? 1 : 0;
}

// Split a full path into its directory and its basename. Handles both "mass0:/ART/x.png" and the
// colon-only form "mass0:x.png", where the device token IS the directory.
int ArtIndex::splitPath(const char *fullPath, char *dirOut, int dirMax, const char **baseOut)
{
    const char *slash = strrchr(fullPath, '/');
    const char *cut;

    if (slash != NULL) {
        cut = slash;
    } else {
        const char *colon = strchr(fullPath, ':');
        if (colon == NULL)
            return 0;
        cut = colon + 1; // keep the colon on the directory side
    }

    int dirLen = (int)(cut - fullPath);
    if (dirLen <= 0 || dirLen >= dirMax)
        return 0;

    memcpy(dirOut, fullPath, dirLen);
    dirOut[dirLen] = '\0';

    *baseOut = (slash != NULL) ? slash + 1 : cut;
    if ((*baseOut)[0] == '\0')
        return 0;

    return 1;
}

ArtIndex::Dir *ArtIndex::pending()
{
    for (Dir &slot : slots_) {
        if (slot.listing)
            return &slot;
    }
    return NULL;
}

int ArtIndex::pumpPending()
{
    Dir *slot = pending();
    if (slot != NULL)
        pump(slot);
    return slot != NULL;
}

void ArtIndex::discardPending()
{
    cancelPending_ = 0;
    while (Dir *slot = pending()) {
        release(slot);
        slot->dir[0] = '\0';
    }
}

ArtIndex::Dir *ArtIndex::allocSlot(const char *dir)
{
    // An empty slot first: a hotplug leaves the BDM ones empty, and an aborted sweep its own. Only when
    // every slot holds a folder is the next in turn replaced, whichever device it was read from.
    Dir *slot = NULL;
    for (int i = 0; i < kSlots && slot == NULL; i++) {
        if (slots_[i].dir[0] == '\0')
            slot = &slots_[i];
    }
    if (slot == NULL) {
        slot = &slots_[next_];
        next_ = (next_ + 1) % kSlots;
    }

    // Safe to free here and ONLY here: this runs on the owner thread, which is the only thread that
    // ever reads these buffers. invalidate() deliberately does not free for exactly this reason.
    release(slot);

    snprintf(slot->dir, sizeof(slot->dir), "%s", dir);
    slot->valid = 0;
    slot->count = 0;
    return slot;
}

// Owner thread only. The next files of a mass* folder, 256 per call (2 KiB: all that fileXio returns at once). None is the
// end of it. Asking once more costs one call and no read, and FatFs refuses a folder whose drive was taken out or changed:
// that is how a listing outlives the news that some drive came or went.
void ArtIndex::pump(Dir *slot)
{
    static Entry block[256];
    const unsigned int generation = gen_;
    int got = -1;

    if (slot->dir[0] != '\0')
        got = fileXioIoctl2(slot->fd, BDM_IOCTL_LIST, NULL, 0, block, sizeof(block)) - BDM_IOCTL_LIST;

    if (got > 0 && got <= 256 && slot->count < kMaxMassEntries) {
        Entry *grown = (Entry *)realloc(slot->entries, (slot->count + got) * sizeof(Entry));
        if (grown != NULL) {
            memcpy(&grown[slot->count], block, got * sizeof(Entry));
            slot->entries = grown;
            slot->count += got;
            return;
        }
    }

    if (got == 0) {
        qsort(slot->entries, slot->count, sizeof(Entry), &hashCmp);
        DIntr();
        if (gen_ == generation) { // else some drive came or went during the call: ask again
            slot->listing = false;
            slot->valid = 1;
        }
        EIntr();
        return;
    }

    // Not listed. Its probes go to the device from now on -- or, if its drive is gone or it was dropped, the next one lists
    // what is there by then.
    LOG("ARTINDEX: '%s' listing ended (%d) after %d entries\n", slot->dir, got, slot->count);
    release(slot);
    if (got == -BDM_IOCTL_LIST - BDM_LIST_GONE || gen_ != generation)
        slot->dir[0] = '\0';
    sweepFailed_ += slot->dir[0] != '\0';
}

// Sweep one directory into a fresh slot. Returns the slot, which may be marked invalid -- an invalid
// slot is still worth keeping, because it stops us re-sweeping a directory that cannot be indexed on
// every single probe.
ArtIndex::Dir *ArtIndex::build(const char *dir)
{
    const unsigned int generation = gen_;
    Dir *slot = allocSlot(dir);
    const char *colon = strchr(dir, ':');
    char alt[kDirMax + 1] = "";

    // OPL's art paths have no slash after the device ("mass0:ART"), and not every driver opens a DIRECTORY that way.
    if (colon != NULL && colon[1] != '/')
        snprintf(alt, sizeof(alt), "%.*s/%s", (int)(colon + 1 - dir), dir, colon + 1);

    if (!strncmp(dir, "mass", 4)) { // its driver lists it, for pump()
        slot->fd = fileXioDopen(alt[0] != '\0' ? alt : dir);
        slot->listing = slot->fd >= 0;
        sweepFailed_ += slot->fd < 0;
        return slot;
    }

    DIR *d = opendir(dir);
    if (d == NULL && alt[0] != '\0')
        d = opendir(alt);
    if (d == NULL) {
        // A missing ART folder, or a device that went away. Not an error: the slot stays invalid and
        // every probe for this directory takes the ordinary path.
        sweepFailed_++;
        LOG("ARTINDEX: cannot list '%s' -- probes will use the device\n", dir);
        return slot;
    }

    // The pictures' real names too (RIPPS2 build 115), so findPicture can answer for PNG in any letter case
    // on case-sensitive mounts. Best effort: if either buffer cannot be had, or the names outgrow kNamesMax,
    // the slot keeps no names.
    int namesUsed = 0, namesSize = 16 * 1024;
    slot->entries = (Entry *)malloc(kMaxEntries * sizeof(Entry));
    if (slot->entries == NULL) {
        closedir(d);
        return slot;
    }
    slot->pics = (Pic *)malloc(kMaxEntries * sizeof(Pic));
    slot->names = slot->pics != NULL ? (char *)malloc(namesSize) : NULL;

    // POSIX readdir returns NULL for BOTH end-of-directory and an I/O error: publishing the entries
    // collected before a failure as a complete index would hide every omitted cover. Only a completed
    // listing may answer "absent".
    // No time limit: a listing reads what ONE missing name reads, plus a call per entry, so a folder that is slow
    // to list is one where every missing picture costs seconds (2.9 s and 4.4 s measured on hardware). Given up at
    // 1.5 s, exactly those folders stayed unlisted. MMCE, where a listing took 35 s and then failed, has none.
    int aborted = 0, overflowed = 0;
    int readError = 0;
    struct dirent *e;
    for (;;) {
        if ((abortFlag_ != NULL && *abortFlag_ != 0) || gen_ != generation || cancelPending_ ||
            (hardAbortFlag_ != NULL && *hardAbortFlag_ != 0)) {
            aborted = 1;
            break;
        }
        errno = 0;
        if ((e = readdir(d)) == NULL) {
            readError = errno;
            break;
        }
        if (e->d_name[0] == '\0' || e->d_name[0] == '.')
            continue;

        if (slot->count >= kMaxEntries) {
            overflowed = 1;
            break;
        }

        slot->entries[slot->count].hash = hashName(e->d_name);
        slot->entries[slot->count++].at = 1; // no place in the folder to go to

        int ext = slot->names != NULL ? pictureExt(e->d_name) : -1;
        if (ext > 0) {
            int len = (int)strlen(e->d_name) + 1;
            if (namesUsed + len > namesSize) {
                char *grown = namesSize * 2 <= kNamesMax ? (char *)realloc(slot->names, namesSize * 2) : NULL;
                if (grown == NULL) {
                    free(slot->names);
                    slot->names = NULL;
                    continue;
                }
                slot->names = grown;
                namesSize *= 2;
            }
            memcpy(&slot->names[namesUsed], e->d_name, len);
            slot->pics[slot->picCount].hash = hashName(e->d_name, (size_t)ext);
            slot->pics[slot->picCount].name = namesUsed;
            slot->picCount++;
            namesUsed += len;
        }
    }
    if (closedir(d) < 0 && !readError)
        readError = errno ? errno : EIO;

    if (aborted || readError != 0 || overflowed) {
        // Not complete: aborted, it is read again when it is next asked for; failed or too large, its slot stays
        // invalid and probes use the device.
        LOG("ARTINDEX: '%s' not indexed (aborted %d, errno %d) after %d entries\n", dir, aborted, readError, slot->count);
        release(slot);
        sweepFailed_ += readError != 0;
        if (aborted) {
            slot->dir[0] = '\0';
            cancelPending_ = 0;
        }
        return slot;
    }

    // The buffers above are sized for the directory limit; only slots that cost what their folder holds let kSlots cover
    // every device at once. A failed shrink keeps the block. An empty list keeps one element: pics must stay non-NULL (NULL
    // means "names not kept, probe the device"), and a POPS folder usually has VCDs but no pictures.
    qsort(slot->entries, slot->count, sizeof(Entry), &hashCmp);
    if (Entry *fit = (Entry *)realloc(slot->entries, (slot->count > 0 ? slot->count : 1) * sizeof(Entry)))
        slot->entries = fit;
    if (slot->names != NULL) {
        qsort(slot->pics, slot->picCount, sizeof(Pic), &hashCmp);
        if (Pic *fit = (Pic *)realloc(slot->pics, (slot->picCount > 0 ? slot->picCount : 1) * sizeof(Pic)))
            slot->pics = fit;
        if (char *fit = (char *)realloc(slot->names, namesUsed > 0 ? namesUsed : 1))
            slot->names = fit;
    } else {
        free(slot->pics);
        slot->pics = NULL;
        slot->picCount = 0;
    }

    // A hotplug or settings apply may have invalidated the index during the sweep. Publish
    // only if the device generation still matches, and set valid after all its data is in place.
    DIntr();
    if (gen_ == generation)
        slot->valid = 1;
    else
        slot->dir[0] = '\0';
    EIntr();
    LOG("ARTINDEX: '%s' indexed, %d entries (%d pictures%s)\n", dir, slot->count, slot->picCount, slot->pics != NULL ? "" : ", names not kept");
    return slot;
}

ArtIndex::Dir *ArtIndex::cachedSlotFor(const char *dir)
{
    int i;

    for (i = 0; i < kSlots; i++) {
        if (slots_[i].dir[0] != '\0' && strcmp(slots_[i].dir, dir) == 0)
            return &slots_[i];
    }

    return NULL;
}

ArtIndex::Dir *ArtIndex::slotFor(const char *dir)
{
    Dir *slot = cachedSlotFor(dir);
    if (slot == NULL)
        slot = build(dir);

    // A mass* folder: read on until it is whole. If the cover that asked is no longer wanted the rest waits, and the next
    // one or an idle worker goes on with it.
    while (slot->listing) {
        if (cancelPending_ || (hardAbortFlag_ != NULL && *hardAbortFlag_ != 0))
            discardPending();
        else
            pump(slot);
        if (abortFlag_ != NULL && *abortFlag_ != 0)
            break;
    }
    return slot;
}

const ArtIndex::Entry *ArtIndex::find(const Dir &slot, unsigned int hash)
{
    return (const Entry *)bsearch(&hash, slot.entries, slot.count, sizeof(Entry), &hashCmp);
}

// Paths this index must never list, so every probe for them is a direct open.
//
// SMB / backslash paths: splitPath expects '/' directory separators.
//
// UDPFS (original #1070): listing a folder costs one network round trip per entry, and an ART folder
// holds several files per game, so the sweep held the art worker for seconds before the first cover --
// and again after ART discovery invalidated it. A missing cover there is one fast open. The listing is
// also only as complete as the server says: PS2-Servers ends a listing early when it cannot stat one
// entry, which this index would take as "every later cover is absent".
//
// MMCE ("mmce0:", "mmce1:") for the same reason, only worse: mmceman serves each readdir entry as its own
// SIO2 transaction with a 1 s timeout, on the bus the pad and the music also use. Hardware (build
// 123b39e, MMCE Games page): the art worker sat in one cover for ~35 s with no file opened, the HUD's
// failed-sweep count then went 0 -> 1, and the covers loaded at once from direct opens (7-61 ms). A big
// ART folder cannot be listed in any time a user will wait for, and a listing that ends in a timeout
// answers nothing. So a missing picture on MMCE is one open for each NAME it could have (1.2-1.5 s each on
// that card, same recording): a game with no background and no screenshots is asked for six, with the OPL
// Manager names. noteAbsent() is what makes each of them once per card. The card's art lives on a FAT/exFAT SD
// card, whose name lookup ignores letter case, so a direct open of "SLUS_123.45_COV.png" also finds
// "Slus_123.45_cov.PNG".
bool ArtIndex::notIndexed(const char *path)
{
    return strchr(path, '\\') != NULL || !strncmp(path, "smb", 3) || !strncmp(path, "udpfs", 5) || !strncmp(path, "mmce", 4);
}

// FNV-1a again, over the whole uppercased path and in 64 bits: unlike a listing's hash, which only ever sends a
// probe to the device, a match here IS the answer, so two paths must not share one.
unsigned long long ArtIndex::hashPath(const char *path)
{
    unsigned long long h = 14695981039346656037ULL;

    for (; *path != '\0'; path++) {
        unsigned char c = (unsigned char)*path;
        if (c >= 'a' && c <= 'z')
            c = (unsigned char)(c - 'a' + 'A');
        h ^= c;
        h *= 1099511628211ULL;
    }

    return h != 0 ? h : 1; // 0 marks a free entry
}

// No generation check, unlike build(): a sweep describes a folder as it was seconds ago, while this is the
// answer of the one open that has just ended.
void ArtIndex::noteAbsent(const char *fullPath)
{
    if (fullPath == NULL || strncmp(fullPath, "mmce", 4) != 0)
        return;

    const unsigned long long key = hashPath(fullPath);
    const int set = (int)(key % kAbsentSets);
    int way = 0;

    DIntr();
    while (way < kAbsentWays && absent_[set][way] != key)
        way++;
    if (way == kAbsentWays)
        absent_[set][absentNext_[set]++ % kAbsentWays] = key;
    EIntr();
}

bool ArtIndex::knownAbsent(const char *fullPath) const
{
    if (strncmp(fullPath, "mmce", 4) != 0)
        return false;

    const unsigned long long key = hashPath(fullPath);
    const unsigned long long *set = absent_[key % kAbsentSets];
    bool known = false;

    DIntr();
    for (int way = 0; way < kAbsentWays; way++)
        known |= set[way] == key;
    EIntr();

    return known;
}

int ArtIndex::mayExist(const char *fullPath)
{
    char dir[kDirMax];
    const char *base = NULL;

    if (fullPath == NULL || fullPath[0] == '\0')
        return 1;

    const bool owner = ownerThread_ >= 0 && GetThreadId() == ownerThread_;

    // Devices this index never lists (see notIndexed): "uncertain; perform the real open", which can
    // never declare existing art absent -- unless an MMCE card has already said this very file is not there.
    // The art worker only: a theme load, on the GUI thread, always looks.
    if (notIndexed(fullPath)) {
        if (!owner || !knownAbsent(fullPath))
            return 1;
        absentAnswered_++;
        return 0;
    }

    // Not the owner thread: never touch the slots at all. See ownerThread_.
    if (!owner) {
        wrongThread_++; // HUD: if this climbs, confinement is rejecting the art worker itself
        return 1;
    }

    if (!splitPath(fullPath, dir, sizeof(dir), &base))
        return 1; // cannot even name the directory: go and look
    if (base[0] == '.')
        return 1; // the directory sweep ignores dot-prefixed files (an app's BOOT=.demo.elf art), as mayExistCached

    Dir *slot = slotFor(dir);
    if (!slot->valid)
        return 1;

    if (const Entry *entry = find(*slot, hashName(base)))
        return (int)entry->at; // a hash match is only a MAYBE -- collisions exist, so confirm on the device

    // Someone invalidated while we were searching, so this listing may describe a device that has
    // since changed. Downgrade to "go and look" rather than report an absence we are no longer sure
    // of -- a wrong "absent" hides art that exists, which is the one outcome this must never produce.
    if (!slot->valid)
        return 1;

    absentAnswered_++;
    return 0; // not in the listing, and the listing was complete: genuinely not there
}

int ArtIndex::mayExistCached(const char *fullPath)
{
    char dir[kDirMax];
    const char *base;
    if (fullPath == NULL)
        return 1;
    if (notIndexed(fullPath))
        return !knownAbsent(fullPath); // never listed: only what an MMCE card itself said
    if (!splitPath(fullPath, dir, sizeof(dir), &base) || base[0] == '.')
        return 1; // the directory sweep ignores dot-prefixed files

    const unsigned int hash = hashName(base);
    // The EE has one core. No syscalls or I/O in this bracket, so the art worker cannot
    // reclaim the hash array and invalidate() cannot change the listing while we search it.
    DIntr();
    const Dir *slot = cachedSlotFor(dir);
    const bool mayExist = slot == NULL || !slot->valid || find(*slot, hash) != NULL;
    EIntr();
    return mayExist;
}

int ArtIndex::findPicture(const char *stemPath, char *out, int outSize)
{
    char dir[kDirMax];
    const char *base = NULL;

    if (stemPath == NULL || stemPath[0] == '\0' || out == NULL || outSize <= 0)
        return -1;
    // The same "go and look" cases as mayExist.
    if (notIndexed(stemPath))
        return -1;
    if (ownerThread_ < 0 || GetThreadId() != ownerThread_)
        return -1;
    if (!splitPath(stemPath, dir, sizeof(dir), &base) || base[0] == '.')
        return -1; // the sweep ignores dot-prefixed files: let the caller open it

    Dir *slot = slotFor(dir);
    if (!slot->valid || slot->pics == NULL)
        return -1;

    size_t baseLen = strlen(base);
    unsigned int want = hashName(base, baseLen);
    int lo = 0, hi = slot->picCount;

    while (lo < hi) { // the first picture with this hash
        int mid = lo + ((hi - lo) >> 1);
        if (slot->pics[mid].hash < want)
            lo = mid + 1;
        else
            hi = mid;
    }

    const char *best = NULL;
    for (; lo < slot->picCount && slot->pics[lo].hash == want; lo++) {
        const char *name = &slot->names[slot->pics[lo].name];
        // A hash match is only a maybe: the name must be exactly base plus one picture extension.
        if (strncasecmp(name, base, baseLen) != 0 || name[baseLen] != '.' || strchr(&name[baseLen + 1], '.') != NULL)
            continue;
        best = name; // pictureExt admitted only PNG entries
        break;
    }

    if (!slot->valid)
        return -1; // invalidated mid-search: the listing may describe a device that has changed

    if (best != NULL) {
        // dir as the caller built it ("mass0:ART"), so the open takes the same path form as before
        size_t dirLen = strlen(dir);
        if (snprintf(out, outSize, "%s%s%s", dir, (dirLen > 0 && dir[dirLen - 1] == ':') ? "" : "/", best) >= outSize)
            return -1;
        return 1;
    }

    absentAnswered_++;
    return 0;
}

void ArtIndex::invalidate(const char *prefix)
{
    const size_t n = strlen(prefix);

    // Callable from ANY thread, so it deliberately does NOT free: the owner thread may be searching a
    // buffer right now, and releasing it underneath would be a use-after-free. Marking the slots
    // unusable is enough -- the next build on the owner thread reclaims the memory, and the bounded
    // kSlots slots cap what can be held meanwhile. gen_ moves for every device: a sweep in flight publishes
    // nothing, and a search in flight answers "go and look".
    DIntr();
    gen_++;

    for (Dir &slot : slots_) {
        if (strncmp(slot.dir, prefix, n) != 0)
            continue;
        slot.valid = 0;
        slot.listing = slot.fd >= 0; // pump() asks whether its drive is still there, or closes it
        if (n == 0 || !slot.listing)
            slot.dir[0] = '\0';
    }
    if (strncmp("mmce", prefix, n < 4 ? n : 4) == 0) // either slot's change forgets both slots' names
        memset(absent_, 0, sizeof(absent_));
    EIntr();
}

void ArtIndex::iopWasReset()
{
    for (Dir &slot : slots_)
        slot.fd = -1; // not to be closed: the number may be another file's by now
    invalidate("");
}

void ArtIndex::debug(int *dirsHeld, unsigned int *absentAnswered, unsigned int *sweepsFailed)
{
    if (sweepsFailed)
        *sweepsFailed = sweepFailed_ + wrongThread_;

    if (dirsHeld) {
        int i, n = 0;
        for (i = 0; i < kSlots; i++) {
            if (slots_[i].valid)
                n++;
        }
        *dirsHeld = n;
    }

    if (absentAnswered)
        *absentAnswered = absentAnswered_;
}
