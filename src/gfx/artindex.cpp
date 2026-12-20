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

#include "include/opl.h"
#include "include/ioman.h" // LOG
#include "include/artindex.h"
#include "include/artindexint.h"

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

int artIndexPendingBusy(void)
{
    return gArtIndex.pendingBusy();
}

int artIndexHasPending(void)
{
    return gArtIndex.hasPending();
}

int artIndexPumpPending(int maxEntries)
{
    return gArtIndex.pumpPending(maxEntries);
}

int artIndexHasValidDir(const char *dir)
{
    return gArtIndex.hasValidDir(dir);
}

void artIndexScheduleDir(const char *fullPath)
{
    gArtIndex.scheduleDir(fullPath);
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
    gArtIndex.invalidate();
}

void artIndexInvalidateDevice(const char *prefix)
{
    gArtIndex.invalidateDevice(prefix);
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

int ArtIndex::picCmp(const void *a, const void *b)
{
    unsigned int x = ((const Pic *)a)->hash;
    unsigned int y = ((const Pic *)b)->hash;

    if (x < y)
        return -1;
    return (x > y) ? 1 : 0;
}

// Owner thread only (see build()).
void ArtIndex::release(Dir *slot)
{
    unsigned int *hashes;
    Pic *pics;
    char *names;

    // Detach buffers under DIntr() so GUI-thread mayExistCached() cannot observe valid == 1
    // alongside freed pointers or reordered writes.
    DIntr();
    slot->valid = 0;
    hashes = slot->hashes;
    pics = slot->pics;
    names = slot->names;
    slot->hashes = NULL;
    slot->pics = NULL;
    slot->names = NULL;
    slot->count = slot->picCount = 0;
    EIntr();

    free(hashes);
    free(pics);
    free(names);
}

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

void ArtIndex::clearPendingFields()
{
    pending_.active = false;
    pending_.dir[0] = '\0';
    pending_.d = NULL;
    pending_.hashes = NULL;
    pending_.count = 0;
    pending_.capacity = 0;
    pending_.generation = 0;
}

// Owner thread only. Release any paused hash-only sweep.
void ArtIndex::discardPending()
{
    if (pending_.active) {
        if (pending_.d != NULL)
            closedir(pending_.d);
        free(pending_.hashes);
        clearPendingFields();
    }
    cancelPending_ = 0;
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

ArtIndex::Dir *ArtIndex::finalizeHashOnly(Dir *slot, const char *dir, DIR *d, unsigned int *hashes, int n, int capacity, unsigned int generation, int readError, int overflowed)
{
    (void)dir;
    (void)capacity;
    if (closedir(d) < 0 && !readError)
        readError = errno ? errno : EIO;

    if (readError != 0) {
        sweepFailed_++;
        LOG("ARTINDEX: '%s' listing failed (errno %d) -- probing files directly\n", dir, readError);
        free(hashes);
        return slot;
    }

    if (overflowed) {
        LOG("ARTINDEX: '%s' has more than %d entries -- not indexing\n", dir, capacity);
        free(hashes);
        return slot;
    }

    qsort(hashes, n, sizeof(unsigned int), &hashCmp);

    unsigned int *fit = (unsigned int *)realloc(hashes, (n > 0 ? n : 1) * sizeof(unsigned int));
    if (fit != NULL)
        hashes = fit;

    DIntr();
    if (gen_ != generation) {
        slot->dir[0] = '\0';
        EIntr();
        free(hashes);
        return slot;
    }
    slot->hashes = hashes;
    slot->count = n;
    slot->pics = NULL;
    slot->picCount = 0;
    slot->names = NULL;
    slot->valid = 1;
    EIntr();

    LOG("ARTINDEX: '%s' indexed, %d entries (0 pictures, names not kept)\n", dir, n);
    return slot;
}

int ArtIndex::pumpPending(int maxEntries)
{
    if (ownerThread_ < 0 || GetThreadId() != ownerThread_)
        return 0;
    if (!pending_.active) {
        cancelPending_ = 0;
        return 0;
    }

    struct PumpGuard
    {
        volatile int &flag;
        explicit PumpGuard(volatile int &f) : flag(f) { flag = 1; }
        ~PumpGuard() { flag = 0; }
    } guard(pumping_);

    if (pending_.generation != gen_ || cancelPending_ || (hardAbortFlag_ != NULL && *hardAbortFlag_ != 0)) {
        discardPending();
        return 0;
    }

    if (pending_.d == NULL) {
        DIR *opened = opendir(pending_.dir);
        if (opened == NULL) {
            const char *colon = strchr(pending_.dir, ':');
            if (colon != NULL && colon[1] != '\0' && colon[1] != '/') {
                char alt[kDirMax + 1];
                int head = (int)(colon - pending_.dir) + 1;
                if (snprintf(alt, sizeof(alt), "%.*s/%s", head, pending_.dir, colon + 1) < (int)sizeof(alt))
                    opened = opendir(alt);
            }
        }
        if (opened == NULL) {
            char dir[kDirMax];
            snprintf(dir, sizeof(dir), "%s", pending_.dir);
            const unsigned int generation = pending_.generation;
            clearPendingFields();
            if (gen_ == generation) {
                allocSlot(dir);
                sweepFailed_++;
            }
            return 0;
        }
        unsigned int *buf = (unsigned int *)malloc((size_t)pending_.capacity * sizeof(unsigned int));
        if (buf == NULL) {
            closedir(opened);
            clearPendingFields();
            return 0;
        }
        pending_.d = opened;
        pending_.hashes = buf;
    }

    DIR *d = pending_.d;
    unsigned int *hashes = pending_.hashes;
    int n = pending_.count;
    const int capacity = pending_.capacity;
    const unsigned int generation = pending_.generation;
    int readError = 0;
    int overflowed = 0;
    int finished = 0;

    for (int step = 0; step < maxEntries; step++) {
        if (gen_ != generation || cancelPending_ || (hardAbortFlag_ != NULL && *hardAbortFlag_ != 0)) {
            discardPending();
            return 0;
        }
        errno = 0;
        struct dirent *e = readdir(d);
        if (e == NULL) {
            readError = errno;
            finished = 1;
            break;
        }
        if (e->d_name[0] == '\0' || e->d_name[0] == '.')
            continue;
        if (n >= capacity) {
            overflowed = 1;
            finished = 1;
            break;
        }
        hashes[n++] = hashName(e->d_name);
    }

    if (!finished) {
        pending_.count = n;
        return 1;
    }

    char dir[kDirMax];
    snprintf(dir, sizeof(dir), "%s", pending_.dir);
    clearPendingFields();

    Dir *slot = cachedSlotFor(dir);
    if (slot == NULL)
        slot = allocSlot(dir);
    else {
        release(slot);
        snprintf(slot->dir, sizeof(slot->dir), "%s", dir);
    }
    finalizeHashOnly(slot, dir, d, hashes, n, capacity, generation, readError, overflowed);
    return 0;
}

int ArtIndex::hasValidDir(const char *dir)
{
    if (dir == NULL || dir[0] == '\0')
        return 0;
    DIntr();
    const Dir *slot = cachedSlotFor(dir);
    const int valid = (slot != NULL && slot->valid) ? 1 : 0;
    EIntr();
    return valid;
}

void ArtIndex::scheduleDir(const char *fullPath)
{
    if (fullPath == NULL || fullPath[0] == '\0')
        return;
    if (ownerThread_ < 0 || GetThreadId() != ownerThread_)
        return;
    if (notIndexed(fullPath) || strncmp(fullPath, "mass", 4) != 0)
        return;
    if (pending_.active || cancelPending_ || (hardAbortFlag_ != NULL && *hardAbortFlag_ != 0))
        return;

    char dir[kDirMax];
    const char *base;
    if (!splitPath(fullPath, dir, sizeof(dir), &base))
        return;
    if (cachedSlotFor(dir) != NULL)
        return;

    snprintf(pending_.dir, sizeof(pending_.dir), "%s", dir);
    pending_.d = NULL;
    pending_.hashes = NULL;
    pending_.count = 0;
    pending_.capacity = kMaxHashes;
    pending_.generation = gen_;
    pending_.active = true;
}

// Sweep one directory into a fresh slot. Returns the slot, which may be marked invalid -- an invalid
// slot is still worth keeping, because it stops us re-sweeping a directory that cannot be indexed on
// every single probe.
ArtIndex::Dir *ArtIndex::build(const char *dir)
{
    const unsigned int generation = gen_;
    const bool hashOnly = !strncmp(dir, "mass", 4); // mmce never reaches here: see notIndexed
    Dir *slot = allocSlot(dir);

    DIR *d = NULL;
    unsigned int *hashes = NULL;
    int capacity = hashOnly ? kMaxHashes : kMaxEntries;
    int n = 0;

    if (hashOnly && pending_.active && pending_.d != NULL && strcmp(pending_.dir, dir) == 0 && pending_.generation == generation) {
        d = pending_.d;
        hashes = pending_.hashes;
        n = pending_.count;
        capacity = pending_.capacity;
        clearPendingFields();
    } else {
        if (pending_.active)
            discardPending();

        // TWO PATH FORMS, because OPL builds art paths without a slash after the device token and not
        // every driver accepts that for a DIRECTORY. bdmDeviceRoot is "mass0:" (bdmsupport.c, no trailing
        // slash) and bdmGetImage appends "ART/<name>_COV", so the directory here is "mass0:ART" -- which
        // opendir rejected, silently leaving this whole module inert. Hardware read IX0/0 on a build where
        // a missing cover still cost 4395 ms in open() alone: the index was never built, for any
        // directory, and nothing said so.
        //
        // Try the path as given, then the "mass0:/ART" form. Costs one extra failed opendir once per
        // directory, only when the first form fails.
        d = opendir(dir);
        if (d == NULL) {
            const char *colon = strchr(dir, ':');
            if (colon != NULL && colon[1] != '\0' && colon[1] != '/') {
                char alt[kDirMax + 1];
                int head = (int)(colon - dir) + 1;
                if (snprintf(alt, sizeof(alt), "%.*s/%s", head, dir, colon + 1) < (int)sizeof(alt)) {
                    d = opendir(alt);
                    if (d != NULL)
                        LOG("ARTINDEX: '%s' listed as '%s'\n", dir, alt);
                }
            }
        }

        if (d == NULL) {
            // Could not list it -- a missing ART folder, or a device that went away. Not an error: the
            // slot stays invalid and every probe for this directory takes the ordinary path.
            sweepFailed_++;
            LOG("ARTINDEX: cannot list '%s' -- probes will use the device\n", dir);
            return slot;
        }

        hashes = (unsigned int *)malloc(capacity * sizeof(unsigned int));
        if (hashes == NULL) {
            closedir(d);
            return slot;
        }
    }

    // The pictures' real names (RIPPS2 build 115), so findPicture can answer for PNG in any letter case
    // on case-sensitive mounts. FAT/exFAT ("mass*") is case-insensitive and uses hash-only indexing.
    // Best effort: if either buffer cannot be had, or the names outgrow kNamesMax, the slot keeps no names.
    Pic *pics = hashOnly ? NULL : (Pic *)malloc(kMaxEntries * sizeof(Pic));
    int picCount = 0, namesUsed = 0, namesSize = 16 * 1024;
    char *names = pics != NULL ? (char *)malloc(namesSize) : NULL;

    int overflowed = 0;
    struct dirent *e;

    // POSIX readdir returns NULL for BOTH end-of-directory and an I/O error. UDPFS can lose a
    // session halfway through this sweep: publishing the entries collected before that failure as a
    // complete index would hide every omitted cover. Only a completed listing may answer "absent".
    // No time limit: a listing reads what ONE missing name reads, plus a call per entry, so a folder that is slow
    // to list is one where every missing picture costs seconds (2.9 s and 4.4 s measured on hardware). Given up at
    // 1.5 s, exactly those folders stayed unlisted. MMCE, where a listing took 35 s and then failed, has none.
    int aborted = 0;
    int readError = 0;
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

        if (n >= capacity) {
            overflowed = 1;
            break;
        }

        hashes[n++] = hashName(e->d_name);

        int ext = names != NULL ? pictureExt(e->d_name) : -1;
        if (ext > 0) {
            int len = (int)strlen(e->d_name) + 1;
            if (namesUsed + len > namesSize) {
                char *grown = namesSize * 2 <= kNamesMax ? (char *)realloc(names, namesSize * 2) : NULL;
                if (grown == NULL) {
                    free(names);
                    names = NULL;
                    continue;
                }
                names = grown;
                namesSize *= 2;
            }
            memcpy(&names[namesUsed], e->d_name, len);
            pics[picCount].hash = hashName(e->d_name, (size_t)ext);
            pics[picCount].name = namesUsed;
            picCount++;
            namesUsed += len;
        }
    }

    if (aborted) {
        const bool hardAbort = hardAbortFlag_ != NULL && *hardAbortFlag_ != 0;
        if (hashOnly && gen_ == generation && !hardAbort && !cancelPending_) {
            snprintf(pending_.dir, sizeof(pending_.dir), "%s", dir);
            pending_.d = d;
            pending_.hashes = hashes;
            pending_.count = n;
            pending_.capacity = capacity;
            pending_.generation = generation;
            pending_.active = true;
        } else {
            closedir(d);
            free(hashes);
            if (cancelPending_)
                cancelPending_ = 0;
        }
        free(pics);
        free(names);
        slot->dir[0] = '\0';
        return slot;
    }

    if (hashOnly) {
        free(pics);
        free(names);
        return finalizeHashOnly(slot, dir, d, hashes, n, capacity, generation, readError, overflowed);
    }

    if (closedir(d) < 0 && !readError)
        readError = errno ? errno : EIO;

    if (names == NULL) {
        free(pics);
        pics = NULL;
    }

    if (readError != 0) {
        // A failed sweep is unknown, not empty: the slot stays invalid and probes use the device.
        sweepFailed_++;
        LOG("ARTINDEX: '%s' listing failed (errno %d) -- probing files directly\n", dir, readError);
        free(hashes);
        free(pics);
        free(names);
        return slot;
    }

    if (overflowed) {
        // A partial listing is the one thing that could make this answer "absent" about a file that
        // exists. Throw it away rather than hold a truthful-looking half-index.
        LOG("ARTINDEX: '%s' has more than %d entries -- not indexing\n", dir, capacity);
        free(hashes);
        free(pics);
        free(names);
        return slot;
    }

    qsort(hashes, n, sizeof(unsigned int), &hashCmp);
    if (pics != NULL)
        qsort(pics, picCount, sizeof(Pic), &picCmp);

    // Give back what the folder did not use: the buffers above are sized for the directory limit, so an
    // untrimmed slot holds ~64 KiB whatever the folder size. Trimmed, a slot costs what its folder
    // holds, which is what lets kSlots cover every device at once. An empty list keeps one element:
    // pics must stay non-NULL (NULL means "names not kept, probe the device"), and a POPS folder
    // usually has VCDs but no pictures. A failed shrink keeps the block.
    unsigned int *fit = (unsigned int *)realloc(hashes, (n > 0 ? n : 1) * sizeof(unsigned int));
    if (fit != NULL)
        hashes = fit;
    if (pics != NULL) {
        Pic *fitPics = (Pic *)realloc(pics, (picCount > 0 ? picCount : 1) * sizeof(Pic));
        if (fitPics != NULL)
            pics = fitPics;
        char *fitNames = (char *)realloc(names, namesUsed > 0 ? namesUsed : 1);
        if (fitNames != NULL)
            names = fitNames;
    }

    // A hotplug or settings apply may have invalidated the index during the sweep. Publish
    // only if the device generation still matches, and set valid after all its data is in place.
    DIntr();
    if (gen_ != generation) {
        slot->dir[0] = '\0';
        EIntr();
        free(hashes);
        free(pics);
        free(names);
        return slot;
    }
    slot->hashes = hashes;
    slot->count = n;
    slot->pics = pics;
    slot->picCount = picCount;
    slot->names = names;
    slot->valid = 1;
    EIntr();

    LOG("ARTINDEX: '%s' indexed, %d entries (%d pictures%s)\n", dir, n, picCount, pics != NULL ? "" : ", names not kept");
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
    return slot != NULL ? slot : build(dir);
}

bool ArtIndex::contains(const Dir &slot, unsigned int hash)
{
    return bsearch(&hash, slot.hashes, slot.count, sizeof(hash), &hashCmp) != NULL;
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

    unsigned int genBefore = gen_;

    Dir *slot = slotFor(dir);
    if (slot == NULL || !slot->valid || slot->hashes == NULL)
        return 1;

    if (contains(*slot, hashName(base)))
        return 1; // a hash match is only a MAYBE -- collisions exist, so confirm on the device

    // Someone invalidated while we were searching, so this listing may describe a device that has
    // since changed. Downgrade to "go and look" rather than report an absence we are no longer sure
    // of -- a wrong "absent" hides art that exists, which is the one outcome this must never produce.
    if (gen_ != genBefore)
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
    const bool mayExist = slot == NULL || !slot->valid || contains(*slot, hash);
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

    unsigned int genBefore = gen_;

    Dir *slot = slotFor(dir);
    if (slot == NULL || !slot->valid || slot->pics == NULL || slot->names == NULL)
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

    if (gen_ != genBefore)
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

void ArtIndex::invalidate()
{
    int i;

    // Callable from ANY thread, so it deliberately does NOT free: the owner thread may be searching a
    // buffer right now, and releasing it underneath would be a use-after-free. Marking the slots
    // unusable is enough -- the next build on the owner thread reclaims the memory, and the bounded
    // kSlots slots cap what can be held meanwhile.
    DIntr();
    gen_++;

    for (i = 0; i < kSlots; i++) {
        slots_[i].valid = 0;
        slots_[i].dir[0] = '\0';
    }
    memset(absent_, 0, sizeof(absent_));
    EIntr();
}

void ArtIndex::invalidateDevice(const char *prefix)
{
    if (prefix == NULL || prefix[0] == '\0') {
        invalidate();
        return;
    }

    const size_t n = strlen(prefix);
    int i;

    // As invalidate(), but only the listings read from one device family. gen_ still moves, so a sweep
    // in flight for ANY directory publishes nothing and a search in flight answers "go and look": the
    // only cost of that is one re-listing, and it keeps the one guarantee that matters (no stale "absent").
    DIntr();
    gen_++;

    for (i = 0; i < kSlots; i++) {
        if (strncmp(slots_[i].dir, prefix, n) == 0) {
            slots_[i].valid = 0;
            slots_[i].dir[0] = '\0';
        }
    }
    if (strncmp("mmce", prefix, n < 4 ? n : 4) == 0) // either slot's change forgets both slots' names
        memset(absent_, 0, sizeof(absent_));
    EIntr();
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
