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
#ifdef _EE
#include <delaythread.h>
#endif

#include "include/opl.h"
#include "include/config.h"
#include "include/pad.h"
#include "include/diaglog.h"
#include "include/mmcesupport.h"
#include "include/util.h"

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

static int diagSaveErr = 0;
static const char *diagSaveStage = NULL;

int diagLastSaveError(const char **stage)
{
    if (stage != NULL)
        *stage = diagSaveStage;
    return diagSaveErr;
}

static void diagMcPause(void)
{
#ifdef _EE
    DelayThread(50 * 1000);
#endif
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

static int diagReadBackup(const char *path, const char *alt, char **outBuf, int *outLen, int *outErr)
{
    int rfd = -1, cap = 4096, len = 0, r = 0, tries;
    int lastErr = 0;
    const int isMc = diagIsMcPath(path);
    char *buf;
    *outBuf = NULL;
    *outLen = 0;
    if (outErr != NULL)
        *outErr = 0;
    if (!isMc)
        return 0;
    for (tries = 0; tries < 4; tries++) {
        int absent = 1;
        lastErr = 0;
        errno = 0;
        rfd = open(path, O_RDONLY);
        if (rfd >= 0)
            break;
        if (errno != ENOENT) {
            absent = 0;
            lastErr = errno;
        }
        if (alt != NULL && alt[0] != '\0') {
            errno = 0;
            rfd = open(alt, O_RDONLY);
            if (rfd >= 0)
                break;
            if (errno != ENOENT) {
                absent = 0;
                if (lastErr == 0)
                    lastErr = errno;
            }
        }
        if (absent)
            return 0;
        if (tries + 1 < 4)
            diagMcPause();
    }
    if (rfd < 0) {
        if (outErr != NULL)
            *outErr = lastErr != 0 ? lastErr : EIO;
        return -1;
    }
    buf = (char *)malloc(cap);
    if (buf == NULL) {
        if (outErr != NULL)
            *outErr = ENOMEM;
        close(rfd);
        return -1;
    }
    errno = 0;
    while ((r = (int)read(rfd, buf + len, cap - len)) > 0) {
        len += r;
        if (len == cap) {
            char *grown;
            if (cap >= DIAG_BACKUP_MAX) {
                char extra;
                errno = 0;
                r = read(rfd, &extra, 1) == 0 ? 0 : -1;
                if (r < 0 && errno == 0)
                    errno = EFBIG;
                break;
            }
            cap *= 2;
            if (cap > DIAG_BACKUP_MAX)
                cap = DIAG_BACKUP_MAX;
            grown = (char *)realloc(buf, cap);
            if (grown == NULL) {
                if (outErr != NULL)
                    *outErr = ENOMEM;
                free(buf);
                close(rfd);
                return -1;
            }
            buf = grown;
        }
    }
    if (r < 0) {
        int err = errno;
        if (outErr != NULL)
            *outErr = err != 0 ? err : EIO;
        close(rfd);
        free(buf);
        return -1;
    }
    errno = 0;
    if (close(rfd) < 0) {
        int err = errno;
        if (outErr != NULL)
            *outErr = err != 0 ? err : EIO;
        free(buf);
        return -1;
    }
    *outBuf = buf;
    *outLen = len;
    return 1;
}

// Keep a boot snapshot at the front of the existing report buffer. Only the space it
// actually uses comes out of the recent log. The live ring stays at its full size.
static char report[DIAG_SIZE];
static int launchLen, bootLen;

void diagBootLaunch(const char *argv0, const char *directory)
{
    snprintf(report, sizeof(report), "Boot argv[0]: %.255s\r\nLaunch directory: %.255s\r\n",
             argv0 && *argv0 ? argv0 : "(missing)", *directory ? directory : "(unknown)");
    bootLen = launchLen = (int)strlen(report);
}

void diagBootSettings(int hybrid, const char *why, int loaded)
{
    const char *source = loaded ? configGetLoadHome() : NULL;
    snprintf(report + launchLen, sizeof(report) - launchLen,
             "HDD layout: %s\r\nBoot home reason: %s\r\nSettings home at boot: %s\r\n"
             "Master settings loaded from: %s\r\nMMCE Game ID at boot: %s\r\n\r\n",
             hybrid < 0 ? "not probed" : hybrid ? "APA + MBR hybrid" : "hybrid not detected",
             why, configGetHomePath(), source && *source ? source : "(none, using defaults)",
             mmceGameIdModeLabel(gMMCEEnableGameID));
    bootLen = (int)strlen(report);
}

int diagSaveReport(const char *dir, char *path, int pathSize, int (*writeSummary)(int fd))
{
    char head[400], altPath[300];
    const char *openPath = path;
    char *backup = NULL;
    int backupLen = 0, hadExisting = 0, backupErr = 0;
    u32 notReady = 0, empty = 0;
    int len, fd = -1, ok, wrapped = 0, headLen, tries;
    int isMc, openTries;

    size_t dirLen;

    diagSaveErr = 0;
    diagSaveStage = NULL;
    if (dir == NULL)
        dir = configGetHomePath(); // the settings folder; configGetDir() is only its device
    dirLen = strlen(dir);
    len = snprintf(path, pathSize, "%s%sDIAG.TXT", dir, dirLen == 0 || dir[dirLen - 1] == '/' || dir[dirLen - 1] == ':' ? "" : "/");
    if (len < 0 || len >= pathSize) {
        diagSaveStage = "open";
        diagSaveErr = ENAMETOOLONG;
        return 0;
    }
    len = diagCopy(report + bootLen, sizeof(report) - bootLen, &wrapped);
    padGetFaultCounters(&notReady, &empty);
    snprintf(head, sizeof(head),
             "RiptOPL %s diagnostics, %d s after boot\r\n"
             "longest run of missed pad reads: %u polls; of empty reads: %u polls\r\n"
             "MMCE: Game ID %s\r\n%s\r\n\r\n",
             OPL_VERSION, (int)(clock() / CLOCKS_PER_SEC), (unsigned)notReady, (unsigned)empty, mmceGameIdModeLabel(gMMCEEnableGameID),
             wrapped ? "(the oldest lines have rolled out of the log)" : "");

    isMc = diagIsMcPath(path);
    openTries = isMc ? 4 : 1;
    altPath[0] = '\0';
    (void)diagAltMcPath(path, altPath, sizeof(altPath));
    hadExisting = diagReadBackup(path, altPath, &backup, &backupLen, &backupErr);

    if (hadExisting < 0) {
        diagSaveStage = "backup";
        diagSaveErr = backupErr != 0 ? backupErr : EIO;
        diagLog("diagSave: cannot back up %s (errno %d)", path, diagSaveErr);
        return 0;
    }
    for (tries = 0; tries < openTries; tries++) {
        openPath = ((tries & 1) && altPath[0] != '\0') ? altPath : path;
        errno = 0;
        fd = open(openPath, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd >= 0)
            break;
        if (isMc && tries + 1 < openTries)
            diagMcPause();
    }
    if (fd < 0) {
        int err = errno;
        diagSaveStage = "open";
        diagSaveErr = err != 0 ? err : EIO;
        free(backup);
        diagLog("diagSave: open %s failed (errno %d)", openPath, diagSaveErr);
        return 0;
    }

    headLen = (int)strlen(head);
    errno = 0;
    ok = diagWriteAll(fd, head, headLen) &&
         diagWriteAll(fd, report, bootLen) &&
         (writeSummary == NULL || writeSummary(fd)) &&
         diagWriteAll(fd, report + bootLen, len);
    if (!ok) {
        diagSaveStage = "write";
        diagSaveErr = errno != 0 ? errno : EIO;
    }
    errno = 0;
    if (close(fd) < 0) { // success is the IOP's descriptor, not 0
        if (ok) {
            diagSaveStage = "close";
            diagSaveErr = errno != 0 ? errno : EIO;
        }
        ok = 0;
    }
    if (!ok) {
        int err = diagSaveErr;
        if (backup != NULL) {
            int rfd = open(openPath, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (rfd >= 0) {
                int rok = diagWriteAll(rfd, backup, backupLen);
                if (close(rfd) < 0 || !rok)
                    unlink(openPath);
            }
        } else if (!hadExisting) {
            unlink(openPath);
        }
        diagLog("diagSave: write/close %s failed (%s, errno %d)", openPath, diagSaveStage != NULL ? diagSaveStage : "write", err);
    }
    free(backup);
    const int synced = ok ? syncPfs(openPath) : 0;
    if (synced < 0) {
        diagSaveStage = "sync";
        diagSaveErr = -synced;
        return 0;
    }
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
