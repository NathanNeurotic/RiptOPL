/*
  Memory-card file writes (include/mcfile.h).
  Licenced under Academic Free License version 3.0
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#ifndef MCFILE_HOST_TEST
#include <delaythread.h>
#endif

#include "include/mcfile.h"

// Plain C on purpose: the host fixtures compile this file as C as well as C++.
enum {
    kMcfTries = 3,
    kMcfBackupMax = 64 * 1024, // larger files are not kept in RAM; a failure then only removes the new one
};

static void mcfPause(void)
{
#ifndef MCFILE_HOST_TEST
    DelayThread(50 * 1000); // a card that just changed state answers the next request
#endif
}

int mcfIsCardPath(const char *path)
{
    return path != NULL && (path[0] == 'm' || path[0] == 'M') && (path[1] == 'c' || path[1] == 'C') &&
           (path[2] == '0' || path[2] == '1') && path[3] == ':';
}

int mcfPort(const char *path)
{
    return mcfIsCardPath(path) ? path[2] - '0' : -1;
}

int mcfCardPresent(int port)
{
    if (port != 0 && port != 1)
        return 0;
    DIR *d = opendir(port ? "mc1:/" : "mc0:/");
    if (d == NULL)
        return 0;
    closedir(d);
    return 1;
}

int mcfOtherForm(const char *path, char *out, int outSize)
{
    if (!mcfIsCardPath(path) || path[4] == '\0')
        return 0;
    int n = (path[4] == '/') ? snprintf(out, outSize, "%.4s%s", path, path + 5) : snprintf(out, outSize, "%.4s/%s", path, path + 4);
    return n > 0 && n < outSize;
}

int mcfExists(const char *path)
{
    char other[256];
    const char *forms[2] = {path, mcfOtherForm(path, other, sizeof(other)) ? other : NULL};
    int unsure = 0;

    for (int i = 0; i < 2; i++) {
        if (forms[i] == NULL)
            continue;
        errno = 0;
        int fd = open(forms[i], O_RDONLY);
        if (fd >= 0) {
            close(fd);
            return 1;
        }
        if (errno != ENOENT)
            unsure = 1;
    }
    // A card path is absent for sure only when its card is there to say so. A card that lists proves the card
    // is there, not that the file is not: an open that failed some other way (EIO) stays unknown.
    if (mcfIsCardPath(path) && !mcfCardPresent(mcfPort(path)))
        return -1;
    return unsure ? -1 : 0;
}

int mcfOpenWrite(const char *path, int flags, char *opened, int openedSize)
{
    char other[256];
    const char *forms[2] = {path, mcfOtherForm(path, other, sizeof(other)) ? other : NULL};
    const int tries = mcfIsCardPath(path) ? kMcfTries : 1;

    flags &= ~O_EXCL; // mcman does not honour it; callers check mcfExists first
    for (int t = 0; t < tries; t++) {
        for (int i = 0; i < 2; i++) {
            if (forms[i] == NULL)
                continue;
            int fd = open(forms[i], flags, 0666);
            if (fd >= 0) {
                if (opened != NULL && openedSize > 0)
                    snprintf(opened, openedSize, "%s", forms[i]);
                return fd;
            }
        }
        if (t + 1 < tries)
            mcfPause();
    }
    return -1;
}

int mcfWriteAll(int fd, const void *buf, int len)
{
    const char *p = (const char *)buf;
    int off = 0;

    if (fd < 0 || len < 0 || (buf == NULL && len > 0))
        return 0;
    while (off < len) {
        int w = write(fd, p + off, len - off);
        if (w <= 0)
            return 0;
        off += w;
    }
    return 1;
}

int mcfEnsureDir(const char *path)
{
    char other[256];
    const char *forms[2] = {path, mcfOtherForm(path, other, sizeof(other)) ? other : NULL};

    for (int i = 0; i < 2; i++) {
        if (forms[i] == NULL)
            continue;
        DIR *d = opendir(forms[i]);
        if (d != NULL) {
            closedir(d);
            return 1;
        }
    }
    for (int i = 0; i < 2; i++)
        if (forms[i] != NULL && mkdir(forms[i], 0777) == 0)
            return 1;
    // A mkdir can fail because the folder appeared meanwhile: list it once more.
    DIR *d = opendir(path);
    if (d != NULL) {
        closedir(d);
        return 1;
    }
    return 0;
}

void mcfBackup(mcf_backup_t *b, const char *path)
{
    char other[256];
    const char *forms[2] = {path, mcfOtherForm(path, other, sizeof(other)) ? other : NULL};

    memset(b, 0, sizeof(*b));
    snprintf(b->path, sizeof(b->path), "%s", path);
    b->size = -1;
    b->usable = 1;
    int unsure = 0;
    for (int i = 0; i < 2; i++) {
        if (forms[i] == NULL)
            continue;
        errno = 0;
        int fd = open(forms[i], O_RDONLY);
        if (fd < 0) {
            if (errno != ENOENT)
                unsure = 1; // maybe there but unreadable: not proof of absence
            continue;
        }
        char *data = (char *)malloc(kMcfBackupMax);
        int size = 0, got = 0;
        while (data != NULL && size < kMcfBackupMax && (got = read(fd, data + size, kMcfBackupMax - size)) > 0)
            size += got;
        // Too big or unreadable: the old file cannot be put back, so a failed write leaves the card as it is.
        char extra;
        if (data == NULL || got < 0 || (size == kMcfBackupMax && read(fd, &extra, 1) > 0)) {
            free(data);
            b->usable = 0;
        } else {
            b->data = data;
            b->size = size;
        }
        close(fd);
        return;
    }
    // Only a clean "no such file" from every spelling makes a failed write safe to undo by removing the
    // path. An open that failed some other way (EIO, a busy card) may hide a file that must not be removed.
    if (unsure)
        b->usable = 0;
}

void mcfFinish(mcf_backup_t *b, int ok)
{
    if (!ok && b->usable) {
        if (b->size < 0) {
            char other[256];
            if (remove(b->path) != 0 && mcfOtherForm(b->path, other, sizeof(other)))
                remove(other);
        } else {
            int fd = mcfOpenWrite(b->path, O_WRONLY | O_CREAT | O_TRUNC, NULL, 0);
            if (fd >= 0) {
                mcfWriteAll(fd, b->data, b->size);
                close(fd);
            }
        }
    }
    free(b->data);
    b->data = NULL;
}

int mcfReplaceFile(const char *path, const void *buf, int len)
{
    mcf_backup_t backup;
    char opened[256];
    int ok = 0;

    if (path == NULL || len < 0 || (buf == NULL && len > 0))
        return -3;
    mcfBackup(&backup, path);
    int fd = mcfOpenWrite(path, O_WRONLY | O_CREAT | O_TRUNC, opened, sizeof(opened));
    if (fd >= 0) {
        ok = mcfWriteAll(fd, buf, len);
        if (close(fd) < 0)
            ok = 0;
    }
    if (!backup.usable && !ok && fd >= 0)
        remove(opened); // never leave a short file behind when the old one could not be kept anyway
    // No write was opened: nothing on the card changed, so there is nothing to roll back.
    mcfFinish(&backup, ok || fd < 0);
    return ok ? 0 : -3;
}
