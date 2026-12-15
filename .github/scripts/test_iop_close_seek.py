"""What the console's file calls answer, where a host build would hide a mistake (#814).

1. close(), closedir() and fileXioClose() give back the IOP's own descriptor (2 or more) when they worked, so only
   "< 0" is a failure. "!= 0" threw away good files: DIAG.TXT, the PS1 list cache. fclose() answers 0 and is not meant.
2. A memory card (mcman) has no 64-bit seek and lseek64() has no fallback: seekAny64() does, and a .pnach file in the
   card's settings folder is read through it.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]

CALL = r'(?<![\w.>])(?:close|closedir|fileXioClose|fileXioDclose)\((?:[^()]|\([^()]*\))*\)'
WRONG = re.compile(CALL + r'\s*[!=]=\s*0\b|\b0\s*[!=]=\s*' + CALL + r'|!\s*' + CALL)
for bad in ('if (close(fd) != 0)', 'closedir(d) == 0)', 'return !close(fd)', 'close(fd.get()) != 0', '0 == fileXioClose(fd)'):
    assert WRONG.search(bad), bad
for good in ('if (close(fd) < 0)', 'if (fclose(f) != 0)', 'closedir(d) >= 0', 'file.close() == 0'):
    assert not WRONG.search(good), good
found = [f'{path.relative_to(root)}:{number}: {line.strip()}'
         for path in sorted((root / 'src').rglob('*')) if path.suffix in ('.c', '.cpp', '.h')
         for number, line in enumerate(path.read_text(encoding='utf-8', errors='replace').splitlines(), 1)
         if WRONG.search(line)]
assert not found, 'a close that worked answers a descriptor, not 0:\n' + '\n'.join(found)

src = (root / 'src/sources/pnachload.cpp').read_text(encoding='utf-8')


def function(signature):
    start = src.index(signature)
    return src[start:src.index('\n}\n', start) + 3]


program = r'''
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static int card, seeks32;
static long long deviceSeek64(int fd, long long off, int whence)
{
    if (card) { errno = 48; return -1; }
    return lseek(fd, off, whence);
}
static off_t deviceSeek(int fd, off_t off, int whence) { ++seeks32; return lseek(fd, off, whence); }
#define lseek64 deviceSeek64
#define lseek deviceSeek
#include "include/seek64.h"
typedef long long s64;
typedef unsigned long long u64;
constexpr size_t PNACH_MAX_FILE_BYTES = 256u * 1024u;
''' + function('static int pnachJoinPath(') + function('static int pnachReadExact(') + function('static char *pnachReadLooseFile(') + r'''
int main(int argc, char **argv)
{
    assert(argc == 2);
    for (card = 0; card <= 1; ++card) {
        size_t len = 0;
        seeks32 = 0;
        char *text = pnachReadLooseFile(argv[1], "A.pnach", &len);
        assert(text != NULL && len == 14 && !strcmp(text, "patch=1,EE,abc"));
        free(text);
        assert((seeks32 > 0) == (card != 0)); // a device with the 64-bit call never needs the other one
    }
    card = 1;
    seeks32 = 0;
    assert(seekAny64(0, 0x100000000LL, SEEK_SET) < 0 && !seeks32); // never cut short to 32 bits
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='iopcalls-') as tmp:
    (Path(tmp) / 'PATCHES').mkdir()
    (Path(tmp) / 'PATCHES/A.pnach').write_text('patch=1,EE,abc')
    cpp, exe = Path(tmp) / 't.cpp', Path(tmp) / 't'
    cpp.write_text(program, encoding='utf-8')
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', str(root), str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe), tmp], check=True)
print('PASS: no close is judged by 0, and a .pnach file on a memory card is read')
