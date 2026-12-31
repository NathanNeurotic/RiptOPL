/*
  Licenced under Academic Free License version 3.0
  Review Open PS2 Loader README & LICENSE files for further details.
*/

// File Manager file operations, after RIPPS2's Memory Files browser (akilluminati47/RIPPS2, ripps2files.c,
// builds 91-125). Plain file I/O only, so the host test runs it on a real folder; the dialog is ui/guifilemgr.cpp.
//
// Kept from RIPPS2's hardware findings:
// - A memory card is opened and made in mcman's own form, "mc0:SAVE/FILE" (no slash after the colon).
// - The first access after a card is detected answers "changed card"; asking again is how every PS2 program
//   deals with it, so card opens and folder makes are tried up to four times.
// - Whether something is there is found by opening it, not stat(): on a card stat() says yes for a path that
//   is not there.
// - A write may take only part of a block; the rest goes again, and a write that takes nothing means full.
// - A copied file is read back for its size before it counts, and removed if it is short.
// - Sizes are 64-bit (a file over 2 GB failed its own size check), and a file over 4 GB is refused before it
//   starts on a FAT drive.
//
// Different from RIPPS2: a name already in the target folder is refused instead of merged or replaced, so a
// paste never changes a file that was there; a move removes its source only once the whole copy is made; a
// folder is never copied or moved into itself.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>

#ifndef FILEMGR_HOST_TEST
#include <libmc.h>
#include <delaythread.h>
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>                  // fileXioDevctl: a BDM drive's format and free space
#include "modules/vmc/genvmc/vmc_alloc.h" // BDM_DEVCTL_VOLINFO, shared with the driver
#include "include/util.h"
#else
int syncPfs(const char *path);
#endif

#include "include/filemgr.h"
#include "include/seek64.h"

#define FM_PATH 320
#define FM_BUF  (64 * 1024)

static int fmErr;
static unsigned long long fmDone, fmTotal; // a copy's progress
static fm_progress_t fmProgress;

int fmError(void)
{
    return fmErr;
}

static int fmFail(int err)
{
    fmErr = err;
    return 0;
}

static void fmPause(void)
{
#ifndef FILEMGR_HOST_TEST
    DelayThread(50 * 1000);
#endif
}

static long long fmSeekEnd(int fd)
{
    long long size = seekAny64(fd, 0, SEEK_END);
    seekAny64(fd, 0, SEEK_SET);
    return size;
}

// The length by reading to the end, for a device that cannot seek there (mmceman answers 0 or less)
static long long fmReadLength(int fd, unsigned char *buf)
{
    long long size = 0;
    int r;
    while ((r = read(fd, buf, FM_BUF)) > 0)
        size += r;
    return r < 0 ? -1 : size;
}

static int fmIsMc(const char *path)
{
    return !strncmp(path, "mc", 2) && (path[2] == '0' || path[2] == '1') && path[3] == ':';
}

// mcman's own form of a card path: "mc0:/A/B" -> "mc0:A/B"; every other path as it is
static const char *fmDevPath(const char *path, char *buf, int size)
{
    if (fmIsMc(path) && path[4] == '/' && path[5] != '\0') {
        snprintf(buf, size, "%.4s%s", path, path + 5);
        return buf;
    }
    return path;
}

char fmSep(const char *path)
{
    return !strncmp(path, "smb", 3) ? '\\' : '/';
}

int fmJoin(char *out, int size, const char *dir, const char *name)
{
    int n = strlen(dir), r;
    char sep = fmSep(dir);

    if (n > 0 && (dir[n - 1] == '/' || dir[n - 1] == '\\' || dir[n - 1] == ':'))
        r = snprintf(out, size, "%s%s", dir, name);
    else
        r = snprintf(out, size, "%s%c%s", dir, sep, name);
    return r >= 0 && r < size;
}

int fmParent(char *out, int size, const char *path)
{
    const char *colon = strchr(path, ':'), *rest, *last = NULL, *p;
    int lead, end, n;

    rest = colon != NULL ? colon + 1 : path; // a path with no device (the host test's) has "/" for its root
    lead = (*rest == '/' || *rest == '\\');  // "mass0:/A" has one, "smb0:A" may not
    end = strlen(path);
    while (end > (int)(rest - path) + lead && (path[end - 1] == '/' || path[end - 1] == '\\'))
        end--; // "mass0:/A/" is "mass0:/A"
    if (end <= (int)(rest - path) + lead)
        return 0; // already the device root
    for (p = rest + lead; p < path + end; p++)
        if (*p == '/' || *p == '\\')
            last = p;
    n = last != NULL ? (int)(last - path) : (int)(rest - path) + lead; // the root keeps its separator
    if (n + 2 > size)
        return 0;
    memcpy(out, path, n);
    out[n] = '\0';
    if (last == NULL && !lead && fmIsMc(path)) // a card root is "mc0:/"
        strcat(out, "/");
    return 1;
}

