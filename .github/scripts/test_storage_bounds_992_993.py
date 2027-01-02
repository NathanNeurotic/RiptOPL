"""Storage bounds (#992, #993), compiled from the drivers' own sources:

- bdmfs_fatfs finds no block device for a mount index below 0 or at the end of its table;
- the ATA driver gives BDM the drive's full 48-bit sector count, and APA's 32-bit count still stops at 0xffffffff.

test_bdm_partitions.py covers the GPT half of #993.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
fatfs = (root / 'modules/bdm/bdmfs_fatfs/src/fs_driver.c').read_text(encoding='utf-8')
atad = (root / 'modules/hdd/atad/src/ps2atad.c').read_text(encoding='utf-8')


def cut(source, pattern):
    match = re.search(pattern, source, re.M | re.S)
    assert match, 'not found: ' + pattern
    return match.group(0)


program = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#define ATA_ENABLE_BDM

#define FATFS_FS_DRIVER_MOUNT_INFO_MAX 4
struct block_device { u64 sectorCount; };
static struct block_device devices[FATFS_FS_DRIVER_MOUNT_INFO_MAX];
static struct { struct block_device *mounted_bd; } fs_driver_mount_info[FATFS_FS_DRIVER_MOUNT_INFO_MAX];
''' + cut(fatfs, r'^struct block_device \*fatfs_fs_driver_get_mounted_bd_from_index\(.*?^\}\n') + r'''
enum { ATA_ID_SECTOTAL_LO = 60, ATA_ID_SECTOTAL_HI, ATA_ID_48BIT_SECTOTAL_LO = 100, ATA_ID_48BIT_SECTOTAL_MI,
       ATA_ID_48BIT_SECTOTAL_HI, ATA_ID_48BIT_SECTOTAL_UI };
static u16 ata_param[256];
static u32 apa; /* the 32-bit count of the last call */
static u64 bdm(int lba48)
{
    struct { int lba48; } devinfo[1] = {{lba48}};
    struct block_device g_ata_bd[1];
    u32 total_sectors_lba48, total_sectors_nonlba48;
    const int i = 0;
''' + cut(atad, r'^ *total_sectors_nonlba48 = .*?^#endif\n') + cut(atad, r'^ *g_ata_bd\[i\]\.sectorCount = devinfo[^;]*;\n') + r'''
    apa = total_sectors_lba48;
    return g_ata_bd[0].sectorCount;
}

int main(void)
{
    for (int i = 0; i < FATFS_FS_DRIVER_MOUNT_INFO_MAX; i++)
        fs_driver_mount_info[i].mounted_bd = &devices[i];
    for (int i = 0; i < FATFS_FS_DRIVER_MOUNT_INFO_MAX; i++)
        assert(fatfs_fs_driver_get_mounted_bd_from_index(i) == &devices[i]);
    assert(fatfs_fs_driver_get_mounted_bd_from_index(FATFS_FS_DRIVER_MOUNT_INFO_MAX) == NULL);
    assert(fatfs_fs_driver_get_mounted_bd_from_index(-1) == NULL);

    ata_param[ATA_ID_SECTOTAL_LO] = 0xffff, ata_param[ATA_ID_SECTOTAL_HI] = 0x0fff;
    ata_param[ATA_ID_48BIT_SECTOTAL_LO] = 0x88b0, ata_param[ATA_ID_48BIT_SECTOTAL_MI] = 0xe8e0; /* 2 TB */
    assert(bdm(1) == 0xe8e088b0ull && apa == 0xe8e088b0u);
    assert(bdm(0) == 0x0fffffffull); /* no LBA48: words 60 and 61 */
    ata_param[ATA_ID_48BIT_SECTOTAL_UI] = 0x2020; /* an adapter's stray text is no size */
    assert(bdm(1) == 0xe8e088b0ull && apa == 0xe8e088b0u);
    ata_param[ATA_ID_48BIT_SECTOTAL_UI] = 0;
    ata_param[ATA_ID_48BIT_SECTOTAL_HI] = 1; /* 4 TB */
    assert(bdm(1) == 0x1e8e088b0ull && apa == 0xffffffffu);
    puts("storage bounds: mount index and ATA sector counts passed");
    return 0;
}
'''

assert re.search(r'GET_LBA:.*?get_mounted_bd_from_index\([^;]*;\s*if \(bd == NULL\).*?bd->sectorOffset', fatfs, re.S), \
    'fs_driver.c: USBMASS_IOCTL_GET_LBA uses the mounted device without checking it'

with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'storage_bounds'
    subprocess.run(['cc', '-std=gnu99', '-Wall', '-Werror', '-fsanitize=bounds', '-fsanitize-undefined-trap-on-error',
                    '-x', 'c', '-', '-o', str(exe)], input=program, text=True, check=True)
    subprocess.run([str(exe)], check=True)
