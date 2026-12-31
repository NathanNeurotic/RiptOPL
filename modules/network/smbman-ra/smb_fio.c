/*
  Copyright 2009-2010, jimmikaelkael
  Licenced under Academic Free License version 3.0
*/

#include "types.h"
#include "defs.h"
#include "irx.h"
#include "intrman.h"
#include "iomanX.h"
#include "io_common.h"
#include "sifman.h"
#include "stdio.h"
#include "sysclib.h"
#include "thbase.h"
#include "thsemap.h"
#include "errno.h"
#include "ps2smb.h"

#include "smb_fio.h"
#include "smb.h"
#include "auth.h"
#include "debug.h"

int smbman_io_sema;

IOMANX_RETURN_VALUE_IMPL(EIO);

// driver ops func tab
static iop_device_ops_t smbman_ops = {
    &smb_init, // init
    &smb_deinit, // deinit
    IOMANX_RETURN_VALUE(EIO), // format
    &smb_open, // open
    &smb_close, // close
    &smb_read, // read
    &smb_write, // write
    &smb_lseek, // lseek
    IOMANX_RETURN_VALUE(EIO), // ioctl
    &smb_remove, // remove
    &smb_mkdir, // mkdir
    &smb_rmdir, // rmdir
    &smb_dopen, // dopen
    &smb_dclose, // dclose
    &smb_dread, // dread
    &smb_getstat, // getstat
    IOMANX_RETURN_VALUE(EIO), // chstat
    &smb_rename, // rename
    &smb_chdir, // chdir
    IOMANX_RETURN_VALUE(EIO), // sync
    IOMANX_RETURN_VALUE(EIO), // mount
    IOMANX_RETURN_VALUE(EIO), // umount
    &smb_lseek64, // lseek64
    &smb_devctl, // devctl
    IOMANX_RETURN_VALUE(EIO), // symlink
    IOMANX_RETURN_VALUE(EIO), // readlink
    IOMANX_RETURN_VALUE(EIO), // ioctl2
};

// driver descriptor
static iop_device_t smbdev = {
    "smb",
    IOP_DT_FS | IOP_DT_FSEXT,
    1,
    "SMB",
    &smbman_ops,
};

#define SMB_NAME_MAX 256

typedef struct
{
    iop_file_t *f;
    int smb_fid;
    s64 filesize;
    s64 position;
    u32 mode;
    unsigned char dir_eos; // SMB1 FIND_LAST: the last returned entry still belongs in the list
    unsigned char dir_stale; // the SMB session closed before this search reached EOS
    unsigned char dir_buf;  // 1 + index of this search's DirBuf, 0 = none (one entry per request)
    unsigned short dir_left; // entries of the last reply not yet returned by dread
    unsigned short dir_off;  // offset of the next of them in DirBuf
    unsigned char unit;      // RiptOPL: 1 = on smb1:'s share (TID1)
    char name[SMB_NAME_MAX];
} FHANDLE;

#define MAX_FDHANDLES 32
FHANDLE smbman_fdhandles[MAX_FDHANDLES];

#define SMB_SEARCH_BUF_MAX 4096
#define SMB_PATH_MAX       1024

static ShareEntry_t ShareList;
static u8 SearchBuf[SMB_SEARCH_BUF_MAX];
// Replies to batched directory searches, one per directory open at once (a scan that probes the
// folders of a folder holds two). A directory opened beyond these reads one entry per request.
#define SMB_DIR_BUFS 4
static u8 DirBuf[SMB_DIR_BUFS][SMB_FIND_BATCH_SIZE];
static u8 DirBufUsed[SMB_DIR_BUFS];
static char smb_curdir[2][SMB_PATH_MAX]; // RiptOPL: one per share (smb0:, smb1:)
static char smb_curpath[SMB_PATH_MAX];
static char smb_secpath[SMB_PATH_MAX];

static int keepalive_mutex  = -1;
static int keepalive_inited = 0;
static int keepalive_locked = 1;
static int keepalive_tid;
static iop_sys_clock_t keepalive_sysclock;

static int UID = -1;
static int TID = -1;
/*
  RiptOPL: smb1: (iomanX unit 1) is a second share on the same server, the menu's Ember Share: a
  second tree on the session smb0: logged on, so it uses the same logon. OPENSHARE on smb1:
  connects it once smb0:'s share is open, CLOSESHARE on smb1: closes it alone, and the keepalive's
  logon again opens both. Every other unit is smb0:, as it always was.
*/
static int TID1 = -1;

static smbLogOn_in_t glogon_info;
static smbOpenShare_in_t gopenshare_info;
static smbOpenShare_in_t gopenshare1_info;
// smb1: was opened and not closed since by the caller: the keepalive's logon opens it again. Only
// the devctls change it; a share the keepalive closes and reopens stays wanted.
static int share1_wanted = 0;

static int smb_unit(iop_file_t *f)
{
    return (f != NULL && f->unit == 1) ? 1 : 0;
}

static int smb_tid(int unit)
{
    return unit == 1 ? TID1 : TID;
}

