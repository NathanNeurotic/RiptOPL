"""A cheat file that exists but will not load must never be reported as "no cheats found".

sbLoadCheats (src/sources/supportbase.c) tries CHT/<ID>.cht, then CHT/<ID>.CHT, then CHT/cht.tar, and returns
-ENOENT only when there is no cheat source at all -- the launch legs show "No cheats found" for that,
and with cheats switched on for ALL games the launch now continues with no prompt. Anything that
exists and fails to load must come back as a load failure, which always prompts.

The loose files come first because the kits ship a cht.tar: a user's own CHT/<ID>.cht must win over the
shipped pack, never be shadowed by it.

It used to probe only the LAST spelling tried, so an existing-but-broken "<ID>.cht" read as absent
whenever "<ID>.CHT" was missing, and a cht.tar member that failed to parse read as absent whenever
the loose files were missing (CodeRabbit on PR #756).

Two more "exists but reads as absent" cases (CodeRabbit's final #756 review): a cht.tar member that is
empty or over CHT_TAR_MEMBER_MAX, and a loose file whose open() fails with EACCES or EBUSY. EIO stays
"absent": SMB answers a missing file with -EIO, so counting it would prompt on every cheats-for-all-
games launch from a share.

A search that finds no cht.tar on any device stops the archive engine until tarClose(). A share or a drive can come
after that, so every start has to look again: the scripted engine below stays stopped the same way.

This compiles sbCheatLogAppend and sbLoadCheats on the host with the tar engine, the .cht parser
and open() replaced by a scripted device, and checks every combination that matters.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
import hostmap  # noqa: F401  (maps host::ui()/app()/library() calls back to the names the mocks use)


root = Path(__file__).resolve().parents[2]
source = (root / 'src/sources/supportbase.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
failures = []


def function_text(signature):
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)\s*\{', source, re.M)
    if match is None:
        failures.append('src/sources/supportbase.c: %s...) not found' % signature)
        return ''
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


member_max = re.search(r'^#define CHT_TAR_MEMBER_MAX\s+(.+)$', source, re.M)
if member_max is None:
    failures.append('src/sources/supportbase.c: #define CHT_TAR_MEMBER_MAX not found')
functions = (function_text('static void sbCheatLogAppend(') + function_text('static void sbCheatsSelect(') +
             function_text('int sbLoadCheats('))

HARNESS = r'''
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned int u32;
typedef struct { int unused; } config_set_t;
#define LOG(...) ((void)0)
#define O_RDONLY 0
#define CHT_TAR_MEMBER_MAX @MEMBER_MAX@
typedef enum { TAR_KIND_CHT = 2 } TarKind;
typedef struct { u32 rawSize; } TarEntryBase;
static void *gAutoLaunchGame, *gAutoLaunchBDMGame;
static char cheatSearchLog[512];

/* Scripted device. Loose files: exists? and what load_cheats returns for each spelling. */
static int lowerExists, lowerLoad, upperExists, upperLoad;
/* cht.tar: a member present (with this size) and what its parse returns. */
static int tarPresent, tarParse;
static TarEntryBase tarEntry;

static int GetCheatsEnabled(void) { return 1; }
static void guiManageCheats(config_set_t *c) { (void)c; }
static void cheatConfigLoadSelections(config_set_t *c) { (void)c; }
static const char *tarGetDevicePrefix(TarKind k) { (void)k; return "mass0:"; }
static int tarStopped;
static int tarClose(TarKind k) { (void)k; tarStopped = 0; return 0; }
static TarEntryBase *tarFind(TarKind k, const char *name)
{
    (void)k;
    tarStopped |= !tarPresent;
    return (!tarStopped && strstr(name, ".cht")) ? &tarEntry : NULL;
}
static u32 tarRead(TarKind k, const TarEntryBase *e, void *dst, u32 n) { (void)k; (void)e; memset(dst, 'x', n); return n; }
static int load_cheats_buf(const char *buf) { (void)buf; return tarParse; }
static int isUpper(const char *p) { size_t n = strlen(p); return n >= 3 && !strcmp(p + n - 3, "CHT"); }
static int load_cheats(const char *p) { return isUpper(p) ? upperLoad : lowerLoad; }
/* exists: 1 = opens, 0 = absent (ENOENT), negative = open fails with that errno (-EACCES, -EIO...) */
static int open(const char *p, int f)
{
    (void)f;
    int e = isUpper(p) ? upperExists : lowerExists;
    if (e > 0)
        return 7;
    errno = e < 0 ? -e : ENOENT;
    return -1;
}
static int close(int fd) { (void)fd; return 0; }

@FUNCTIONS@

static int fails;
static void scenario(const char *name, int le, int ll, int ue, int ul, int tp, u32 tsize, int tparse, int want)
{
    int got;
    lowerExists = le; lowerLoad = ll; upperExists = ue; upperLoad = ul;
    tarPresent = tp; tarEntry.rawSize = tsize; tarParse = tparse;
    got = sbLoadCheats("mass0:/", "SLUS_203.70", NULL);
    /* want: -ENOENT exactly, a load FAILURE (any negative but -ENOENT), or a mode >= 0 */
    if ((want == -ENOENT && got != -ENOENT) || (want == -1 && (got >= 0 || got == -ENOENT)) || (want >= 0 && got != want)) {
        printf("FAIL %s: sbLoadCheats returned %d (want %s)\n", name, got,
               want == -ENOENT ? "-ENOENT" : want == -1 ? "a load failure (not -ENOENT)" : "the cheat mode");
        fails++;
    }
}

int main(void)
{
    /*        name                                   lowE lowLd upE upLd tar size tarParse  want */
    scenario("nothing anywhere",                       0, -1,   0, -1,  0,  0,  0,      -ENOENT);
    scenario("broken <ID>.cht, no <ID>.CHT",           1, -1,   0, -1,  0,  0,  0,      -1);
    scenario("no <ID>.cht, broken <ID>.CHT",           0, -1,   1, -1,  0,  0,  0,      -1);
    scenario("broken .cht whose load says -ENOENT",    1, -ENOENT, 0, -1, 0, 0,  0,      -1);
    scenario("good <ID>.cht",                          1,  0,   0, -1,  0,  0,  0,      0);
    scenario("good <ID>.CHT (select mode)",            0, -1,   1,  1,  0,  0,  0,      1);
    scenario("broken tar member, no loose file",       0, -1,   0, -1,  1, 64, -1,      -1);
    scenario("good tar member",                        0, -1,   0, -1,  1, 64,  0,      0);
    scenario("empty tar member, no loose file",        0, -1,   0, -1,  1,  0,  0,      -1);
    scenario("oversized tar member, no loose file",    0, -1,   0, -1,  1, 2000000, 0,  -1);
    scenario("empty tar member, good loose file",      1,  0,   0, -1,  1,  0,  0,      0);
    scenario("loose .cht refused (EACCES)",            -EACCES, -1, 0, -1, 0, 0, 0,     -1);
    scenario("loose .CHT held by a dead session (EBUSY)", 0, -1, -EBUSY, -1, 0, 0, 0,   -1);
    scenario("SMB not-found is EIO: still absent",     -EIO, -1, -EIO, -1, 0, 0, 0,     -ENOENT);
    scenario("broken tar member, good loose file",     1,  0,   0, -1,  1, 64, -1,      0);
    scenario("good loose file wins over a good tar",   1,  1,   0, -1,  1, 64,  0,      1);
    return fails ? 1 : 0;
}
'''


def run_harness():
    program = (HARNESS.replace('@MEMBER_MAX@', member_max.group(1).strip() if member_max else '0')
               .replace('@FUNCTIONS@', functions))
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'cheats.c'
        exe = Path(tmp) / 'cheats'
        src.write_text(program, encoding='utf-8')
        build = subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Werror', '-Wno-unused-function', '-o', str(exe), str(src)],
                               capture_output=True, text=True)
        if build.returncode != 0:
            failures.append('harness did not compile:\n' + build.stderr)
            return
        result = subprocess.run([str(exe)], capture_output=True, text=True)
        if result.returncode != 0:
            lines = [line for line in result.stdout.splitlines() if line]
            # A crash prints nothing: never let a dead harness read as a pass.
            failures.extend(lines or ['harness exited %d with no result:\n%s' % (result.returncode, result.stderr)])


if not failures:
    run_harness()

if failures:
    print('Cheat load checks FAILED:')
    for failure in failures:
        print(' - ' + failure)
    sys.exit(1)
print('cheat load: 16 device/tar scenarios OK (absent -> -ENOENT, broken -> load failure)')
