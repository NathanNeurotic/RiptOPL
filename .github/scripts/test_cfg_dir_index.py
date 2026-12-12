"""CFG folder index (sbCfgIndexArm / sbCfgIndexMissing in src/sources/supportbase.cpp).

The CFG Titles pass reads every row's config, and most rows have no CFG file. While the pass is armed, the
first read lists the CFG folder once and later reads skip files it does not hold. Executed here against a
real temporary folder: hits and misses ignore letter case, a missing CFG folder means no files, another
thread is never answered from the index, an unarmed index answers nothing, and a list that mixes devices
gives up instead of re-listing per row.
"""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
src = (ROOT / 'src/sources/supportbase.cpp').read_text()
start = src.index('static struct\n{\n    int armed;')
end = src.index('config_set_t *sbPopulateConfigIn(')
code = src[start:end]

HARNESS = r'''
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
static int thread = 1, opens;
static int GetThreadId(void) { return thread; }
static DIR *countOpen(const char *p) { opens++; return opendir(p); }
#define opendir countOpen
@CODE@
#undef opendir
int main(int, char **argv)
{
    char dir[512], path[600], other[600];
    snprintf(dir, sizeof(dir), "%s/CFG/", argv[1]);
    /* Unarmed: nothing is known, every read goes ahead. */
    snprintf(path, sizeof(path), "%sNope.cfg", dir);
    assert(sbCfgIndexMissing(path) == 0 && opens == 0);
    sbCfgIndexArm(1);
    assert(sbCfgIndexMissing(path) == 1 && opens == 1);
    snprintf(path, sizeof(path), "%sslus_005.94.cfg", dir); /* file is SLUS_005.94.cfg */
    assert(sbCfgIndexMissing(path) == 0);
    snprintf(path, sizeof(path), "%sCrash.cfg", dir);
    assert(sbCfgIndexMissing(path) == 0 && opens == 1); /* one listing for the pass */
    thread = 2;
    snprintf(path, sizeof(path), "%sNope.cfg", dir);
    assert(sbCfgIndexMissing(path) == 0); /* another thread reads files itself */
    thread = 1;
    /* A device with no CFG folder holds no CFG files. */
    snprintf(other, sizeof(other), "%s/none/CFG/Crash.cfg", argv[1]);
    assert(sbCfgIndexMissing(other) == 1);
    /* Rows from several devices: after a few listings the index steps aside. */
    for (int i = 0; i < 6; i++)
        sbCfgIndexMissing(i % 2 ? path : other);
    int before = opens;
    assert(sbCfgIndexMissing(other) == 0 && sbCfgIndexMissing(path) == 0 && opens == before);
    sbCfgIndexArm(0);
    sbCfgIndexArm(1);
    assert(sbCfgIndexMissing(path) == 1);
    sbCfgIndexArm(0);
    puts("PASS: CFG folder index -- one listing per pass, case-insensitive, owner thread only, mixed devices step aside");
    return 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    t = Path(tmp)
    (t / 'CFG').mkdir()
    for name in ('SLUS_005.94.cfg', 'Crash.cfg', 'readme.txt'):
        (t / 'CFG' / name).write_text('Title=x\n')
    cfile = t / 'index.cpp'
    cfile.write_text(HARNESS.replace('@CODE@', code))
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                    str(cfile), '-o', str(t / 'index')], check=True)
    subprocess.run([str(t / 'index'), tmp], check=True, timeout=30)
