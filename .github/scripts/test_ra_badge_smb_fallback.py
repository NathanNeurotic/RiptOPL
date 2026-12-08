"""Exercise the actual RA badge watch-list lookup with a mocked filesystem.

A local game-list refresh must not touch an unavailable SMB share (#725).
Preserve the mounted-share fallback and the PS1 local-only behavior.
"""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "src/sources/rabadge.cpp").read_text()
start = source.index("int RaBadge::watchListExists(")
function = source[start:source.index("\n}", start) + 2]

program = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

static bool connected;
static int localSize, remoteSize, localCalls, remoteCalls, stateCalls;

static int fakeStat(const char *path, struct stat *st)
{
    int size;
    if (strncmp(path, "smb0:", 5) == 0) {
        ++remoteCalls;
        assert(strcmp(path, "smb0:RA/SLUS_123.45.wl") == 0);
        size = remoteSize;
    } else {
        ++localCalls;
        assert(strcmp(path, "pfs0:/RA/SLUS_123.45.wl") == 0);
        size = localSize;
    }
    if (size < 0)
        return -1;
    st->st_size = size;
    return 0;
}

static int ethIsSMBShareConnected()
{
    ++stateCalls;
    return connected;
}

class RaBadge {
public:
    int watchListExists(const char *, const char *, int);
};

#define stat(...) fakeStat(__VA_ARGS__)
@FUNCTION@
#undef stat

static void reset(bool mounted, int local, int remote)
{
    connected = mounted;
    localSize = local;
    remoteSize = remote;
    localCalls = remoteCalls = stateCalls = 0;
}

int main()
{
    RaBadge badge;
    const char *serial = "SLUS_123.45";

    reset(false, -1, 10);
    assert(!badge.watchListExists("pfs0:/", serial, 0));
    assert(localCalls == 1 && remoteCalls == 0 && stateCalls == 1);

    reset(false, 0, 10);
    assert(!badge.watchListExists("pfs0:/", serial, 0));
    assert(localCalls == 1 && remoteCalls == 0 && stateCalls == 1);

    reset(false, 10, 10);
    assert(badge.watchListExists("pfs0:/", serial, 0));
    assert(localCalls == 1 && remoteCalls == 0 && stateCalls == 0);

    reset(true, -1, 10);
    assert(badge.watchListExists("pfs0:/", serial, 0));
    assert(localCalls == 1 && remoteCalls == 1 && stateCalls == 1);

    reset(true, -1, 0);
    assert(!badge.watchListExists("pfs0:/", serial, 0));
    assert(localCalls == 1 && remoteCalls == 1 && stateCalls == 1);

    reset(true, -1, -1);
    assert(!badge.watchListExists("pfs0:/", serial, 0));
    assert(localCalls == 1 && remoteCalls == 1 && stateCalls == 1);

    reset(true, -1, 10);
    assert(!badge.watchListExists("pfs0:/", serial, 1));
    assert(localCalls == 1 && remoteCalls == 0 && stateCalls == 0);

    reset(true, -1, 10);
    assert(badge.watchListExists("smb0:", serial, 0));
    assert(localCalls == 0 && remoteCalls == 1 && stateCalls == 0);

    reset(true, -1, -1);
    assert(!badge.watchListExists("smb0:", serial, 0));
    assert(localCalls == 0 && remoteCalls == 1 && stateCalls == 0);

    reset(true, -1, 10);
    assert(!badge.watchListExists(nullptr, serial, 0));
    assert(!badge.watchListExists("pfs0:/", nullptr, 0));
    assert(!badge.watchListExists("pfs0:/", "", 0));
    assert(localCalls == 0 && remoteCalls == 0 && stateCalls == 0);
    puts("PASS: RA badge SMB fallback");
}
'''

with tempfile.TemporaryDirectory(prefix="ra-badge-smb-") as directory:
    cpp = Path(directory) / "test.cpp"
    exe = Path(directory) / "test"
    cpp.write_text(program.replace("@FUNCTION@", function))
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++11", "-Wall", "-Wextra",
                    "-Werror", str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