const char *fmBaseName(const char *path)
{
    const char *p, *base = path;
    for (p = path; *p != '\0'; p++)
        if ((*p == '/' || *p == '\\' || *p == ':') && p[1] != '\0')
            base = p + 1;
    return base;
}

int fmNameOk(const char *name)
{
    int n = strlen(name);
    if (n < 1 || n >= FM_NAME || !strcmp(name, ".") || !strcmp(name, ".."))
        return 0;
    return strpbrk(name, "/\\:") == NULL;
}

int fmExists(const char *path)
{
    char buf[FM_PATH];
    const char *p = fmDevPath(path, buf, sizeof(buf));
    int fd = open(p, O_RDONLY);
    DIR *d;

    if (fd >= 0) {
        close(fd);
        return 1;
    }
    if (p != path && (fd = open(path, O_RDONLY)) >= 0) {
        close(fd);
        return 1;
    }
    if ((d = opendir(path)) != NULL) {
        closedir(d);
        return 1;
    }
    return 0;
}

static int fmIsDir(const char *dir, const char *name, unsigned long long *size)
{
    char path[FM_PATH];
    struct stat st;

    *size = 0;
    if (!fmJoin(path, sizeof(path), dir, name))
        return 0;
    if (stat(path, &st) == 0) {
        if (S_ISDIR(st.st_mode))
            return 1;
        *size = (unsigned long long)st.st_size;
        return 0;
    }
    return 0;
}

static int fmCompare(const void *a, const void *b)
{
    const fm_entry_t *x = (const fm_entry_t *)a, *y = (const fm_entry_t *)b;
    if (x->isDir != y->isDir)
        return x->isDir ? -1 : 1;
    return strcasecmp(x->name, y->name);
}

// The browser can display a bounded prefix. Recursive operations need the
// whole directory: grow in place instead of reopening and restatting each prefix.
static int fmReadEntries(const char *dir, fm_entry_t **entries, int capacity, int recursive)
{
    DIR *d = opendir(dir);
    int n = 0, error = 0;

    if (d == NULL)
        return -2;
    while (recursive || n < capacity) {
        errno = 0;
        struct dirent *de = readdir(d);
        if (de == NULL) {
            if (errno != 0)
                error = -2;
            break;
        }
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        if (!de->d_name[0] || strlen(de->d_name) >= FM_NAME) {
            if (!recursive)
                continue;
            error = -2; // a move must never drop an unrepresentable child
            break;
        }
        if (n == capacity) {
            if (capacity >= 65536) {
                error = -1;
                break;
            }
            int next = capacity ? capacity * 2 : 64;
            fm_entry_t *grown = (fm_entry_t *)realloc(*entries, next * sizeof(fm_entry_t));
            if (grown == NULL) {
                error = -1;
                break;
            }
            *entries = grown;
            capacity = next;
        }
        fm_entry_t *entry = &(*entries)[n++];
        strcpy(entry->name, de->d_name);
        entry->isDir = fmIsDir(dir, de->d_name, &entry->size);
#ifdef DT_DIR
        if (!entry->isDir && entry->size == 0 && de->d_type == DT_DIR)
            entry->isDir = 1;
#endif
    }
    if (closedir(d) < 0)
        return -2;
    return error ? error : n;
}

int fmList(const char *dir, fm_entry_t *out, int max)
{
    int n = fmReadEntries(dir, &out, max, 0);
    if (n < 0)
        return -1;
    if (n > 1)
        qsort(out, n, sizeof(out[0]), fmCompare);
    return n;
}

// Only the browser needs sorting. A failed walk never publishes a partial list.
static fm_entry_t *fmChildren(const char *dir, int *count)
{
    fm_entry_t *list = NULL;
    *count = fmReadEntries(dir, &list, 0, 1);
    if (*count < 0) {
        free(list);
        return NULL;
    }
    return list;
}

