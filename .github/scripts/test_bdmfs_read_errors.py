#!/usr/bin/env python3
"""Fault-inject the actual BDM FatFs read wrappers at their IOP driver boundary.

The RPC/newlib layer is not emulated. Verify exact FRESULT propagation, true EOF,
short successful reads, failed partial reads, and balanced filesystem locking.
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "modules/bdm/bdmfs_fatfs/src/fs_driver.c").read_text()
header = (ROOT / "modules/bdm/bdmfs_fatfs/fatfs/include/ff.h").read_text()
codes = re.search(r"typedef enum\s*\{\s*FR_OK\b.*?\}\s*FRESULT;", header, re.S).group(0)


def function(signature):
    start = source.index(signature)
    return source[start:source.index("\n}", start) + 2]


program = r'''
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
@CODES@
typedef unsigned int UINT;
typedef struct { void *privdata; } iop_file_t;
typedef struct { char fname[256]; } FILINFO;
typedef struct { int mode; } iox_stat_t;
typedef struct { char name[256]; iox_stat_t stat; } iox_dirent_t;
#define M_DEBUG(...) ((void)0)
static int locked, locks, unlocks, reads, directories, stats, count;
static FRESULT result;
static const char *name;
static void _fs_lock(void) { assert(!locked); locked = 1; ++locks; }
static void _fs_unlock(void) { assert(locked); locked = 0; ++unlocks; }
static FRESULT f_read(void *file, void *buf, UINT size, UINT *br)
{
    assert(locked && file && buf && count >= 0 && (UINT)count <= size);
    ++reads;
    *br = count;
    memset(buf, 0xab, count);
    return result;
}
static FRESULT f_readdir(void *dir, FILINFO *info)
{
    assert(locked && dir);
    ++directories;
    /* A failed call may leave the output untouched. */
    if (result == FR_OK)
        snprintf(info->fname, sizeof(info->fname), "%s", name);
    return result;
}
static void fileInfoToStat(FILINFO *info, iox_stat_t *stat)
{
    assert(locked && info->fname[0]);
    ++stats;
    stat->mode = 42;
}
@READ@
@DREAD@
int main(void)
{
    int handle = 1;
    iop_file_t fd = { &handle }, invalid = { NULL };
    unsigned char buf[16];
    iox_dirent_t entry, untouched;
    memset(&untouched, 0x5a, sizeof(untouched));
    entry = untouched;
    assert(fs_read(&invalid, buf, sizeof(buf)) == -ENOENT);
    assert(fs_dread(&invalid, &entry) == -ENOENT);
    assert(!locks && !reads && !directories && !stats);
    result = FR_OK;
    for (count = 0; count <= (int)sizeof(buf); ++count) {
        assert(fs_read(&fd, buf, sizeof(buf)) == count);
        assert(!locked && locks == unlocks);
    }
    name = "";
    assert(fs_dread(&fd, &entry) == 0);
    assert(!memcmp(&entry, &untouched, sizeof(entry)) && !stats);
    name = "cover.png";
    assert(fs_dread(&fd, &entry) == 1);
    assert(!strcmp(entry.name, name) && entry.stat.mode == 42 && stats == 1);
    char long_name[256];
    memset(long_name, 'x', sizeof(long_name) - 1);
    long_name[255] = '\0';
    name = long_name;
    assert(fs_dread(&fd, &entry) == 1 && entry.name[255] == '\0' && stats == 2);
    for (int error = FR_DISK_ERR; error <= FR_INVALID_PARAMETER; ++error) {
        result = (FRESULT)error;
        for (count = 0; count <= 8; count += 8) {
            assert(fs_read(&fd, buf, sizeof(buf)) == -error);
            assert(!locked && locks == unlocks);
        }
        entry = untouched;
        assert(fs_dread(&fd, &entry) == -error);
        assert(!memcmp(&entry, &untouched, sizeof(entry)) && stats == 2);
        assert(!locked && locks == unlocks);
    }
    /* A later successful operation remains usable after a failure. */
    result = FR_OK;
    count = 4;
    name = "again";
    assert(fs_read(&fd, buf, sizeof(buf)) == 4);
    assert(fs_dread(&fd, &entry) == 1 && !strcmp(entry.name, name));
    assert(!locked && locks == unlocks && locks == reads + directories);
    puts("PASS: BDM read and directory errors, EOF, short reads, names and lock balance");
    return 0;
}
'''.replace("@CODES@", codes).replace("@READ@", function("static int fs_read(")).replace("@DREAD@", function("static int fs_dread("))

with tempfile.TemporaryDirectory() as temp:
    src = Path(temp) / "read_errors.c"
    exe = Path(temp) / "read_errors"
    src.write_text(program)
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-fno-pie", "-no-pie",
                    str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=15)
