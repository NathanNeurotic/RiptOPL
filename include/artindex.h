#ifndef __ART_INDEX_H
#define __ART_INDEX_H

/* An in-RAM listing of an art directory, so that "this cover does not exist" can be answered without
 * asking the device.
 *
 * WHY THIS EXISTS. FAT and exFAT resolve a path by walking directory entries linearly; there is no
 * index on the volume. A lookup for a file that IS there can stop at its entry, but a lookup for one
 * that is NOT there cannot answer until it has read the whole directory. So a missing cover is the
 * worst case by construction, and it is the case a game library hits constantly -- most libraries
 * have art for some titles and not others.
 *
 * Hardware, this build, same USB stick, art loads timed end to end:
 *      512x725 cover ....  203 ms
 *      140x200 cover ....   82 ms
 *      140x200 cover ....  2922 ms
 * Thirteen times the pixels, fourteen times faster. Decode and transfer are therefore not the cost;
 * by elimination it is open(), and a linear directory walk is the mechanism that fits. Reported from
 * hardware as "as soon as it hits a missing artwork, it basically hangs like hell".
 *
 * ONE sequential sweep of the directory replaces every one of those walks. readdir returns entries in
 * storage order, so the sweep costs roughly what a SINGLE failed lookup costs -- and after it, every
 * miss for that directory is a binary search in RAM.
 *
 * THE SAFETY RULE, AND IT IS THE WHOLE DESIGN: this may only ever answer "definitely absent" or
 * "don't know, go and look". It must never answer "present" authoritatively, and it must never
 * answer "absent" on incomplete information. Every uncertainty -- no index, a sweep that failed, a
 * directory too large to hold, a hash collision -- resolves to "go and look", which is exactly the
 * behaviour that existed before this file. The worst a bug here can do is make things as slow as
 * they were; it cannot hide art that exists.
 *
 * Both kinds of "absent" are only as current as the device they came from: a listing, and a name an
 * MMCE card said it does not have (artIndexNoteAbsent). Keeping one past a change of that device is the
 * one way to break the rule. See artIndexInvalidateDevice for who has to drop what.
 */

/* Register the one thread allowed to build and reclaim listings (the art worker). Every other caller of
 * artIndexMayExist gets 1 = "go and look", which is the pre-index behaviour. Confinement rather than a
 * lock: texDiscoverLoad has callers on two threads, and a semaphore between the art path and the
 * render thread is a shape this codebase has already been burned by. */
void artIndexSetOwnerThread(int threadId);
void artIndexSetAbortFlag(volatile int *abortRequested);
void artIndexSetHardAbortFlag(volatile int *hardAbort);
void artIndexAbortPending(void);
void artIndexRequestDiscardPending(void);
int artIndexCancelPendingRequested(void);
int artIndexHasPending(void);
int artIndexPumpPending(void);

/* 1 = this file may exist, probe it normally. 0 = it is definitely NOT there, skip the open. Any other value is
 * for a file in a mass* folder's listing: open() given it as its mode goes straight to the file, where it would else
 * read the folder up to it (vmc_alloc.h BDM_OPEN_AT).
 *
 * Takes the full path INCLUDING extension, e.g. "mass0:/ART/SLUS_123.45_COV.png". Lazily sweeps the
 * containing directory on first use. Returns 1 for anything it cannot answer with certainty, which
 * includes being called from any thread other than the registered owner.
 *
 * The sweep can take as long as one failed lookup used to, which is why it belongs on the art worker
 * and not on the GUI thread.
 */
int artIndexMayExist(const char *fullPath);

// Same answer, using a completed listing only. Safe on the I/O worker and never starts a sweep.
int artIndexMayExistCached(const char *fullPath);

/* Tell the index that the device itself said fullPath is not there: an open that failed with "no such file",
 * never one that failed for any other reason. MMCE is the one device that keeps this, because it is never
 * listed: both questions above then answer 0 for that name until the card changes or everything is dropped.
 * Safe from any thread; other devices' paths are ignored. */
void artIndexNoteAbsent(const char *fullPath);

/* RIPPS2 build 115 (akilluminati47): a picture by its path WITHOUT extension ("mass0:ART/SLUS_123.45_COV"),
 * in any letter case and as .png. 1 = found, and out holds the name the device
 * lists, which is what PFS needs since it minds letter case; 0 = definitely none (the listing was complete);
 * -1 = don't know (no listing, names not kept, wrong thread, SMB/UDPFS/MMCE): probe the device as before. */
int artIndexFindPicture(const char *stemPath, char *out, int outSize);

/* Drop everything, for every device: a settings apply, a forced device refresh, Menu > Refresh.
 * Cheap, and safe from any thread. */
void artIndexInvalidate(void);

/* The same for one device family: the listings whose directory starts with prefix ("mass" for BDM, "pfs" for an
 * APA HDD), or the missing names of "mmce".
 *
 * Code that re-arms the fail memo (cacheInvalidateFailMemo) because one device's contents may have changed must
 * call this for that device too, or the new art is asked for and answered "absent" from here. Today that is a BDM
 * hotplug ("mass", menuUpdateHook), a remount of the HDD ("pfs", hddMountSupportHome) and a card that came back
 * ("mmce", probePresence).
 *
 * Scoped because listing a folder again costs a whole directory sweep: a USB hotplug keeps the APA HDD's, and those
 * of every massN: drive that is still mounted, which its driver is asked about (ArtIndex::pump). */
void artIndexInvalidateDevice(const char *prefix);

/* The same as artIndexInvalidate, after the IOP was reset: the folders it held open there are gone. */
void artIndexIopWasReset(void);

/* Debug HUD: directories currently held, and how many probes this has answered as "absent" without
 * touching the device. Either argument may be NULL. */
void artIndexDebug(int *dirsHeld, unsigned int *absentAnswered, unsigned int *sweepsFailed);

#endif
