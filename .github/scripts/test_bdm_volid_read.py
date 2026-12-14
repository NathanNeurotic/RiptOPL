#!/usr/bin/env python3
"""BDM_DEVCTL_VOLID (bdmfs_fatfs fs_devctl): a volume's identity from one boot-sector read.

The boot sector goes straight to the block driver's read, and its DMA wants an aligned buffer: only MX4SIO
bounces one that is not. This compiles the driver's own VOLID case against a block driver that refuses a
buffer not 64-byte aligned, and checks the serial each FAT type keeps at its own offset, and the errors.
The buffer's declared alignment is checked at compile time too: a host compiler may align a plain array by
chance, the IOP's does not have to.
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
driver = (ROOT / 'modules/bdm/bdmfs_fatfs/src/fs_driver.c').read_text(encoding='utf-8')
start = driver.index('        case BDM_DEVCTL_VOLID: {')
case = driver[start:driver.index('        case USBMASS_DEVCTL_STOP_UNIT:', start)]
declaration = re.search(r'static BYTE boot\[FF_MAX_SS\][^;]*;', case)
assert declaration, 'the VOLID case reads into its static boot buffer'
case = case.replace(declaration.group(0), declaration.group(0) +
                    ' _Static_assert(__alignof__(boot) >= 64, "the block driver DMAs into it: align it");', 1)

program = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
typedef unsigned char BYTE;
typedef unsigned int UINT;
typedef unsigned int DWORD;
typedef DWORD LBA_t;
typedef enum { RES_OK = 0, RES_ERROR } DRESULT;
#define FF_MAX_SS 512
enum { FS_FAT12 = 1, FS_FAT16, FS_FAT32, FS_EXFAT };
typedef struct { BYTE fs_type, pdrv; DWORD n_fatent; LBA_t volbase; } FATFS;
struct block_device { int unused; };
typedef struct { FATFS fatfs; struct block_device *mounted_bd; } fatfs_fs_driver_mount_info;
static fatfs_fs_driver_mount_info fs_driver_mount_info[2];
#define FATFS_FS_DRIVER_MOUNT_INFO_MAX ((int)(sizeof(fs_driver_mount_info) / sizeof(fs_driver_mount_info[0])))
struct iop_device { const char *name; };
typedef struct { struct iop_device *device; int unit; } iop_file_t;
static int resolved;
static int fs_driver_resolve_volume(const char *name, int unit) { (void)name; (void)unit; return resolved; }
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
#define BDM_DEVCTL_VOLID 0x52500003
static int volid(iop_file_t *fd, void *buf, unsigned int buflen)
{
    int ret = -1;
    switch (BDM_DEVCTL_VOLID) {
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
    unsigned int out[4];
    FATFS *fs = &fs_driver_mount_info[0].fatfs;

    fs_driver_mount_info[0].mounted_bd = &bd;
    fs->pdrv = 1;
    fs->volbase = 2048;
    fs->n_fatent = 123456;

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

    failRead = 1; /* the device did not answer */
    assert(volid(&fd, out, sizeof(out)) == -EIO);
    failRead = 0;
    assert(volid(&fd, out, 8) == -EINVAL && volid(&fd, NULL, sizeof(out)) == -EINVAL);
    resolved = 2; /* no such volume */
    assert(volid(&fd, out, sizeof(out)) == -EINVAL);
    resolved = 1; /* nothing mounted there */
    assert(volid(&fd, out, sizeof(out)) == -ENXIO);
    assert(reads == 4); /* only the failed read reached the device */
    return 0;
}
'''.replace('@CASE@', case)

with tempfile.TemporaryDirectory(prefix='bdm-volid-') as temp:
    source = Path(temp) / 'volid.c'
    source.write_text(program, encoding='utf-8')
    exe = Path(temp) / 'volid'
    subprocess.run(['gcc', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', str(source), '-o', str(exe)],
                   check=True)
    subprocess.run([str(exe)], check=True)
print('ok   BDM_DEVCTL_VOLID: one boot-sector read into a 64-byte aligned buffer; exFAT/FAT32/FAT16 serials; errors')
