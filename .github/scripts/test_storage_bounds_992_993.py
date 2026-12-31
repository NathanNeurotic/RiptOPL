"""Verify storage bounds fixes for bdmfs_fatfs (#992), GPT and ATAD (#993).

Covers:
1. fatfs_fs_driver_get_mounted_bd_from_index rejects negative and == MAX indices.
2. fs_ioctl2 GET_LBA returns -ENXIO when backing block_device lookup is NULL.
3. part_connect_gpt filters sub-devices (sectorOffset != 0 || parNr != 0) and
   rejects inverted partition ranges (last_lba < first_lba).
4. ps2atad exposes full 48-bit u64 sectorCount for LBA48 BDM drives and checks
   ATA_ID_48BIT_SECTOTAL_UI when saturating 32-bit total_sectors_lba48.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
failures = []


def read(rel):
    return (root / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def function_text(source, where, signature):
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)\s*\{', source, re.M)
    if match is None:
        failures.append(f'{where}: {signature}...) not found')
        return ''
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


fs_driver = read('modules/bdm/bdmfs_fatfs/src/fs_driver.c')
gpt = read('modules/bdm/src/part_driver_gpt.c')
atad = read('modules/hdd/atad/src/ps2atad.c')

# 1. Source wiring checks
if 'if (bd == NULL) {\n                ret = -ENXIO;\n                break;\n            }' not in fs_driver:
    failures.append('modules/bdm/bdmfs_fatfs/src/fs_driver.c: missing NULL check on bd in fs_ioctl2')

if 'if (bd->sectorOffset != 0 || bd->parNr != 0)\n        return -1;' not in gpt:
    failures.append('modules/bdm/src/part_driver_gpt.c: missing sub-device filter in part_connect_gpt')

if 'pGptPartitionEntry[x].last_lba < pGptPartitionEntry[x].first_lba' not in gpt:
    failures.append('modules/bdm/src/part_driver_gpt.c: missing last_lba < first_lba check')

if 'ata_param[ATA_ID_48BIT_SECTOTAL_UI] || ata_param[ATA_ID_48BIT_SECTOTAL_HI]' not in atad:
    failures.append('modules/hdd/atad/src/ps2atad.c: missing ATA_ID_48BIT_SECTOTAL_UI saturation check')

if 'g_ata_bd[i].sectorCount = devinfo[i].lba48 ? total_sectors_lba48_64 : total_sectors_nonlba48;' not in atad:
    failures.append('modules/hdd/atad/src/ps2atad.c: missing 64-bit LBA48 sectorCount assignment for BDM')

# 2. Compiled C harness exercising fatfs_fs_driver_get_mounted_bd_from_index
get_bd_fn = function_text(
    fs_driver,
    'modules/bdm/bdmfs_fatfs/src/fs_driver.c',
    'struct block_device *fatfs_fs_driver_get_mounted_bd_from_index(',
)

if get_bd_fn:
    program = f'''
#include <assert.h>
#include <stddef.h>
#include <stdio.h>

#define FATFS_FS_DRIVER_MOUNT_INFO_MAX 4
struct block_device {{ int id; }};
struct mount_info {{ struct block_device *mounted_bd; }};
static struct block_device devs[FATFS_FS_DRIVER_MOUNT_INFO_MAX];
static struct mount_info fs_driver_mount_info[FATFS_FS_DRIVER_MOUNT_INFO_MAX];

{get_bd_fn}

int main(void) {{
    for (int i = 0; i < FATFS_FS_DRIVER_MOUNT_INFO_MAX; i++) {{
        devs[i].id = i + 1;
        fs_driver_mount_info[i].mounted_bd = &devs[i];
    }}
    assert(fatfs_fs_driver_get_mounted_bd_from_index(-1) == NULL);
    assert(fatfs_fs_driver_get_mounted_bd_from_index(-100) == NULL);
    assert(fatfs_fs_driver_get_mounted_bd_from_index(FATFS_FS_DRIVER_MOUNT_INFO_MAX) == NULL);
    assert(fatfs_fs_driver_get_mounted_bd_from_index(FATFS_FS_DRIVER_MOUNT_INFO_MAX + 5) == NULL);
    for (int i = 0; i < FATFS_FS_DRIVER_MOUNT_INFO_MAX; i++) {{
        assert(fatfs_fs_driver_get_mounted_bd_from_index(i) == &devs[i]);
    }}
    printf("PASS: storage bounds checks verified (#992, #993)\\n");
    return 0;
}}
'''
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'storage_bounds.c'
        exe = Path(tmp) / ('storage_bounds.exe' if sys.platform == 'win32' else 'storage_bounds')
        src.write_text(program, encoding='utf-8')
        build = subprocess.run(
            ['gcc', '-std=gnu99', '-Wall', '-Werror', '-fsanitize=bounds', '-fsanitize-undefined-trap-on-error', '-o', str(exe), str(src)],
            capture_output=True,
            text=True,
            check=False,
        )
        if build.returncode != 0:
            failures.append(f'storage_bounds harness did not compile:\n{build.stderr}')
        else:
            run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
            sys.stdout.write(run.stdout)
            if run.returncode != 0:
                failures.append(f'storage_bounds harness exited {run.returncode}')

if failures:
    print('Storage bounds checks FAILED:')
    for failure in failures:
        print(' - ' + failure)
    sys.exit(1)
