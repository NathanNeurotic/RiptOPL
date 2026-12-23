"""A native BDM memory card file in up to VMC_MAX_FRAGS pieces is read, written and erased where its pages really are.

The OPL core reaches a BDM VMC by sector number, so a file in several pieces needs a map: page to sector, in file
order. A page sent past the end of its piece lands in whatever file comes next on the drive, which is why cards in
more than one piece used to be refused (upstream OPL #1695, #1819).

The real code, compiled on the host:
 - the in-game side: modules/mcemu/device-bdm.c and MceEraseBlock (modules/mcemu/mcemu.c), which erases several
   pages per device write, over a small disk where every sector outside the cards belongs to another file and must
   keep its bytes;
 - the launch side: bdmCheckNativeVmcLayout (src/sources/bdmlaunch.cpp) over fragment lists answered the way
   get_frag_list in modules/bdm/bdmfs_fatfs answers them: the file's total count, whole clusters, no more entries
   than the buffer holds;
 - both, joined by that walker, on FAT32 and exFAT images made and read back with the shipped FatFs.
Also checks that the settings the launcher writes and the ones mcemu reads have one layout, member by member.
Host only: no console or emulator is involved.
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SANITIZE = [] if os.name == 'nt' else ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer']


def read(rel):
    return (ROOT / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def block(source, start, end):
    i = source.index(start)
    return source[i:source.index(end, i) + len(end)]


def function(source, signature):
    i = source.index(signature)
    return source[i:source.index('\n}\n', i) + 3]


mcemu_h = read('modules/mcemu/mcemu.h')
mcemu_utils = read('modules/mcemu/mcemu_utils.h')
mcemu = read('modules/mcemu/mcemu.c')
bdmlaunch = read('src/sources/bdmlaunch.cpp')
bdmsupport_h = read('include/bdmsupport.h')
ee_mcemu_h = read('include/mcemu.h')

# mcemu.h without the IOP headers: the real card structures and the real prototypes.
STUB_MCEMU_H = r'''
#ifndef _MCEMU_H_
#define _MCEMU_H_
#include <stdint.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#include "bdm_map.h"
#define MCEMU_PORTS 2
#define DPRINTF(...) do { } while (0)
@TYPES@
extern McImageSpec vmcSpec[MCEMU_PORTS];
@IMPORTS@
@DEVICE_H@
static inline void mips_memset(void *d, int c, unsigned n) { memset(d, c, n); }
#endif
'''.replace('@TYPES@', block(mcemu_h, '/* Memory Card Spec (do not change this structure) */', '} MemoryCard;')) \
   .replace('@IMPORTS@', '\n'.join(re.search(r'^int ' + name + r'\([^;]*\);', mcemu_utils, re.M).group(0)
                                   for name in ('bdm_readSector', 'bdm_writeSector'))) \
   .replace('@DEVICE_H@', read('modules/mcemu/device.h'))

STUB_FRAGMENT_H = r'''
#ifndef __USBHDFSD_COMMON_H__
#define __USBHDFSD_COMMON_H__
#include <stdint.h>
/* ps2sdk common/include/usbhdfsd-common.h */
typedef struct bd_fragment { uint64_t sector; uint32_t count; } __attribute__((packed)) bd_fragment_t;
#define USBMASS_IOCTL_GET_LBA 0x0002
#define USBMASS_IOCTL_GET_FRAGLIST 0x0005
#endif
'''

INGAME = r'''
#include <stdio.h>
#include "mcemu.h"
McImageSpec vmcSpec[MCEMU_PORTS];
@ERASE@

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL in game: " __VA_ARGS__); puts(""); failures++; } } while (0)

/* A stretch of a large drive: past 2^32 sectors, so a truncated sector number shows. */
#define BASE 0x123456000ULL
#define SECTORS 4096
#define PAGES 64
static u8 disk[SECTORS][512], before[SECTORS][512];
static int where[MCEMU_PORTS][PAGES]; /* page -> index on the disk, worked out here and not by the code under test */
static u8 owner[SECTORS];             /* 1 + slot of a card's sector, 0 for another file's */
static int transfers, outside, failSector;

static int transfer(u64 lba, unsigned n, u8 *in, const u8 *out)
{
    transfers++;
    for (unsigned i = 0; i < n; i++) {
        if (lba < BASE || lba + i >= BASE + SECTORS) {
            outside++;
            return 0;
        }
        if ((int)(lba - BASE + i) == failSector)
            return 0;
    }
    for (unsigned i = 0; i < n; i++) {
        if (out)
            memcpy(disk[lba - BASE + i], out + i * 512, 512);
        else
            memcpy(in + i * 512, disk[lba - BASE + i], 512);
    }
    return 1;
}
int bdm_readSector(u64 lba, unsigned short int nsectors, unsigned char *buffer) { return transfer(lba, nsectors, buffer, NULL); }
int bdm_writeSector(u64 lba, unsigned short int nsectors, const unsigned char *buffer) { return transfer(lba, nsectors, NULL, buffer); }

/* Card 0 is in five pieces, two of them earlier on the disk than the piece before; card 1 is in one. */
static const int pieces[MCEMU_PORTS][5][2] = {{{2000, 6}, {100, 3}, {3000, 20}, {2500, 1}, {50, 34}}, {{700, PAGES}}};

static void reset(void)
{
    memset(vmcSpec, 0, sizeof(vmcSpec));
    memset(owner, 0, sizeof(owner));
    for (int s = 0; s < SECTORS; s++)
        memset(disk[s], 0x40 + s % 100, 512);
    memcpy(before, disk, sizeof(disk));
    for (int slot = 0; slot < MCEMU_PORTS; slot++) {
        McImageSpec *card = &vmcSpec[slot];
        int page = 0;
        card->active = 1;
        card->cspec.PageSize = 512;
        card->cspec.BlockSize = 16;
        card->cspec.CardSize = PAGES;
        for (int i = 0; i < 5 && pieces[slot][i][1]; i++) {
            card->map.frags[i].sector = BASE + pieces[slot][i][0];
            card->map.frags[i].count = pieces[slot][i][1];
            card->map.count++;
            for (int k = 0; k < pieces[slot][i][1]; k++) {
                where[slot][page++] = pieces[slot][i][0] + k;
                owner[pieces[slot][i][0] + k] = 1 + slot;
            }
        }
    }
    transfers = outside = 0;
    failSector = -1;
}
/* Sectors that are not card `slot`'s and no longer hold what they held. */
static int damage(int slot)
{
    int n = 0;
    for (int s = 0; s < SECTORS; s++)
        n += owner[s] != 1 + slot && memcmp(disk[s], before[s], 512) != 0;
    return n;
}
static int holds(int slot, int page, int value)
{
    u8 want[512];
    memset(want, value, 512);
    return memcmp(disk[where[slot][page]], want, 512) == 0;
}

int main(void)
{
    static u8 buf[8 * 512];

    setvbuf(stdout, NULL, _IONBF, 0); /* keep what was found before a sanitizer stops the run */
    for (int slot = 0; slot < MCEMU_PORTS; slot++) {
        reset();
        int wrong = 0;
        for (int page = 0; page < PAGES; page++) {
            memset(buf, page + 1, 512);
            wrong += DeviceWritePage(slot, buf, page) != 1 || !holds(slot, page, page + 1);
        }
        CHECK(wrong == 0 && outside == 0, "card %d: %d of %d page writes missed their sector", slot, wrong, PAGES);
        CHECK(damage(slot) == 0, "card %d: page writes changed %d sectors of other files", slot, damage(slot));
        for (int page = wrong = 0; page < PAGES; page++) {
            memset(disk[where[slot][page]], page + 7, 512);
            memset(buf, 0, 512);
            wrong += DeviceReadPage(slot, buf, page) != 1 || buf[0] != page + 7 || buf[511] != page + 7;
        }
        CHECK(wrong == 0 && outside == 0, "card %d: %d of %d page reads came from another sector", slot, wrong, PAGES);

        /* An erase sends several pages per device write; a piece may end inside any of them. */
        for (int first = 0; first < PAGES; first += 16) {
            MemoryCard mcd = {.mcnum = slot, .dbufp = buf, .cspec = vmcSpec[slot].cspec};
            reset();
            CHECK(MceEraseBlock(&mcd, first) == 1, "card %d: erasing the block at page %d fails", slot, first);
            for (int page = wrong = 0; page < PAGES; page++)
                wrong += page >= first && page < first + 16 ? !holds(slot, page, 0xFF)
                                                            : memcmp(disk[where[slot][page]], before[where[slot][page]], 512) != 0;
            CHECK(wrong == 0, "card %d: the erase at page %d left %d pages of the card wrong", slot, first, wrong);
            CHECK(damage(slot) == 0 && outside == 0, "card %d: the erase at page %d overwrote %d sectors of other files", slot, first, damage(slot));
            /* Four device writes of four pages, and one more for each batch a piece ends in. */
            int wanted = 0;
            for (int page = first; page < first + 16; page++)
                wanted += (page - first) % 4 == 0 || where[slot][page] != where[slot][page - 1] + 1;
            CHECK(transfers == wanted, "card %d: the erase at page %d took %d device writes, not %d", slot, first, transfers, wanted);
        }
    }

    /* Eight different pages in one write, over the ends of two pieces. */
    reset();
    for (int i = 0; i < 8; i++)
        memset(buf + i * 512, 0x11 * (i + 1), 512);
    CHECK(DeviceWritePages(0, buf, 3, 8) == 1, "a batch over two piece ends fails");
    for (int i = 0; i < 8; i++)
        CHECK(holds(0, 3 + i, 0x11 * (i + 1)), "page %d of a batch over two piece ends holds another page's bytes", 3 + i);
    CHECK(damage(0) == 0 && transfers == 3, "a batch over two piece ends took %d device writes or changed another file", transfers);

    /* Nothing is sent to the drive for a page the card does not have. */
    memset(buf, 0xEE, sizeof(buf));
    reset();
    CHECK(DeviceWritePage(0, buf, PAGES) == 0 && DeviceReadPage(0, buf, PAGES) == 0 && DeviceWritePage(1, buf, PAGES + 5) == 0 &&
              DeviceWritePage(0, buf, 0xFFFFFFFF) == 0 && transfers == 0,
          "a page past the end of the card is not refused");
    CHECK(DeviceWritePages(1, buf, PAGES - 2, 4) == 0 && transfers == 0, "a batch that runs past the end of the card is not refused");
    reset();
    vmcSpec[0].cspec.CardSize = 40; /* a map longer than the card */
    CHECK(DeviceWritePage(0, buf, 39) == 1 && DeviceWritePage(0, buf, 40) == 0 && DeviceReadPage(0, buf, 41) == 0 &&
              DeviceWritePages(0, buf, 38, 4) == 0 && transfers == 1,
          "a page past the end of the card is reached through a map that goes on");
    reset();
    vmcSpec[0].map.count = 2; /* the map ends at page 9 */
    CHECK(DeviceReadPage(0, buf, 8) == 1 && DeviceWritePage(0, buf, 9) == 0 && DeviceReadPage(0, buf, 40) == 0 && transfers == 1,
          "a page past the end of the map is not refused");
    reset();
    vmcSpec[0].map.count = VMC_MAX_FRAGS + 1;
    CHECK(DeviceWritePage(0, buf, 0) == 0 && transfers == 0, "a map longer than its table is used");
    reset();
    vmcSpec[1].active = 0;
    CHECK(DeviceWritePage(1, buf, 0) == 0 && DeviceReadPage(1, buf, 0) == 0 && transfers == 0, "a slot without a card reaches the drive");
    vmcSpec[1].active = (int)0xC0DEFAC1; /* the slot as built, never filled in by a launch */
    CHECK(DeviceWritePage(1, buf, 0) == 0 && transfers == 0, "a slot no launch has written reaches the drive");
    CHECK(DeviceWritePage(2, buf, 0) == 0 && DeviceReadPage(-1, buf, 0) == 0 && transfers == 0, "a slot that does not exist reaches the drive");

    /* A failed transfer is reported whichever piece it is in. */
    for (int page = 4; page < 8; page++) {
        reset();
        failSector = where[0][page];
        CHECK(DeviceWritePages(0, buf, 4, 4) == 0, "a batch whose page %d did not land is reported as written", page);
        CHECK(damage(0) == 0, "a failed batch changed another file");
    }

    if (failures == 0)
        puts("in game: every page, batch and erase of a card in five pieces stays on its own sectors");
    return failures != 0;
}
'''.replace('@ERASE@', function(mcemu, 'int MceEraseBlock(MemoryCard *mcd, int page)\n{'))

LAUNCH = r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#include "nativevmc.h"
#include "bdm_map.h"
#define LOG(...) ((void)0)

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL at launch: " __VA_ARGS__); puts(""); failures++; } } while (0)

static bd_fragment_t list[VMC_MAX_FRAGS + 16];
static int listed, lbaAnswers;
static u64 firstSector;
static int fileXioIoctl2(int fd, int cmd, void *arg, unsigned int arglen, void *out, unsigned int outlen)
{
    if (fd != 7 || arg != NULL || arglen != 0)
        return -1;
    if (cmd == USBMASS_IOCTL_GET_LBA) {
        if (lbaAnswers && outlen >= sizeof(u64))
            memcpy(out, &firstSector, sizeof(u64));
        return 0;
    }
    if (cmd != USBMASS_IOCTL_GET_FRAGLIST)
        return -1;
    for (int i = 0; i < listed && (i + 1) * sizeof(bd_fragment_t) <= outlen; i++)
        memcpy((u8 *)out + i * sizeof(bd_fragment_t), &list[i], sizeof(bd_fragment_t));
    return listed;
}
@CHECKER@

#define CARD (8u * 2048) /* sectors of an 8 MB card */
static bdm_vmc_map_t map;
static int fragments;
/* An 8 MB card in n pieces of equal length, each earlier on the drive than the one before. */
static void pieces(int n)
{
    memset(list, 0, sizeof(list));
    memset(&map, 0xAA, sizeof(map));
    listed = n;
    lbaAnswers = 1;
    for (int i = 0; i < n && i < VMC_MAX_FRAGS + 16; i++) {
        list[i].sector = 0x200000000ULL - (u64)i * CARD * 2;
        list[i].count = CARD / n + (i < (int)(CARD % n));
    }
    firstSector = list[0].sector;
}
static int check(u64 limit) { return bdmCheckNativeVmcLayout(7, 8, limit, &map, &fragments); }
/* The map holds the card's sectors in file order and nothing else. */
static int mapped(int n)
{
    u64 total = 0;
    if ((int)map.count != n)
        return 0;
    for (int i = 0; i < n; i++) {
        if (map.frags[i].sector != list[i].sector || map.frags[i].count == 0 || map.frags[i].count > list[i].count)
            return 0;
        total += map.frags[i].count;
    }
    return total == CARD;
}
#define ANYWHERE ((u64)-1)

int main(void)
{
    const int counts[] = {1, 2, 3, 5, VMC_MAX_FRAGS - 1, VMC_MAX_FRAGS};

    setvbuf(stdout, NULL, _IONBF, 0);
    for (int n : counts) {
        pieces(n);
        int verdict = check(ANYWHERE);
        CHECK(verdict == NATIVE_VMC_OK && fragments == n && mapped(n), "a card in %d pieces is not mapped (verdict %d, %d mapped)", n, verdict, (int)map.count);
    }
    pieces(VMC_MAX_FRAGS + 1);
    CHECK(check(ANYWHERE) == NATIVE_VMC_FRAGMENTED && fragments == VMC_MAX_FRAGS + 1 && map.count == 0, "one piece too many must be refused as fragmented, with the count");
    pieces(VMC_MAX_FRAGS + 1);
    CHECK(check(1ULL << 28) == NATIVE_VMC_LBA_RANGE, "out of reach comes before fragmented");

    /* Clusters: the last piece is longer than the card needs, and only the card's part is mapped. */
    pieces(3);
    list[2].count += 60;
    CHECK(check(ANYWHERE) == NATIVE_VMC_OK && mapped(3), "a card that ends inside a cluster is not mapped to its own sectors");
    pieces(2);
    listed = 3; /* clusters allocated past the end of the card */
    list[2].sector = 5000;
    list[2].count = 64;
    CHECK(check(ANYWHERE) == NATIVE_VMC_OK && mapped(2), "clusters past the end of the card must stay out of the map");

    /* Every piece must be below the first sector the core cannot reach; clusters past the card need not be. */
    const u64 limit = 1ULL << 28;
    for (int far = 0; far < 3; far++) {
        for (int over = 0; over < 2; over++) {
            pieces(3);
            for (int i = 0; i < 3; i++)
                list[i].sector = 1000 + (u64)i * CARD;
            list[far].sector = limit - list[far].count + over;
            firstSector = list[0].sector;
            int verdict = check(limit);
            CHECK(verdict == (over ? NATIVE_VMC_LBA_RANGE : NATIVE_VMC_OK), "piece %d ending %d sectors past the reachable part: verdict %d", far, over, verdict);
        }
    }
    for (int far = 1; far < 3; far++) { /* and wholly past it */
        pieces(3);
        for (int i = 0; i < 3; i++)
            list[i].sector = 1000 + (u64)i * CARD;
        list[far].sector = limit + 1000;
        firstSector = list[0].sector;
        CHECK(check(limit) == NATIVE_VMC_LBA_RANGE && map.count == 0, "piece %d past the reachable part is accepted", far);
    }
    pieces(1);
    list[0].sector = firstSector = limit - CARD;
    list[0].count = CARD + 64;
    CHECK(check(limit) == NATIVE_VMC_OK && mapped(1), "cluster slack past the reachable part refuses a card that fits");
    pieces(1);
    list[0].sector = firstSector = ANYWHERE - 5;
    CHECK(check(ANYWHERE) == NATIVE_VMC_LBA_RANGE, "a range that wraps round is accepted");

    /* Lists that cannot describe a card: the driver's errors, holes, a short list, one sector mapped twice. */
    const int answers[] = {0, -1, -5, -74};
    for (int answer : answers) {
        pieces(2);
        listed = answer;
        CHECK(check(ANYWHERE) == NATIVE_VMC_LAYOUT_UNKNOWN && map.count == 0, "the driver's answer %d is taken for a layout", answer);
    }
    pieces(2);
    lbaAnswers = 0;
    CHECK(check(ANYWHERE) == NATIVE_VMC_LAYOUT_UNKNOWN && map.count == 0, "a store that does not know its sectors is taken for one that does");
    for (int piece = 0; piece < 2; piece++) {
        pieces(2);
        list[piece].count = 0;
        CHECK(check(ANYWHERE) == NATIVE_VMC_LAYOUT_UNKNOWN && map.count == 0, "an empty piece %d is accepted", piece);
        pieces(2);
        list[piece].sector = 0;
        firstSector = list[0].sector;
        CHECK(check(ANYWHERE) == NATIVE_VMC_LAYOUT_UNKNOWN && map.count == 0, "piece %d at sector 0 is accepted", piece);
    }
    pieces(3);
    list[0].count = list[2].count = CARD / 2;
    list[1].count = 0;
    CHECK(check(ANYWHERE) == NATIVE_VMC_LAYOUT_UNKNOWN && map.count == 0, "an empty piece among enough others is accepted");
    pieces(2);
    list[1].count--;
    CHECK(check(ANYWHERE) == NATIVE_VMC_LAYOUT_UNKNOWN && map.count == 0, "a list shorter than the card is accepted");
    pieces(2);
    firstSector++;
    CHECK(check(ANYWHERE) == NATIVE_VMC_LAYOUT_UNKNOWN && map.count == 0, "a list that starts elsewhere than the file is accepted");
    const int apart[] = {0, 1, -1, (int)(CARD / 4) - 1, 1 - (int)(CARD / 4)};
    for (int by : apart) {
        pieces(4);
        list[3].sector = list[1].sector + by;
        CHECK(check(ANYWHERE) == NATIVE_VMC_LAYOUT_UNKNOWN && map.count == 0, "two pieces %d sectors apart share sectors and are accepted", by);
    }
    pieces(4);
    list[3].sector = list[1].sector + CARD / 4; /* touching, not overlapping */
    CHECK(check(ANYWHERE) == NATIVE_VMC_OK && mapped(4), "two pieces side by side are refused");
    pieces(2);
    CHECK(bdmCheckNativeVmcLayout(7, 0, ANYWHERE, &map, &fragments) == NATIVE_VMC_INVALID && map.count == 0, "a card without a size is mapped");

    if (failures == 0)
        printf("at launch: 1 to %d pieces are mapped in file order; more, damaged, short and out-of-reach lists are refused\n", VMC_MAX_FRAGS);
    return failures != 0;
}
'''

IMAGES = r'''
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include "mcemu.h"
#include "ff.h"
#include "diskio.h"
#include "nativevmc.h"
#define LOG(...) ((void)0)
#define M_DEBUG(...) ((void)0)
#define DEBUG_U64_2XU32(x) ((void)0)

/* A drive whose file system starts at sector PART: FatFs counts from there, mcemu from the start of the drive. */
#define PART 2048
#define VOLUME 81920
#define DRIVE (PART + VOLUME)
#define CARD (8 * 2048) /* pages of an 8 MB card, one for each sector */
static u8 (*drive)[512], (*before)[512];
struct block_device { u64 sectorOffset; };
static struct block_device partition = {PART};
static struct block_device *fatfs_fs_driver_get_mounted_bd_from_index(unsigned int n) { (void)n; return &partition; }
DSTATUS disk_initialize(BYTE n) { (void)n; return 0; }
DSTATUS disk_status(BYTE n) { (void)n; return 0; }
DRESULT disk_read(BYTE n, BYTE *out, LBA_t sector, UINT count)
{
    (void)n;
    if (sector >= VOLUME || count > VOLUME - sector)
        return RES_ERROR;
    memcpy(out, drive[PART + sector], (size_t)count * 512);
    return RES_OK;
}
DRESULT disk_write(BYTE n, const BYTE *in, LBA_t sector, UINT count)
{
    (void)n;
    if (sector >= VOLUME || count > VOLUME - sector)
        return RES_ERROR;
    memcpy(drive[PART + sector], in, (size_t)count * 512);
    return RES_OK;
}
DRESULT disk_ioctl(BYTE n, BYTE cmd, void *out)
{
    (void)n;
    switch (cmd) {
        case CTRL_SYNC: return RES_OK;
        case GET_SECTOR_COUNT: *(LBA_t *)out = VOLUME; return RES_OK;
        case GET_SECTOR_SIZE: *(WORD *)out = 512; return RES_OK;
        case GET_BLOCK_SIZE: *(DWORD *)out = 1; return RES_OK;
        default: return RES_PARERR;
    }
}
DWORD get_fattime(void) { return (2026 - 1980U) << 25 | 12U << 21 | 23U << 16; }
int ff_mutex_create(int n) { (void)n; return 1; }
void ff_mutex_delete(int n) { (void)n; }
int ff_mutex_take(int n) { (void)n; return 1; }
void ff_mutex_give(int n) { (void)n; }
@WALKER@

static FIL card;
static int fileXioIoctl2(int fd, int cmd, void *in, unsigned int insize, void *out, unsigned int outsize)
{
    assert(fd == 7 && in == NULL && insize == 0);
    if (cmd == USBMASS_IOCTL_GET_LBA) {
        u64 lba = clst2sect(card.obj.fs, card.obj.sclust) + partition.sectorOffset;
        assert(outsize == sizeof(lba));
        memcpy(out, &lba, sizeof(lba));
        return 0;
    }
    assert(cmd == USBMASS_IOCTL_GET_FRAGLIST);
    return get_frag_list(&card, out, outsize);
}
@CHECKER@

McImageSpec vmcSpec[MCEMU_PORTS];
@ERASE@
int bdm_readSector(u64 lba, unsigned short int nsectors, unsigned char *buffer)
{
    if (lba >= DRIVE || nsectors > DRIVE - lba)
        return 0;
    memcpy(buffer, drive[lba], (size_t)nsectors * 512);
    return 1;
}
int bdm_writeSector(u64 lba, unsigned short int nsectors, const unsigned char *buffer)
{
    if (lba >= DRIVE || nsectors > DRIVE - lba)
        return 0;
    memcpy(drive[lba], buffer, (size_t)nsectors * 512);
    return 1;
}

/* What page `page` holds after write number `age`: no two pages alike, and no other file has such a sector. */
static void content(u8 *buf, u32 page, u32 age)
{
    const u32 words[4] = {0x50434D56, page, age, page * 2654435761u + age};
    for (int i = 0; i < 512; i += sizeof(words))
        memcpy(buf + i, words, sizeof(words));
}
static void other(const char *name, unsigned int bytes)
{
    static u8 filler[4096];
    FIL f;
    UINT put;
    memset(filler, 0x5A, sizeof(filler));
    assert(f_open(&f, name, FA_CREATE_NEW | FA_WRITE) == FR_OK);
    for (; bytes; bytes -= put)
        assert(f_write(&f, filler, bytes < sizeof(filler) ? bytes : sizeof(filler), &put) == FR_OK && put > 0);
    assert(f_close(&f) == FR_OK);
}
static void writePages(int from, int to)
{
    u8 buf[512];
    UINT put;
    for (int page = from; page < to; page++) {
        content(buf, page, 0);
        assert(f_write(&card, buf, sizeof(buf), &put) == FR_OK && put == sizeof(buf));
    }
    assert(f_sync(&card) == FR_OK);
}
/* The card in n pieces between other files, the last of them at the front of the volume, before all the others. */
static void build(BYTE format, int n, FATFS *fs)
{
    const MKFS_PARM options = {.fmt = format | FM_SFD, .n_fat = 1, .align = 1, .n_root = 512, .au_size = 512};
    static u8 work[4096];
    char name[32];

    memset(drive, 0xC3, (size_t)DRIVE * 512);
    assert(f_mkfs("0:", &options, work, sizeof(work)) == FR_OK && f_mount(fs, "0:", 1) == FR_OK);
    assert(f_mkdir("0:/VMC") == FR_OK);
    if (n > 1)
        other("0:/front.bin", (CARD / n + 1) * 512);
    assert(f_open(&card, "0:/VMC/card.bin", FA_CREATE_NEW | FA_WRITE) == FR_OK);
    for (int i = 0; i < n - (n > 1); i++) {
        writePages((int)((long long)CARD * i / n), (int)((long long)CARD * (i + 1) / n));
        snprintf(name, sizeof(name), "0:/g%03d.bin", i);
        other(name, 512 * (1 + i % 5));
    }
    if (n > 1) {
        FIL rest;
        assert(f_open(&rest, "0:/rest.bin", FA_CREATE_NEW | FA_WRITE) == FR_OK);
        static const u8 zero[512];
        UINT put;
        do
            assert(f_write(&rest, zero, sizeof(zero), &put) == FR_OK);
        while (put == sizeof(zero));
        assert(f_close(&rest) == FR_OK && f_unlink("0:/front.bin") == FR_OK);
        writePages((int)((long long)CARD * (n - 1) / n), CARD);
    }
    assert(f_close(&card) == FR_OK);
}

static void run(BYTE format, int n)
{
    static int page_of[DRIVE]; /* 1 + the page a sector holds, found by looking for it on the drive */
    static u8 want[512], got[512];
    const char *kind = format == FM_EXFAT ? "exFAT" : "FAT32";
    bdm_vmc_map_t map;
    int fragments, found = 0, firstAt = 0, lastAt = 0;
    FATFS fs;
    UINT put;

    build(format, n, &fs);
    for (int s = 0; s < DRIVE; s++) {
        u32 words[4];
        memcpy(words, drive[s], sizeof(words));
        page_of[s] = 0;
        if (words[0] != 0x50434D56 || words[1] >= CARD)
            continue;
        content(want, words[1], 0);
        assert(memcmp(drive[s], want, 512) == 0);
        page_of[s] = 1 + words[1];
        found++;
        if (words[1] == 0)
            firstAt = s;
        if (words[1] == CARD - 1)
            lastAt = s;
    }
    assert(found == CARD && (n == 1 || lastAt < firstAt));
    memcpy(before, drive, (size_t)DRIVE * 512);

    /* The launch: the real check asks the real walker about the real file. */
    assert(f_open(&card, "0:/VMC/card.bin", FA_READ) == FR_OK);
    int verdict = bdmCheckNativeVmcLayout(7, 8, DRIVE, &map, &fragments);
    assert(f_close(&card) == FR_OK && f_mount(NULL, "0:", 0) == FR_OK);
    assert(fragments == n);
    if (n > VMC_MAX_FRAGS) {
        assert(verdict == NATIVE_VMC_FRAGMENTED && map.count == 0);
        printf("%s image: a card in %d pieces is refused\n", kind, n);
        return;
    }
    assert(verdict == NATIVE_VMC_OK && (int)map.count == n);

    /* The game: read the whole card, write the whole card, erase every third block. */
    memset(vmcSpec, 0, sizeof(vmcSpec));
    vmcSpec[1].active = 1;
    vmcSpec[1].cspec = (McSpec){.PageSize = 512, .BlockSize = 16, .CardSize = CARD};
    vmcSpec[1].map = map;
    for (int page = 0; page < CARD; page++) {
        content(want, page, 0);
        assert(DeviceReadPage(1, got, page) == 1 && memcmp(got, want, 512) == 0);
        content(want, page, 1);
        assert(DeviceWritePage(1, want, page) == 1);
    }
    for (int page = 0; page < CARD; page += 48) {
        MemoryCard mcd = {.mcnum = 1, .dbufp = got, .cspec = vmcSpec[1].cspec};
        assert(MceEraseBlock(&mcd, page) == 1);
    }

    /* Every sector of the drive: the card's hold what the game wrote, all the others what they held before. */
    for (int s = 0; s < DRIVE; s++) {
        const int page = page_of[s] - 1;
        if (page < 0) {
            assert(memcmp(drive[s], before[s], 512) == 0);
            continue;
        }
        content(want, page, 1);
        if (page / 16 % 3 == 0)
            memset(want, 0xFF, 512);
        assert(memcmp(drive[s], want, 512) == 0);
    }

    /* And the same through the file system, as the menu will read the card again. */
    assert(f_mount(&fs, "0:", 1) == FR_OK && f_open(&card, "0:/VMC/card.bin", FA_READ) == FR_OK);
    assert(f_size(&card) == CARD * 512);
    for (int page = 0; page < CARD; page++) {
        content(want, page, 1);
        if (page / 16 % 3 == 0)
            memset(want, 0xFF, 512);
        assert(f_read(&card, got, 512, &put) == FR_OK && put == 512 && memcmp(got, want, 512) == 0);
    }
    assert(f_close(&card) == FR_OK && f_mount(NULL, "0:", 0) == FR_OK);
    printf("%s image: a card in %d piece%s reads, writes and erases in place, every other sector untouched\n", kind, n, n > 1 ? "s" : "");
}

int main(void)
{
    drive = malloc((size_t)DRIVE * 512);
    before = malloc((size_t)DRIVE * 512);
    assert(drive && before);
    setvbuf(stdout, NULL, _IONBF, 0);
    for (int i = 0; i < 2; i++) {
        const BYTE format = i ? FM_EXFAT : FM_FAT32;
        run(format, 1);
        run(format, 7); /* no piece is a whole number of erase blocks */
        run(format, VMC_MAX_FRAGS);
        run(format, VMC_MAX_FRAGS + 1);
    }
    free(before);
    free(drive);
    return 0;
}
'''.replace('@ERASE@', function(mcemu, 'int MceEraseBlock(MemoryCard *mcd, int page)\n{'))

LAYOUT = r'''
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#include "bdm_map.h"
namespace ee {
@EE@
}
namespace iop {
@IOP@
}
int main(void)
{
    int ok = sizeof(ee::bdm_vmc_infos_t) == sizeof(iop::McImageSpec) && sizeof(ee::vmc_spec_t) == sizeof(iop::McSpec);
    ok = ok && offsetof(ee::bdm_vmc_infos_t, active) == 0 && offsetof(iop::McImageSpec, active) == 0; /* the slot marker */
    ok = ok && offsetof(ee::bdm_vmc_infos_t, flags) == offsetof(iop::McImageSpec, flags);
    ok = ok && offsetof(ee::bdm_vmc_infos_t, specs) == offsetof(iop::McImageSpec, cspec);
    ok = ok && offsetof(ee::bdm_vmc_infos_t, map) == offsetof(iop::McImageSpec, map);
    ok = ok && offsetof(ee::vmc_spec_t, block_size) == offsetof(iop::McSpec, BlockSize) && offsetof(ee::vmc_spec_t, card_size) == offsetof(iop::McSpec, CardSize);
    printf("%s: the launcher's slot is %u bytes, mcemu's is %u\n", ok ? "one layout" : "FAIL layout", (unsigned)sizeof(ee::bdm_vmc_infos_t), (unsigned)sizeof(iop::McImageSpec));
    return !ok;
}
'''


def ee_slot():
    start = bdmsupport_h.rindex('typedef struct\n{', 0, bdmsupport_h.index('} bdm_vmc_infos_t;'))
    spec = ee_mcemu_h.rindex('typedef struct\n{', 0, ee_mcemu_h.index('} vmc_spec_t;'))
    return (ee_mcemu_h[spec:ee_mcemu_h.index('} vmc_spec_t;')] + '} vmc_spec_t;\n'
            + bdmsupport_h[start:bdmsupport_h.index('} bdm_vmc_infos_t;')] + '} bdm_vmc_infos_t;')


def launch_checker():
    """bdmCheckNativeVmcLayout and the helper it compares pieces with."""
    parts = [function(bdmlaunch, 'int bdmCheckNativeVmcLayout(int iop_fd')]
    if 'bdmFragsOverlap(' in parts[0]:
        parts.insert(0, function(bdmlaunch, 'static int bdmFragsOverlap('))
    return '\n'.join(parts)


def shipped_fatfs(build):
    """The tree's FatFs beside the test, with f_mkfs switched on for the images."""
    fatfs = ROOT / 'modules/bdm/bdmfs_fatfs/fatfs'
    for source in [fatfs / 'ff.c', fatfs / 'ffunicode.c', *sorted((fatfs / 'include').glob('*.h'))]:
        shutil.copyfile(source, build / source.name)
    (build / 'module_debug.h').write_text('#include <stdint.h>\ntypedef uint64_t u64;\n#define M_DEBUG(...) ((void)0)\n'
                                          '#define M_PRINTF(...) ((void)0)\n#define DEBUG_U64_2XU32(x) ((void)0)\n', encoding='utf-8')
    config, changed = re.subn(r'(#define FF_USE_MKFS\s+)[01]\b', r'\g<1>1', (build / 'ffconf.h').read_text(encoding='utf-8'))
    assert changed == 1
    (build / 'ffconf.h').write_text(config, encoding='utf-8')
    # MinGW defines _WIN32 but the library's VC-only integer branch is not GCC.
    header = (build / 'ff.h').read_text(encoding='utf-8')
    (build / 'ff.h').write_text(header.replace('#if defined(_WIN32)', '#if defined(_MSC_VER)'), encoding='utf-8')
    return [str(build / 'ff.c'), str(build / 'ffunicode.c')]