static int smb_LogOn(smbLogOn_in_t *logon);
static int smb_OpenShare(smbOpenShare_in_t *openshare);
static int smb_OpenShare1(smbOpenShare_in_t *openshare);

//-------------------------------------------------------------------------
// Timer Interrupt handler for Echoing the server every 3 seconds, when
// not already doing IO, and counting after an IO operation has finished
//
static unsigned int timer_intr_handler(void *args)
{
    iSignalSema(keepalive_mutex);
    iSetAlarm(&keepalive_sysclock, timer_intr_handler, NULL);

    return (unsigned int)args;
}

//-------------------------------------------------------------------------
static void keepalive_deinit(void)
{
    int oldstate;

    // Cancel the alarm
    if (keepalive_inited) {
        CpuSuspendIntr(&oldstate);
        CancelAlarm(timer_intr_handler, NULL);
        CpuResumeIntr(oldstate);
        keepalive_inited = 0;
    }
}

//-------------------------------------------------------------------------
static void keepalive_init(void)
{
    // set up the alarm
    if ((!keepalive_inited) && (!keepalive_locked)) {
        keepalive_deinit();
        SetAlarm(&keepalive_sysclock, timer_intr_handler, NULL);
        keepalive_inited = 1;
    }
}

//-------------------------------------------------------------------------
static void keepalive_lock(void)
{
    keepalive_locked = 1;
}

//-------------------------------------------------------------------------
static void keepalive_unlock(void)
{
    keepalive_locked = 0;
}

//-------------------------------------------------------------------------
static void smb_io_lock(void)
{
    keepalive_deinit();

    WaitSema(smbman_io_sema);
}

//-------------------------------------------------------------------------
static void smb_io_unlock(void)
{
    SignalSema(smbman_io_sema);

    keepalive_init();
}

//-------------------------------------------------------------------------
static void keepalive_thread(void *args)
{
    int opened_share = 0;

    (void)args;

    while (1) {
        int r;

        // wait for keepalive mutex
        WaitSema(keepalive_mutex);

        // ensure no IO is already processing
        WaitSema(smbman_io_sema);

        // echo the SMB server
        r = smb_Echo("PS2 KEEPALIVE ECHO", 18);
        if (r < 0) {
            keepalive_lock();

            if (TID != -1)
                opened_share = 1;

            if (UID != -1) {
                r = smb_LogOn((smbLogOn_in_t *)&glogon_info);
                if (r == 0) {
                    if (opened_share && smb_OpenShare((smbOpenShare_in_t *)&gopenshare_info) == 0 && share1_wanted)
                        smb_OpenShare1((smbOpenShare_in_t *)&gopenshare1_info);
                }
            }

            keepalive_unlock();
        }

        SignalSema(smbman_io_sema);
    }
}

//--------------------------------------------------------------
int smb_init(iop_device_t *dev)
{
    iop_thread_t thread;

    (void)dev;

    // create a mutex for IO ops
    smbman_io_sema = CreateMutex(IOP_MUTEX_UNLOCKED);

    // create a mutex for keep alive
    keepalive_mutex = CreateMutex(IOP_MUTEX_LOCKED);

    // set the keepalive timer (3 seconds)
    USec2SysClock(3000 * 1000, &keepalive_sysclock);

    // starting the keepalive thead
    thread.attr      = TH_C;
    thread.option    = 0;
    thread.thread    = (void *)keepalive_thread;
    thread.stacksize = 0x600;
    thread.priority  = 0x64;

    keepalive_tid = CreateThread(&thread);
    StartThread(keepalive_tid, NULL);

    return 0;
}

//--------------------------------------------------------------
int smb_initdev(void)
{
    int i;

    DelDrv(smbdev.name);
    if (AddDrv((iop_device_t *)&smbdev))
        return 1;

    for (i = 0; i < MAX_FDHANDLES; i++) {
        FHANDLE *fh;

        fh           = (FHANDLE *)&smbman_fdhandles[i];
        fh->f        = NULL;
        fh->smb_fid  = -1;
        fh->filesize = 0;
        fh->position = 0;
        fh->mode     = 0;
    }

    return 0;
}

//--------------------------------------------------------------
int smb_deinit(iop_device_t *dev)
{
    (void)dev;

    keepalive_deinit();
    DeleteThread(keepalive_tid);

    DeleteSema(smbman_io_sema);

    DeleteSema(keepalive_mutex);
    keepalive_mutex = -1;

    return 0;
}

//--------------------------------------------------------------
static FHANDLE *smbman_getfilefreeslot(void)
{
    int i;

    for (i = 0; i < MAX_FDHANDLES; i++) {
        FHANDLE *fh;

        fh = (FHANDLE *)&smbman_fdhandles[i];
        if (fh->f == NULL)
            return fh;
    }

    return 0;
}

