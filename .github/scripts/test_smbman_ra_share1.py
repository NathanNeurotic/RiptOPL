"""SMB1 driver (smbman-ra), smb1: the Ember Share: retiring the handles of a closed share, and when
the keepalive's logon opens smb1: again."""
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
fio = (root / "modules/network/smbman-ra/smb_fio.c").read_text()


def function(source, signature):
    start = source.index(signature)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end] + "\n"


code = r"""
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;
typedef struct { int unit; void *privdata; } iop_file_t;
#define O_RDONLY 1
#define O_DIROPEN 0x100
#define SMB_NAME_MAX 256
enum { SMB_DEVCTL_GETPASSWORDHASHES = 1, SMB_DEVCTL_LOGON, SMB_DEVCTL_LOGOFF, SMB_DEVCTL_GETSHARELIST,
       SMB_DEVCTL_OPENSHARE, SMB_DEVCTL_CLOSESHARE, SMB_DEVCTL_ECHO, SMB_DEVCTL_QUERYDISKINFO };
typedef struct { int x; } smbGetPasswordHashes_in_t, smbGetPasswordHashes_out_t, smbLogOn_in_t,
    smbGetShareList_in_t, smbOpenShare_in_t, smbEcho_in_t, smbQueryDiskInfo_out_t;
static int UID = 1, TID = 10, TID1 = 11, closes[64], nclose, open1_result;
static int smb_Close(int uid, int tid, int fid) { (void)uid; closes[nclose++] = tid * 100 + fid; return 0; }
static int smb_FindClose2(int uid, int tid, int sid) { (void)uid; (void)tid; (void)sid; return 0; }
static int smb_AbortConnection(void) { return 0; }
static void smb_io_lock(void) {}
static void smb_io_unlock(void) {}
static void smb_GetPasswordHashes(smbGetPasswordHashes_in_t *in, smbGetPasswordHashes_out_t *out) { (void)in; (void)out; }
static int smb_LogOn(smbLogOn_in_t *a) { (void)a; return 0; }
static int smb_LogOff(void) { return 0; }
static int smb_GetShareList(smbGetShareList_in_t *a) { (void)a; return 0; }
static int smb_OpenShare(smbOpenShare_in_t *a) { (void)a; return 0; }
static int smb_CloseShare(void) { return 0; }
static int smb_EchoServer(smbEcho_in_t *a) { (void)a; return 0; }
static int smb_QueryDiskInfo(smbQueryDiskInfo_out_t *a) { (void)a; return 0; }
static int smb_CloseShare1(void) { TID1 = -1; return 0; }
static int smb_OpenShare1(smbOpenShare_in_t *a) { (void)a; if (open1_result == 0) TID1 = 11; return open1_result; }
"""
start = fio.index("typedef struct", fio.index("#define SMB_NAME_MAX"))
code += fio[start:fio.index("} FHANDLE;", start) + len("} FHANDLE;")] + "\n"
code += "#define MAX_FDHANDLES 4\nstatic FHANDLE smbman_fdhandles[MAX_FDHANDLES];\nstatic u8 DirBufUsed[4];\n"
code += "static int share1_wanted = 0;\n"
code += function(fio, "static int smb_unit(") + function(fio, "static int smb_tid(")
code += function(fio, "static FHANDLE *smbman_getfilefreeslot(")
code += function(fio, "void smb_closeAll(") + function(fio, "int smb_close(")
code += function(fio, "static int smb_devctl1(") + function(fio, "int smb_devctl(")
code += r"""
static FHANDLE *take(iop_file_t *f, int unit, int mode, int fid) {
    FHANDLE *fh = smbman_getfilefreeslot();
    assert(fh != NULL);
    memset(fh, 0, sizeof(*fh));
    fh->f = f, fh->unit = unit, fh->mode = mode, fh->smb_fid = fid;
    f->unit = unit, f->privdata = fh;
    return fh;
}
static int devctl(int unit, int cmd) {
    iop_file_t f = {unit, NULL};
    smbOpenShare_in_t arg = {0};
    return smb_devctl(&f, "smb", cmd, &arg, sizeof(arg), NULL, 0);
}
int main(void) {
    iop_file_t f0, f1, d1, extra[MAX_FDHANDLES];
    for (int i = 0; i < MAX_FDHANDLES; i++)
        smbman_fdhandles[i].smb_fid = -1;

    // Closing smb1: retires its file and its unfinished search; smb0:'s file is left alone.
    FHANDLE *h0 = take(&f0, 0, O_RDONLY, 5), *h1 = take(&f1, 1, O_RDONLY, 6), *hd = take(&d1, 1, O_DIROPEN, 7);
    smb_closeAll(1);
    TID1 = -1;
    assert(nclose == 1 && closes[0] == 1106); // only smb1:'s file, on smb1:'s tree; no Close for a search id
    assert(h1->smb_fid == -1 && h1->f == &f1 && hd->smb_fid == -1 && hd->dir_stale && h0->smb_fid == 5);

    // The retired handles still close, and their slots come free: open/close cycles cannot exhaust
    // the table.
    assert(smb_close(&f1) == -EBADF && h1->f == NULL);
    assert(smb_close(&d1) == 0 && hd->f == NULL);
    for (int round = 0; round < 3; round++) {
        TID1 = 11;
        for (int i = 0; i < MAX_FDHANDLES - 1; i++)
            take(&extra[i], 1, O_RDONLY, 20 + i);
        assert(smbman_getfilefreeslot() == NULL);
        smb_closeAll(1);
        TID1 = -1;
        for (int i = 0; i < MAX_FDHANDLES - 1; i++)
            assert(smb_close(&extra[i]) == -EBADF);
    }
    assert(smbman_getfilefreeslot() != NULL && h0->f == &f0 && h0->smb_fid == 5);

    // A directory opened but not read yet has no search id; it is retired too, so it never starts
    // its search on a share opened later under smb1:. smb0:'s unread directory is left alone.
    iop_file_t u0, u1;
    FHANDLE *hu0 = take(&u0, 0, O_DIROPEN, -1), *hu1 = take(&u1, 1, O_DIROPEN, -1);
    nclose = 0;
    TID1 = 11;
    smb_closeAll(1);
    TID1 = -1;
    assert(nclose == 0 && hu1->dir_stale && hu1->f == &u1 && !hu0->dir_stale);
    assert(smb_close(&u1) == 0 && hu1->f == NULL);
    assert(smb_close(&u0) == 0 && hu0->f == NULL);

    // The keepalive opens smb1: again only while the caller wants it.
    open1_result = 0;
    assert(devctl(1, SMB_DEVCTL_OPENSHARE) == 0 && share1_wanted);
    assert(devctl(0, SMB_DEVCTL_ECHO) == 0 && share1_wanted);
    assert(devctl(1, SMB_DEVCTL_CLOSESHARE) == 0 && !share1_wanted);
    assert(devctl(1, SMB_DEVCTL_OPENSHARE) == 0 && share1_wanted);
    open1_result = -ENOENT;
    assert(devctl(1, SMB_DEVCTL_OPENSHARE) == -ENOENT && !share1_wanted);
    open1_result = 0;
    int unit0_closes[] = {SMB_DEVCTL_LOGON, SMB_DEVCTL_LOGOFF, SMB_DEVCTL_OPENSHARE, SMB_DEVCTL_CLOSESHARE};
    for (unsigned i = 0; i < sizeof(unit0_closes) / sizeof(unit0_closes[0]); i++) {
        assert(devctl(1, SMB_DEVCTL_OPENSHARE) == 0 && share1_wanted);
        assert(devctl(0, unit0_closes[i]) == 0 && !share1_wanted);
    }
    puts("PASS: smb1: retires its handles when its share closes, and is reopened only while wanted");
    return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="smbman-share1-") as tmp:
    source = Path(tmp) / "test.c"
    exe = Path(tmp) / "test"
    source.write_text(code)
    compiler = shutil.which("gcc") or shutil.which("clang")
    assert compiler, "A C host compiler is required"
    subprocess.run([compiler, "-std=gnu11", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