static unsigned long long fmTreeWalk(const char *path, int isDir, int depth, int *files)
{
    struct stat st;
    char child[FM_PATH];
    unsigned long long total = 0;
    fm_entry_t *kids;
    int n, i;

    if (!isDir) {
        (*files)++;
        return stat(path, &st) == 0 ? (unsigned long long)st.st_size : 0;
    }
    if (depth > FM_DEPTH || (kids = fmChildren(path, &n)) == NULL)
        return 0;
    for (i = 0; i < n; i++) {
        if (!fmJoin(child, sizeof(child), path, kids[i].name))
            continue;
        if (kids[i].isDir)
            total += fmTreeWalk(child, 1, depth + 1, files);
        else {
            (*files)++;
            total += kids[i].size;
        }
    }
    free(kids);
    return total;
}

unsigned long long fmTreeSize(const char *path, int isDir, int *count)
{
    int files = 0;
    unsigned long long total = fmTreeWalk(path, isDir, 0, &files);
    if (count != NULL)
        *count = files;
    return total;
}

// Below 16 MiB, skip BDM_DEVCTL_VOLINFO: on a fresh exFAT USB mount, FatFs f_getfree() scans
// the entire allocation bitmap one 512-byte sector at a time over USB 1.1 (several seconds on
// multi-TB drives). Small writes report ENOSPC directly and fmCopyFile removes partial output.
#define FM_ROOM_CHECK_MIN_SIZE (16LL * 1024 * 1024)

// The drive's room for a file this big: a FAT drive takes nothing over 4 GB, and none takes more than it has
static int fmRoomFor(const char *dstDir, long long size)
{
#ifndef FILEMGR_HOST_TEST
    unsigned int o[4];
    char dev[16];
    int n;

    if (strncmp(dstDir, "mass", 4) != 0 || size < FM_ROOM_CHECK_MIN_SIZE)
        return 1;
    for (n = 0; dstDir[n] != '\0' && dstDir[n] != ':' && n < (int)sizeof(dev) - 2; n++)
        dev[n] = dstDir[n];
    dev[n++] = ':';
    dev[n] = '\0';
    memset(o, 0, sizeof(o));
    if (fileXioDevctl(dev, BDM_DEVCTL_VOLINFO, NULL, 0, o, sizeof(o)) != 0 || o[3] < 1 || o[3] > 4)
        return 1; // the driver does not say: let the write find out
    if (o[3] != 4 && size > 0xFFFFFFFFLL)
        return 0;
    if ((unsigned long long)o[0] * o[2] < (unsigned long long)size) // o[0]: free clusters, o[2]: cluster bytes, o[3]: FatFs fs_type
        return 0;
#else
    (void)dstDir;
    (void)size;
#endif
    return 1;
}

// Confirm a memory-card destination is absent before opening with O_TRUNC.
// Returns 1 if it exists, 0 only on confirmed ENOENT, or -1 if indeterminate.
static int fmMcCheckAbsent(const char *dst, const char *d)
{
    for (int tries = 0; tries < 4; tries++) {
        int absent = 1;
        // An ENOENT on one spelling cannot override a read error on the other.
        for (int form = 0; form < (d == dst ? 1 : 2); form++) {
            errno = 0;
            int fd = open(form ? dst : d, O_RDONLY);
            if (fd >= 0) {
                close(fd);
                return 1;
            }
            if (errno != ENOENT)
                absent = 0;
        }
        errno = 0;
        DIR *dir = opendir(dst);
        if (dir != NULL) {
            closedir(dir);
            return 1;
        }
        if (absent && (errno == ENOENT || errno == ENOTDIR))
            return 0;
        fmPause();
    }
    return -1;
}

static int fmRemove(const char *path, int isDir);

