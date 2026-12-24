"""Exercise modules/bdm/libbdm/src/bd_cache.c -- the BDM block cache every FAT/exFAT device reads
through -- against a simulated block device that can fail or cut reads short.

The source is compiled unmodified on the host with stub SDK headers. The defect this guards: a
failed or short 8-sector refill used to be returned as a SUCCESSFUL read of the evicted block's
bytes, and cached under the new LBA. Run with --baseline <file> to point it at another bd_cache.c
(for example the SDK original) and watch those cases fail.

All devices share one cache, so it also checks that no device gets another one's data and that the
IOP pays for the 128 KiB once, and only when a file system reads.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
source = root / 'modules/bdm/libbdm/src/bd_cache.c'
if len(sys.argv) == 3 and sys.argv[1] == '--baseline':
    source = Path(sys.argv[2])

STUB_TAMTYPES = r'''
#pragma once
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
'''

STUB_BDM = r'''
#pragma once
#include <tamtypes.h>
struct block_device
{
    void *priv;
    char *name;
    unsigned int devNr;
    unsigned int parNr;
    unsigned char parId;
    unsigned int sectorSize;
    u64 sectorOffset;
    u64 sectorCount;
    int (*read)(struct block_device *bd, u64 sector, void *buffer, u16 count);
    int (*write)(struct block_device *bd, u64 sector, const void *buffer, u16 count);
    void (*flush)(struct block_device *bd);
    int (*stop)(struct block_device *bd);
    char *path;
};
'''

STUB_INTRMAN = r'''
#pragma once
extern int intr_off;
static inline int CpuSuspendIntr(int *state) { *state = intr_off; intr_off = 1; return 0; }
static inline int CpuResumeIntr(int state) { intr_off = state; return 0; }
'''

STUB_THBASE = r'''
#pragma once
extern int thread; /* who is reading: the harness sets it */
static inline int GetThreadId(void) { return thread; }
'''

STUB_SYSMEM = r'''
#pragma once
#include <assert.h>
#include <stdlib.h>
#define ALLOC_FIRST 0
extern int alloc_fail; /* the harness sets it to make the next allocations fail */
extern int big_allocs; /* how often 64 KiB or more were taken */
/* The console's memory list is broken while a call changes it, and a thread that comes in meanwhile walks it for ever.
   So every call needs interrupts off. */
extern int intr_off;
static inline void *AllocSysMemory(int mode, int size, void *ptr) { assert(intr_off); (void)mode; (void)ptr; if (alloc_fail) return NULL; big_allocs += size >= 65536; return calloc(1, (size_t)size); }
static inline int FreeSysMemory(void *ptr) { assert(intr_off); free(ptr); return 0; }
'''

HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <bd_cache.h>

#define DISK_SECTORS 256
static unsigned char disk[DISK_SECTORS * 512], disk2[DISK_SECTORS * 512];
static int fail_from = -1, fail_to = -1; /* read of any sector in [from, to] fails */
static int short_reads;                  /* reads return at most this many sectors (0 = off) */
static int device_reads;
int alloc_fail, big_allocs; /* for the sysmem stub */
int intr_off;
int thread = 1, bdm_thread_id = 2;

static int dev_read(struct block_device *bd, u64 sector, void *buffer, u16 count)
{
    device_reads++;
    if (sector >= DISK_SECTORS || count > DISK_SECTORS - sector)
        return -5; /* past the end: the drivers return -EIO */
    for (u64 s = sector; s < sector + count; s++)
        if ((int)s >= fail_from && (int)s <= fail_to)
            return -5;
    int n = count;
    if (short_reads && n > short_reads)
        n = short_reads;
    memcpy(buffer, (unsigned char *)bd->priv + sector * 512, (size_t)n * 512);
    return n;
}

static int dev_write(struct block_device *bd, u64 sector, const void *buffer, u16 count)
{
    memcpy((unsigned char *)bd->priv + sector * 512, buffer, (size_t)count * 512);
    return count;
}

static void dev_flush(struct block_device *bd) { (void)bd; }
static int dev_stop(struct block_device *bd) { (void)bd; return 0; }

static int is_sector(const unsigned char *buf, int lba)
{
    for (int i = 0; i < 512; i++)
        if (buf[i] != (unsigned char)(lba * 7 + 1))
            return 0;
    return 1;
}

int main(void)
{
    unsigned char buf[8 * 512];
    for (int s = 0; s < DISK_SECTORS; s++)
        memset(disk + s * 512, s * 7 + 1, 512);

    struct block_device raw = {0};
    raw.priv = disk;
    raw.name = "sim";
    raw.sectorSize = 512;
    raw.sectorCount = DISK_SECTORS;
    raw.read = dev_read;
    raw.write = dev_write;
    raw.flush = dev_flush;
    raw.stop = dev_stop;
    struct block_device *bd = bd_cache_create(&raw);

    /* A device no file system reads, an APA drive, takes no cache: only BDM's thread looks at it. Without memory
       for the cache the reads still work. */
    thread = bdm_thread_id;
    assert(bd->read(bd, 1, buf, 1) == 1 && is_sector(buf, 1));
    assert(big_allocs == 0);
    thread = 1;
    alloc_fail = 1;
    assert(bd->read(bd, 1, buf, 1) == 1 && is_sector(buf, 1));
    memset(buf, 9 * 7 + 1, 512);
    assert(bd->write(bd, 9, buf, 1) == 1);
    alloc_fail = 0;

    /* A normal read fills the cache; a second read of the block is a hit. */
    assert(bd->read(bd, 0, buf, 1) == 1 && is_sector(buf, 0));
    int before = device_reads;
    assert(bd->read(bd, 3, buf, 1) == 1 && is_sector(buf, 3));
    assert(device_reads == before);

    /* THE DEFECT. The refill for LBA 16 fails. The read must fail -- not hand back the bytes of the
       block that slot held before (LBA 0-7). */
    for (int i = 0; i < 32 * 8; i += 8) { /* touch every other block so the LBA 0 block is evicted */
        fail_from = fail_to = -1;
        bd->read(bd, 40 + (u64)i % 200, buf, 1);
    }
    fail_from = 16;
    fail_to = 23;
    memset(buf, 0xEE, sizeof(buf));
    int r = bd->read(bd, 16, buf, 1);
    assert(r != 1);
    assert(!is_sector(buf, 0));

    /* ...and the failure must not be cached: once the device recovers, the real data comes back. */
    fail_from = fail_to = -1;
    assert(bd->read(bd, 16, buf, 1) == 1 && is_sector(buf, 16));
    assert(bd->read(bd, 17, buf, 1) == 1 && is_sector(buf, 17));

    /* A read error on a sector the caller did not ask for (inside the 8-sector refill) must not fail
       the sectors it did ask for. */
    fail_from = fail_to = 37;
    assert(bd->read(bd, 34, buf, 2) == 2 && is_sector(buf, 34) && is_sector(buf + 512, 35));
    fail_from = fail_to = -1;
    assert(bd->read(bd, 37, buf, 1) == 1 && is_sector(buf, 37));

    /* A short refill is not cached: the caller still gets exactly what it asked for. */
    short_reads = 4;
    assert(bd->read(bd, 100, buf, 2) == 2 && is_sector(buf, 100) && is_sector(buf + 512, 101));
    short_reads = 0;
    assert(bd->read(bd, 106, buf, 1) == 1 && is_sector(buf, 106));

    /* The last sectors of the device: the 8-sector refill runs past the end, the read must not. */
    assert(bd->read(bd, DISK_SECTORS - 2, buf, 1) == 1 && is_sector(buf, DISK_SECTORS - 2));
    assert(bd->read(bd, DISK_SECTORS - 1, buf, 1) == 1 && is_sector(buf, DISK_SECTORS - 1));

    /* The last 64-bit sector, from a damaged partition table: sector + 1 wraps to 0, which lies before the end of
       every block. The device must answer, not a block of the cache. */
    before = device_reads;
    assert(bd->read(bd, 0xffffffffffffffffULL, buf, 1) == -5 && device_reads == before + 1);

    /* Writes still invalidate: after a write through the cache, a read sees the new bytes. */
    assert(bd->read(bd, 200, buf, 1) == 1);
    memset(buf, (200 * 7 + 1) ^ 0xFF, 512);
    assert(bd->write(bd, 200, buf, 1) == 1);
    memset(disk + 200 * 512, 200 * 7 + 1, 512); /* restore the pattern on disk ... */
    assert(bd->read(bd, 200, buf, 1) == 1 && is_sector(buf, 200)); /* ... and the cache must not mask it */

    /* A second device gets its own data for a sector the first one has in the cache, and keeps the first one's
       block there. */
    struct block_device raw2 = raw;
    raw2.priv = disk2;
    memset(disk2, 0x55, sizeof(disk2));
    struct block_device *bd2 = bd_cache_create(&raw2);
    assert(bd->read(bd, 0, buf, 1) == 1 && is_sector(buf, 0));
    assert(bd2->read(bd2, 0, buf, 1) == 1 && buf[0] == 0x55 && buf[511] == 0x55);
    before = device_reads;
    assert(bd->read(bd, 3, buf, 1) == 1 && is_sector(buf, 3));
    assert(bd2->read(bd2, 3, buf, 1) == 1 && buf[0] == 0x55);
    assert(device_reads == before);
    /* A wild sector number, from a broken partition table, gets no other device's block either. */
    assert(bd->read(bd, (1ull << 48) + 3, buf, 1) < 0);

    /* Another drive in the same socket: the driver uses the same block_device again, and the cache still holds the
       old drive's blocks. */
    bd_cache_destroy(bd2);
    memset(disk2, 0x66, sizeof(disk2));
    bd2 = bd_cache_create(&raw2);
    assert(bd2->read(bd2, 0, buf, 1) == 1 && buf[0] == 0x66);

    /* BDM's own thread reads the device itself: the cache is not made for two threads. */
    thread = bdm_thread_id;
    before = device_reads;
    assert(bd2->read(bd2, 0, buf, 1) == 1 && buf[0] == 0x66);
    assert(device_reads == before + 1);
    thread = 1;

    /* Long mixed use: what comes back is always what is on the drive that was asked. */
    struct block_device *both[2] = {bd, bd2};
    unsigned char *disks[2] = {disk, disk2};
    unsigned int seed = 1;
    for (int i = 0; i < 300000; i++) {
        seed = seed * 1103515245 + 12345;
        int d = (seed >> 16) & 1, n = 1 + (seed >> 17) % 7, s = (seed >> 20) % (DISK_SECTORS - 7);
        if ((seed >> 28) == 0) {
            memset(buf, i, sizeof(buf));
            assert(both[d]->write(both[d], s, buf, n) == n);
        }
        assert(both[d]->read(both[d], s, buf, n) == n && !memcmp(buf, disks[d] + s * 512, n * 512));
    }

    /* All of that in 128 KiB of memory. */
    assert(big_allocs == 1);

    /* No memory: BDM mounts the device uncached. */
    alloc_fail = 1;
    assert(bd_cache_create(&raw) == NULL);
    alloc_fail = 0;

    bd_cache_destroy(bd2);
    bd_cache_destroy(bd);
    puts("bd_cache: all cases passed");
    return 0;
}
'''


def main():
    with tempfile.TemporaryDirectory() as tmp:
        stubs = Path(tmp) / 'stubs'
        stubs.mkdir()
        (stubs / 'tamtypes.h').write_text(STUB_TAMTYPES)
        (stubs / 'bdm.h').write_text(STUB_BDM)
        (stubs / 'sysmem.h').write_text(STUB_SYSMEM)
        (stubs / 'intrman.h').write_text(STUB_INTRMAN)
        (stubs / 'thbase.h').write_text(STUB_THBASE)
        harness = Path(tmp) / 'harness.c'
        harness.write_text(HARNESS)
        exe = Path(tmp) / 'bd_cache_test'
        cmd = ['cc', '-std=gnu99', '-Wall', '-Werror', '-Wno-unused-function',
               '-I', str(stubs), '-I', str(root / 'modules/bdm/libbdm/include'),
               '-I', str(root / 'modules/bdm/libbdm/src/include'),
               str(source), str(harness), '-o', str(exe)]
        result = subprocess.run(cmd, capture_output=True, text=True)
        if result.returncode != 0:
            print('bd_cache harness failed to compile:\n' + result.stderr)
            sys.exit(1)
        result = subprocess.run([str(exe)], capture_output=True, text=True)
        sys.stdout.write(result.stdout)
        if result.returncode != 0:
            print('bd_cache checks FAILED:\n' + result.stderr)
            sys.exit(1)


main()
