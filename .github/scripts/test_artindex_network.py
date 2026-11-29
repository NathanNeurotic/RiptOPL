#!/usr/bin/env python3
"""ART lookups skip network sweeps and only give cached negatives for complete, current listings."""
import re
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
src = (root / 'src/gfx/artindex.cpp').read_text()
body = src[src.index('int ArtIndex::mayExist(const char *fullPath)'):]
body = body[:body.index('\n}\n')]
guard = re.search(r'if \(([^\n]*!strncmp\(fullPath, "smb", 3\)[^\n]*)\)\n\s*return 1;', body)
assert guard, 'network-share guard missing'
assert '!strncmp(fullPath, "udpfs", 5)' in guard.group(1), 'UDPFS art must bypass the directory index'
# The guard must run before any slot is built (opendir/readdir on the share).
assert body.index(guard.group(0)) < body.index('slotFor('), 'guard must precede the directory sweep'
print('PASS: SMB and UDPFS art bypass the directory index')

stubs = r'''
#include <cassert>
#include <dirent.h>
#include <sys/stat.h>

static int threadId = 7, sweeps;
static bool invalidateDuringSweep;
static int GetThreadId() { return threadId; }
static void DIntr() {}
static void EIntr() {}
#define LOG(...) ((void)0)
static DIR *countOpen(const char *name) { ++sweeps; return opendir(name); }
void artIndexInvalidate();
static dirent *readEntry(DIR *dir) {
    if (invalidateDuringSweep) {
        invalidateDuringSweep = false;
        artIndexInvalidate();
    }
    return readdir(dir);
}
#define opendir countOpen
#define readdir readEntry
'''
main = r'''
int main() {
    constexpr const char *missing = "mass0:ART/MISS_BGM.ogg";
    constexpr const char *present = "mass0:ART/HIT_BGM.ogg";
    assert(mkdir("mass0:ART", 0700) == 0);
    fclose(fopen("mass0:ART/Hit_Bgm.OGG", "wb"));
    artIndexSetOwnerThread(threadId);
    threadId = 8;
    assert(artIndexMayExistCached(missing) == 1 && sweeps == 0);
    threadId = 7;
    assert(artIndexMayExist(missing) == 0 && sweeps == 1);
    threadId = 8;
    assert(artIndexMayExistCached(present) == 1 && artIndexMayExistCached(missing) == 0 && sweeps == 1);
    artIndexInvalidate();
    assert(artIndexMayExistCached(missing) == 1 && sweeps == 1);
    threadId = 7;
    invalidateDuringSweep = true;
    assert(artIndexMayExist(missing) == 1 && sweeps == 2);
    threadId = 8;
    assert(artIndexMayExistCached(missing) == 1 && sweeps == 2);
    threadId = 7;
    assert(artIndexMayExist(missing) == 0 && sweeps == 3);
}
'''
production = re.sub(r'^#include (?:<kernel\.h>|"include/(?:opl|ioman)\.h").*$', '', src, flags=re.M)
with tempfile.TemporaryDirectory() as tmp:
    source, exe = Path(tmp) / 'index.cpp', Path(tmp) / 'index'
    source.write_text(stubs + production + main)
    subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', str(root), str(source),
                    '-o', str(exe)], check=True)
    subprocess.run([str(exe)], cwd=tmp, check=True, timeout=15)
print('PASS: cached BGM probes use complete ART listings without further I/O')
