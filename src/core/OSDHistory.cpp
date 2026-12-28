/*  Play history management functions
    Note: while the code for updating the data itself was a copy of the original,
    the code that reads/writes the history file was written with general know-how,
    for simplicity.
    The original code used libmc and was also designed to allow the host software (the browser) access the history.
    (the browser's boot animation would vary according to the user's play history)

    OPL does not need the browser side of that. The file I/O below is back on libmc for another reason:
    it keeps the write off fileXio, which a stuck cover read can hold (see HistoryMcWait).    */

#include <errno.h>
#include <kernel.h>
#include <delaythread.h>
#include <libcdvd.h>
#include <limits.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <libmc.h>
#include <libmc-common.h>

#include "include/util.h"
#include "include/diaglog.h"
#include "include/OSDHistory.h"

/*  The OSDs have this weird bug whereby the size of the icon file is hardcoded to 1776 bytes... even though that is way too long!
    Unfortunately, using the right size will cause the icon to be deemed as corrupted data by the HDDOSD. */
constexpr int SONY_SYSDATA_ICON_SYS_SIZE = 1776;

extern unsigned char icon_sys_A[];
extern unsigned char icon_sys_J[];
extern unsigned char icon_sys_C[];

#define DEBUG_PRINTF(args...)

// The history goes to the card through libmc: mcserv's own SIF RPC channel, not newlib/fileXio. fileXio
// serves one request at a time, so a cover read stuck on a slow device used to hold every mc0: open()
// behind it, and the launch either froze or skipped this write. Every libmc call is issued MC_NOWAIT and
// waited for at most HISTORY_MC_WAIT_MS, so a card that stops answering costs the record, not the launch.
// Buffers the card reads into or writes from are static: after a timeout the IOP may still finish the
// call later, and it must not land in a dead stack frame.
constexpr int HISTORY_MC_WAIT_MS = 2000;

// The result of the libmc call just issued (submitted: its return value): 0 with *result set,
// -ETIMEDOUT when it is still running after HISTORY_MC_WAIT_MS, -EBUSY when libmc refused it
// (not initialised, or another call still in flight). The wait is measured as time elapsed since the
// start: clock_t is a 32-bit microsecond count on the EE, and a deadline taken within 2 s of its wrap
// came out below the start, so the wait ended at once. Most calls finish within a millisecond, so the
// first 20 looks are 1 ms apart and the rest 5 ms.
static int HistoryMcWait(int submitted, int *result)
{
    if (submitted != 0)
        return -EBUSY;
    const clock_t start = clock();
    int cmd;
    for (int looks = 0;; looks++) {
        const int state = mcSync(MC_NOWAIT, &cmd, result);
        if (state == 1)
            return 0;
        if (state < 0)
            return -EBUSY;
        if (clock() - start >= (clock_t)HISTORY_MC_WAIT_MS * (CLOCKS_PER_SEC / 1000))
            return -ETIMEDOUT;
        DelayThread(looks < 20 ? 1000 : 5 * 1000);
    }
}

// Close fd and report the close. A timed-out close leaves the handle to the IOP reset that follows.
static int HistoryMcClose(int fd)
{
    int result;
    const int wait = HistoryMcWait(mcClose(fd), &result);
    return wait != 0 ? wait : (result < 0 ? -EIO : 0);
}

