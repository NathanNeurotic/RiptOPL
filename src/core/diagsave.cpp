/*
  DIAG.TXT, ported from RIPPS2 build 115 (akilluminati47/RIPPS2, ripps2status.c). See include/diaglog.h; the log
  itself is platform/diaglog.cpp.
*/

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>

#include "include/opl.h"
#include "include/config.h"
#include "include/pad.h"
#include "include/diaglog.h"
#include "include/mmcesupport.h"
#include "include/mcfile.h"

#define DIAG_SIZE (16 * 1024) // as large as the ring, so a copy holds all of it

int diagSaveReport(const char *dir, char *path, int pathSize, int (*writeSummary)(int fd))
{
    static char copy[DIAG_SIZE];
    char head[400];
    u32 notReady = 0, empty = 0;
    int len, fd, ok, wrapped = 0;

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
    // On a memory card: both path spellings, whole writes, and the previous DIAG.TXT back if this one fails (#749).
    mcf_backup_t backup;
    const int card = mcfIsCardPath(path);
    if (card) {
        mcfBackup(&backup, path);
        if (!backup.usable) {
            diagLog("Save Diagnostics: cannot back up %s", path);
            return 0;
        }
    }
    if ((fd = mcfOpenWrite(path, O_WRONLY | O_CREAT | O_TRUNC, NULL, 0)) < 0) {
        diagLog("Save Diagnostics: cannot open %s (errno %d)", path, errno);
        if (card)
            mcfFinish(&backup, 1); // nothing was written; keep whatever is there
        return 0;
    }
    ok = mcfWriteAll(fd, head, (int)strlen(head)) && (writeSummary == NULL || writeSummary(fd)) && mcfWriteAll(fd, copy, len);
    if (close(fd) != 0)
        ok = 0;
    if (!ok)
        diagLog("Save Diagnostics: write to %s failed (errno %d)", path, errno);
    if (card)
        mcfFinish(&backup, ok);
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