//--------------------------------------------------------------
static char *prepare_path(int unit, const char *path, char *full_path, int max_path)
{
    const char *p, *p2;
    int i;

    if (max_path < 3) {
        if (max_path > 0)
            full_path[0] = '\0';
        return full_path;
    }

    // Reserve space for 2 backslashes and a NULL.
    strncpy(full_path, smb_curdir[unit], max_path - 3);
    full_path[max_path - 3] = '\0';
    strcat(full_path, "\\");

    // Skip all leading slashes and backslashes.
    p = path;
    while ((*p == '\\') || (*p == '/'))
        p++;

    // Locate the end of the path, ignoring any trailing slashes and backslashes.
    p2 = &path[strlen(path)];
    while ((*p2 == '\\') || (*p2 == '/'))
        p2--;

    // Copy path. Reserve space for a backslash and a NULL
    for (i = strlen(full_path); (p <= p2) && (max_path - i - 2 > 0); p++, i++) { // Convert all slashes along the path to backslashes.
        full_path[i] = (*p == '/') ? '\\' : *p;
    }

    // Append a backslash and null-terminate.
    full_path[i]     = '\\';
    full_path[i + 1] = '\0';

    return full_path;
}

//--------------------------------------------------------------
int smb_open(iop_file_t *f, const char *filename, int flags, int mode)
{
    int r = 0;
    FHANDLE *fh;
    s64 filesize;

    (void)mode;

    if (!filename)
        return -ENOENT;

    int tid = smb_tid(smb_unit(f));
    if ((UID == -1) || (tid == -1))
        return -ENOTCONN;

    char *path = prepare_path(smb_unit(f), filename, smb_curpath, SMB_PATH_MAX);

    smb_io_lock();
    tid = smb_tid(smb_unit(f)); // under the lock: a keepalive logon may have replaced it

    fh = smbman_getfilefreeslot();
    if (fh) {
        r = smb_OpenAndX(UID, tid, path, &filesize, flags);
        if (r >= 0) {
            f->privdata  = fh;
            fh->f        = f;
            fh->unit     = smb_unit(f);
            fh->smb_fid  = r;
            fh->mode     = flags;
            fh->filesize = filesize;
            fh->position = 0;
            if (fh->mode & O_TRUNC)
                fh->filesize = 0;
            else if (fh->mode & O_APPEND)
                fh->position = filesize;
            strncpy(fh->name, path, SMB_NAME_MAX - 1);
            fh->name[SMB_NAME_MAX - 1] = '\0';
            r = 0;
        }
    } else
        r = -EMFILE;

    smb_io_unlock();

    return r;
}

//--------------------------------------------------------------
int smb_close(iop_file_t *f)
{
    FHANDLE *fh = (FHANDLE *)f->privdata;
    int r       = 0;

    // A directory opened and closed without a dread() never acquired a search ID.
    // It still owns a local handle, which must be released rather than leaked.
    if (fh == NULL)
        return -EBADF;
    if (fh->mode != O_DIROPEN && (UID == -1 || smb_tid(fh->unit) == -1 || fh->smb_fid == -1)) {
        // RiptOPL: its share or session closed (smb_closeAll closed the file on the server): nothing
        // to send, but the local slot is still this file's and is freed here, or it leaks.
        smb_io_lock();
        memset(fh, 0, sizeof(FHANDLE));
        fh->smb_fid = -1;
        smb_io_unlock();
        return -EBADF;
    }

    smb_io_lock();

    if (fh) {
        int tid = smb_tid(fh->unit);
        if (fh->mode != O_DIROPEN) {
            r = smb_Close(UID, tid, fh->smb_fid);
            if (r != 0) {
                goto io_unlock;
            }
        } else if (UID != -1 && tid != -1 && fh->smb_fid != -1 && !fh->dir_eos) {
            // Release server-side search handles when a directory is closed before EOS
            // (e.g. Ember's per-folder image probe stopping on the first .cue).
            r = smb_FindClose2(UID, tid, fh->smb_fid);
            if (r == -ETIMEDOUT) {
                smb_AbortConnection();
                // Search IDs belong to the old session. Keep the local handles
                // closeable, but report an error when their caller resumes a scan.
                for (int i = 0; i < MAX_FDHANDLES; i++) {
                    FHANDLE *search = &smbman_fdhandles[i];
                    if (search->f != NULL && search->mode == O_DIROPEN &&
                        search->smb_fid != -1 && !search->dir_eos) {
                        search->smb_fid = -1;
                        search->dir_stale = 1;
                    }
                }
            }
        }
        if (fh->dir_buf)
            DirBufUsed[fh->dir_buf - 1] = 0;
        memset(fh, 0, sizeof(FHANDLE));
        fh->smb_fid = -1;
    }

io_unlock:
    smb_io_unlock();

    return r;
}

