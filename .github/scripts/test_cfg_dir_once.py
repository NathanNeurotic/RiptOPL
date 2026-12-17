"""A game's settings folder for a read-only server is made once, also when it is there already.

A game on a read-only UDPBD server, or on NFS with NFS Writes Off, keeps its settings in a CFG folder
next to OPL's own. That folder was made on the first selection, and a failed mkdir was tried again on
the next one. A folder that was already there failed it on every selection: USB (FatFs) and a memory
card report that with codes of their own, not EEXIST, so only a look at the folder tells
(perf audit #803, P2SRC-06).

This compiles sbMakeCfgDirOnce (src/sources/supportbase.cpp) on the host with a scripted device.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
src = (root / 'src/sources/supportbase.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
start = src.index('void sbMakeCfgDirOnce(const char *cfgDir, char *made, int madeSize)\n{\n')
helper = src[start:src.index('\n}\n', start) + 3]

with tempfile.TemporaryDirectory(prefix='cfg-dir-') as tmp:
    cpp = Path(tmp) / 'cfgdir.cpp'
    cpp.write_text(r'''
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
typedef struct { int unused; } DIR;
static int asks, looks, existsCode; /* the error the device gives for a folder that is there */
static bool there, down;
static int mkdir(const char *path, int)
{
    ++asks;
    assert(path[strlen(path) - 1] != '/');
    errno = down ? EIO : existsCode;
    if (down || there)
        return -1;
    there = true;
    return 0;
}
static DIR folder;
[[maybe_unused]] static DIR *opendir(const char *path)
{
    ++looks;
    assert(path[strlen(path) - 1] != '/');
    return there && !down ? &folder : NULL;
}
[[maybe_unused]] static int closedir(DIR *dir) { assert(dir == &folder); return 2; } /* the console's success is a descriptor, not 0 */
''' + helper + r'''
static int selections(const char *cfgDir, int times)
{
    static char made[256];
    asks = looks = 0;
    for (int i = 0; i < times; ++i)
        sbMakeCfgDirOnce(cfgDir, made, sizeof(made));
    return asks;
}
int main()
{
    /* There already, on USB: FatFs says FR_EXIST (8). Asked once, not on every selection. */
    there = true;
    existsCode = 8;
    assert(selections("mass0:/OPL/CFG/", 5) == 1);
    /* The same on a memory card (mcman), and on pfs or SMB, which say EEXIST. */
    there = true;
    existsCode = 4;
    assert(selections("mc0:/OPL/CFG/", 5) == 1);
    there = true;
    existsCode = EEXIST;
    assert(selections("pfs0:/OPL/CFG/", 5) == 1);
    /* Not there yet: made, and not asked again. */
    there = false;
    assert(selections("mc1:/OPL/CFG/", 5) == 1 && there && looks == 0);
    /* The device does not answer: asked again on each selection until it does. */
    there = false;
    down = true;
    assert(selections("mass1:/OPL/CFG/", 3) == 3 && !there);
    down = false;
    assert(selections("mass1:/OPL/CFG/", 3) == 1 && there);
    return 0;
}
''')
    exe = Path(tmp) / 'cfgdir'
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-o', str(exe), str(cpp)], check=True)
    subprocess.run([str(exe)], check=True)
print('PASS: a settings folder that is there already is not made again on every selection')