static int CreateSystemDataFolder(int port, const char *dir, char FolderRegionLetter)
{
    char fullpath[64];
    int fd, result, size, wait;
    const void *icon;

    snprintf(fullpath, sizeof(fullpath), "%s/icon.sys", dir);
    if ((wait = HistoryMcWait(mcOpen(port, 0, fullpath, sceMcFileAttrReadable), &fd)) != 0)
        return wait;
    if (fd >= 0)
        return HistoryMcClose(fd);
    if (fd != sceMcResNoEntry)
        return -EIO;

    // Like mkdir() before: an existing folder is not an error, so only a stalled card stops here.
    if ((wait = HistoryMcWait(mcMkDir(port, 0, dir), &result)) != 0)
        return wait;
    // mcman creates, or truncates an existing file, in its create branch.
    if ((wait = HistoryMcWait(mcOpen(port, 0, fullpath, sceMcFileAttrWriteable | sceMcFileCreateFile), &fd)) != 0)
        return wait;
    if (fd < 0)
        return -EIO;
    switch (FolderRegionLetter) {
        case 'I':
            icon = icon_sys_J;
            size = SONY_SYSDATA_ICON_SYS_SIZE;
            break;
        case 'C':
            icon = icon_sys_C;
            size = SONY_SYSDATA_ICON_SYS_SIZE;
            break;
        default: // case 'A':
            icon = icon_sys_A;
            size = SONY_SYSDATA_ICON_SYS_SIZE;
            break;
    }
    // Yes, just let it write past the end of the icon. Read the comment above.
    if ((wait = HistoryMcWait(mcWrite(fd, icon, size), &result)) != 0)
        return wait;
    result = result == size ? 0 : -EIO;
    const int closed = HistoryMcClose(fd);
    return closed != 0 ? closed : result;
}

static int LoadHistoryFile(int port, const char *dir, struct HistoryEntry *HistoryEntries)
{
    char fullpath[64];
    int fd, got, end, result, wait;

    snprintf(fullpath, sizeof(fullpath), "%s/history", dir);
    if ((wait = HistoryMcWait(mcOpen(port, 0, fullpath, sceMcFileAttrReadable), &fd)) != 0)
        return wait;
    if (fd < 0)
        return fd == sceMcResNoEntry ? -ENOENT : -EIO;

    const int want = (int)(MAX_HISTORY_ENTRIES * sizeof(struct HistoryEntry));
    if ((wait = HistoryMcWait(mcRead(fd, HistoryEntries, want), &got)) != 0)
        return wait;
    result = got == want ? 0 : -EIO;
    // A short transfer alone is not proof of a truncated file. Only repair at a
    // confirmed EOF, keeping every complete record before the interrupted write.
    if (got >= 0 && got < want) {
        if ((wait = HistoryMcWait(mcSeek(fd, 0, SEEK_END), &end)) != 0)
            return wait;
        if (end == got) {
            const int complete = got / sizeof(*HistoryEntries);
            memset(HistoryEntries + complete, 0, want - complete * sizeof(*HistoryEntries));
            result = 0;
        }
    }
    const int closed = HistoryMcClose(fd);
    return closed != 0 ? closed : result;
}

static int SaveHistoryFile(int port, const char *dir, const struct HistoryEntry *HistoryEntries)
{
    char fullpath[64];
    int fd, result, wait;

    snprintf(fullpath, sizeof(fullpath), "%s/history", dir);
    // mcman's create branch truncates an existing file, as O_TRUNC did through newlib.
    if ((wait = HistoryMcWait(mcOpen(port, 0, fullpath, sceMcFileAttrWriteable | sceMcFileCreateFile), &fd)) != 0)
        return wait;
    if (fd < 0)
        return -EIO;
    const int size = (int)(MAX_HISTORY_ENTRIES * sizeof(struct HistoryEntry));
    if ((wait = HistoryMcWait(mcWrite(fd, HistoryEntries, size), &result)) != 0)
        return wait;
    result = result == size ? 0 : -EIO;
    const int closed = HistoryMcClose(fd);
    return closed != 0 ? closed : result;
}

static int AddOldHistoryFileRecord(int port, const char *dir, const struct HistoryEntry *OldHistoryEntry)
{
    char fullpath[64];
    int fd, result, wait;

    snprintf(fullpath, sizeof(fullpath), "%s/history.old", dir);
    // Appends only to an existing file, as the O_APPEND open without O_CREAT did.
    if ((wait = HistoryMcWait(mcOpen(port, 0, fullpath, sceMcFileAttrWriteable), &fd)) != 0)
        return wait;
    if (fd < 0)
        return fd == sceMcResNoEntry ? -ENOENT : -EIO;
    if ((wait = HistoryMcWait(mcSeek(fd, 0, SEEK_END), &result)) != 0)
        return wait;
    if (result < 0) {
        const int closed = HistoryMcClose(fd);
        return closed != 0 ? closed : -EIO;
    }
    if ((wait = HistoryMcWait(mcWrite(fd, OldHistoryEntry, sizeof(*OldHistoryEntry)), &result)) != 0)
        return wait;
    result = result == (int)sizeof(*OldHistoryEntry) ? 0 : -EIO;
    HistoryMcClose(fd);
    return result;
}

