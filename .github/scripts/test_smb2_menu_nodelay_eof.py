"""The SMB2/3 menu driver disables Nagle on its TCP socket and stops reads at the known file size.

Compiles the real smb2man_wait, smb2man_tcp_connect and smb2man_read from smb2man.c against a
loopback TCP listener and a scripted usmb2_pread stub, and checks that imports.lst exports
I_lwip_setsockopt for the IOP build.
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'modules/network/smb2man/smb2man.c').read_text(encoding='utf-8')
imports = (ROOT / 'modules/network/smb2man/imports.lst').read_text(encoding='utf-8')

ps2ip_block = imports[imports.index('ps2ip_IMPORTS_start'):imports.index('ps2ip_IMPORTS_end')]
assert 'I_lwip_setsockopt' in ps2ip_block.splitlines(), 'imports.lst must import I_lwip_setsockopt'


def function(signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2]


program = r'''
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

@STATUS@
#ifndef STATUS_END_OF_FILE
#define STATUS_END_OF_FILE 0xC0000011u
#endif
#define SMB2MAN_CONNECT_MS 5000
#define SMB2MAN_IO_MAX     65536
#define SMB2MAN_IOCTL(fd, cmd, arg) ioctl(fd, cmd, arg)
#define LOCK()   (++locked)
#define UNLOCK() (--locked)

typedef struct { void *privdata; } iop_file_t;
struct usmb2_context { int fd; uint32_t status; };
@FILE_STRUCT@

static struct usmb2_context context = { .fd = 3, .status = 0 };
static struct usmb2_context *smb2 = &context;
static struct smb2man_file file_table[1];
static uint32_t io_read_max = SMB2MAN_IO_MAX;
static uint32_t conn_ip;
static int conn_port;
static int locked;
static int pread_calls;
static int last_n;
static uint64_t last_offset;
static int call_ns[8];
static uint64_t backing_size;

static void smb2man_sock_close(int fd) { close(fd); }
static void smb2man_check_session(void) {}
static int smb2man_lock_file(iop_file_t *f)
{
    (void)f;
    LOCK();
    return 0;
}

static int32_t usmb2_pread(struct usmb2_context *u, uint8_t *fid, uint8_t *buf, int n, uint64_t offset)
{
    (void)fid;
    if (pread_calls < 8)
        call_ns[pread_calls] = n;
    pread_calls++;
    last_n = n;
    last_offset = offset;
    if (offset >= backing_size) {
        u->status = STATUS_END_OF_FILE;
        return -1;
    }
    uint64_t avail = backing_size - offset;
    int give = (uint64_t)n < avail ? n : (int)avail;
    for (int i = 0; i < give; i++)
        buf[i] = (uint8_t)(((offset + (uint64_t)i) * 7u + 3u) & 0xffu);
    u->status = 0;
    return give;
}

@CODE@

static void reset_file(uint64_t fsize, uint64_t fpos, uint64_t bsize)
{
    memset(&file_table[0], 0, sizeof(file_table[0]));
    file_table[0].size = fsize;
    file_table[0].pos = fpos;
    file_table[0].used = 1;
    backing_size = bsize;
    pread_calls = 0;
    last_n = -1;
    last_offset = 0;
    memset(call_ns, 0, sizeof(call_ns));
    context.fd = 3;
    context.status = 0;
}

static void test_tcp_nodelay(void)
{
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    assert(srv >= 0);

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port = 0;
    assert(bind(srv, (struct sockaddr *)&sin, sizeof(sin)) == 0);
    assert(listen(srv, 4) == 0);

    socklen_t slen = sizeof(sin);
    assert(getsockname(srv, (struct sockaddr *)&sin, &slen) == 0);
    conn_ip = htonl(INADDR_LOOPBACK);
    conn_port = ntohs(sin.sin_port);

    int fd = smb2man_tcp_connect();
    assert(fd >= 0);
    int acc = accept(srv, NULL, NULL);
    assert(acc >= 0);

    int nodelay = 0;
    socklen_t optlen = sizeof(nodelay);
    assert(getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, &optlen) == 0);
    assert(nodelay != 0);

    close(fd);
    close(acc);
    close(srv);
}

static void test_read_eof_clamp(void)
{
    static uint8_t buf[131072];
    iop_file_t f = {0};

    /* 1. Small file read with an oversized buffer stops at file->size without a second EOF read. */
    reset_file(100, 0, 100);
    assert(smb2man_read(&f, buf, 4096) == 100);
    assert(file_table[0].pos == 100 && pread_calls == 1 && last_n == 100 && !locked);
    for (int i = 0; i < 100; i++)
        assert(buf[i] == (uint8_t)((i * 7u + 3u) & 0xffu));

    /* 2. Reading again at EOF returns 0 without hitting the wire. */
    pread_calls = 0;
    assert(smb2man_read(&f, buf, 4096) == 0);
    assert(pread_calls == 0 && !locked);

    /* 3. Reading past EOF (after seeking beyond file->size) returns 0 without hitting the wire. */
    reset_file(100, 200, 100);
    assert(smb2man_read(&f, buf, 64) == 0);
    assert(pread_calls == 0 && !locked);

    /* 4. Multi-chunk read crossing io_read_max (64 KB) clamps the final chunk cleanly. */
    reset_file(70000, 0, 70000);
    assert(smb2man_read(&f, buf, 131072) == 70000);
    assert(file_table[0].pos == 70000 && pread_calls == 2 && !locked);
    assert(call_ns[0] == 65536 && call_ns[1] == 4464);

    /* 5. >4 GiB file: no 32-bit truncation near start or near end. */
    reset_file(0x1C0001234ULL, 0, 0x1C0001234ULL);
    assert(smb2man_read(&f, buf, 1024) == 1024);
    assert(pread_calls == 1 && last_n == 1024 && file_table[0].pos == 1024 && !locked);

    reset_file(0x1C0001234ULL, 0x1C0001000ULL, 0x1C0001234ULL);
    assert(smb2man_read(&f, buf, 4096) == 0x234);
    assert(pread_calls == 1 && last_n == 0x234 && last_offset == 0x1C0001000ULL);
    assert(file_table[0].pos == 0x1C0001234ULL && !locked);

    /* 6. File shrank on the server after open: existing STATUS_END_OF_FILE break still works. */
    reset_file(1000, 0, 400);
    assert(smb2man_read(&f, buf, 1000) == 400);
    assert(file_table[0].pos == 400 && pread_calls == 2 && !locked);

    /* 7. Zero and negative sizes. */
    reset_file(100, 0, 100);
    assert(smb2man_read(&f, buf, 0) == 0 && pread_calls == 0 && !locked);
    assert(smb2man_read(&f, buf, -1) == -EINVAL && pread_calls == 0 && !locked);
}

int main(void)
{
    test_tcp_nodelay();
    test_read_eof_clamp();
    puts("SMB2/3 menu driver: TCP_NODELAY set and reads clamped at EOF");
    return 0;
}
'''

status_defs = '\n'.join(re.findall(r'^#define STATUS_\w+ +0x\w+$', source, re.M))
file_struct = source[source.index('struct smb2man_file\n{'):source.index('};', source.index('struct smb2man_file\n{')) + 2]
code = '\n'.join([
    function('static int smb2man_wait('),
    function('static int smb2man_tcp_connect('),
    function('static int smb2man_read('),
])
program = (
    program
    .replace('@STATUS@', status_defs)
    .replace('@FILE_STRUCT@', file_struct)
    .replace('@CODE@', code)
)

with tempfile.TemporaryDirectory() as tmp:
    c, exe = Path(tmp) / 'nodelay_eof.c', Path(tmp) / 'nodelay_eof'
    c.write_text(program, encoding='utf-8')
    subprocess.run(
        ['cc', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-o', str(exe), str(c)],
        check=True,
    )
    subprocess.run([str(exe)], check=True)
