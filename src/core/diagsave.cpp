/*
  DIAG.TXT, ported from RIPPS2 build 115 (akilluminati47/RIPPS2, ripps2status.c). See include/diaglog.h; the log
  itself is platform/diaglog.cpp.
*/

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>

#include "include/opl.h"
#include "include/config.h"
#include "include/pad.h"
#include "include/diaglog.h"
#include "include/mmcesupport.h"

#define DIAG_SIZE       (16 * 1024) // as large as the ring, so a copy holds all of it
#define DIAG_BACKUP_MAX (DIAG_SIZE + 8192)

static int diagIsMcPath(const char *path)
{
    return path != NULL &&
           (path[0] == 'm' || path[0] == 'M') &&
           (path[1] == 'c' || path[1] == 'C') &&
           (path[2] == '0' || path[2] == '1') && path[3] == ':';
}

static int diagAltMcPath(const char *path, char *alt, int altSize)
{
    size_t len;
    if (!diagIsMcPath(path))
        return 0;
    len = strlen(path);
    if (path[4] == '/' && path[5] != '\0' && (int)len < altSize) {
        memcpy(alt, path, 4);
        memcpy(alt + 4, path + 5, len - 4);
        return 1;
    }
    if (path[4] != '/' && path[4] != '\0' && (int)len + 2 <= altSize) {
        memcpy(alt, path, 4);
        alt[4] = '/';
        memcpy(alt + 5, path + 4, len - 3);
        return 1;
    }
    return 0;
}

static int diagWriteAll(int fd, const char *buf, int len)
{
    int off = 0;
    if (len <= 0)
        return 1;
    while (off < len) {
        int w = (int)write(fd, buf + off, len - off);
        if (w <= 0)
            return 0;
        off += w;
    }
    return 1;
}

static int diagReadBackup(const char *path, const char *alt, char **outBuf, int *outLen)
{
    int rfd, cap = 4096, len = 0, r = 0;
    char *buf;
    *outBuf = NULL;
    *outLen = 0;
    if (!diagIsMcPath(path))
        return 0;
    errno = 0;
    rfd = open(path, O_RDONLY);
    if (rfd < 0) {
        int absent = errno == ENOENT;
        if (alt != NULL && alt[0] != '\0') {
            errno = 0;
            rfd = open(alt, O_RDONLY);
            absent = absent && errno == ENOENT;
        }
        if (rfd < 0)
            return absent ? 0 : -1;
    }
    buf = (char *)malloc(cap);
    if (buf == NULL) {
        close(rfd);
        return -1;
    }
    while ((r = (int)read(rfd, buf + len, cap - len)) > 0) {
        len += r;
        if (len == cap) {
            char *grown;
            if (cap >= DIAG_BACKUP_MAX) {
                char extra;
                r = read(rfd, &extra, 1) == 0 ? 0 : -1;
                break;
            }
            cap *= 2;
            if (cap > DIAG_BACKUP_MAX)
                cap = DIAG_BACKUP_MAX;
            grown = (char *)realloc(buf, cap);
            if (grown == NULL) {
                free(buf);
                close(rfd);
                return -1;
            }
            buf = grown;
        }
    }
    if (close(rfd) < 0 || r < 0) {
        free(buf);
        return -1;
    }
    *outBuf = buf;
    *outLen = len;
    return 1;
}

int diagSaveReport(const char *dir, char *path, int pathSize, int (*writeSummary)(int fd))
{
    static char copy[DIAG_SIZE];
    char head[400], altPath[300];
    const char *openPath = path;
    char *backup = NULL;
    int backupLen = 0, hadExisting = 0;
    u32 notReady = 0, empty = 0;
    int len, fd = -1, ok, wrapped = 0, headLen, tries;

    size_t dirLen;

    if (dir == NULL)
        dir = configGetHomePath(); // the settings folder; configGetDir() is only its device
    dirLen = strlen(dir);
    len = snprintf(path, pathSize, "%s%sDIAG.TXT", dir, dirLen == 0 || dir[dirLen - 1] == '/' || dir[dirLen - 1] == ':' ? "" : "/");
    if (len < 0 || len >= pathSize)
        return 0;
    len = diagCopy(copy, sizeof(copy), &wrapped);
    padGetFaultCounters(&notReady, &empty);
    snprintf(head, sizeof(head),
             "RiptOPL %s diagnostics, %d s after boot\r\n"
             "longest run of missed pad reads: %u polls; of empty reads: %u polls\r\n"
             "MMCE: Game ID %s\r\n%s\r\n\r\n",
             OPL_VERSION, (int)(clock() / CLOCKS_PER_SEC), (unsigned)notReady, (unsigned)empty, mmceGameIdModeLabel(gMMCEEnableGameID),
             wrapped ? "(the oldest lines have rolled out of the log)" : "");

    altPath[0] = '\0';
    (void)diagAltMcPath(path, altPath, sizeof(altPath));
    hadExisting = diagReadBackup(path, altPath, &backup, &backupLen);

    if (hadExisting < 0) {
        diagLog("diagSave: cannot back up %s", path);
        return 0;
    }
    for (tries = 0; tries < (diagIsMcPath(path) ? 3 : 1); tries++) {
        openPath = (tries == 1 && altPath[0] != '\0') ? altPath : path;
        fd = open(openPath, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd >= 0)
            break;
    }
    if (fd < 0) {
        int err = errno;
        free(backup);
        diagLog("diagSave: open %s failed (errno %d)", path, err);
        return 0;
    }

    headLen = (int)strlen(head);
    ok = diagWriteAll(fd, head, headLen) &&
         (writeSummary == NULL || writeSummary(fd)) &&
         diagWriteAll(fd, copy, len);
    if (close(fd) != 0)
        ok = 0;
    if (!ok) {
        int err = errno;
        if (backup != NULL) {
            int rfd = open(openPath, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (rfd >= 0) {
                int rok = diagWriteAll(rfd, backup, backupLen);
                if (close(rfd) != 0 || !rok)
                    unlink(openPath);
            }
        } else if (!hadExisting) {
            unlink(openPath);
        }
        diagLog("diagSave: write/close %s failed (errno %d)", openPath, err);
    }
    free(backup);
    return ok;
}

int diagSave(const char *dir, char *path, int pathSize)
{
    return diagSaveReport(dir, path, pathSize, NULL);
}

void diagSaveBeforeLaunch(void)
{
    char path[300];
    const char *dir = configGetDir();

    if (!gEnableDebug || dir == NULL || !strncmp(dir, "mc", 2) || !strncmp(dir, "mmce", 4))
        return;
    diagSave(NULL, path, sizeof(path));
}