static u16 GetTimestamp(void)
{
    // The original obtained the time and date from globals.
    // return osdHistorySetDate(currentYear, currentMonth, currentDate);
    sceCdCLOCK time;
    sceCdReadClock(&time);
    return osdHistorySetDate(btoi(time.year), btoi(time.month & 0x7F), btoi(time.day));
}

static int AddHistoryRecord(const char *name)
{
    // Static: the card reads into and writes from these, possibly after a timeout (see HistoryMcWait).
    static struct HistoryEntry HistoryEntries[MAX_HISTORY_ENTRIES], OldHistoryEntry;
    struct HistoryEntry *NewEntry;
    int i, value, LeastUsedRecord, LeastUsedRecordLaunchCount, LeastUsedRecordTimestamp, NewLaunchCount, result;
    u8 BlankSlotList[MAX_HISTORY_ENTRIES];
    int NumBlankSlots, NumSlotsUsed, IsNewRecord;
    char SystemRegionLetter;
    char path[32];
    int port;
    DEBUG_PRINTF("OSDHistory@%s: starts\n", __func__);

    for (i = 0; i < 2; i++) {
        // Keep mcGetInfo outputs in static storage: if mcSync times out after 2 s,
        // a late IOP reply writes through these pointers and must never hit a dead stack frame.
        static int mcType, format;
        int cardResult = -EIO;
        mcType = 0;
        format = 0;
        // A newly inserted formatted card returns -1. Ignore stale outputs on RPC failure.
        // Poll with MC_NOWAIT under a 2 s cap: an unbounded wait never returns if mcserv/SIO2 stalls.
        const int wait = HistoryMcWait(mcGetInfo(i, 0, &mcType, NULL, &format), &cardResult);
        if (wait == -ETIMEDOUT)
            return -ETIMEDOUT;
        if (wait == 0 && cardResult >= -1 && mcType == sceMcTypePS2 && format == MC_FORMATTED)
            break;
    }
    if (i == 2)
        return -1;

    port = i;
    snprintf(path, sizeof(path), "/%s", GetSystemDataPath());
    diagLog("history %s: mc%d:%s", name, port, path);
    result = LoadHistoryFile(port, path, HistoryEntries);
    if (result != 0) {
        // Only a genuinely missing file needs a new folder and history.
        if (result != -ENOENT)
            return result;
        SystemRegionLetter = GetSystemFolderLetter();
        if (SystemRegionLetter == 'R') { // @El_isra: R is the default prefix on OPL and FreeMcBoot code, however, no known ps2 uses this prefix for system folders. So skip creating a folder named like that
            DEBUG_PRINTF("\n\tERROR: SystemRegionLetter is R\n\n");
            return -2;
        }
        if ((result = CreateSystemDataFolder(port, path, SystemRegionLetter)) != 0) {
            DEBUG_PRINTF("\tERROR: Can't create system data folder: error=%d, regionletter=%c\n", result, SystemRegionLetter);
            return result;
        }
        memset(HistoryEntries, 0, sizeof(HistoryEntries));
    }

    LeastUsedRecord = 0;
    LeastUsedRecordTimestamp = INT_MAX;
    LeastUsedRecordLaunchCount = INT_MAX;
    IsNewRecord = 1;

    for (i = 0; i < MAX_HISTORY_ENTRIES; i++) {
        if (HistoryEntries[i].LaunchCount < LeastUsedRecordLaunchCount) {
            LeastUsedRecord = i;
            LeastUsedRecordLaunchCount = HistoryEntries[i].LaunchCount;
        }
        if (LeastUsedRecordLaunchCount == HistoryEntries[i].LaunchCount) {
            if (HistoryEntries[i].DateStamp < LeastUsedRecordTimestamp) {
                LeastUsedRecordTimestamp = HistoryEntries[i].DateStamp;
                LeastUsedRecord = i;
            }
        }

        // In v1.0x, this was strcmp
        if (!strncmp(HistoryEntries[i].name, name, sizeof(HistoryEntries[i].name))) {
            IsNewRecord = 0;

            HistoryEntries[i].DateStamp = GetTimestamp();
            if ((HistoryEntries[i].bitmask & 0x3F) != 0x3F) {
                NewLaunchCount = HistoryEntries[i].LaunchCount + 1;
                if (NewLaunchCount >= 0x80) {
                    NewLaunchCount = 0x7F;
                }

                if (NewLaunchCount >= 14) {
                    if ((NewLaunchCount - 14) % 10 == 0) {
                        while ((HistoryEntries[i].bitmask >> (value = rand() % 6)) & 1) {
                        };
                        HistoryEntries[i].ShiftAmount = value;
                        HistoryEntries[i].bitmask |= 1 << value;
                    }
                }

                HistoryEntries[i].LaunchCount = NewLaunchCount;
            } else {
                // Was a check against 0x40 in v1.0x
                if (HistoryEntries[i].LaunchCount < 0x3F) {
                    HistoryEntries[i].LaunchCount++;
                } else {
                    HistoryEntries[i].LaunchCount = HistoryEntries[i].bitmask & 0x3F;
                    HistoryEntries[i].ShiftAmount = 7;
                }
            }
        }
    }
    /*
    i = 0;
    do { // Original does this. I guess, it is used to ensure that the next random value is truly random?
        rand();
        i++;
    } while (i < (currentMinute * 60 + currentSecond));
    */
    if (IsNewRecord) {
        // Count and consolidate a list of blank slots.
        NumBlankSlots = 0;
        NumSlotsUsed = 0;
        for (i = 0; i < MAX_HISTORY_ENTRIES; i++) {
            if (HistoryEntries[i].name[0] == '\0') {
                BlankSlotList[NumBlankSlots] = i;
                NumBlankSlots++;
            } else {
                // Not present in v1.0x.
                if (HistoryEntries[i].ShiftAmount == 0x7) {
                    NumSlotsUsed++;
                }
            }
        }

        if (NumSlotsUsed != MAX_HISTORY_ENTRIES) {
            if (NumBlankSlots > 0) {
                // Randomly choose an empty slot.
                NewEntry = &HistoryEntries[result = BlankSlotList[rand() % NumBlankSlots]];
            } else {
                // Copy out the victim record
                NewEntry = &HistoryEntries[LeastUsedRecord];
                memcpy(&OldHistoryEntry, NewEntry, sizeof(OldHistoryEntry));

                // Unlike the original, add the old history record here.
                AddOldHistoryFileRecord(port, path, &OldHistoryEntry);
            }

            // Initialize the new entry.
            strncpy(NewEntry->name, name, sizeof(NewEntry->name) - 1);
            NewEntry->LaunchCount = 1;
            NewEntry->bitmask = 1;
            NewEntry->ShiftAmount = 0;
            NewEntry->DateStamp = GetTimestamp();
        }
    }

    // Unlike the original, save here.
    return SaveHistoryFile(port, path, HistoryEntries);
}

static void GetBootFilename(const char *bootpath, char *filename)
{ // Extract filename from the full path to the file on the CD/DVD.
    int i, length;

    filename[0] = '\0';
    for (i = length = strlen(bootpath); i > 0; i--) {
        if (bootpath[i] == '\\' || bootpath[i] == ':' || bootpath[i] == '/') {
            if (length > 2 && bootpath[length - 1] == '1' && bootpath[length - 2] == ';')
                length -= 2;
            length -= (i + 1);
            // belomaxorka/YAOPL 80c5558d bounds the copy. Clamp to the 15 characters AddHistoryRecord()
            // stores in HistoryEntry.name, so its 16-byte compare finds the same record on the next launch.
            if (length > 15)
                length = 15;
            strncpy(filename, &bootpath[i + 1], length);
            filename[length] = '\0';
            break;
        }
    }

    if (i == 0) { // The boot path contains only the filename.
        strncpy(filename, bootpath, 15);
        filename[15] = '\0';
    }
}

int AddHistoryRecordUsingFullPath(const char *path)
{
    char filename[17];

    GetBootFilename(path, filename);
    const int result = AddHistoryRecord(filename);
    diagLog("history %s: result %d", filename, result);
    return result;
}
