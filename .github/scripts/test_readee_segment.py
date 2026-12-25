#!/usr/bin/env python3
"""A read into the EE's uncached mirror leaves the data around it alone.

sceCdRead moves the 64-byte aligned middle of a read by DMA. The EE side then copies the unaligned head and tail
itself, through the two pointers cdvd_readee() sends back. Those pointers used to lose the address segment of the
game's buffer: for a buffer in the uncached mirror (0x20000000) the EE wrote the head and tail through its data
cache, and when the cache lines were written back later they overwrote whatever the game had stored next to them.
Official OPL #1807 and neutrino #242 (Viktor Rosvall) keep the segment.

Compiles the real cdvd_readee() from modules/iopcore/cdvdfsv/ncmd.c and plays the EE's part with a small model of
memory and a write-back data cache of 64-byte lines. For cached, uncached and kernel segments, every alignment of
the buffer that matters and one to nine sectors: the sectors arrive intact, DMA only ever gets physical
addresses, and what the game stores next to the buffer after the read is still there after the write-back.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / 'modules/iopcore/cdvdfsv/ncmd.c').read_text(encoding='utf-8').replace('\r\n', '\n')
OPL_H = (ROOT / 'modules/iopcore/common/cdvdman_opl.h').read_text(encoding='utf-8')


def struct(name):
    match = re.search(r'typedef struct\n\{(?:(?!typedef)[\s\S])*?\} ' + name + ';', SOURCE)
    if match is None:
        sys.exit('ncmd.c: %s not found' % name)
    return match.group(0)


start = SOURCE.index('static inline void cdvd_readee(void *buf)\n{')
readee = SOURCE[start:SOURCE.index('\n}\n', start) + 3]
sectors = re.search(r'#define CDVDMAN_FS_SECTORS (\d+)', OPL_H).group(1)

HARNESS = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef struct { u8 trycount, spindlctrl, datapattern, pad; } sceCdRMode;
enum { SCECdSecS2048, SCECdSecS2328, SCECdSecS2340 };
enum { SCECdErNO = 0, SCECdErABRT = 1, SCECdErREADCF = 0xfd, CDSC_SET_ERROR = 1 };
#define CDVDMAN_FS_SECTORS @SECTORS@

/* EE memory and its data cache. Only the window the test reads into exists. */
#define BASE 0x00200000u
#define SIZE (32 * 1024)
static u8 ram[SIZE], cache[SIZE];
static u8 dirty[SIZE / 64];
static int bad_dma;

static u8 *at(u32 address) /* physical window offset, or stop */
{
    u32 physical = address & 0x1fffffff;
    if (physical < BASE || physical >= BASE + SIZE) {
        printf("address %08x is outside the buffer window\n", address);
        exit(1);
    }
    return ram + (physical - BASE);
}

static void ee_store(u32 address, u8 value) /* a store by the CPU */
{
    u32 offset = at(address) - ram, line = offset / 64;
    if ((address >> 28) == 0 || (address >> 28) == 8) { /* cached: the store fills and dirties the whole line */
        if (!dirty[line])
            memcpy(cache + line * 64, ram + line * 64, 64);
        dirty[line] = 1;
        cache[offset] = value;
    } else
        ram[offset] = value;
}

static void ee_write_back(void)
{
    u32 line;
    for (line = 0; line < SIZE / 64; line++)
        if (dirty[line]) {
            memcpy(ram + line * 64, cache + line * 64, 64);
            dirty[line] = 0;
        }
}

static u8 disc(u32 lsn, u32 offset) { return (u8)(lsn * 37 + offset * 11 + (offset >> 8) + 1); }

static u8 iop_buffer[(CDVDMAN_FS_SECTORS + 1) * 2048];
static u8 *cdvdfsv_buf = iop_buffer;
static void sceCdDiskReady(int mode) { (void)mode; }
static int sceCdGetError(void) { return SCECdErNO; }
static void sceCdSC(int code, int *param) { (void)code; (void)param; }
static void sceCdSync(int mode) { (void)mode; }
static int sceCdRead(u32 lsn, u32 count, void *buf, sceCdRMode *mode)
{
    u32 i;
    (void)mode;
    for (i = 0; i < count * 2048; i++)
        ((u8 *)buf)[i] = disc(lsn + i / 2048, i % 2048);
    return 1;
}
/* The two replies go to addresses of their own; everything else is sector data by DMA. */
#define REPLY1 0x00700000u
#define REPLY2 0x00700100u
static u8 reply[1024];
static void sysmemSendEE(void *buf, void *ee, int size)
{
    u32 to = (u32)(uintptr_t)ee;
    if (to == REPLY1)
        memcpy(reply, buf, size);
    else if (to != REPLY2) {
        if (to >> 29)
            bad_dma = 1;
        memcpy(at(to), buf, size);
    }
}

@STRUCT_CALL@
@STRUCT_READEE@
@FUNCTION@

static int check(u32 segment, u32 align, u32 count)
{
    union { RpcCdvd_t call; int result; } rpc;
    cdvdfsv_readee_t done;
    u32 start = BASE + 4096 + align, bytes = count * 2048, i;
    const char *wrong = NULL;

    memset(ram, 0xEE, sizeof(ram));
    memset(dirty, 0, sizeof(dirty));
    bad_dma = 0;
    memset(&rpc, 0, sizeof(rpc));
    rpc.call.lsn = 100;
    rpc.call.sectors = count;
    rpc.call.buf = (void *)(uintptr_t)(segment | start);
    rpc.call.eeaddr1 = (void *)(uintptr_t)(0x20000000u | REPLY1);
    rpc.call.eeaddr2 = (void *)(uintptr_t)(0x20000000u | REPLY2);
    cdvd_readee(&rpc);

    /* What libcdvd does on the EE when the read is done. */
    memcpy(&done, reply, sizeof(done));
    for (i = 0; i < done.b1len; i++)
        ee_store((u32)(uintptr_t)done.pdst1 + i, done.buf1[i]);
    for (i = 0; i < done.b2len; i++)
        ee_store((u32)(uintptr_t)done.pdst2 + i, done.buf2[i]);

    /* The game stores something next to its buffer, through the segment it uses for the buffer. */
    for (i = 1; i <= 16; i++) {
        ee_store((segment | start) - i, 0x5A);
        ee_store((segment | start) + bytes + i - 1, 0xA5);
    }
    ee_write_back();

    if (rpc.result != (int)bytes)
        wrong = "the read reports the wrong size";
    for (i = 0; i < bytes; i++)
        if (*at(start + i) != disc(100 + i / 2048, i % 2048))
            wrong = "the sectors did not arrive intact";
    for (i = 1; i <= 16; i++)
        if (*at(start - i) != 0x5A || *at(start + bytes + i - 1) != 0xA5)
            wrong = "data the game stored next to the buffer was overwritten";
    if (bad_dma)
        wrong = "DMA got an address with a segment in it";
    if (wrong != NULL)
        printf("segment %08x, buffer at +%u, %u sectors: %s\n", segment, align, count, wrong);
    return wrong != NULL;
}

int main(void)
{
    static const u32 segments[] = {0x00000000u, 0x20000000u, 0x80000000u, 0xa0000000u};
    static const u32 aligns[] = {0, 4, 16, 60};
    unsigned int s, a;
    u32 count;
    int runs = 0, bad = 0;
    for (s = 0; s < 4; s++)
        for (a = 0; a < 4; a++)
            for (count = 1; count <= 9; count++, runs++)
                bad += check(segments[s], aligns[a], count);
    printf("%d reads, %d wrong\n", runs, bad);
    return bad != 0;
}
'''

source = HARNESS.replace('@SECTORS@', sectors)
for mark, text in (('@STRUCT_CALL@', struct('RpcCdvd_t')), ('@STRUCT_READEE@', struct('cdvdfsv_readee_t')),
                   ('@FUNCTION@', readee)):
    source = source.replace(mark, text)

with tempfile.TemporaryDirectory() as tmp:
    c, exe = Path(tmp) / 'readee.c', Path(tmp) / 'readee'
    c.write_text(source, encoding='utf-8')
    built = subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Wno-pointer-to-int-cast', '-Wno-int-to-pointer-cast',
                            '-fsanitize=address,undefined', '-fno-sanitize=alignment', '-o', str(exe), str(c)],
                           capture_output=True, text=True)
    if built.returncode != 0:
        sys.exit('the cdvd_readee harness did not compile:\n' + built.stderr)
    ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)

if ran.returncode != 0:
    lines = ran.stdout.splitlines()
    print('\n'.join('FAIL: ' + line for line in lines[:6] + lines[-1:]) + ran.stderr[:1000])
    sys.exit(1)
print('cdvd_readee: ' + ran.stdout.strip() + '; neighbours of an uncached buffer survive the cache write-back')
