#!/usr/bin/env python3
"""A cover on a mass* drive is found from its place in the folder, not by reading the folder up to it.

FAT and exFAT look a name up by reading its folder from the start. In an ART folder of thousands of files that
took seconds for every cover. The FAT driver now hands the menu a whole folder with the place of each file
(BDM_IOCTL_LIST), and open() takes that place as its mode (BDM_OPEN_AT).

This runs the menu's index (src/gfx/artindex.cpp) on the driver's own open, dopen, dclose and list code on the
pinned FatFs, on exFAT and FAT32 images, and counts sector reads. A place is only ever a hint: a file that was
replaced since is still found, and no other file is ever opened in its stead. A listing is kept for as long as its
drive stays mounted, and is never taken for complete after a read error.
"""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
driver = (root / 'modules/bdm/bdmfs_fatfs/src/fs_driver.c').read_text(encoding='utf-8').replace('\r\n', '\n')
textures = (root / 'src/gfx/textures.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
loader = (root / 'src/gfx/artload.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
end = loader[:loader.index('    gArtW.running = 0;\n    ExitDeleteThread();')]
end = end[end.rindex('\n    }\n') + 7:]
fatfs = root / 'modules/bdm/bdmfs_fatfs/fatfs'


def function(signature):
    start = driver.index(signature)
    return driver[start:driver.index('\n}\n', start) + 3]


names = driver[driver.index('#define FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_DEFINITIONS'):]
names = names[:names.index('\n\n', names.index('ON_STACK_IMPLEMENTATION'))]
structures = driver[driver.index('#define MAX_FILES'):driver.index('static int fs_open(')]
ioctl2 = function('int fs_ioctl2(iop_file_t *fd, int cmd, void *data, unsigned int datalen, void *rdata, unsigned int rdatalen)')
case = re.search(r'\n        case BDM_IOCTL_LIST:.*?\n        }\n', ioctl2, re.S)
assert case and ioctl2.index('_fs_lock();') < case.start(), 'fs_ioctl2 answers BDM_IOCTL_LIST under the driver lock'

program = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ff.h"
#include "diskio.h"
#include "vmc_alloc.h"
#include "disk.h"
typedef uint8_t u8;
typedef uint32_t u32;
#include "module_debug.h"
#define O_RDONLY 1 /* the IOP's values */
#define O_WRONLY 2
#define O_APPEND 0x100
#define O_CREAT 0x200
#define O_TRUNC 0x400
#define FIO_O_EXCL 0x800
#define FIO_O_DIROPEN 8
typedef struct { const char *name; } iop_device_t;
typedef struct { int mode, unit; iop_device_t *device; void *privdata; } iop_file_t;
static int locked;
static void _fs_lock(void) { assert(!locked); locked = 1; }
static void _fs_unlock(void) { assert(locked); locked = 0; }
static int fs_driver_resolve_volume(const char *name, int unit) { return strcmp(name, "mass") || unit ? -1 : 0; }

static unsigned char *disk;
static const unsigned int sectors = 131072;
int diskReads, diskFailAfter = -1, dirsOpen, pendingAtClose;
DSTATUS disk_initialize(BYTE n) { (void)n; return 0; }
DSTATUS disk_status(BYTE n) { (void)n; return 0; }
DRESULT disk_read(BYTE n, BYTE *out, LBA_t sector, UINT count)
{
    (void)n; assert(sector < sectors && count <= sectors - sector);
    diskReads += count;
    if (diskFailAfter >= 0 && diskReads > diskFailAfter)
        return RES_ERROR;
    memcpy(out, disk + (size_t)sector * 512, (size_t)count * 512); return RES_OK;
}
DRESULT disk_write(BYTE n, const BYTE *in, LBA_t sector, UINT count)
{
    (void)n; assert(sector < sectors && count <= sectors - sector);
    memcpy(disk + (size_t)sector * 512, in, (size_t)count * 512); return RES_OK;
}
DRESULT disk_ioctl(BYTE n, BYTE cmd, void *out)
{
    (void)n;
    switch (cmd) {
    case CTRL_SYNC: return RES_OK;
    case GET_SECTOR_COUNT: *(LBA_t *)out = sectors; return RES_OK;
    case GET_SECTOR_SIZE: *(WORD *)out = 512; return RES_OK;
    case GET_BLOCK_SIZE: *(DWORD *)out = 1; return RES_OK;
    default: return RES_PARERR;
    }
}
DWORD get_fattime(void) { return (2026 - 1980U) << 25 | 12U << 21 | 22U << 16; }
int ff_mutex_create(int n) { (void)n; return 1; }
void ff_mutex_delete(int n) { (void)n; }
int ff_mutex_take(int n) { (void)n; return 1; }
void ff_mutex_give(int n) { (void)n; }

@NAMES@
@STRUCTURES@
@OPEN@
@DOPEN@
@DCLOSE@
static iop_device_t mass = {"mass"};
static iop_file_t dirs[16];

/* What fileXio does with "massN:" for the menu. */
static const char *enter(iop_file_t *fd, const char *path, int mode)
{
    assert(!strncmp(path, "mass", 4) && path[5] == ':');
    *fd = (iop_file_t){mode, path[4] - '0', &mass, NULL};
    return path + 6;
}
int fileXioDopen(const char *path)
{
    for (int i = 0; i < 16; i++)
        if (dirs[i].device == NULL) {
            const int ret = fs_dopen(&dirs[i], enter(&dirs[i], path, FIO_O_DIROPEN));
            if (ret < 0) {
                dirs[i].device = NULL;
                return ret;
            }
            dirsOpen++;
            return i;
        }
    return -EMFILE;
}
int fileXioDclose(int fd)
{
    assert(fd >= 0 && fd < 16 && dirs[fd].device != NULL);
    pendingAtClose = pendingNow();
    const int ret = fs_dclose(&dirs[fd]);
    dirs[fd].device = NULL;
    dirsOpen--;
    return ret;
}
int fileXioIoctl2(int fdnum, int command, void *arg, unsigned int arglen, void *rdata, unsigned int rdatalen)
{
    assert(fdnum >= 0 && fdnum < 16 && dirs[fdnum].device != NULL);
    assert(command == BDM_IOCTL_LIST && arg == NULL && arglen == 0 && rdatalen <= 2048); /* fileXio's limit */
    iop_file_t *fd = &dirs[fdnum];
    FIL *file = fd->privdata;
    int ret = 0;
    _fs_lock();
    switch (command) {@CASE@
    }
    _fs_unlock();
    return ret;
}
/* The number a file holds, or the driver's error. */
int readNumber(const char *path, int mode)
{
    iop_file_t fd;
    int number = -1, ret = fs_open(&fd, enter(&fd, path, O_RDONLY), O_RDONLY, mode);
    UINT got;
    if (ret < 0)
        return ret;
    assert(f_read(fd.privdata, &number, sizeof(number), &got) == FR_OK && got == sizeof(number));
    assert(f_close(fd.privdata) == FR_OK);
    return number;
}
/* As any writer on the drive does it. */
void writeNumber(const char *path, int number)
{
    FIL f;
    UINT put;
    assert(f_open(&f, path, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK);
    assert(f_write(&f, &number, sizeof(number), &put) == FR_OK && put == sizeof(number) && f_close(&f) == FR_OK);
}
void removeFile(const char *path) { assert(f_unlink(path) == FR_OK); }

static FATFS fs;
void mountAgain(void) /* the stick was out: nothing opened before is valid any more */
{
    assert(f_mount(NULL, "0:", 0) == FR_OK && f_mount(&fs, "0:", 1) == FR_OK);
}
void format(int exfat)
{
    static BYTE work[4096];
    MKFS_PARM param = {.fmt = (exfat ? FM_EXFAT : FM_FAT32) | FM_SFD, .n_fat = 1, .align = 1, .n_root = 512, .au_size = 512};
    if (disk == NULL)
        assert((disk = malloc((size_t)sectors * 512)) != NULL);
    memset(disk, 0, (size_t)sectors * 512);
    assert(f_mkfs("0:", &param, work, sizeof(work)) == FR_OK && f_mount(&fs, "0:", 1) == FR_OK && f_mkdir("/ART") == FR_OK);
}
'''.replace('@NAMES@', names).replace('@STRUCTURES@', structures).replace('@OPEN@', function('static int fs_open('))\
   .replace('@DOPEN@', function('static int fs_dopen(')).replace('@DCLOSE@', function('static int fs_dclose('))\
   .replace('@CASE@', case.group(0))

interface = r'''
#ifdef __cplusplus
extern "C" {
#endif
extern int diskReads, diskFailAfter, dirsOpen, pendingAtClose;
int pendingNow(void); /* whoever waits for the loader looks at this */
int fileXioDopen(const char *path);
int fileXioDclose(int fd);
int fileXioIoctl2(int fd, int command, void *arg, unsigned int arglen, void *buf, unsigned int buflen);
int readNumber(const char *path, int mode);
void writeNumber(const char *path, int number);
void removeFile(const char *path);
void mountAgain(void);
void format(int exfat);
#ifdef __cplusplus
}
#endif
'''

main = r'''
#include <assert.h>
#include <stdio.h>
#include "include/artindex.h"
#include "disk.h"
static const int kFiles = 3000;
static const int kPlace = 40; /* sectors: this image's 512-byte clusters put the folder's chain on 30 of the FAT's */
static const char *cover(char *out, const char *root, int i)
{
    snprintf(out, 64, "%sART/SLUS_%03d.%02d_COV.png", root, i / 100, i % 100);
    return out;
}
struct GSTEXTURE;
#define ERR_BAD_FILE -1
#define ERR_LOAD_ABORTED -8
int pendingNow() { return artIndexHasPending(); }
static int opens;
static bool texLoadAbortRequested() { return false; }
static int texLoad(GSTEXTURE *, const char *path, int openMode)
{
    opens++;
    return readNumber(path, openMode) < 0 ? ERR_BAD_FILE : 0;
}
@FIND@
static int cost() { const int reads = diskReads; diskReads = 0; return reads; }
static void run(int exfat)
{
    char path[64];
    format(exfat);
    for (int i = 0; i < kFiles; i++)
        writeNumber(cover(path, "/", i), i);
    writeNumber("/ART/Slus_999.01_cov.PNG", 1);
    writeNumber("/ART/SHORT.PNG", 2);
    for (int i = 100; i < 130; i++) /* holes near the top */
        removeFile(cover(path, "/", i));
    mountAgain();
    artIndexInvalidate();

    /* Without its place the last cover costs the whole folder, and so does one that is not there. */
    cost();
    assert(readNumber(cover(path, "mass0:", kFiles - 1), 0) == kFiles - 1);
    const int folder = cost();
    assert(folder > 500);
    /* The listing costs that once. */
    int at = artIndexMayExist(path);
    const int listing = cost();
    assert(at != 0 && at != 1 && listing > 500 && listing <= folder + 10);
    assert(artIndexMayExist("mass0:ART/SLUS_100.00_ICO.png") == 0 && artIndexMayExist(cover(path, "mass0:", 110)) == 0 && cost() == 0);
    /* Then every file is found where it is, in any letter case. */
    int most = 0;
    for (int i = 0; i < kFiles; i++) {
        if (i >= 100 && i < 130)
            continue;
        at = artIndexMayExist(cover(path, "mass0:", i));
        assert(cost() == 0 && readNumber(path, at) == i);
        const int reads = cost();
        most = reads > most ? reads : most;
    }
    assert(most <= kPlace);
    assert(readNumber("mass0:ART/SLUS_999.01_COV.png", artIndexMayExist("mass0:ART/SLUS_999.01_COV.png")) == 1 && cost() <= kPlace);
    assert(readNumber("mass0:ART/short.png", artIndexMayExist("mass0:ART/short.png")) == 2 && cost() <= kPlace);

    /* A place is a hint. The file moved to one of the holes: found from the top, and never another file. */
    cover(path, "mass0:", 2500);
    at = artIndexMayExist(path);
    removeFile("/ART/SLUS_025.00_COV.png");
    assert(readNumber(path, at) < 0);
    writeNumber("/ART/SLUS_025.00_COV.png", 77);
    assert(readNumber(path, at) == 77);
    /* A place behind the end of the folder, and what other callers pass for a mode. */
    assert(readNumber(path, at | 0x0fffffe0) == 77);
    const int modes[] = {0, 1, 0666, 0777, -1, 0x15, 0x7fffffff};
    for (const int mode : modes)
        assert(readNumber(path, mode) == 77);

    /* Another drive came: this one is still mounted, so its listing stays and nothing is read. */
    cost();
    artIndexInvalidateDevice("mass");
    assert(artIndexMayExistCached("mass0:ART/SLUS_100.00_ICO.png") == 1); /* until the driver was asked */
    assert(artIndexMayExist("mass0:ART/SLUS_100.00_ICO.png") == 0 && artIndexMayExist(path) == at && cost() == 0);
    assert(artIndexMayExistCached("mass0:ART/SLUS_100.00_ICO.png") == 0 && dirsOpen == 1);

    /* This one was out and came back with one more cover, more often than the driver has folder structures. */
    for (int i = 0; i < 40; i++) {
        cover(path, "/", 5000 + i);
        writeNumber(path, 5000 + i);
        mountAgain();
        artIndexInvalidateDevice("mass");
        cover(path, "mass0:", 5000 + i);
        assert(artIndexMayExist(path) == 1); /* the old listing is refused, so this one goes and looks */
        at = artIndexMayExist(path);
        assert(at != 0 && at != 1 && readNumber(path, at) == 5000 + i && dirsOpen == 1);
    }

    /* The cover that asked is no longer wanted: the listing waits and is read on, not begun again. */
    volatile int abort = 1;
    artIndexInvalidate();
    assert(artIndexPumpPending() == 1 && dirsOpen == 0); /* dropped: only its folder is closed */
    cost();
    artIndexSetAbortFlag(&abort);
    assert(artIndexMayExist(path) == 1 && artIndexHasPending() && cost() < folder / 4);
    artIndexSetAbortFlag(nullptr);
    while (artIndexPumpPending())
        ;
    assert(cost() <= folder + 100 && dirsOpen == 1);
    assert(artIndexMayExistCached("mass0:ART/SLUS_100.00_ICO.png") == 0 && artIndexMayExist(path) == at);
    /* Its drive went away meanwhile. */
    artIndexInvalidate();
    artIndexSetAbortFlag(&abort);
    assert(artIndexMayExist(path) == 1 && artIndexHasPending());
    mountAgain();
    artIndexSetAbortFlag(nullptr);
    assert(artIndexMayExist("mass0:ART/SLUS_100.00_ICO.png") == 1 && dirsOpen == 0);
    assert(artIndexMayExist("mass0:ART/SLUS_100.00_ICO.png") == 0 && dirsOpen == 1);

    /* A read error is not the end of the folder: nothing is taken for absent, and the folder is not read again and again. */
    artIndexInvalidate();
    cost();
    diskFailAfter = folder / 2;
    assert(artIndexMayExist("mass0:ART/SLUS_100.00_ICO.png") == 1);
    diskFailAfter = -1;
    cost();
    assert(artIndexMayExist("mass0:ART/SLUS_100.00_ICO.png") == 1 && artIndexMayExist(path) == 1 && cost() == 0 && dirsOpen == 0);
    artIndexInvalidateDevice("mass");
    assert(artIndexMayExist("mass0:ART/SLUS_100.00_ICO.png") == 0);

    /* Whoever waits for the loader to let go of a drive asks for a half-read listing to be dropped. */
    const auto half = [&] {
        artIndexInvalidate();
        artIndexSetAbortFlag(&abort);
        assert(artIndexMayExist(path) == 1 && artIndexHasPending());
        artIndexSetAbortFlag(nullptr);
    };
    half();
    artIndexRequestDiscardPending();
    assert(artIndexCancelPendingRequested() && artIndexMayExist(path) == 1);
    assert(!artIndexCancelPendingRequested() && !artIndexHasPending() && dirsOpen == 0 && pendingAtClose);
    half();
    artIndexAbortPending(); /* the loader itself */
    assert(!artIndexHasPending() && dirsOpen == 0 && pendingAtClose);
    half();
    artIndexSetHardAbortFlag(&abort); /* a game is starting */
    assert(artIndexMayExist(path) == 1 && !artIndexHasPending() && dirsOpen == 0);
    artIndexSetHardAbortFlag(nullptr);
    /* The loader's last lines: Ember goes on with these drivers, so not even a finished listing keeps its folder. */
    assert(artIndexMayExist(path) == at && dirsOpen == 1);
@END@    assert(dirsOpen == 0);

    /* What the cover loader makes of it: one that is missing is never opened, and only the first waits for the listing. */
    cost();
    opens = 0;
    assert(texFindArt(nullptr, "mass0:ART/SLUS_100.00_COV", true) == ERR_BAD_FILE && opens == 0 && cost() <= folder + 100);
    assert(texFindArt(nullptr, "mass0:ART/SLUS_100.01_ICO", true) == ERR_BAD_FILE && opens == 0 && cost() == 0);
    assert(texFindArt(nullptr, "mass0:ART/SLUS_029.99_COV", true) == 0 && opens == 1 && cost() <= kPlace);

    /* The IOP was reset: its numbers for open folders are somebody else's by now. */
    artIndexIopWasReset();
    assert(!artIndexHasPending() && dirsOpen == 1 && fileXioDclose(0) == 0);
    /* No such folder, and no such drive. */
    assert(artIndexMayExist("mass0:POPS/ART/NO.png") == 1 && artIndexMayExist("mass3:ART/NO.png") == 1 && dirsOpen == 0);
    printf("ok   %s: %d files listed with %d sector reads, each then opened with at most %d (the last took %d)\n",
           exfat ? "exFAT" : "FAT32", kFiles, listing, most, folder);
}
int main(void)
{
    artIndexSetOwnerThread(7);
    run(1);
    run(0);
    return 0;
}
'''.replace('@END@', end).replace('@FIND@', textures[(at := textures.index('static int texFindArt(')):textures.index('\n}\n', at) + 3])

with tempfile.TemporaryDirectory(prefix='art-fatfs-') as temp:
    build = Path(temp)
    (build / 'include').mkdir()
    for h in ('artindex.h', 'artindexint.h'):
        shutil.copy(root / 'include' / h, build / 'include' / h)
    (build / 'include/opl.h').write_text('')
    (build / 'include/ioman.h').write_text('#define LOG(...) ((void)0)\n')
    (build / 'kernel.h').write_text('static inline int GetThreadId(void) { return 7; }\n'
                                    'static inline void DIntr(void) {}\nstatic inline void EIntr(void) {}\n')
    (build / 'fileXio_rpc.h').write_text('#include "disk.h"\n')
    (build / 'disk.h').write_text(interface)
    (build / 'module_debug.h').write_text('#include <stdint.h>\ntypedef uint64_t u64;\n#define M_DEBUG(...) ((void)0)\n'
                                          '#define M_PRINTF(...) ((void)0)\n#define DEBUG_U64_2XU32(x) ((void)0)\n')
    for source in [fatfs / 'ff.c', fatfs / 'ffunicode.c', *sorted((fatfs / 'include').glob('*.h'))]:
        shutil.copyfile(source, build / source.name)
    config = build / 'ffconf.h'
    text, changed = re.subn(r'(#define FF_USE_MKFS\s+)[01]\b', r'\g<1>1', config.read_text())  # test images only
    assert changed == 1
    config.write_text(text)
    header = build / 'ff.h'  # MinGW defines _WIN32 but the library's VC-only integer branch is not GCC
    header.write_text(header.read_text().replace('#if defined(_WIN32)', '#if defined(_MSC_VER)'))
    (build / 'driver.c').write_text(program, encoding='utf-8')
    (build / 'main.cpp').write_text(main, encoding='utf-8')
    flags = ['-O2', '-g', '-fsanitize=address,undefined', '-I', str(build)]
    subprocess.run(['gcc', '-c', '-w', *flags, str(build / 'ff.c'), '-o', str(build / 'ff.o')], check=True)
    subprocess.run(['gcc', '-c', '-w', *flags, str(build / 'ffunicode.c'), '-o', str(build / 'ffunicode.o')], check=True)
    subprocess.run(['gcc', '-c', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-variable', '-Wno-sign-compare',
                    '-Wno-unused-function', *flags, '-I', str(root / 'modules/vmc/genvmc'), str(build / 'driver.c'),
                    '-o', str(build / 'driver.o')], check=True)
    exe = build / 'index.exe'
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', *flags, '-I', str(root), str(build / 'main.cpp'),
                    str(root / 'src/gfx/artindex.cpp'), str(build / 'driver.o'), str(build / 'ff.o'),
                    str(build / 'ffunicode.o'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=180)