static int fmCopyFile(const char *src, const char *dst, unsigned char *buf)
{
    char sbuf[FM_PATH], dbuf[FM_PATH];
    const char *s = fmDevPath(src, sbuf, sizeof(sbuf)), *d = fmDevPath(dst, dbuf, sizeof(dbuf));
    int in = -1, out = -1, r, tries, ok = 1;
    unsigned long long copied = 0;
    long long size;

    for (tries = 0; tries < 4 && (in = open(s, O_RDONLY)) < 0 && fmIsMc(src); tries++) {
        if (s != src && (in = open(src, O_RDONLY)) >= 0)
            break;
        fmPause();
    }
    if (in < 0)
        return fmFail(FM_ERR_READ);
    size = fmSeekEnd(in);
    if (size == 0)
        size = -1; // empty, or a device that cannot seek to the end: the read decides
    if (!fmRoomFor(dst, size)) {
        close(in);
        return fmFail(FM_ERR_WRITE);
    }
    const char *openedDst = d;
    if (fmIsMc(dst)) {
        // mcman does not honor O_EXCL reliably; require confirmed absence before O_TRUNC.
        int present = fmMcCheckAbsent(dst, d);
        if (present != 0) {
            close(in);
            return fmFail(present > 0 ? FM_ERR_EXISTS : FM_ERR_WRITE);
        }
        for (tries = 0; tries < 4; tries++) {
            openedDst = ((tries & 1) && d != dst) ? dst : d;
            out = open(openedDst, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (out >= 0)
                break;
            fmPause();
        }
    } else {
        // O_EXCL: never onto something that is there (the caller checked; this closes the gap)
        out = open(d, O_WRONLY | O_CREAT | O_EXCL, 0666);
    }
    if (out < 0) {
        close(in);
        return fmFail(fmExists(dst) ? FM_ERR_EXISTS : FM_ERR_WRITE);
    }
    while ((r = read(in, buf, FM_BUF)) > 0) {
        int off = 0, w = 0;
        while (off < r && (w = write(out, buf + off, r - off)) > 0)
            off += w;
        if (off < r) {
            fmErr = FM_ERR_WRITE;
            ok = 0;
            break;
        }
        copied += (unsigned long long)r;
        fmDone += (unsigned long long)r;
        if (fmProgress != NULL)
            fmProgress(fmBaseName(src), fmDone, fmTotal);
    }
    if (r < 0) {
        fmErr = FM_ERR_READ;
        ok = 0;
    }
    if (close(out) < 0) {
        fmErr = FM_ERR_WRITE;
        ok = 0;
    }
    close(in);
    if (ok) { // read back for its size before it counts
        int chk = open(openedDst, O_RDONLY);
        // mcman may briefly refuse the first read after close. Verify before discarding the copy.
        for (tries = 1; chk < 0 && fmIsMc(dst) && tries < 4; tries++) {
            fmPause();
            chk = open(openedDst, O_RDONLY);
        }
        long long got = chk >= 0 ? fmSeekEnd(chk) : -1;
        if (chk >= 0 && got <= 0)
            got = fmReadLength(chk, buf);
        if (chk >= 0)
            close(chk);
        if (got < 0 || (unsigned long long)got != copied || (size >= 0 && copied != (unsigned long long)size)) {
            fmErr = FM_ERR_WRITE;
            ok = 0;
        }
    }
    if (!ok) {
        // Only this successful create owns the partial file. Keep the copy error across cleanup retries.
        int err = fmErr;
        fmRemove(openedDst, 0);
        fmErr = err;
    }
    return ok;
}

static int fmMkdirDev(const char *path)
{
    char buf[FM_PATH];
    const char *p = fmDevPath(path, buf, sizeof(buf));
    int tries;

    for (tries = 0; tries < 4; tries++) {
        if (mkdir(p, 0777) == 0)
            return 1;
        if (!fmIsMc(path))
            break;
        fmPause(); // "changed card": ask again
    }
    return 0;
}

static int fmDeleteTree(const char *path, int isDir, int depth);

static int fmCopyTree(const char *src, const char *dst, int isDir, int depth, unsigned char *buf)
{
    char s[FM_PATH], d[FM_PATH];
    fm_entry_t *kids;
    int n, i, ok = 1;

    if (!isDir)
        return fmCopyFile(src, dst, buf);
    if (depth > FM_DEPTH)
        return fmFail(FM_ERR_DEEP);
    if (!fmMkdirDev(dst))
        return fmFail(fmExists(dst) ? FM_ERR_EXISTS : FM_ERR_WRITE);
    kids = fmChildren(src, &n);
    if (n < 0)
        ok = fmFail(n == -1 ? FM_ERR_MEMORY : FM_ERR_READ);
    for (i = 0; i < n && ok; i++) {
        if (!fmJoin(s, sizeof(s), src, kids[i].name) || !fmJoin(d, sizeof(d), dst, kids[i].name))
            ok = fmFail(FM_ERR_NAME);
        else
            ok = fmCopyTree(s, d, kids[i].isDir, depth + 1, buf);
    }
    free(kids);
    // Only this successful top-level mkdir gives us a tree to roll back.
    // A failed probe followed by a refused create can mean the target was there all along.
    if (!ok && depth == 0) {
        int err = fmErr;
        fmDeleteTree(dst, 1, 0);
        fmErr = err;
    }
    return ok;
}

// 1 if dst is src or under it ("mass0:/A" and "mass0:/A/B", not "mass0:/AB")
static int fmUnder(const char *dst, const char *src)
{
    int n = strlen(src);
    if (strncasecmp(dst, src, n) != 0)
        return 0;
    return dst[n] == '\0' || dst[n] == '/' || dst[n] == '\\';
}

static int fmTarget(const char *src, int isDir, const char *dstDir, char *dst, int size)
{
    if (!fmJoin(dst, size, dstDir, fmBaseName(src)))
        return fmFail(FM_ERR_NAME);
    if (isDir && fmUnder(dst, src))
        return fmFail(FM_ERR_INSIDE);
    if (fmExists(dst))
        return fmFail(FM_ERR_EXISTS);
    return 1;
}

static int fmCopyTo(const char *src, int isDir, const char *dst, fm_progress_t progress)
{
    unsigned char *buf;
    int ok;

    if ((buf = (unsigned char *)malloc(FM_BUF)) == NULL)
        return fmFail(FM_ERR_MEMORY);
    fmDone = 0;
    fmTotal = fmTreeSize(src, isDir, NULL);
    fmProgress = progress;
    ok = fmCopyTree(src, dst, isDir, 0, buf);
    fmProgress = NULL;
    free(buf);
    if (ok && syncPfs(dst) < 0) { // a move removes its source next
        fmDeleteTree(dst, isDir, 0);
        ok = fmFail(FM_ERR_WRITE);
    }
    return ok;
}

int fmCopy(const char *src, int isDir, const char *dstDir, fm_progress_t progress)
{
    char dst[FM_PATH];

    fmErr = FM_OK;
    if (!fmTarget(src, isDir, dstDir, dst, sizeof(dst)))
        return 0;
    return fmCopyTo(src, isDir, dst, progress);
}

static int fmRemove(const char *path, int isDir)
{
    int tries;
    for (tries = 0; tries < 4; tries++) {
        if ((isDir ? rmdir(path) : remove(path)) == 0 && !fmExists(path))
            return 1;
        fmPause(); // a card can refuse a removal straight after the same files were read
    }
    return fmFail(FM_ERR_DELETE);
}

static int fmDeleteTree(const char *path, int isDir, int depth)
{
    char child[FM_PATH];
    fm_entry_t *kids;
    int n, i, ok = 1;

    if (!isDir)
        return fmRemove(path, 0);
    if (depth > FM_DEPTH)
        return fmFail(FM_ERR_DEEP);
    kids = fmChildren(path, &n);
    if (n < 0)
        return fmFail(n == -1 ? FM_ERR_MEMORY : FM_ERR_DELETE);
    for (i = 0; i < n; i++) {
        if (!fmJoin(child, sizeof(child), path, kids[i].name) || !fmDeleteTree(child, kids[i].isDir, depth + 1))
            ok = 0;
    }
    free(kids);
    return ok && fmRemove(path, 1);
}

int fmDelete(const char *path, int isDir)
{
    char parent[FM_PATH];

    fmErr = FM_OK;
    if (fmParent(parent, sizeof(parent), path) == 0)
        return fmFail(FM_ERR_NAME); // never a device root
    return fmDeleteTree(path, isDir, 0);
}

// Two paths on the same device ("mass0:" and "mass0:"), where a rename can move between folders
static int fmSameDevice(const char *a, const char *b)
{
    const char *ca = strchr(a, ':'), *cb = strchr(b, ':');
#ifdef FILEMGR_HOST_TEST
    if (ca == NULL && cb == NULL)
        return 1; // the host test's plain paths: one device
#endif
    return ca != NULL && cb != NULL && ca - a == cb - b && !strncasecmp(a, b, ca - a);
}

#ifndef FILEMGR_HOST_TEST
// A card entry is renamed through mcserv, as Launchstation does: the card's ioman device has no rename, so
// rename() fails there. The card is woken first, since the first access after it is detected answers
// "changed card". A rename is one short command: it never copies.
static int fmMcRename(const char *from, const char *to)
{
    sceMcTblGetDir info;
    const char *leaf = fmBaseName(to);
    int type = 0, ret = -1, port = from[2] - '0', tries, sub = -1;

    memset(&info, 0, sizeof(info));
    if (strlen(leaf) >= sizeof(info.EntryName))
        return 0;
    memcpy(info.EntryName, leaf, strlen(leaf));
    for (tries = 0; tries < 4; tries++) {
        if (mcGetInfo(port, 0, &type, NULL, NULL) >= 0)
            mcSync(0, NULL, &ret);
        sub = mcSetFileInfo(port, 0, from + 4, &info, 0x10 /* the name */);
        if (sub >= 0 && mcSync(0, NULL, &ret) > 0 && ret == 0)
            return 1;
        DelayThread(200 * 1000);
    }
    return 0;
}
#endif

static int fmRenameDev(const char *from, const char *to)
{
    char fbuf[FM_PATH], tbuf[FM_PATH];
#ifndef FILEMGR_HOST_TEST
    if (fmIsMc(from)) {
        char pf[FM_PATH], pt[FM_PATH];
        if (!fmParent(pf, sizeof(pf), from) || !fmParent(pt, sizeof(pt), to) || strcasecmp(pf, pt))
            return 0; // a card renames within a folder only; a move to another folder is a copy
        return fmMcRename(from, to) && fmExists(to) && (!strcasecmp(from, to) || !fmExists(from));
    }
#endif
    // On FAT and exFAT a rename that only changes the case still finds the old name: it is the same entry
    return rename(fmDevPath(from, fbuf, sizeof(fbuf)), fmDevPath(to, tbuf, sizeof(tbuf))) == 0 && fmExists(to) &&
           (!strcasecmp(from, to) || !fmExists(from));
}

// A move as a copy, then the source removed only once the whole copy is made; a failed copy is taken back
static int fmCopyThenDelete(const char *src, int isDir, const char *dst, fm_progress_t progress)
{
    if (!fmCopyTo(src, isDir, dst, progress))
        return 0;
    return fmDeleteTree(src, isDir, 0);
}

int fmMove(const char *src, int isDir, const char *dstDir, fm_progress_t progress)
{
    char dst[FM_PATH];

    fmErr = FM_OK;
    if (!fmTarget(src, isDir, dstDir, dst, sizeof(dst)))
        return 0;
    if (fmSameDevice(src, dst) && fmRenameDev(src, dst))
        return 1;
    return fmCopyThenDelete(src, isDir, dst, progress);
}

int fmRename(const char *path, const char *newName)
{
    char dir[FM_PATH], dst[FM_PATH];
    struct stat st;
    int isDir;

    fmErr = FM_OK;
    if (!fmNameOk(newName))
        return fmFail(FM_ERR_NAME);
    if (!fmParent(dir, sizeof(dir), path) || !fmJoin(dst, sizeof(dst), dir, newName))
        return fmFail(FM_ERR_NAME);
    if (!strcmp(fmBaseName(path), newName))
        return 1;
    if (fmExists(dst) && strcasecmp(fmBaseName(path), newName) != 0)
        return fmFail(FM_ERR_EXISTS);
    if (fmRenameDev(path, dst))
        return 1;
    if (fmIsMc(path))
        return fmFail(FM_ERR_WRITE); // a card is never copied to rename: that needs a second copy of the file
    // a device that cannot rename (or only a file): copy under the new name, then remove the old one
    isDir = stat(path, &st) == 0 && S_ISDIR(st.st_mode);
    if (fmExists(dst))
        return fmFail(FM_ERR_EXISTS); // only the case of the name changed and the device kept it
    return fmCopyThenDelete(path, isDir, dst, NULL);
}

int fmMakeDir(const char *dir, const char *name)
{
    char path[FM_PATH];

    fmErr = FM_OK;
    if (!fmNameOk(name) || !fmJoin(path, sizeof(path), dir, name))
        return fmFail(FM_ERR_NAME);
    if (fmExists(path))
        return fmFail(FM_ERR_EXISTS);
    if (!fmMkdirDev(path))
        return fmFail(FM_ERR_WRITE);
    return 1;
}

void fmSizeText(unsigned long long bytes, char *out, int size)
{
    unsigned long long kb = (bytes + 1023) / 1024;
    if (kb >= 1024ULL * 1024)
        snprintf(out, size, "%u.%u GB", (unsigned)(kb >> 20), (unsigned)((kb & ((1 << 20) - 1)) * 10 >> 20));
    else if (kb >= 1024)
        snprintf(out, size, "%u.%u MB", (unsigned)(kb >> 10), (unsigned)((kb & 1023) * 10 >> 10));
    else
        snprintf(out, size, "%u KB", (unsigned)kb);
}