//--------------------------------------------------------------
// RiptOPL: the open files of one unit's share (0 or 1), or of both (-1), before that share or the
// session closes. Their ids die with it, so they are retired: reads and writes then fail with EBADF
// and an unfinished directory search with EIO, never reaching a share opened again later under the
// same unit, and close() still frees the local slot.
void smb_closeAll(int unit)
{
    int i;

    for (i = 0; i < MAX_FDHANDLES; i++) {
        FHANDLE *fh;

        fh = (FHANDLE *)&smbman_fdhandles[i];
        if (fh->f == NULL || (unit >= 0 && fh->unit != unit))
            continue;
        if (fh->mode != O_DIROPEN) {
            if (fh->smb_fid != -1 && smb_tid(fh->unit) != -1)
                smb_Close(UID, smb_tid(fh->unit), fh->smb_fid);
        } else if (!fh->dir_eos) {
            // Also a directory not read yet (no search id): its first dread would otherwise send
            // FIND_FIRST2 to whatever share the unit has open by then.
            fh->dir_stale = 1;
        }
        fh->smb_fid = -1;
    }
}

//--------------------------------------------------------------
int smb_lseek(iop_file_t *f, int pos, int where)
{
    return (int)smb_lseek64(f, pos, where);
}

//--------------------------------------------------------------
int smb_read(iop_file_t *f, void *buf, int size)
{
    FHANDLE *fh = (FHANDLE *)f->privdata;
    int r;

    if ((UID == -1) || (smb_tid(fh->unit) == -1) || (fh->smb_fid == -1))
        return -EBADF;

    if ((fh->position + size) > fh->filesize)
        size = fh->filesize - fh->position;

    smb_io_lock();

    r = smb_ReadFile(UID, smb_tid(fh->unit), fh->smb_fid, fh->position, buf, size);
    if (r > 0) {
        fh->position += r;
    }

    smb_io_unlock();

    return r;
}

//--------------------------------------------------------------
int smb_write(iop_file_t *f, void *buf, int size)
{
    FHANDLE *fh = (FHANDLE *)f->privdata;
    int r;

    if ((UID == -1) || (smb_tid(fh->unit) == -1) || (fh->smb_fid == -1))
        return -EBADF;

    if ((!(fh->mode & O_RDWR)) && (!(fh->mode & O_WRONLY)))
        return -EACCES;

    smb_io_lock();

    r = smb_WriteFile(UID, smb_tid(fh->unit), fh->smb_fid, fh->position, buf, size);
    if (r > 0) {
        fh->position += r;
        if (fh->position > fh->filesize)
            fh->filesize += fh->position - fh->filesize;
    }

    smb_io_unlock();

    return r;
}

//--------------------------------------------------------------
int smb_remove(iop_file_t *f, const char *filename)
{
    int r;


    if (!filename)
        return -ENOENT;

    int tid = smb_tid(smb_unit(f));
    if ((UID == -1) || (tid == -1))
        return -ENOTCONN;

    char *path = prepare_path(smb_unit(f), filename, smb_curpath, SMB_PATH_MAX);

    smb_io_lock();
    tid = smb_tid(smb_unit(f)); // under the lock: a keepalive logon may have replaced it

    DPRINTF("smb_remove: filename=%s\n", filename);

    r = smb_Delete(UID, tid, path);

    smb_io_unlock();

    return r;
}

//--------------------------------------------------------------
int smb_mkdir(iop_file_t *f, const char *dirname, int mode)
{
    int r;

    (void)mode;

    if (!dirname)
        return -ENOENT;

    int tid = smb_tid(smb_unit(f));
    if ((UID == -1) || (tid == -1))
        return -ENOTCONN;

    char *path = prepare_path(smb_unit(f), dirname, smb_curpath, SMB_PATH_MAX);

    smb_io_lock();
    tid = smb_tid(smb_unit(f)); // under the lock: a keepalive logon may have replaced it

    r = smb_ManageDirectory(UID, tid, path, SMB_COM_CREATE_DIRECTORY);

    smb_io_unlock();

    return r;
}

//--------------------------------------------------------------
int smb_rmdir(iop_file_t *f, const char *dirname)
{
    int r;
    PathInformation_t info;


    if (!dirname)
        return -ENOENT;

    int tid = smb_tid(smb_unit(f));
    if ((UID == -1) || (tid == -1))
        return -ENOTCONN;

    char *path = prepare_path(smb_unit(f), dirname, smb_curpath, SMB_PATH_MAX);

    smb_io_lock();
    tid = smb_tid(smb_unit(f)); // under the lock: a keepalive logon may have replaced it

    r = smb_QueryPathInformation(UID, tid, &info, path, 0);
    if (r < 0) {
        goto io_unlock;
    }
    if (!(info.FileAttributes & EXT_ATTR_DIRECTORY)) {
        r = -ENOTDIR;
        goto io_unlock;
    }

    r = smb_ManageDirectory(UID, tid, path, SMB_COM_DELETE_DIRECTORY);

io_unlock:
    smb_io_unlock();

    return r;
}

