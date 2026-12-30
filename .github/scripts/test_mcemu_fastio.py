"""Run mcemu's Fast I/O hooks with a fixed EE receive buffer and injected transfer failures."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
rpc = (root / "modules/mcemu/mcemu_rpc.c").read_text(encoding="utf-8")
program = r'''
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef uintptr_t u32; /* pass host pointers as EE addresses */
typedef uint64_t u64;
typedef struct { void *src, *dest; int size, attr; } SifDmaTransfer_t;
typedef struct { void *server; } SifRpcClientData_t;
typedef int SifRpcReceiveData_t;
#define DPRINTF(...) ((void)0)
static void *allocation;
static int fail_alloc;
#define _SysAlloc(n) (allocation = fail_alloc ? NULL : malloc(n))
#define _SysFree free
#define CpuSuspendIntr(s) (*(s) = 1)
#define CpuResumeIntr(s) assert((s) == 1)
#define LIBMC_RPC_BUFFER_SIZE 128
#define LIBMC_RPCNO 0x80000400
static int transferred, short_io, fail_dma, fail_rpc, calls, dmas, last, fail_get, fail_bind;
static int dma_busy;
static unsigned char ee[4096] __attribute__((aligned(64)));
static int SifBindRpc(SifRpcClientData_t *p, u32 id, int mode) {
    p->server = fail_bind ? NULL : ee; return fail_bind == 1 ? -1 : 0;
}
static int file_io(int fd, void *buf, int len) {
    assert(!dma_busy);
    if (fd < 0) return fd;
    if (short_io) return short_io == 1 ? len - 1 : 0;
    if (fd == 2) assert(!memcmp(buf, ee + transferred, len));
    transferred += len;
    return len;
}
static int (*pMcRead)(int, void *, int) = file_io, (*pMcWrite)(int, void *, int) = file_io;
static int sceSifSetDma(SifDmaTransfer_t *d, int n) {
    assert(n == 1 && d->src == allocation && d->dest == ee);
    last = d->size; dmas++; return fail_dma ? 0 : (int)0x80000001u;
}
static int sceSifDmaStat(int id) { assert(id == (int)0x80000001u); return dma_busy ? 0 : -1; }
static int sceSifCallRpc(SifRpcClientData_t *p, int func, int mode, void *buf, int len, ...) {
    assert(func == 2 && buf == (char *)allocation + 1024 && len == 128 && ((int *)buf)[3] == last);
    calls++; return fail_rpc ? -1 : 0;
}
static int SifRpcGetOtherData(SifRpcReceiveData_t *r, void *src, void *dst, int n, int mode) {
    assert(!((uintptr_t)src & 63) && n > 0 && n <= 1024);
    last = n; memcpy(dst, src, n); return fail_get ? -1 : 0;
}
@RPC@
int main(void) {
    fail_alloc = 1;
    assert(!hookMcman62() && !fast);
    fail_alloc = 0;
    fail_bind = 1;
    assert(!hookMcman62() && !fast);
    fail_bind = 2;
    assert(!hookMcman62() && !fast);
    assert(hookMcman63(1, (u32)ee, 1) < 0 && hookMcman68(2, (u32)ee, 1) < 0);
    fail_bind = 0;
    assert(hookMcman62());
    pMcRead = pMcWrite = NULL;
    assert(hookMcman63(1, (u32)ee, 1) < 0 && hookMcman68(2, (u32)ee, 1) < 0);
    pMcRead = pMcWrite = file_io;
    assert(hookMcman63(-8, (u32)ee, 1) == -8 && hookMcman68(-9, (u32)ee, 1) == -9);
    for (short_io = 1; short_io <= 2; short_io++) {
        assert(hookMcman63(1, (u32)ee, 2048) < 0 && !dmas && !calls);
        assert(hookMcman68(2, (u32)ee, 2048) < 0);
        assert(hookMcman68(2, (u32)ee + 3, 16) < 0);
    }
    short_io = 0; fail_dma = 1;
    assert(hookMcman63(1, (u32)ee, 2048) < 0 && dmas == 1 && !calls);
    fail_dma = 0; fail_rpc = 1;
    assert(hookMcman63(1, (u32)ee, 2048) < 0 && dmas == 2 && calls == 1);
    fail_rpc = 0; dma_busy = 1;
    assert(hookMcman63(1, (u32)ee, 1) < 0 && hookMcman68(2, (u32)ee, 1) < 0);
    dma_busy = 0;
    assert(hookMcman63(1, (u32)ee, 1124) == 0 && calls == 3 && last == 100);
    for (int i = 0; i < sizeof(ee); i++) ee[i] = i * 7;
    transferred = 3;
    assert(hookMcman68(2, (u32)ee + 3, 31) == 0 && transferred == 34 && last == 34);
    transferred = 3;
    assert(hookMcman68(2, (u32)ee + 3, 2131) == 0 && transferred == 2134 && last == 86);
    fail_get = 1;
    assert(hookMcman68(2, (u32)ee, 42) < 0 && transferred == 2134);
    fail_bind = 1;
    assert(!hookMcman62() && hookMcman63(1, (u32)ee, 1) < 0);
    fail_bind = 0;
    assert(hookMcman62());
    free(fast);
}
'''.replace('@RPC@', rpc.replace('#include "mcemu.h"', ''))
with tempfile.TemporaryDirectory() as directory:
    src, exe = Path(directory) / 'fastio.c', Path(directory) / 'fastio.exe'
    src.write_text(program, encoding='utf-8')
    subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Werror', str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
print('PASS: mcemu Fast I/O rejects short transfers and failed DMA/RPC, including unaligned tails')
