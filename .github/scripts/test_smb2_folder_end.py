"""The SMB2/3 menu driver tells the end of a folder, an empty folder and a failed read apart.

Compiles the real smb2man_querydir and smb2man_dread against scripted server replies. A server ends a
listing with STATUS_NO_MORE_FILES. For a folder that holds nothing, not even "." and "..", it may answer the
first request with STATUS_NO_SUCH_FILE, as on SMB1 ([MS-SMB2] 3.3.5.18 allows both).
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'modules/network/smb2man/smb2man.c').read_text(encoding='utf-8')


def function(signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2]


program = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
@STATUS@
#define SMB2MAN_DIRBUF 4096
#define CMD_QUERYDIR   14
#define LOCK()         (++locked)
#define UNLOCK()       (--locked)
#define htole32(x)     (x)
typedef struct { void *privdata; } iop_file_t;
typedef struct { int mode; } iox_stat_t;
typedef struct { char name[256]; iox_stat_t stat; void *privdata; } iox_dirent_t;
static struct usmb2_context { int fd; uint8_t buf[256]; } context, *smb2 = &context;
@DIR@
static int worker_busy, locked, requests;
static const uint32_t *replies; /* one status for each request; 0 brings two entries */
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static int smb2man_dir_live(const struct smb2man_dir *d) { return d->session == 1; }
static void smb2man_check_session(void) {}
static void smb2man_fill_stat(iox_stat_t *s, const uint8_t *t, uint64_t size, uint32_t attr) { (void)t; (void)size; s->mode = (int)attr; }
static void smb2man_name_utf8(char *out, int max, const uint8_t *in, int units)
{
    assert(units < max);
    for (int i = 0; i < units; i++)
        out[i] = (char)in[2 * i];
    out[units] = '\0';
}
static uint32_t usmb2_build_request(struct usmb2_context *c, int cmd, int size, int credits, const void *out, int outlen, uint8_t *in, int inmax)
{
    (void)size; (void)credits; (void)out; (void)outlen; (void)inmax;
    assert(cmd == CMD_QUERYDIR);
    uint32_t status = replies[requests++], next = 72, length = 2, total = 72 + 66;
    if (status == 0) {
        memset(in, 0, total);
        memcpy(in, &next, 4);
        memcpy(in + 60, &length, 4);
        in[64] = 'A';
        memcpy(in + 72 + 60, &length, 4);
        in[72 + 64] = 'B';
        memcpy(&c->buf[4], &total, 4);
    }
    return status;
}
@CODE@
/* Reads the folder: how many entries came, and what the last call returned. */
static int list(const uint32_t *script, int fd, int *last)
{
    static struct smb2man_dir d;
    iop_file_t f = {&d};
    iox_dirent_t entry;
    int n = 0;
    memset(&d, 0, sizeof(d));
    d.session = 1;
    replies = script;
    requests = 0;
    context.fd = fd;
    while ((*last = smb2man_dread(&f, &entry)) > 0) {
        assert(!strcmp(entry.name, n % 2 ? "B" : "A"));
        n++;
    }
    assert(!locked && smb2man_dread(&f, &entry) <= 0);
    return n;
}
int main(void)
{
    int last;
    assert(list((const uint32_t[]){0, 0, STATUS_NO_MORE_FILES}, 3, &last) == 4 && last == 0 && requests == 3);
    assert(list((const uint32_t[]){STATUS_NO_MORE_FILES}, 3, &last) == 0 && last == 0 && requests == 1);
    assert(list((const uint32_t[]){STATUS_NO_SUCH_FILE, STATUS_NO_SUCH_FILE}, 3, &last) == 0);
    assert(last == 0 && requests == 1); /* empty, and nothing more is asked */
    assert(list((const uint32_t[]){0, STATUS_ACCESS_DENIED, STATUS_ACCESS_DENIED}, 3, &last) == 2 && last == -EIO);
    assert(list((const uint32_t[]){STATUS_NO_SUCH_FILE, STATUS_NO_SUCH_FILE}, -1, &last) == 0 && last == -EIO); /* connection lost */
    puts("SMB2/3 folders: the end, an empty folder and a failed read are told apart");
    return 0;
}
'''
program = program.replace('@STATUS@', '\n'.join(re.findall(r'^#define STATUS_\w+ +0x\w+$', source, re.M)))
program = program.replace('@DIR@', source[source.index('struct smb2man_dir\n{'):source.index('};', source.index('struct smb2man_dir\n{')) + 2])
program = program.replace('@CODE@', function('static int smb2man_querydir(') + '\n' + function('static int smb2man_dread('))
with tempfile.TemporaryDirectory() as tmp:
    c, exe = Path(tmp) / 'folder.c', Path(tmp) / 'folder'
    c.write_text(program, encoding='utf-8')
    subprocess.run(['cc', '-std=gnu11', '-Wall', '-Werror', '-fsanitize=address,undefined', '-o', str(exe), str(c)], check=True)
    subprocess.run([str(exe)], check=True)