//--------------------------------------------------------------
static void FileTimeToDate(u64 FileTime, u8 *datetime)
{
    u8 daysPerMonth[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int i;
    u64 time;
    u16 years, days;
    u8 leapdays, months, hours, minutes, seconds;

    time = FileTime / 10000000; // convert to seconds from 100-nanosecond intervals

    years = (u16)(time / ((u64)60 * 60 * 24 * 365)); // hurray for interger division
    time -= years * ((u64)60 * 60 * 24 * 365);       // truncate off the years

    leapdays = (years / 4) - (years / 100) + (years / 400);
    years += 1601; // add base year from FILETIME struct;

    days = (u16)(time / (60 * 60 * 24));
    time -= (unsigned int)days * (60 * 60 * 24);
    days -= leapdays;

    if ((years % 4) == 0 && ((years % 100) != 0 || (years % 400) == 0))
        daysPerMonth[1]++;

    months = 0;
    for (i = 0; i < 12; i++) {
        if (days > daysPerMonth[i]) {
            days -= daysPerMonth[i];
            months++;
        } else
            break;
    }

    if (months >= 12) {
        months -= 12;
        years++;
    }
    hours = (u8)(time / (60 * 60));
    time -= (u16)hours * (60 * 60);

    minutes = (u8)(time / 60);
    time -= minutes * 60;

    seconds = (u8)(time);

    datetime[0] = 0;
    datetime[1] = seconds;
    datetime[2] = minutes;
    datetime[3] = hours;
    datetime[4] = days + 1;
    datetime[5] = months + 1;
    datetime[6] = (u8)(years & 0xFF);
    datetime[7] = (u8)((years >> 8) & 0xFF);
}

static void smb_statFiller(const PathInformation_t *info, iox_stat_t *stat)
{
    FileTimeToDate(info->Created, stat->ctime);
    FileTimeToDate(info->LastAccess, stat->atime);
    FileTimeToDate(info->Change, stat->mtime);

    stat->size   = (int)(info->EndOfFile & 0xffffffff);
    stat->hisize = (int)((info->EndOfFile >> 32) & 0xffffffff);

    stat->mode = (info->FileAttributes & EXT_ATTR_DIRECTORY) ? FIO_S_IFDIR : FIO_S_IFREG;
}

//--------------------------------------------------------------
int smb_dopen(iop_file_t *f, const char *dirname)
{
    int r = 0;
    PathInformation_t info;
    FHANDLE *fh;

    if (!dirname)
        return -ENOENT;

    int tid = smb_tid(smb_unit(f));
    if ((UID == -1) || (tid == -1))
        return -ENOTCONN;

    char *path = prepare_path(smb_unit(f), dirname, smb_curpath, SMB_PATH_MAX);

    smb_io_lock();
    tid = smb_tid(smb_unit(f)); // under the lock: a keepalive logon may have replaced it

    // test if the dir exists
    r = smb_QueryPathInformation(UID, tid, &info, path, 1);
    if (r < 0) {
        goto io_unlock;
    }

    if (!(info.FileAttributes & EXT_ATTR_DIRECTORY)) {
        r = -ENOTDIR;
        goto io_unlock;
    }

    fh = smbman_getfilefreeslot();
    if (fh) {
        f->privdata  = fh;
        fh->f        = f;
        fh->unit     = smb_unit(f);
        fh->mode     = O_DIROPEN;
        fh->smb_fid  = -1;
        fh->dir_eos  = 0;
        fh->dir_stale = 0;
        fh->dir_left  = 0;
        fh->dir_buf   = 0;
        for (r = 0; r < SMB_DIR_BUFS; r++) {
            if (!DirBufUsed[r]) {
                DirBufUsed[r] = 1;
                fh->dir_buf   = r + 1;
                break;
            }
        }
        fh->filesize = 0;
        fh->position = 0;

        strncpy(fh->name, path, SMB_NAME_MAX - 3);
        fh->name[SMB_NAME_MAX - 3] = '\0';
        size_t name_len = strlen(fh->name);
        if (name_len == 0 || fh->name[name_len - 1] != '\\')
            strcat(fh->name, "\\");
        strcat(fh->name, "*");

        r = 0;
    } else
        r = -EMFILE;

io_unlock:
    smb_io_unlock();

    return r;
}

//--------------------------------------------------------------
int smb_dclose(iop_file_t *f)
{
    return smb_close(f);
}

//--------------------------------------------------------------
int smb_dread(iop_file_t *f, iox_dirent_t *dirent)
{
    FHANDLE *fh = (FHANDLE *)f->privdata;
    int r;
    int tid = fh != NULL ? smb_tid(fh->unit) : TID;

    if ((UID == -1) || (tid == -1))
        return -ENOTCONN;

    smb_io_lock();
    tid = fh != NULL ? smb_tid(fh->unit) : TID; // under the lock, as in smb_open

    memset((void *)dirent, 0, sizeof(iox_dirent_t));

    SearchInfo_t *info = (SearchInfo_t *)SearchBuf;

    if (fh->dir_stale) {
        r = -EIO;
        goto io_unlock;
    }

    u8 *batch = fh->dir_buf ? DirBuf[fh->dir_buf - 1] : NULL;
    int count = 0;

    if (fh->dir_left == 0) {
        // FIND_FIRST2 returns the final entry with EndOfSearch set. Do not send
        // FIND_NEXT2 on a search that the server has already closed.
        if (fh->dir_eos) {
            r = 0;
            goto io_unlock;
        }

        if (fh->smb_fid == -1) {
            info->SID = -1;
            r = smb_FindFirstNext2(UID, tid, fh->name, TRANS2_FIND_FIRST2, info, batch, SMB_FIND_BATCH_SIZE, &count);
            // A reply that opened a search owns it even when its entries are rejected, so dclose closes it.
            if (r <= 0 && info->SID != -1) {
                fh->smb_fid = info->SID;
                fh->dir_eos = (info->EOS != 0);
            }
        } else {
            info->SID = fh->smb_fid;
            r         = smb_FindFirstNext2(UID, tid, NULL, TRANS2_FIND_NEXT2, info, batch, SMB_FIND_BATCH_SIZE, &count);
        }
        if (r != 0) {
            if (r > 0) {
                fh->dir_eos = 1; // empty directory or end of list; normal end, not a scan error
                r           = 0;
            }
            goto io_unlock;
        }
        fh->dir_eos  = (info->EOS != 0);
        fh->dir_left = count;
        fh->dir_off  = 0;
    }

    if (batch != NULL) {
        fh->dir_off += smb_FindEntry(&batch[fh->dir_off], info);
        fh->dir_left--;
    }
    smb_statFiller(&info->fileInfo, &dirent->stat);
    strncpy(dirent->name, info->FileName, SMB_NAME_MAX - 1);
    dirent->name[SMB_NAME_MAX - 1] = '\0';
    r = 1;

io_unlock:
    smb_io_unlock();

    return r;
}

//--------------------------------------------------------------
int smb_getstat(iop_file_t *f, const char *filename, iox_stat_t *stat)
{
    int r;
    PathInformation_t info;


    if (!filename)
        return -ENOENT;

    int tid = smb_tid(smb_unit(f));
    if ((UID == -1) || (tid == -1))
        return -ENOTCONN;

    char *path = prepare_path(smb_unit(f), filename, smb_curpath, SMB_PATH_MAX);

    smb_io_lock();
    tid = smb_tid(smb_unit(f)); // under the lock: a keepalive logon may have replaced it

    memset((void *)stat, 0, sizeof(iox_stat_t));

    r = smb_QueryPathInformation(UID, tid, &info, path, 0);
    if (r < 0) {
        goto io_unlock;
    }

    smb_statFiller(&info, stat);

io_unlock:
    smb_io_unlock();

    return r;
}

//--------------------------------------------------------------
int smb_rename(iop_file_t *f, const char *oldname, const char *newname)
{
    int r;


    if ((!oldname) || (!newname))
        return -ENOENT;

    int tid = smb_tid(smb_unit(f));
    if ((UID == -1) || (tid == -1))
        return -ENOTCONN;

    char *oldpath = prepare_path(smb_unit(f), oldname, smb_curpath, SMB_PATH_MAX);
    char *newpath = prepare_path(smb_unit(f), newname, smb_secpath, SMB_PATH_MAX);

    smb_io_lock();
    tid = smb_tid(smb_unit(f)); // under the lock: a keepalive logon may have replaced it

    DPRINTF("smb_rename: oldname=%s newname=%s\n", oldname, newname);

    r = smb_Rename(UID, tid, oldpath, newpath);

    smb_io_unlock();

    return r;
}

//--------------------------------------------------------------
int smb_chdir(iop_file_t *f, const char *dirname)
{
    int r = 0, i;
    PathInformation_t info;


    if (!dirname)
        return -ENOENT;

    int tid = smb_tid(smb_unit(f));
    if ((UID == -1) || (tid == -1))
        return -ENOTCONN;

    char *path = prepare_path(smb_unit(f), dirname, smb_curpath, SMB_PATH_MAX);

    smb_io_lock();
    tid = smb_tid(smb_unit(f)); // under the lock: a keepalive logon may have replaced it

    if ((path[strlen(path) - 2] == '.') && (path[strlen(path) - 1] == '.')) {
        char *p = (char *)smb_curdir[smb_unit(f)];
        for (i = strlen(p) - 1; i >= 0; i--) {
            if (p[i] == '\\') {
                p[i] = 0;
                break;
            }
        }
    } else if (path[strlen(path) - 1] == '.') {
        smb_curdir[smb_unit(f)][0] = 0;
    } else {
        r = smb_QueryPathInformation(UID, tid, &info, path, 0);
        if (r < 0) {
            goto io_unlock;
        }

        if (!(info.FileAttributes & EXT_ATTR_DIRECTORY)) {
            r = -ENOTDIR;
            goto io_unlock;
        }

        strncpy(smb_curdir[smb_unit(f)], path, SMB_PATH_MAX - 1);
    }

io_unlock:
    smb_io_unlock();

    return r;
}

//--------------------------------------------------------------
s64 smb_lseek64(iop_file_t *f, s64 pos, int where)
{
    s64 r;
    FHANDLE *fh = (FHANDLE *)f->privdata;

    smb_io_lock();

    switch (where) {
        case SEEK_CUR:
            r = fh->position + pos;
            if (r > fh->filesize) {
                r = -EINVAL;
                goto io_unlock;
            }
            break;
        case SEEK_SET:
            r = pos;
            if (fh->filesize < pos) {
                r = -EINVAL;
                goto io_unlock;
            }
            break;
        case SEEK_END:
            r = fh->filesize;
            break;
        default:
            r = -EINVAL;
            goto io_unlock;
    }

    fh->position = r;

io_unlock:
    smb_io_unlock();

    return r;
}

//--------------------------------------------------------------
void DMA_sendEE(void *buf, int size, void *EE_addr)
{
    SifDmaTransfer_t dmat;
    int oldstate, id;

    dmat.dest = (void *)EE_addr;
    dmat.size = size;
    dmat.src  = (void *)buf;
    dmat.attr = 0;

    id = 0;
    while (!id) {
        CpuSuspendIntr(&oldstate);
        id = sceSifSetDma(&dmat, 1);
        CpuResumeIntr(oldstate);
    }
    while (sceSifDmaStat(id) >= 0)
        ;
}

//--------------------------------------------------------------
static void smb_GetPasswordHashes(smbGetPasswordHashes_in_t *in, smbGetPasswordHashes_out_t *out)
{
    LM_Password_Hash((const unsigned char *)in->password, (unsigned char *)out->LMhash);
    NTLM_Password_Hash((const unsigned char *)in->password, (unsigned char *)out->NTLMhash);
}

//--------------------------------------------------------------
static int smb_LogOff(void);

static int smb_LogOn(smbLogOn_in_t *logon)
{
    u32 capabilities;
    int r;

    if (UID != -1) {
        smb_LogOff();
    }

    r = smb_Connect(logon->serverIP, logon->serverPort);
    if (r < 0)
        return -SMB_DEVCTL_LOGON_ERR_CONN;

    r = smb_NegotiateProtocol(&capabilities);
    if (r < 0)
        return -SMB_DEVCTL_LOGON_ERR_PROT;

    r = smb_SessionSetupAndX(logon->User, logon->Password, logon->PasswordType, capabilities);
    if (r < 0)
        return -SMB_DEVCTL_LOGON_ERR_LOGON;

    UID = r;

    memcpy((void *)&glogon_info, (void *)logon, sizeof(smbLogOn_in_t));

    keepalive_unlock();

    return 0;
}

//--------------------------------------------------------------
static int smb_LogOff(void)
{
    int r;

    if (UID == -1)
        return -ENOTCONN;

    if (TID1 != -1) {
        smb_closeAll(1);
        smb_TreeDisconnect(UID, TID1);
        TID1 = -1;
    }
    if (TID != -1) {
        smb_closeAll(0);
        smb_TreeDisconnect(UID, TID);
        TID = -1;
    }

    r = smb_LogOffAndX(UID);
    if (r < 0)
        return r;

    UID = -1;

    keepalive_lock();

    smb_Disconnect();

    return 0;
}

//--------------------------------------------------------------
static int smb_GetShareList(smbGetShareList_in_t *getsharelist)
{
    int i, r, sharecount, shareindex;
    char tree_str[64];
    server_specs_t *specs;

    specs = (server_specs_t *)getServerSpecs();

    if (TID != -1) {
        smb_TreeDisconnect(UID, TID);
        TID = -1;
    }

    // Tree Connect on IPC slot
    sprintf(tree_str, "\\\\%s\\IPC$", specs->ServerIP);
    r = smb_TreeConnectAndX(UID, tree_str, NULL, 0);
    if (r < 0)
        return r;

    TID = r;

    if (UID == -1)
        return -ENOTCONN;

    // does a 1st enum to count shares (+IPC)
    r = smb_NetShareEnum(UID, TID, (ShareEntry_t *)&ShareList, 0, 0);
    if (r < 0)
        return r;

    sharecount = r;
    shareindex = 0;

    // now we list the following shares if any
    for (i = 0; i < sharecount; i++) {

        r = smb_NetShareEnum(UID, TID, (ShareEntry_t *)&ShareList, i, 1);
        if (r < 0)
            return r;

        // if the entry is not IPC, we send it on EE, and increment shareindex
        if ((strcmp(ShareList.ShareName, "IPC$")) && (shareindex < getsharelist->maxent)) {
            DMA_sendEE((void *)&ShareList, sizeof(ShareList), (void *)(getsharelist->EE_addr + (shareindex * sizeof(ShareEntry_t))));
            shareindex++;
        }
    }

    // disconnect the tree
    r = smb_TreeDisconnect(UID, TID);
    if (r < 0)
        return r;

    TID = -1;

    // return the number of shares
    return shareindex;
}

//--------------------------------------------------------------
static int smb_OpenShare(smbOpenShare_in_t *openshare)
{
    int r;
    char tree_str[274];
    server_specs_t *specs;

    specs = (server_specs_t *)getServerSpecs();

    // RiptOPL: a new smb0: share closes smb1:'s; the menu opens it again after this one.
    if (TID1 != -1) {
        smb_closeAll(1);
        smb_TreeDisconnect(UID, TID1);
        TID1 = -1;
    }
    if (TID != -1) {
        smb_TreeDisconnect(UID, TID);
        TID = -1;
    }

    sprintf(tree_str, "\\\\%s\\%s", specs->ServerIP, openshare->ShareName);
    r = smb_TreeConnectAndX(UID, tree_str, openshare->Password, openshare->PasswordType);
    if (r < 0)
        return r;

    TID = r;

    memcpy((void *)&gopenshare_info, (void *)openshare, sizeof(smbOpenShare_in_t));

    return 0;
}

//--------------------------------------------------------------
// RiptOPL: smb1:'s share, a second tree on the session smb0:'s share is open on.
static int smb_CloseShare1(void)
{
    if (TID1 == -1)
        return 0;
    smb_closeAll(1);
    smb_TreeDisconnect(UID, TID1);
    TID1 = -1;
    return 0;
}

static int smb_OpenShare1(smbOpenShare_in_t *openshare)
{
    int r;
    char tree_str[274];
    server_specs_t *specs;

    if (UID == -1 || TID == -1)
        return -ENODEV;
    smb_CloseShare1();

    specs = (server_specs_t *)getServerSpecs();
    sprintf(tree_str, "\\\\%s\\%s", specs->ServerIP, openshare->ShareName);
    r = smb_TreeConnectAndX(UID, tree_str, openshare->Password, openshare->PasswordType);
    if (r < 0)
        return r;

    TID1 = r;
    if (openshare != &gopenshare1_info)
        memcpy((void *)&gopenshare1_info, (void *)openshare, sizeof(smbOpenShare_in_t));

    return 0;
}

// smb1:'s devctls: OPENSHARE, CLOSESHARE, and ECHO, which says whether its share is open without a
// round trip (smb0:'s ECHO tests the session both use). Called with the IO lock held.
static int smb_devctl1(int cmd, void *arg)
{
    switch (cmd) {
        case SMB_DEVCTL_OPENSHARE: {
            int r         = smb_OpenShare1((smbOpenShare_in_t *)arg);
            share1_wanted = r == 0;
            return r;
        }
        case SMB_DEVCTL_CLOSESHARE:
            share1_wanted = 0;
            return smb_CloseShare1();
        case SMB_DEVCTL_ECHO:
            return (UID != -1 && TID != -1 && TID1 != -1) ? 0 : -ENODEV;
    }
    return -EINVAL;
}

//--------------------------------------------------------------
static int smb_CloseShare(void)
{
    int r;

    if (TID == -1)
        return -ENOTCONN;

    smb_CloseShare1(); // RiptOPL: smb1:'s share goes with smb0:'s
    smb_closeAll(0);

    r = smb_TreeDisconnect(UID, TID);
    if (r < 0)
        return r;

    TID = -1;

    return 0;
}

//--------------------------------------------------------------
static int smb_EchoServer(smbEcho_in_t *echo)
{
    return smb_Echo(echo->echo, echo->len);
}

//--------------------------------------------------------------
static int smb_QueryDiskInfo(smbQueryDiskInfo_out_t *querydiskinfo)
{
    if ((UID == -1) || (TID == -1))
        return -ENOTCONN;

    return smb_QueryInformationDisk(UID, TID, querydiskinfo);
}

//--------------------------------------------------------------
int smb_devctl(iop_file_t *f, const char *devname, int cmd, void *arg, unsigned int arglen, void *bufp, unsigned int buflen)
{
    int r = 0;

    (void)devname;
    (void)arglen;
    (void)buflen;

    smb_io_lock();

    if (smb_unit(f) == 1) {
        r = smb_devctl1(cmd, arg);
        smb_io_unlock();
        return r;
    }
    // These close smb1:'s share; the caller opens it again if it still wants it.
    if (cmd == SMB_DEVCTL_LOGON || cmd == SMB_DEVCTL_LOGOFF || cmd == SMB_DEVCTL_OPENSHARE || cmd == SMB_DEVCTL_CLOSESHARE)
        share1_wanted = 0;

    switch (cmd) {

        case SMB_DEVCTL_GETPASSWORDHASHES:
            smb_GetPasswordHashes((smbGetPasswordHashes_in_t *)arg, (smbGetPasswordHashes_out_t *)bufp);
            r = 0;
            break;

        case SMB_DEVCTL_LOGON:
            r = smb_LogOn((smbLogOn_in_t *)arg);
            break;

        case SMB_DEVCTL_LOGOFF:
            r = smb_LogOff();
            break;

        case SMB_DEVCTL_GETSHARELIST:
            r = smb_GetShareList((smbGetShareList_in_t *)arg);
            break;

        case SMB_DEVCTL_OPENSHARE:
            r = smb_OpenShare((smbOpenShare_in_t *)arg);
            break;

        case SMB_DEVCTL_CLOSESHARE:
            r = smb_CloseShare();
            break;

        case SMB_DEVCTL_ECHO:
            r = smb_EchoServer((smbEcho_in_t *)arg);
            break;

        case SMB_DEVCTL_QUERYDISKINFO:
            r = smb_QueryDiskInfo((smbQueryDiskInfo_out_t *)bufp);
            break;

        default:
            r = -EINVAL;
    }

    smb_io_unlock();

    return r;
}
