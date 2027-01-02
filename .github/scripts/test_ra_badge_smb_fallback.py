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

# Exercise the actual sbLoadWatchList fallback against the same connected/disconnected share rules.
sb_source = (ROOT / "src/sources/supportbase.cpp").read_text()
sb_start = sb_source.index("int sbLoadWatchList(")
sb_fn = sb_source[sb_start:sb_source.index("\n}", sb_start) + 2]

load_program = r'''
#include <cassert>
#include <cstdio>
#include <cstring>

static bool connected;
static int localRes, remoteRes, localHunt, remoteHunt, sbRaHuntTotal;
static int localReads, remoteReads, huntRestores, stateCalls, netUps;

static void sbLoadRaHunt(const char *path, const char *)
{
    if (strncmp(path, "smb0:", 5) == 0)
        sbRaHuntTotal = remoteHunt;
    else {
        sbRaHuntTotal = localHunt;
        ++huntRestores;
    }
}

static int sbReadWatchList(const char *path, const char *file)
{
    sbRaHuntTotal = 0;
    if (!path || !file)
        return -1;
    if (strncmp(path, "smb0:", 5) == 0) {
        sbRaHuntTotal = remoteHunt;
        ++remoteReads;
        return remoteRes;
    }
    sbRaHuntTotal = localHunt;
    ++localReads;
    return localRes;
}

static int ethIsSMBShareConnected()
{
    ++stateCalls;
    return connected;
}

static void raLaunchNetworkUp()
{
    ++netUps;
}

@FUNCTION@

static void reset(bool mounted, int local, int remote, int lHunt = 0, int rHunt = 0)
{
    connected = mounted;
    localRes = local;
    remoteRes = remote;
    localHunt = lHunt;
    remoteHunt = rHunt;
    sbRaHuntTotal = 0;
    localReads = remoteReads = huntRestores = stateCalls = netUps = 0;
}

int main()
{
    reset(false, 4, 9);
    assert(sbLoadWatchList("mass0:/", "SLUS_123.45") == 4);
    assert(localReads == 1 && remoteReads == 0 && stateCalls == 0 && netUps == 1);

    reset(false, -1, 9);
    assert(sbLoadWatchList("mass0:/", "SLUS_123.45") < 0);
    assert(localReads == 1 && remoteReads == 0 && stateCalls == 1 && netUps == 0);

    reset(true, -1, 9);
    assert(sbLoadWatchList("mass0:/", "SLUS_123.45") == 9);
    assert(localReads == 1 && remoteReads == 1 && stateCalls == 1 && netUps == 1 && huntRestores == 0);

    /* The game's own device keeps its hunt list, whether or not the share has one too. */
    reset(true, -1, 9, 12, 0);
    assert(sbLoadWatchList("mass0:/", "SLUS_123.45") == 9);
    assert(sbRaHuntTotal == 12 && huntRestores == 1 && netUps == 1);

    reset(true, -1, 9, 12, 20);
    assert(sbLoadWatchList("mass0:/", "SLUS_123.45") == 9);
    assert(sbRaHuntTotal == 12 && huntRestores == 1 && netUps == 1);

    reset(true, -1, 9, 0, 20);
    assert(sbLoadWatchList("mass0:/", "SLUS_123.45") == 9);
    assert(sbRaHuntTotal == 20 && huntRestores == 0 && netUps == 1);

    reset(true, -1, -1, 12, 0);
    assert(sbLoadWatchList("mass0:/", "SLUS_123.45") < 0);
    assert(sbRaHuntTotal == 12 && huntRestores == 1 && netUps == 0);

    reset(true, -1, -1);
    assert(sbLoadWatchList("mass0:/", "SLUS_123.45") < 0);
    assert(localReads == 1 && remoteReads == 1 && stateCalls == 1 && netUps == 0);

    reset(true, -1, -1);
    assert(sbLoadWatchList("smb0:", "SLUS_123.45") < 0);
    assert(localReads == 0 && remoteReads == 1 && stateCalls == 0 && netUps == 0);

    reset(true, -1, 9);
    assert(sbLoadWatchList(nullptr, "SLUS_123.45") < 0);
    assert(localReads == 0 && remoteReads == 0 && stateCalls == 0 && netUps == 0);
    puts("PASS: sbLoadWatchList SMB fallback");
}
'''

with tempfile.TemporaryDirectory(prefix="ra-load-smb-") as directory:
    cpp = Path(directory) / "load.cpp"
    exe = Path(directory) / "load"
    cpp.write_text(load_program.replace("@FUNCTION@", sb_fn))
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++11", "-Wall", "-Wextra",
                    "-Werror", str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
