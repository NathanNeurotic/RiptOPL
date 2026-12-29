#!/usr/bin/env python3
"""A game's read waits while a stream's fill has the drive.

CDVDFSV reads for the EE in pieces and asks CDVDMAN for each one. A sound stream of the game can take the drive
between two pieces, or just before the first. The read then gave up with SCECdErREADCF, and since nothing was sent
back, the EE wrote the head and tail of its previous read into memory once more. Over UDPFS, about one read in a
hundred failed like this while a sound stream ran.

Compiles the real cdvd_readee(), cdvd_readiopm() and cdvd_readchain() of modules/iopcore/cdvdfsv/ncmd.c against a
drive that a stream takes before every single piece.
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


def function(start):
    start = SOURCE.index(start)
    return SOURCE[start:SOURCE.index('\n}\n', start) + 3]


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
enum { SCECdErNO = 0, SCECdErABRT = 1, SCECdErREADCF = 0xfd, SCECdErREADCFR = 0xfc, CDSC_SET_ERROR = 1 };
#define CDVDMAN_FS_SECTORS @SECTORS@

static u8 ee[256 * 1024], iop[256 * 1024], fsvbuf[(CDVDMAN_FS_SECTORS + 1) * 2048], *cdvdfsv_buf = fsvbuf;
#define EE_BUF  0x1000u
#define REPLY1  0x3f000u /* where cdvd_readee() sends the unaligned head and tail */
#define REPLY2  0x3f800u
#define READPOS 0x3fc00u
static u8 disc(u32 lsn, u32 offset) { return (u8)(lsn * 37 + offset * 11 + (offset >> 8) + 1); }

static void fail(const char *what)
{
    printf("%s\n", what);
    exit(1);
}

/* The drive. A stream takes it again whenever it becomes free, so every read finds it busy once. */
static enum { STREAM, FREE, GAME } drive;
static int asked, polls, err;
static void waited(void)
{
    asked = 0;
    drive = drive == STREAM ? FREE : STREAM;
}
static int sceCdSync(int mode)
{
    if (mode == 0)
        waited();
    else if (drive == GAME && ++polls % 3 == 0)
        waited();
    return mode != 0 && drive == GAME;
}
static void sceCdDiskReady(int mode) { (void)mode; }
static void DelayThread(int usec)
{
    (void)usec;
    if (drive == STREAM)
        waited();
}
static int sceCdGetReadPos(void) { return 0; }
static int sceCdGetError(void) { return err; }
static void sceCdSC(int code, int *param)
{
    if (code == CDSC_SET_ERROR)
        err = *param;
}
static int sceCdRead(u32 lsn, u32 count, void *buf, sceCdRMode *mode)
{
    u8 *to = (u8 *)buf >= fsvbuf && (u8 *)buf < fsvbuf + sizeof(fsvbuf) ? buf : iop + (uintptr_t)buf;
    u32 i;

    (void)mode;
    if (drive != FREE) {
        if (asked++)
            fail("asks the busy drive again without waiting");
        return 0;
    }
    drive = GAME;
    for (i = 0; i < count * 2048; i++)
        to[i] = disc(lsn + i / 2048, i % 2048);
    return 1;
}
static void sysmemSendEE(void *buf, void *to, int size) { memcpy(ee + (uintptr_t)to, buf, size); }

@STRUCTS@
@FUNCTIONS@

static void begin(void)
{
    memset(ee, 0, sizeof(ee));
    memset(iop, 0, sizeof(iop));
    drive = STREAM;
    asked = polls = err = 0;
}
static void arrived(const char *what, const u8 *at, u32 lsn, u32 count)
{
    u32 i;
    if (err != SCECdErNO)
        fail(what);
    for (i = 0; i < count * 2048; i++)
        if (at[i] != disc(lsn + i / 2048, i % 2048))
            fail(what);
}

int main(void)
{
    union { RpcCdvd_t call; int result; } rpc;
    union { RpcCdvdchain_t entry[66]; int result; } chain;
    cdvdfsv_readee_t part;
    u32 align, count, lsn = 100;

    for (align = 0; align < 64; align += 28)
        for (count = 1; count <= 3 * CDVDMAN_FS_SECTORS; count++) {
            begin();
            memset(&rpc, 0, sizeof(rpc));
            rpc.call.lsn = lsn;
            rpc.call.sectors = count;
            rpc.call.buf = (void *)(uintptr_t)(EE_BUF + align);
            rpc.call.eeaddr1 = (void *)(uintptr_t)REPLY1;
            rpc.call.eeaddr2 = (void *)(uintptr_t)REPLY2;
            cdvd_readee(&rpc);
            memcpy(&part, ee + REPLY1, sizeof(part)); /* the EE does the rest */
            memcpy(ee + (uintptr_t)part.pdst1, part.buf1, part.b1len);
            memcpy(ee + (uintptr_t)part.pdst2, part.buf2, part.b2len);
            arrived("a read to the EE failed while a stream ran", ee + EE_BUF + align, lsn, count);
            if (rpc.result != (int)count * 2048)
                fail("a read to the EE reports the wrong size");
        }

    begin();
    memset(&rpc, 0, sizeof(rpc));
    rpc.call.lsn = lsn;
    rpc.call.sectors = 20;
    rpc.call.buf = (void *)(uintptr_t)0x2000;
    rpc.call.eeaddr2 = (void *)(uintptr_t)REPLY2;
    cdvd_readiopm(&rpc);
    arrived("a read to the IOP failed while a stream ran", iop + 0x2000, lsn, 20);

    begin();
    memset(&chain, 0xff, sizeof(chain)); /* -1 ends the chain */
    chain.entry[65].sectors = READPOS;
    chain.entry[0].lsn = lsn;
    chain.entry[0].sectors = 20;
    chain.entry[0].buf = (void *)(uintptr_t)EE_BUF;
    chain.entry[1].lsn = lsn + 50;
    chain.entry[1].sectors = 3;
    chain.entry[1].buf = (void *)(uintptr_t)(0x2000 | 1); /* bit 0: into IOP memory */
    cdvd_readchain(&chain);
    arrived("a chain of reads to the EE failed while a stream ran", ee + EE_BUF, lsn, 20);
    arrived("a chain of reads to the IOP failed while a stream ran", iop + 0x2000, lsn + 50, 3);
    memcpy(&count, ee + READPOS, 4);
    if (count != 23 * 2048)
        fail("a chain of reads reports the wrong position");
    return 0;
}
'''

source = (HARNESS.replace('@SECTORS@', re.search(r'#define CDVDMAN_FS_SECTORS (\d+)', OPL_H).group(1))
          .replace('@STRUCTS@', '\n'.join(struct(n) for n in ('RpcCdvd_t', 'RpcCdvdchain_t', 'cdvdfsv_readee_t')))
          .replace('@FUNCTIONS@', ''.join(map(function, (
              'static void cdvd_readwait(', 'static inline void cdvd_readee(void *buf)\n{',
              'static inline void cdvd_readiopm(void *buf)\n{', 'static inline void cdvd_readchain(void *buf)\n{')))))

with tempfile.TemporaryDirectory() as tmp:
    c, exe = Path(tmp) / 'read.c', Path(tmp) / 'read'
    c.write_text(source, encoding='utf-8')
    built = subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Wno-pointer-to-int-cast', '-Wno-int-to-pointer-cast',
                            '-fsanitize=address,undefined', '-fno-sanitize=alignment', '-o', str(exe), str(c)],
                           capture_output=True, text=True)
    if built.returncode != 0:
        sys.exit('the harness did not compile:\n' + built.stderr)
    ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)

if ran.returncode != 0:
    sys.exit('FAIL: ' + ran.stdout + ran.stderr[:1000])
print('reads to the EE and the IOP wait for the drive while a stream fills')
