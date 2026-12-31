"""smbman-ra (the menu's SMB1 driver) keeps the server's lengths and long paths inside its buffers (#991).

Compiles the real GetSMBServerReply() and smb_ReadAndX() from smb.c, and prepare_path(), smb_open() and
smb_dopen() from smb_fio.c, and runs them on scripted replies. RecvData() checks that every byte lands in SMB_buf or
in the caller's buffer, and that the driver never waits for bytes the reply does not have. After a reply that
makes sense, an error reply included, the next one starts where this one ended. After any other the
connection is closed, so nothing left of it is taken for the next one.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
folder = root / 'modules/network/smbman-ra'
smb = (folder / 'smb.c').read_text(encoding='utf-8')
fio = (folder / 'smb_fio.c').read_text(encoding='utf-8')


def cut(source, pattern):
    match = re.search(pattern, source, re.M | re.S)
    assert match, 'not found: ' + pattern
    return match.group(0) + '\n'


def function(source, name):
    return cut(source, r'^(static )?(int|void|u8|char) \*?' + name + r'\([^;{]*\)[^;{]*\{.*?^\}')


program = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int16_t s16;
typedef int64_t s64;
#define O_TRUNC 0x400
#define O_APPEND 0x100
#define O_DIROPEN 0x8
typedef struct { int unit; void *privdata; } iop_file_t;
typedef struct { int x; } ShareEntry_t, smbQueryDiskInfo_out_t; /* from ps2smb.h, not used here */
''' + (folder / 'smb.h').read_text(encoding='utf-8').replace('#include "ps2smb.h"', '') + cut(smb, r'^#define ZERO_PKT_ALIGNED.*?$') + cut(smb, r'^(static )?struct\n\{\n[^}]*?u32 sessionHeader;.*?SMB_buf;') + r'''
static int main_socket;
static u8 stream[70000];
static int stream_len, stream_pos, waited, aborted; /* waited: a receive for more than the server sent */
static struct { char before[64], data[4096], after[64]; } user;

static int inside(const void *p, int size, const void *start, size_t length)
{
    return (const char *)p >= (const char *)start && size <= (const char *)start + length - (const char *)p;
}
static int RecvData(int sock, char *buf, int size, int timeout_ms)
{
    (void)sock, (void)timeout_ms;
    assert(size > 0 && (inside(buf, size, &SMB_buf, sizeof(SMB_buf)) || inside(buf, size, user.data, sizeof(user.data))));
    if (size > stream_len - stream_pos) {
        waited = 1;
        return 0;
    }
    memcpy(buf, stream + stream_pos, size);
    stream_pos += size;
    return size;
}
int smb_AbortConnection(void) { return aborted = 1; }
static int SendData(int sock, char *buf, int size) { (void)sock, (void)buf; return size; }
''' + ''.join(function(smb, f) for f in ('nb_SetSessionMessage', 'nb_GetSessionMessageLength', 'nb_GetPacketType',
                                         'GetSMBServerReply', 'smb_ReadAndX')) + r'''
#define HEAD ((int)sizeof(ReadAndXResponse_t))

/* A READ_ANDX reply of `length` bytes with these fields; its bytes from the headers on count up. */
static void reply(int length, u32 status, int offset, u32 data)
{
    ReadAndXResponse_t head;
    memset(&head, 0, sizeof(head));
    head.smbH.Magic = SMB_MAGIC;
    head.smbH.Eclass = (short)status;
    head.smbH.Ecode = (short)(status >> 16);
    head.DataOffset = (u16)offset;
    head.DataLengthLow = (u16)data;
    head.DataLengthHigh = data >> 16;
    for (int i = 0; i < (int)sizeof(stream); i++)
        stream[i] = (u8)i;
    stream[0] = 0, stream[1] = (u8)(length >> 16), stream[2] = (u8)(length >> 8), stream[3] = (u8)length;
    memcpy(stream + 4, &head, sizeof(head));
    stream_len = 4 + length;
    stream_pos = waited = aborted = 0;
    memset(&user, 0x5A, sizeof(user));
}
static int read_file(int nbytes)
{
    int r = smb_ReadAndX(1, 2, 3, 0, user.data, nbytes);
    assert(!waited && (aborted || stream_pos == stream_len));
    for (int i = 0; i < 64; i++)
        assert(user.before[i] == 0x5A && user.after[i] == 0x5A);
    for (int i = r > 0 ? r : 0; i < (int)sizeof(user.data); i++)
        assert(user.data[i] == 0x5A); /* nothing past what was reported read */
    return r;
}
#define IN_STEP (stream_pos == stream_len && !aborted)

''' + cut(fio, r'^#define SMB_NAME_MAX .*?^\} FHANDLE;') + r'''
#define SMB_PATH_MAX 1024
#define SMB_DIR_BUFS 4
static u8 DirBufUsed[SMB_DIR_BUFS];
static char smb_curdir[2][SMB_PATH_MAX], smb_curpath[SMB_PATH_MAX];
static int UID = 1, TID = 2;
static FHANDLE handle;
static FHANDLE *smbman_getfilefreeslot(void) { return handle.f == NULL ? &handle : NULL; }
static int smb_unit(iop_file_t *f) { return f->unit; }
static int smb_tid(int unit) { (void)unit; return TID; }
static void smb_io_lock(void) {}
static void smb_io_unlock(void) {}
int smb_QueryPathInformation(int uid, int tid, PathInformation_t *info, char *path, int basic)
{
    (void)uid, (void)tid, (void)path, (void)basic;
    info->FileAttributes = EXT_ATTR_DIRECTORY;
    return 0;
}
int smb_OpenAndX(int uid, int tid, char *filename, s64 *filesize, int mode)
{
    (void)uid, (void)tid, (void)filename, (void)mode;
    *filesize = 0;
    return 7;
}
''' + ''.join(function(fio, f) for f in ('prepare_path', 'smb_open', 'smb_dopen')) + r'''
int main(void)
{
    /* Whole and short reads, with the padding byte that Samba and Windows send. */
    reply(HEAD + 1 + 512, 0, HEAD + 1, 512);
    assert(read_file(512) == 512 && IN_STEP && !memcmp(user.data, stream + 4 + HEAD + 1, 512));
    reply(HEAD + 100, 0, HEAD, 100);
    assert(read_file(512) == 100 && IN_STEP && !memcmp(user.data, stream + 4 + HEAD, 100));

    /* End of the file: no data, with the offset set or 0, with padding or none. */
    reply(HEAD + 1, 0, HEAD + 1, 0);
    assert(read_file(512) == 0 && IN_STEP);
    reply(HEAD + 1, 0, 0, 0);
    assert(read_file(512) == 0 && IN_STEP);
    reply(HEAD, 0, 0, 0);
    assert(read_file(512) == 0 && IN_STEP);

    /* An error reply is 35 bytes. Waiting for the read headers took 3 s and then the next reply's bytes. */
    reply(35, 0xC0000022, 0, 0);
    assert(read_file(512) == -EIO && IN_STEP);
    reply(HEAD - 1, 0, HEAD, 8); /* no error, but too short for a read */
    assert(read_file(512) == -EIO && aborted);

    /* Lengths that fit neither the reply, nor the request, nor SMB_buf. */
    reply(HEAD + 1024, 0, HEAD, 1024); /* more than asked for */
    assert(read_file(512) == -EIO);
    reply(HEAD + 512, 0, HEAD, 0x80000200u); /* negative */
    assert(read_file(512) == -EIO);
    reply(HEAD + 512, 0, HEAD - 1, 512); /* starts in the headers */
    assert(read_file(512) == -EIO);
    reply(HEAD + 100, 0, HEAD, 512); /* ends past the reply */
    assert(read_file(512) == -EIO);
    reply(HEAD + 100, 0, HEAD + 101, 1); /* starts past it */
    assert(read_file(512) == -EIO);
    reply(60000, 0, 59000, 512); /* padding larger than SMB_buf, with data and without */
    assert(read_file(512) == -EIO);
    reply(60000, 0, 0, 0);
    assert(read_file(512) == -EIO);

    /* Every other command takes its whole reply into SMB_buf. */
    int most = sizeof(SMB_buf.smb);
    reply(most, 0, 0, 0);
    assert(GetSMBServerReply(0, NULL, 0) == most && IN_STEP);
    reply(most + 1, 0, 0, 0);
    assert(GetSMBServerReply(0, NULL, 0) < 0 && aborted);
    reply(0, 0, 0, 0);
    assert(GetSMBServerReply(0, NULL, 0) < 0);

    /* Paths: joined as before, and terminated where the current folder fills the buffer. */
    struct { char path[64], after[8]; } out;
    memset(&out, 'x', sizeof(out));
    strcpy(smb_curdir[0], "sub");
    assert(!strcmp(prepare_path(0, "/game/foo.iso", out.path, sizeof(out.path)), "sub\\game\\foo.iso"));
    memset(smb_curdir[0], 'A', 200);
    prepare_path(0, "b", out.path, sizeof(out.path));
    assert(strlen(out.path) < sizeof(out.path) && out.after[0] == 'x');

    /* A folder's search pattern has to fit the handle. One that does not is refused, not cut short to another folder. */
    static char name[SMB_PATH_MAX];
    iop_file_t file = {0, NULL};
    memset(smb_curdir, 0, sizeof(smb_curdir));
    assert(smb_dopen(&file, "") == 0 && !strcmp(handle.name, "\\*"));
    handle.f = NULL;
    memset(name, 'd', SMB_NAME_MAX - 4); /* with the leading backslash, "\*" and the NUL: all of handle.name */
    assert(smb_dopen(&file, name) == 0 && strlen(handle.name) == SMB_NAME_MAX - 1 && !strcmp(handle.name + SMB_NAME_MAX - 3, "\\*"));
    handle.f = NULL;
    name[SMB_NAME_MAX - 4] = '/'; /* already ends with the separator */
    assert(smb_dopen(&file, name) == 0 && strlen(handle.name) == SMB_NAME_MAX - 1 && !strcmp(handle.name + SMB_NAME_MAX - 3, "\\*"));
    handle.f = NULL;
    name[SMB_NAME_MAX - 4] = 'd';
    assert(smb_dopen(&file, name) == -ENAMETOOLONG && handle.f == NULL);
    memset(name, 'f', 400); /* a file opens by its whole path; the handle keeps a terminated start of it */
    memset(&handle, 'x', sizeof(handle));
    handle.f = NULL;
    assert(smb_open(&file, name, 0, 0) == 0 && strlen(handle.name) == SMB_NAME_MAX - 1);

    puts("smbman-ra: reply lengths, end of file, error replies and long paths passed");
    return 0;
}
'''

assert re.search(r'memset\(\(void \*\)dirent, 0, sizeof\(iox_dirent_t\)\);.*strncpy\(dirent->name, info->FileName, SMB_NAME_MAX - 1\);',
                 fio, re.S), 'smb_dread: a name of the full length is no longer terminated'

with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'bounds'
    subprocess.run(['cc', '-std=gnu99', '-Wall', '-Werror', '-Wno-stringop-truncation', '-Wno-unused-variable',
                    '-x', 'c', '-', '-o', str(exe)], input=program, text=True, check=True)
    subprocess.run([str(exe)], check=True)
