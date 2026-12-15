#!/usr/bin/env python3
"""A volume's identity from one boot-sector read: BDM_DEVCTL_VOLID by unit (bdmfs_fatfs fs_devctl), and
BDM_IOCTL_VOLID through an open file's own handle (fs_ioctl2).

The boot sector goes straight to the block driver's read, and its DMA wants an aligned buffer: only MX4SIO
bounces one that is not. This compiles the driver's own read (fs_volume_id) and both cases against a block
driver that refuses a buffer not 64-byte aligned, and checks the serial each FAT type keeps at its own offset,
and the errors. The buffer's declared alignment is checked at compile time too: a host compiler may align a
plain array by chance, the IOP's does not have to.

Through a handle the answer is the volume the file was opened on. A file whose mount is gone answers -ENXIO
without reading the device, as FatFs refuses every other call on it: another stick mounted in its place has
another mount ID, and a stick pulled is unmounted or leaves its drive with no block device. The ioctl answers
its own code when it read the identity: the driver's ioctl2 answers 0 to a code it does not know.
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
driver = (ROOT / 'modules/bdm/bdmfs_fatfs/src/fs_driver.c').read_text(encoding='utf-8').replace('\r\n', '\n')
codes = (ROOT / 'modules/vmc/genvmc/vmc_alloc.h').read_text(encoding='utf-8')
assert '#define BDM_IOCTL_VOLID' in codes, 'vmc_alloc.h defines BDM_IOCTL_VOLID, the identity through a handle'
values = re.findall(r'#define (VMC_ALLOC_\w+|BDM_\w+)\s+(0x[0-9A-Fa-f]+)', codes)
assert len({int(v, 16) for _, v in values}) == len(values), 'each VMC/BDM code is its own value'


def function_text(signature, what):
    start = driver.find(signature)
    assert start >= 0, what
    return driver[start:driver.index('\n}\n', start) + 3]


reader = function_text('static int fs_volume_id(FATFS *vfs, void *buf, unsigned int buflen)',
                       'fs_volume_id: the identity read the devctl and the ioctl share')
declaration = re.search(r'static BYTE boot\[FF_MAX_SS\][^;]*;', reader)
assert declaration, 'fs_volume_id reads into its static boot buffer'
reader = reader.replace(declaration.group(0), declaration.group(0) +
                        ' _Static_assert(__alignof__(boot) >= 64, "the block driver DMAs into it: align it");', 1)
start = driver.index('        case BDM_DEVCTL_VOLID: {')
by_unit = driver[start:driver.index('        case USBMASS_DEVCTL_STOP_UNIT:', start)]
ioctl2 = function_text('int fs_ioctl2(iop_file_t *fd, int cmd, void *data, unsigned int datalen, void *rdata, unsigned int rdatalen)',
                       'fs_ioctl2')
case = re.search(r'\n        case BDM_IOCTL_VOLID:.*?(?=\n        (?:case |default:))', ioctl2, re.S)
assert case, 'fs_ioctl2 answers BDM_IOCTL_VOLID'
assert ioctl2.index('_fs_lock();') < case.start(), 'BDM_IOCTL_VOLID is served under the driver lock'

program = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
typedef unsigned char BYTE;
typedef unsigned short WORD;
typedef unsigned int UINT;
typedef unsigned int DWORD;
typedef DWORD LBA_t;
typedef BYTE DSTATUS;
typedef enum { RES_OK = 0, RES_ERROR } DRESULT;
#define STA_NOINIT 0x01
#define STA_NODISK 0x02
#define FF_MAX_SS 512
enum { FS_FAT12 = 1, FS_FAT16, FS_FAT32, FS_EXFAT };
typedef struct { BYTE fs_type, pdrv; WORD id; DWORD n_fatent; LBA_t volbase; } FATFS;
typedef struct { FATFS *fs; WORD id; } FFOBJID; /* ff.h: the mount a file or directory was opened on */
typedef struct { FFOBJID obj; } FIL;
struct block_device { int unused; };
typedef struct { FATFS fatfs; struct block_device *mounted_bd; } fatfs_fs_driver_mount_info;
static fatfs_fs_driver_mount_info fs_driver_mount_info[2];
#define FATFS_FS_DRIVER_MOUNT_INFO_MAX ((int)(sizeof(fs_driver_mount_info) / sizeof(fs_driver_mount_info[0])))
struct iop_device { const char *name; };
typedef struct { struct iop_device *device; int unit; } iop_file_t;
static int resolved;
static int fs_driver_resolve_volume(const char *name, int unit) { (void)name; (void)unit; return resolved; }
/* diskio.c: a drive whose block device is gone is not initialised. */
static DSTATUS disk_status(BYTE pdrv) { return fs_driver_mount_info[pdrv].mounted_bd == NULL ? (STA_NOINIT | STA_NODISK) : 0; }
static BYTE sector[FF_MAX_SS];
static int reads, failRead;
/* The block driver: DMA into the caller's buffer, which must be aligned. */
static DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t at, UINT count)
{
    assert(((uintptr_t)buff & 63) == 0);
    assert(pdrv == 1 && at == 2048 && count == 1);
    reads++;
    if (failRead)
        return RES_ERROR;
    memcpy(buff, sector, sizeof(sector));
    return RES_OK;
}
@CODES@
@READER@
static int volid(iop_file_t *fd, void *buf, unsigned int buflen)
{
    int ret = -1;
    switch (BDM_DEVCTL_VOLID) {
@BY_UNIT@
    }
    return ret;
}
static int volidOf(FIL *file, void *rdata, unsigned int rdatalen)
{
    int ret = -1;
    switch (BDM_IOCTL_VOLID) {
@CASE@
    }
    return ret;
}
static void serialAt(int at, unsigned int serial)
{
    memset(sector, 0xee, sizeof(sector));
    for (int i = 0; i < 4; i++)
        sector[at + i] = (BYTE)(serial >> (8 * i));
}
int main(void)
{
    struct block_device bd;
    struct iop_device dev = {"mass"};
    iop_file_t fd = {&dev, 0};
    unsigned int out[4], again[4];
    FATFS *fs = &fs_driver_mount_info[1].fatfs;

    fs_driver_mount_info[1].mounted_bd = &bd;
    fs->pdrv = 1;
    fs->id = 7;
    fs->volbase = 2048;
    fs->n_fatent = 123456;
    resolved = 1;

    fs->fs_type = FS_EXFAT; /* BPB_VolIDEx */
    serialAt(100, 0x1234abcdu);
    assert(volid(&fd, out, sizeof(out)) == 0 && out[0] == 0x1234abcdu && out[1] == FS_EXFAT && out[2] == 123456 && out[3] == 2048);
    fs->fs_type = FS_FAT32; /* BS_VolID32 */
    serialAt(67, 0xcafef00du);
    assert(volid(&fd, out, sizeof(out)) == 0 && out[0] == 0xcafef00du && out[1] == FS_FAT32);
    fs->fs_type = FS_FAT16; /* BS_VolID */
    serialAt(39, 0x0badbeefu);
    assert(volid(&fd, out, sizeof(out)) == 0 && out[0] == 0x0badbeefu && out[1] == FS_FAT16);
    assert(reads == 3);

    /* Through a file open on that volume: the same four words, and its own code for an answer. */
    FIL file = {{fs, 7}};
    memset(again, 0, sizeof(again));
    assert(volidOf(&file, again, sizeof(again)) == BDM_IOCTL_VOLID && !memcmp(again, out, sizeof(out)) && reads == 4);
    serialAt(39, 0x5eed5eedu); /* another card in a reader that stayed: its own serial, read afresh */
    assert(volidOf(&file, again, sizeof(again)) == BDM_IOCTL_VOLID && again[0] == 0x5eed5eedu && reads == 5);
    assert(volidOf(&file, again, 8) == -EINVAL && volidOf(&file, NULL, sizeof(again)) == -EINVAL && reads == 5);
    failRead = 1;
    assert(volidOf(&file, again, sizeof(again)) == -EIO && reads == 6);
    failRead = 0;
    /* A file whose mount is gone answers without reading the device. */
    fs->id = 8; /* another stick mounted in its place */
    assert(volidOf(&file, again, sizeof(again)) == -ENXIO);
    fs->id = 7;
    fs->fs_type = 0; /* unmounted */
    assert(volidOf(&file, again, sizeof(again)) == -ENXIO);
    fs->fs_type = FS_FAT16;
    fs_driver_mount_info[1].mounted_bd = NULL; /* its stick pulled, the volume not dropped yet */
    assert(volidOf(&file, again, sizeof(again)) == -ENXIO);
    fs_driver_mount_info[1].mounted_bd = &bd;
    FIL never = {{NULL, 0}};
    assert(volidOf(&never, again, sizeof(again)) == -ENXIO);
    assert(reads == 6);
    assert(volidOf(&file, again, sizeof(again)) == BDM_IOCTL_VOLID && reads == 7); /* the same file, still that volume */

    failRead = 1; /* the device did not answer */
    assert(volid(&fd, out, sizeof(out)) == -EIO);
    failRead = 0;
    assert(volid(&fd, out, 8) == -EINVAL && volid(&fd, NULL, sizeof(out)) == -EINVAL);
    resolved = 2; /* no such volume */
    assert(volid(&fd, out, sizeof(out)) == -EINVAL);
    resolved = 0; /* nothing mounted there */
    assert(volid(&fd, out, sizeof(out)) == -ENXIO);
    assert(reads == 8); /* only the failed read reached the device */
    return 0;
}
'''
program = (program.replace('@CODES@', codes).replace('@READER@', reader).replace('@BY_UNIT@', by_unit)
           .replace('@CASE@', case.group(0)))

with tempfile.TemporaryDirectory(prefix='bdm-volid-') as temp:
    source = Path(temp) / 'volid.c'
    source.write_text(program, encoding='utf-8')
    exe = Path(temp) / 'volid'
    subprocess.run(['gcc', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', str(source), '-o', str(exe)],
                   check=True)
    subprocess.run([str(exe)], check=True)
print('ok   BDM_DEVCTL_VOLID: one boot-sector read into a 64-byte aligned buffer; exFAT/FAT32/FAT16 serials; errors')
print('ok   BDM_IOCTL_VOLID: the volume an open file is on, read afresh; a file whose mount is gone reads nothing')
