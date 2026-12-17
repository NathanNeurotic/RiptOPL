/*
  gamemanage.cpp -- Hide Game and Delete everything.

  Ported from RIPPS2 by Akilluminati47 (akilluminati47/RIPPS2, build 114: SHROUD and LAST RITES).

  Hide Game: a hidden game leaves every list (its device's page, All Games, Favourites, Recent,
  Random Game) until it is shown again. Each device keeps its own list, hidden.txt in its prefix
  beside CFG/ and ART/, so the list goes where the drive goes. One line a game: "0" (PS2) or "1"
  (PS1), a tab, then the game's name. Settings > Show hidden games lists them anyway, so they can be
  shown again from the game's menu.

  Delete everything: the game's parts through the source's own delete (which also rebuilds ul.cfg),
  then its CFG, art and cheats, unless another copy of the game on the same page uses them. VMC
  saves are kept. The APA HDD has no delete here: removing a partition is not taken.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include "include/opl.h" // umbrella: SDK base types (u32/GSTEXTURE) that iosupport.h depends on
#include "include/gamemanage.h"
#include "include/gamesource.h"
#include "include/bdmsupport.h" // bdmGetGeneration, bdmModeVolumeId, bdmFileVolumeId
#include "include/supportbase.h"
#include "include/sema_lock.h"
#define NEWLIB_PORT_AWARE // fileXioIoctl2: hidden.txt on BDM is cut through its own handle, which no POSIX call does
#include <fileXio_rpc.h>
#include "include/ps2sdkapi_compat.h"     // ps2sdk_get_iop_fd: the cut takes the IOP-side fd
#include "modules/vmc/genvmc/vmc_alloc.h" // BDM_IOCTL_TRUNCATE, shared with the bdmfs_fatfs fork

int gShowHidden;

typedef struct
{
    char prefix[160];   // the prefix the list was read from; another prefix reads it again
    unsigned int stamp; // the mount behind it (GameSource::listStamp); another mount reads it again
    int loaded, count;
    int readFailed; // the mount's file could not be read: held empty, never written back, read again on a reload
    int changed;    // the pages were built from other bytes than the list holds now (edited elsewhere, e.g. on a PC)
    int lastReadFailed; // whether the last read failed: the names held are from an earlier one, or none
    int complete; // 0: the file held more than HIDDEN_MAX names, or one could not be kept; never written back
    char *names[HIDDEN_MAX];
    unsigned char ps1[HIDDEN_MAX];
    char *raw;  // the bytes the file holds now, as last read or written; NULL/0 = no file
    int rawLen; // a failed write puts these back, so a cut write cannot leave the list short on disk
} hidden_list_t;

static hidden_list_t hiddenLists[MODE_COUNT];
static int hiddenSema = -1;
// Each mode's hidden count as last left under the lock (-1: none held), for the GUI's no-wait query.
static volatile int hiddenPublished[MODE_COUNT];

static void hiddenPublish(int mode)
{
    const hidden_list_t *list = &hiddenLists[mode];
    hiddenPublished[mode] = list->loaded && !list->readFailed ? list->count : -1;
}

// Declared after the lock: publishes the mode's count when the call leaves, before the lock is let go.
struct HiddenPublishOnExit
{
    int mode;
    ~HiddenPublishOnExit() { hiddenPublish(mode); }
};

// The menu thread's hold on the lock: taken when it is free, never waited for. The I/O worker holds it across
// a hidden.txt read or write, and the frame must not wait for a device.
struct HiddenPollLock
{
    bool held;
    HiddenPollLock()
        : held(hiddenSema < 0 || PollSema(hiddenSema) >= 0)
    {
    }
    ~HiddenPollLock()
    {
        if (held && hiddenSema >= 0)
            SignalSema(hiddenSema);
    }
};

void hiddenInit(void)
{
    for (int m = 0; m < MODE_COUNT; m++)
        hiddenPublished[m] = -1;
    if (hiddenSema < 0) {
        ee_sema_t sema;
        sema.init_count = 1;
        sema.max_count = 1;
        sema.option = 0;
        sema.attr = 0;
        hiddenSema = CreateSema(&sema);
    }
}

// The prefix a source keeps its list in; NULL when it keeps none (the network catalogue, apps).
static const char *hiddenPrefix(item_list_t *source, char *out, int size)
{
    int mode = source->mode;
    if (mode < 0 || mode >= MODE_COUNT || mode == HTTP_MODE || mode == APP_MODE || mode == FAV_MODE || source->source == NULL ||
        !gsOf(source)->hasPrefix())
        return NULL;
    const char *prefix = gsOf(source)->prefix(source);
    if (prefix == NULL || prefix[0] == '\0' || (int)strlen(prefix) >= size)
        return NULL;
    snprintf(out, size, "%s", prefix);
    return out;
}

static void hiddenClear(hidden_list_t *list)
{
    for (int i = 0; i < list->count; i++)
        free(list->names[i]);
    list->count = 0;
}

static int hiddenAppend(hidden_list_t *list, int ps1, const char *name)
{
    if (list->count >= HIDDEN_MAX || name[0] == '\0' || strlen(name) >= (size_t)HIDDEN_NAME_MAX)
        return 0; // a name longer than hidden_entry_t keeps could not be shown or unhidden as it is
    char *copy = static_cast<char *>(malloc(strlen(name) + 1));
    if (copy == NULL)
        return 0;
    strcpy(copy, name);
    list->ps1[list->count] = ps1 != 0;
    list->names[list->count++] = copy;
    return 1;
}

static int hiddenFind(const hidden_list_t *list, int ps1, const char *name)
{
    for (int i = 0; i < list->count; i++)
        if (list->ps1[i] == (ps1 != 0) && !strcmp(list->names[i], name))
            return i;
    return -1;
}

static bool hiddenOpenFailureIsAbsent(const char *path, int err)
{
    // Device first: on mass, errno 2 is FatFs FR_INT_ERR, not ENOENT (configOpenFailureIsAbsent's rule).
    return !strncmp(path, "mass", 4) ? (err == 4 || err == 5 || err == 6) : (err == ENOENT);
}

// The whole file in one buffer. 1 = read (*buf may be NULL when it is empty), 0 = there is no such file,
// 2 = bigger than any list this writes: the whole lines of its first HIDDEN_FILE_MAX bytes, -1 = an I/O error
// or a read that does not add up to the file's size. The size comes from SEEK_END where the device has it:
// BDM's FAT driver reports some f_read errors as 0 bytes, which a read loop alone takes for the end of
// the file. mmceman has no SEEK_END; there a short read is the end of the file (its guarantee, see
// texStageExternalFileIntoMemory).
static int hiddenReadFile(const char *path, char **buf, int *len)
{
    *buf = NULL;
    *len = 0;
    errno = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return hiddenOpenFailureIsAbsent(path, errno) ? 0 : -1;

    int size = lseek(fd, 0, SEEK_END);
    // Only mmceman cannot tell a file's size; there a read that stops short is the end of the file. Anywhere
    // else a failed seek leaves no way to tell a short read from the whole file, and a list read short would
    // be saved back over the rest: fail the read instead.
    if (size < 0 && strncmp(path, "mmce", 4) != 0) {
        close(fd);
        return -1;
    }
    if (size >= 0 && lseek(fd, 0, SEEK_SET) != 0) {
        close(fd);
        return -1;
    }
    // One byte past the size it had: a PC can add to a file on a share while it is read here, and what was
    // asked for alone would look like the whole file.
    const int expected = size >= 0 && size < HIDDEN_FILE_MAX ? size : HIDDEN_FILE_MAX;
    const int capacity = expected + 1;
    char *data = static_cast<char *>(malloc(capacity));
    if (data == NULL) {
        close(fd);
        return -1;
    }
    int total = 0, failed = 0;
    while (total < capacity) {
        int want = capacity - total;
        if (want > 4096)
            want = 4096;
        int got = read(fd, data + total, want);
        if (got < 0) {
            failed = 1;
            break;
        }
        total += got;
        if (got < want)
            break;
    }
    const bool tooLong = total > HIDDEN_FILE_MAX;
    if (size >= 0 && total != size && !(tooLong && size > HIDDEN_FILE_MAX))
        failed = 1;
    if (close(fd) < 0)
        failed = 1;
    if (failed) {
        free(data);
        return -1;
    }
    if (tooLong) { // a name cut at the end is another game's, or no game's
        while (total > 0 && data[total - 1] != '\n')
            total--;
    }
    if (total == 0) {
        free(data);
        data = NULL;
    }
    *buf = data;
    *len = total;
    return tooLong ? 2 : 1;
}

static void hiddenParse(hidden_list_t *list, const char *data, int len)
{
    char line[HIDDEN_NAME_MAX + 8];
    int at = 0;
    list->complete = 1;
    while (at < len) {
        int end = at;
        while (end < len && data[end] != '\n')
            end++;
        int n = end - at;
        while (n > 0 && data[at + n - 1] == '\r')
            n--;
        if (n > 0 && data[at] == '#') {
            // a comment, of any length (files edited on a PC may carry them)
        } else if (n >= (int)sizeof(line)) {
            list->complete = 0; // a name longer than any this writes: keep the file as it is
        } else {
            memcpy(line, data + at, n);
            line[n] = '\0';
            // "0<tab>name" or "1<tab>name"; a bare name is a PS2 game, '#' starts a comment
            if (line[0] != '\0' && line[0] != '#') {
                const bool tagged = (line[0] == '0' || line[0] == '1') && line[1] == '\t';
                const int ps1 = tagged && line[0] == '1';
                const char *name = tagged ? line + 2 : line;
                // A name listed twice is one entry: unhiding it must clear every line that hides it.
                if (name[0] != '\0' && hiddenFind(list, ps1, name) < 0 && !hiddenAppend(list, ps1, name))
                    list->complete = 0;
            }
        }
        at = end + 1;
    }
}

// (with the lock held) The source's list, read again when force is set or the prefix changed. On an I/O
// error the list already held is kept as it was and NULL comes back with *ioError set: a list that
// could not be read is never taken for an empty one, so a later write cannot drop what it held.
static hidden_list_t *hiddenLoad(item_list_t *source, int force, int *ioError = NULL)
{
    char prefix[160], path[200];
    hidden_list_t *list = &hiddenLists[source->mode];

    if (ioError != NULL)
        *ioError = 0;

    if (hiddenPrefix(source, prefix, sizeof(prefix)) == NULL) {
        hiddenClear(list);
        free(list->raw);
        list->raw = NULL;
        list->rawLen = 0;
        list->loaded = 0;
        return NULL;
    }
    const unsigned int stamp = gsOf(source)->listStamp(source);
    if (list->loaded && !force && !strcmp(list->prefix, prefix) && list->stamp == stamp)
        return list;

    snprintf(path, sizeof(path), "%s%s", prefix, HIDDEN_FILE);
    char *data = NULL;
    int len = 0;
    const int read = hiddenReadFile(path, &data, &len);
    list->lastReadFailed = read < 0;
    if (read < 0) {
        if (ioError != NULL)
            *ioError = 1;
        if (!list->loaded || strcmp(list->prefix, prefix) != 0 || list->stamp != stamp) {
            // Another device now (USB stick B in A's slot): A's names are not B's. Hold an empty list that
            // is never written back, until a reload reads B's file.
            hiddenClear(list);
            free(list->raw);
            list->raw = NULL;
            list->rawLen = 0;
            snprintf(list->prefix, sizeof(list->prefix), "%s", prefix);
            list->stamp = stamp;
            list->loaded = 1;
            list->complete = 0;
            list->readFailed = 1;
        }
        return NULL;
    }

    // Only a list the pages were built from can be out of date; a first read has nothing to differ from. Once
    // out of date they stay so until it is reported or they are built again: the manager can be left between
    // the read that finds an edit and the copy that reports it.
    const bool sameMount = list->loaded && !list->readFailed && !strcmp(list->prefix, prefix) && list->stamp == stamp;
    const bool sameBytes = list->rawLen == len && (len == 0 || memcmp(list->raw, data, len) == 0);
    list->changed = sameMount && (list->changed || !sameBytes);
    hiddenClear(list);
    free(list->raw);
    snprintf(list->prefix, sizeof(list->prefix), "%s", prefix);
    list->stamp = stamp;
    list->loaded = 1;
    list->readFailed = 0;
    list->complete = 1;
    list->raw = data;
    list->rawLen = len;
    if (data != NULL)
        hiddenParse(list, data, len);
    if (read == 2)
        list->complete = 0; // the rest of the file was not read
    return list;
}

static bool hiddenValid(const item_list_t *source)
{
    return source != NULL && source->mode >= 0 && source->mode < MODE_COUNT;
}

int hiddenHasPrefix(item_list_t *source)
{
    char prefix[160];
    return hiddenValid(source) && hiddenPrefix(source, prefix, sizeof(prefix)) != NULL;
}

int hiddenCachedCount(item_list_t *source)
{
    char prefix[160];
    if (!hiddenValid(source) || hiddenPrefix(source, prefix, sizeof(prefix)) == NULL)
        return -1;
    // The GUI asks this while building the Start Menu: never wait for a hidden.txt read or write the I/O
    // worker holds the lock for. Then the count it last left is the answer.
    HiddenPollLock lock;
    if (!lock.held)
        return hiddenPublished[source->mode];
    const hidden_list_t *list = &hiddenLists[source->mode];
    return (list->loaded && !list->readFailed && !strcmp(list->prefix, prefix)) ? list->count : -1;
}

int hiddenMountOf(item_list_t *source, hidden_mount_t *mount)
{
    if (!hiddenValid(source) || hiddenPrefix(source, mount->prefix, sizeof(mount->prefix)) == NULL)
        return 0;
    mount->stamp = gsOf(source)->listStamp(source);
    mount->generation = bdmGetGeneration();
    mount->volume = strncmp(mount->prefix, "mass", 4) ? 0 : bdmModeVolumeId(source->mode);
    return 1;
}

int hiddenMountIs(item_list_t *source, const hidden_mount_t *mount)
{
    hidden_mount_t now;
    if (!hiddenMountOf(source, &now) || strcmp(now.prefix, mount->prefix) != 0 || now.stamp != mount->stamp)
        return 0;
    // On BDM no device came or went since, and the row's list was built in that generation: rows of stick A still
    // shown after B took its slot carry A's build.
    return strncmp(now.prefix, "mass", 4) != 0 || (now.generation == mount->generation && mount->stamp == mount->generation);
}

void hiddenReload(item_list_t *source)
{
    if (!hiddenValid(source))
        return;
    raii::SemaLock lock(hiddenSema);
    HiddenPublishOnExit publish{source->mode};
    hiddenLoad(source, 1);
    hiddenLists[source->mode].changed = 0; // the caller builds the page from the list held now
}

int hiddenHas(item_list_t *source, int ps1, const char *name)
{
    if (!hiddenValid(source) || name == NULL || name[0] == '\0')
        return 0;
    raii::SemaLock lock(hiddenSema);
    HiddenPublishOnExit publish{source->mode};
    hidden_list_t *list = hiddenLoad(source, 0);
    return list != NULL && hiddenFind(list, ps1, name) >= 0;
}

int hiddenLookup(item_list_t *source, int ps1, const char *name)
{
    if (!hiddenValid(source) || name == NULL || name[0] == '\0')
        return 0;
    raii::SemaLock lock(hiddenSema);
    HiddenPublishOnExit publish {source->mode};
    // Someone is asking now: a list whose last read failed is read again. The device may answer this time, and
    // if it does not, the names an earlier read left are no answer for what the file holds.
    int ioError = 0;
    const hidden_list_t *list = hiddenLoad(source, hiddenLists[source->mode].lastReadFailed, &ioError);
    if (list == NULL)
        return ioError ? -1 : 0;
    return hiddenFind(list, ps1, name) >= 0;
}

// One open and one write, in place (as the Favourites file: no .new copy beside it). len 0 removes the file.
static int hiddenWriteImage(const char *path, const char *image, int len)
{
    if (len == 0) {
        errno = 0;
        int fd = open(path, O_RDONLY);
        if (fd < 0)
            return hiddenOpenFailureIsAbsent(path, errno) ? 1 : 0; // a card that did not answer is no proof
        close(fd);
        return unlink(path) == 0;
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return 0;
    int written = 0;
    while (written < len) {
        int count = write(fd, image + written, len - written);
        if (count <= 0 || count > len - written)
            break;
        written += count;
    }
    const int closed = close(fd);
    return written == len && closed >= 0;
}

// Writes len bytes at the start of the open file and cuts the file there when it was longer, all through the handle:
// on the device it was opened on, whatever the path names by now. 1 done; 0 not, and the file may hold part of each.
// A driver without the cut (BDM_IOCTL_TRUNCATE) still writes a list that is not shorter.
static int hiddenPutInPlace(int fd, const char *bytes, int len)
{
    const off_t size = lseek(fd, 0, SEEK_END);
    if (size < 0 || lseek(fd, 0, SEEK_SET) != 0)
        return 0;
    int written = 0;
    while (written < len) {
        int count = write(fd, bytes + written, len - written);
        if (count <= 0 || count > len - written)
            return 0;
        written += count;
    }
    return len >= size || fileXioIoctl2(ps2sdk_get_iop_fd(fd), BDM_IOCTL_TRUNCATE, NULL, 0, NULL, 0) == BDM_IOCTL_TRUNCATE;
}

// hidden.txt on a BDM device. A swap that comes after the last look but before the IOP serves the open (one that
// waits its turn behind another device's read) would put the open on the other stick, and an open that cuts the file
// would cut that stick's list. So the file is opened without being cut, the device is looked at once the open has
// returned, and only then is anything written: through that handle, which cuts the file to length too. bdm's thread
// reports a stick's removal when it next runs, and a new stick is plugged in, enumerated and then mounted by that
// thread; IOP-to-EE packets arrive in order, so an open that met the new stick returns behind that report, with the
// generation already moved. Only a thread held off for the whole swap mounts the new stick before it reports the old
// one, so the handle is also asked which volume it was opened on: the one the slot was identified as when the rows were
// read, or nothing is written. FatFs refuses a handle whose volume is gone, so what is written after that answer goes
// to no other stick. Nothing after the look goes by path: an emptied list leaves the file empty, as removing it would
// go by path. A file is made only for a list with names in it, after a look of its own, and never over one that stands
// there by then (O_EXCL): a stick swapped in after that look is at most left an empty file, no list. With no file and
// no names there is nothing to write, but a list read from a file that held anything is not taken as saved once that
// file is gone: no handle says which stick answers there.
// 1 written; 0 not, the bytes the file held put back while the device answers; HIDDEN_DEVICE_CHANGED nothing written.
static int hiddenWriteBound(item_list_t *source, const hidden_mount_t *mount, const char *path, const char *image,
                            int len, const char *old, int oldLen)
{
    errno = 0;
    int fd = open(path, O_WRONLY);
    const bool absent = fd < 0 && hiddenOpenFailureIsAbsent(path, errno);
    if (absent && len > 0 && hiddenMountIs(source, mount))
        fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (!hiddenMountIs(source, mount)) {
        if (fd >= 0)
            close(fd);
        return HIDDEN_DEVICE_CHANGED;
    }
    if (fd < 0) {
        if (!absent || len > 0)
            return 0;
        return oldLen == 0 ? 1 : HIDDEN_DEVICE_CHANGED; // no names and no file: done, unless it was read from one
    }
    // Unknown is no proof, not even against unknown.
    if (mount->volume == 0 || bdmFileVolumeId(fd) != mount->volume) {
        close(fd);
        return HIDDEN_DEVICE_CHANGED;
    }
    int ok = hiddenPutInPlace(fd, image, len);
    if (!ok) // through the handle, so to this device's file even if another device came or went meanwhile
        (void)hiddenPutInPlace(fd, old, oldLen);
    if (close(fd) < 0)
        ok = 0;
    return ok;
}

// Writes the list. The whole file is built in memory first, so running out of memory leaves the file
// untouched. 1 saved, 0 not, HIDDEN_DEVICE_CHANGED nothing touched: the list was read from the mount the change was
// made for, and a slow device gives a swap time to happen between that read and this write. On BDM the write goes
// through a handle the device is looked at behind, which says it is on the volume the rows were read from
// (hiddenWriteBound). Elsewhere no swap is told apart: the file is opened cut, and a write or close that fails puts
// back the bytes the file held (list->raw), as a restart would otherwise read a short or empty list.
static int hiddenSave(item_list_t *source, hidden_list_t *list, const hidden_mount_t *mount)
{
    char path[200];
    snprintf(path, sizeof(path), "%s%s", list->prefix, HIDDEN_FILE);

    int len = 0;
    for (int i = 0; i < list->count; i++)
        len += 3 + (int)strlen(list->names[i]);
    char *image = len > 0 ? static_cast<char *>(malloc(len + 1)) : NULL;
    if (len > 0 && image == NULL)
        return 0;
    int at = 0;
    for (int i = 0; i < list->count; i++)
        at += snprintf(image + at, len + 1 - at, "%d\t%s\n", list->ps1[i] ? 1 : 0, list->names[i]);

    if (!hiddenMountIs(source, mount)) {
        free(image);
        return HIDDEN_DEVICE_CHANGED;
    }
    if (!strncmp(list->prefix, "mass", 4)) {
        const int wrote = hiddenWriteBound(source, mount, path, image, len, list->raw, list->rawLen);
        if (wrote != 1) {
            free(image);
            return wrote;
        }
    } else if (!hiddenWriteImage(path, image, len)) {
        if (hiddenMountIs(source, mount))
            hiddenWriteImage(path, list->raw, list->rawLen);
        free(image);
        return 0;
    }
    free(list->raw);
    list->raw = image;
    list->rawLen = len;
    return 1;
}

int hiddenReadFresh(item_list_t *source)
{
    if (!hiddenValid(source))
        return -1;
    raii::SemaLock lock(hiddenSema);
    HiddenPublishOnExit publish{source->mode};
    int ioError = 0;
    if (hiddenLoad(source, 1, &ioError) == NULL)
        return ioError ? -2 : -1;
    return 0;
}

int hiddenCopyEntries(item_list_t *source, hidden_entry_t *out, int maxCount, int *changed)
{
    if (changed != NULL)
        *changed = 0;
    if (!hiddenValid(source))
        return -1;
    // Never reads the device and never waits for the lock: hiddenReadFresh (the I/O worker) has just read it,
    // and an SMB share that stops answering must not hold the menu. A list not read for this mount since then
    // is not offered, nor one the worker holds now.
    char prefix[160];
    if (hiddenPrefix(source, prefix, sizeof(prefix)) == NULL)
        return -1;
    HiddenPollLock lock;
    if (!lock.held)
        return -2;
    hidden_list_t *list = &hiddenLists[source->mode];
    if (!list->loaded || strcmp(list->prefix, prefix) != 0 || list->stamp != gsOf(source)->listStamp(source) ||
        list->lastReadFailed)
        return -2;
    if (changed != NULL)
        *changed = list->changed;
    list->changed = 0; // reported once: the caller rebuilds the pages
    if (!list->complete)
        return -3; // more names than this keeps, or one too long: the manager leaves the device out
    int n = list->count;
    if (out == NULL || maxCount <= 0)
        return n;
    if (n > maxCount)
        n = maxCount;
    for (int i = 0; i < n; i++) {
        out[i].ps1 = list->ps1[i];
        out[i].hidden = 1;
        snprintf(out[i].name, sizeof(out[i].name), "%s", list->names[i]);
    }
    return n;
}

int hiddenApplyChanges(item_list_t *source, const hidden_entry_t *changes, int count, const hidden_mount_t *mount)
{
    if (!hiddenValid(source))
        return -1;
    if (changes == NULL || count <= 0)
        return 1;

    raii::SemaLock lock(hiddenSema);
    HiddenPublishOnExit publish{source->mode};
    int ioError = 0;
    hidden_list_t *list = hiddenLoad(source, 1, &ioError);
    if (list == NULL)
        return ioError ? 0 : -1;
    if (!list->complete)
        return 0; // writing it back would drop the names this could not keep

    const int origCount = list->count;
    char **origNames = origCount > 0 ? static_cast<char **>(malloc((size_t)origCount * sizeof(char *))) : NULL;
    unsigned char *origPs1 = origCount > 0 ? static_cast<unsigned char *>(malloc((size_t)origCount)) : NULL;
    if (origCount > 0 && (origNames == NULL || origPs1 == NULL)) {
        free(origNames);
        free(origPs1);
        return 0;
    }
    for (int i = 0; i < origCount; i++) {
        origNames[i] = list->names[i];
        origPs1[i] = list->ps1[i];
    }

    auto pointerInOrig = [origNames, origCount](const char *ptr) -> bool {
        for (int k = 0; k < origCount; k++)
            if (origNames[k] == ptr)
                return true;
        return false;
    };

    // Removals first, then additions: the final list is what must fit in HIDDEN_MAX, so a full list can
    // swap one hidden game for another in one save.
    int ok = 1;
    for (int pass = 0; pass < 2 && ok; pass++) {
        for (int i = 0; i < count && ok; i++) {
            if (changes[i].name[0] == '\0' || (changes[i].hidden != 0) != (pass == 1))
                continue;
            int at = hiddenFind(list, changes[i].ps1, changes[i].name);
            if (changes[i].hidden) {
                if (at < 0 && !hiddenAppend(list, changes[i].ps1, changes[i].name))
                    ok = 0;
            } else if (at >= 0) {
                // A name this batch appended has no owner once removed: neither rollback nor the success
                // sweep below would see it again.
                if (!pointerInOrig(list->names[at]))
                    free(list->names[at]);
                for (int j = at; j + 1 < list->count; j++) {
                    list->names[j] = list->names[j + 1];
                    list->ps1[j] = list->ps1[j + 1];
                }
                list->count--;
            }
        }
    }

    if (ok)
        ok = hiddenSave(source, list, mount);

    if (ok > 0) {
        for (int i = 0; i < origCount; i++) {
            bool kept = false;
            for (int j = 0; j < list->count; j++) {
                if (list->names[j] == origNames[i]) {
                    kept = true;
                    break;
                }
            }
            if (!kept)
                free(origNames[i]);
        }
    } else {
        for (int j = 0; j < list->count; j++) {
            if (!pointerInOrig(list->names[j]))
                free(list->names[j]);
        }
        for (int i = 0; i < origCount; i++) {
            list->names[i] = origNames[i];
            list->ps1[i] = origPs1[i];
        }
        list->count = origCount;
    }

    free(origNames);
    free(origPs1);
    return ok;
}

int hiddenSet(item_list_t *source, int ps1, const char *name, int hide, const hidden_mount_t *mount)
{
    char copy[HIDDEN_NAME_MAX];
    int result;

    if (!hiddenValid(source) || name == NULL || name[0] == '\0')
        return -1;
    if (strlen(name) >= sizeof(copy))
        return 0; // a longer name could not be found again to unhide it
    snprintf(copy, sizeof(copy), "%s", name); // name may be a row of the page the refresh rebuilds
    raii::SemaLock lock(hiddenSema);
    HiddenPublishOnExit publish{source->mode};
    int ioError = 0;
    hidden_list_t *list = hiddenLoad(source, 1, &ioError);
    if (list == NULL) {
        result = ioError ? 0 : -1;
    } else if (!list->complete) {
        result = 0; // writing it back would drop the names this could not keep
    } else {
        int at = hiddenFind(list, ps1, copy);
        if (hide ? at >= 0 : at < 0) {
            result = 1; // already as asked
        } else if (hide) {
            result = hiddenAppend(list, ps1, copy) ? hiddenSave(source, list, mount) : 0;
            if (result <= 0 && hiddenFind(list, ps1, copy) >= 0) {
                free(list->names[--list->count]); // not saved: not hidden
            }
        } else {
            char *gone = list->names[at];
            unsigned char gonePs1 = list->ps1[at];
            for (int i = at; i + 1 < list->count; i++) {
                list->names[i] = list->names[i + 1];
                list->ps1[i] = list->ps1[i + 1];
            }
            list->count--;
            result = hiddenSave(source, list, mount);
            if (result > 0) {
                free(gone);
            } else { // not saved: still hidden
                for (int i = list->count; i > at; i--) {
                    list->names[i] = list->names[i - 1];
                    list->ps1[i] = list->ps1[i - 1];
                }
                list->names[at] = gone;
                list->ps1[at] = gonePs1;
                list->count++;
            }
        }
    }
    return result;
}

// ---- Delete everything ----

static void gmAdd(gm_delete_plan_t *plan, int what, const char *dir, char sep, const char *name)
{
    if (plan->count >= GM_MAX_FILES)
        return;
    if (snprintf(plan->files[plan->count].path, sizeof(plan->files[0].path), "%s%c%s", dir, sep, name) >=
        (int)sizeof(plan->files[0].path))
        return;
    plan->files[plan->count++].what = what;
    if (what == GM_FILE_CFG)
        plan->cfg++;
    else if (what == GM_FILE_ART)
        plan->art++;
    else
        plan->cht++;
}

static int gmIsArt(const char *name, const char *startup)
{
    static const char *const exts[] = {".png", ".jpg", ".jpeg"};
    size_t n = strlen(startup), len = strlen(name);
    if (len <= n + 1 || strncasecmp(name, startup, n) != 0 || name[n] != '_')
        return 0;
    for (unsigned int i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        size_t e = strlen(exts[i]);
        if (len > n + 1 + e && !strcasecmp(name + len - e, exts[i]))
            return 1;
    }
    return 0;
}

// Any letter case, as the art index and the cheat loader find them. A folder that cannot be listed
// falls back to the names OPL itself looks for.
static void gmCollect(gm_delete_plan_t *plan, const char *dir, char sep, const char *startup, int what)
{
    char want[160];
    DIR *d = opendir(dir);
    if (d == NULL) {
        const char *colon = strchr(dir, ':');
        char alt[200];
        if (colon != NULL && colon[1] != '\0' && colon[1] != '/' && colon[1] != '\\' &&
            snprintf(alt, sizeof(alt), "%.*s/%s", (int)(colon - dir) + 1, dir, colon + 1) < (int)sizeof(alt))
            d = opendir(alt); // "mass0:ART" is listed as "mass0:/ART" (see artindex.cpp)
    }
    if (what != GM_FILE_ART)
        snprintf(want, sizeof(want), "%s.%s", startup, what == GM_FILE_CFG ? "cfg" : "cht");
    if (d != NULL) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (what == GM_FILE_ART ? gmIsArt(e->d_name, startup) : !strcasecmp(e->d_name, want))
                gmAdd(plan, what, dir, sep, e->d_name);
        }
        closedir(d);
        return;
    }

    static const char *const art[] = {"COV", "COV2", "ICO", "LAB", "LGO", "BG", "SCR", "SCR2", "BG_00", "SCR_00", "SCR_01"};
    static const char *const artExt[] = {"png", "jpg", "jpeg"};
    char path[256];
    if (what != GM_FILE_ART) {
        const char *const ext[] = {what == GM_FILE_CFG ? "cfg" : "cht", what == GM_FILE_CFG ? NULL : "CHT"};
        for (int k = 0; k < 2 && ext[k] != NULL; k++) {
            snprintf(want, sizeof(want), "%s.%s", startup, ext[k]);
            snprintf(path, sizeof(path), "%s%c%s", dir, sep, want);
            int fd = open(path, O_RDONLY);
            if (fd >= 0) {
                close(fd);
                gmAdd(plan, what, dir, sep, want);
            }
        }
        return;
    }
    for (unsigned int i = 0; i < sizeof(art) / sizeof(art[0]); i++)
        for (unsigned int k = 0; k < sizeof(artExt) / sizeof(artExt[0]); k++) {
            snprintf(want, sizeof(want), "%s_%s.%s", startup, art[i], artExt[k]);
            snprintf(path, sizeof(path), "%s%c%s", dir, sep, want);
            int fd = open(path, O_RDONLY);
            if (fd >= 0) {
                close(fd);
                gmAdd(plan, what, dir, sep, want);
            }
        }
}

int gmPlanDelete(item_list_t *support, int id, gm_delete_plan_t *plan)
{
    static const char *const dirs[] = {"CFG", "ART", "CHT"};
    char dir[200];

    memset(plan, 0, sizeof(*plan));
    if (support == NULL || support->source == NULL || support->mode == HDD_MODE || support->mode == FAV_MODE)
        return 0;
    GameSource *gs = gsOf(support);
    if (!gs->hasDelete() || !gs->hasGame() || !gs->hasPrefix())
        return 0;
    base_game_info_t *game = static_cast<base_game_info_t *>(gs->game(support, id));
    const char *prefix = gs->prefix(support);
    if (game == NULL || game->format == GAME_FORMAT_FOLDER || game->startup[0] == '\0' || game->parts <= 0 ||
        prefix == NULL || prefix[0] == '\0')
        return 0;
    plan->parts = game->parts;

    int count = gs->count(support);
    for (int i = 0; i < count && !plan->shared; i++) {
        const char *startup = i != id ? gs->startup(support, i) : NULL;
        plan->shared = startup != NULL && !strcmp(startup, game->startup);
    }
    if (plan->shared)
        return 1; // another copy keeps the CFG, art and cheats

    char sep = support->mode == ETH_MODE ? '\\' : '/';
    for (int what = GM_FILE_CFG; what <= GM_FILE_CHT; what++) {
        snprintf(dir, sizeof(dir), "%s%s", prefix, dirs[what]);
        gmCollect(plan, dir, sep, game->startup, what);
    }
    return 1;
}

int gmDeleteExtras(const gm_delete_plan_t *plan)
{
    int failed = 0;
    for (int i = 0; i < plan->count; i++)
        failed += unlink(plan->files[i].path) != 0;
    return failed;
}