failed = False
with tempfile.TemporaryDirectory() as temp:
    temp = Path(temp)
    (temp / 'usbhdfsd-common.h').write_text(STUB_FRAGMENT_H, encoding='utf-8')
    (temp / 'mcemu.h').write_text(STUB_MCEMU_H, encoding='utf-8')
    shutil.copyfile(ROOT / 'modules/mcemu/bdm_map.h', temp / 'bdm_map.h')
    shutil.copyfile(ROOT / 'modules/mcemu/device-bdm.c', temp / 'device-bdm.c')
    (temp / 'ingame.c').write_text(INGAME, encoding='utf-8')
    (temp / 'launch.cpp').write_text(LAUNCH.replace('@CHECKER@', launch_checker()), encoding='utf-8')
    iop = block(mcemu_h, '/* Memory Card Spec (do not change this structure) */', '} McImageSpec;')
    (temp / 'layout.cpp').write_text(LAYOUT.replace('@EE@', ee_slot()).replace('@IOP@', iop), encoding='utf-8')
    walker = function(read('modules/bdm/bdmfs_fatfs/src/fs_driver.c'), 'static int get_frag_list(')
    (temp / 'images.c').write_text(IMAGES.replace('@WALKER@', walker).replace('@CHECKER@', launch_checker()), encoding='utf-8')
    fatfs = shipped_fatfs(temp)
    warn = ['-Wall', '-Wextra', '-Werror', '-Wno-sign-compare', '-DBDM_DRIVER', '-I', str(temp), '-I', str(ROOT / 'include')]
    for name, command in (
            ('in game', ['gcc', '-std=gnu99', *warn, *SANITIZE, str(temp / 'ingame.c'), str(temp / 'device-bdm.c')]),
            ('at launch', ['g++', '-std=c++17', *warn, *SANITIZE, str(temp / 'launch.cpp')]),
            ('images', ['gcc', '-std=gnu99', '-O2', *warn, str(temp / 'images.c'), str(temp / 'device-bdm.c'), *fatfs]),
            ('layout', ['g++', '-std=c++17', *warn, str(temp / 'layout.cpp')])):
        exe = temp / (name.replace(' ', '') + '.exe')
        built = subprocess.run([*command, '-o', str(exe)], capture_output=True, text=True, timeout=120)
        if built.returncode != 0:
            print(f'FAIL {name}: did not compile\n{built.stderr[-3000:]}')
            failed = True
            continue
        ran = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
        print((ran.stdout + ran.stderr[-3000:]).rstrip())
        failed |= ran.returncode != 0
if failed:
    sys.exit(1)
