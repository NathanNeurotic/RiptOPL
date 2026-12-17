"""xeRAbora 2.6.0 hardcore parity: the build's proof, version, mods, patch reply and key handling.

The PC client grants hardcore only to "RAI1 <serial> <hash> <mods> <proof> <version>" where proof is
the md5 of "<name>:<secret>:<serial>:<hash>:<mods>:<version>" (xeRAbora docs/HARDCORE.md) and mods is 00.
The key is issued privately: it must come from a CI secret, never the tree. With HARDCORE on the client
answers a patch request "RAW1 OK 0 HARDCORE", which the Game patches menu must name instead of a failure.
"""
from pathlib import Path
import hashlib
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]


def body(source, name):
    start = source.index(name)
    return source[start:source.index('\n}', start) + 2] + '\n'


rahash = (root / 'src/sources/rahash.cpp').read_text(encoding='utf-8')
rapatch = (root / 'src/sources/rapatch.cpp').read_text(encoding='utf-8')
KEY = 'RiptOPL:s3cretKey42'
HASH = '0123456789abcdef0123456789abcdef'
VERSION = '1.2.0-dbae059'
program = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "include/md5.h"
#include "modules/network/common/ra_patch.h"
#include "modules/network/common/ra_snap.h"
struct RaPatchKind { unsigned int bit; char name[48]; };
constexpr int RA_PATCH_HARDCORE = -20;
#ifdef WITH_KEY
#define RA_BUILD_KEY "''' + KEY + r'''"
#else
#define RA_BUILD_KEY ""
#endif
#undef RA_AGENT_VERSION
#ifdef BAD_VERSION
#define RA_AGENT_VERSION "1.2.0 bad!"
#elif defined(EMPTY_VERSION)
#define RA_AGENT_VERSION ""
#else
#define RA_AGENT_VERSION "''' + VERSION + r'''"
#endif
''' + body(rahash, 'static void md5_hex(') + body(rahash, 'int raHashProof(') + body(rapatch, 'int raPatchParseKinds(') + r'''
static int parse(const char *reply) {
    RaPatchKind kinds[RA_PATCH_KINDS];
    return raPatchParseKinds(reply, (int)strlen(reply), kinds);
}
int main(int argc, char **argv) {
    char proof[33] = "x";
    int rc = raHashProof("SLUS_210.65", "''' + HASH + r'''", argc > 1 ? 3 : 0, proof);
#if defined(WITH_KEY) && !defined(BAD_VERSION) && !defined(EMPTY_VERSION)
    assert(rc == 0 && strlen(proof) == 32);
    puts(proof);
    assert(raHashProof("SLUS_210.65", "", 0, proof) == -1 && !proof[0]);
    assert(raHashProof("", "''' + HASH + r'''", 0, proof) == -1 && !proof[0]);
#else
    assert(rc == -1 && !proof[0]);
    puts("none");
#endif
    (void)argv;
    assert(parse("RAW1 OK 0 HARDCORE") == RA_PATCH_HARDCORE);
    assert(parse("RAW1 OK 0 HARDCORE    ") == RA_PATCH_HARDCORE); /* padded for the PS2 socket DMA */
    assert(parse("RAW1 OK 0") == 0);
    assert(parse("RAW1 OK 1\n0 12 Widescreen 16:9") == 1);
    assert(parse("RAW1 OK 1 HARDCORE\n0 12 Widescreen 16:9") == -1); /* hardcore never comes with kinds */
    assert(parse("RAW1 OK 0 HARDCOREX") == -1 && parse("RAW1 OK 0 SOFTCORE") == -1);
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='ra-hardcore-') as tmp:
    src = Path(tmp) / 'test.cpp'
    src.write_text(program, encoding='utf-8')
    md5 = Path(tmp) / 'md5.o'
    subprocess.run(['gcc', '-c', '-I', str(root), str(root / 'src/platform/md5.c'), '-o', str(md5)], check=True)
    results = {}
    for name, defines in (('key', ['-DWITH_KEY']), ('nokey', []),
                          ('badver', ['-DWITH_KEY', '-DBAD_VERSION']),
                          ('emptyver', ['-DWITH_KEY', '-DEMPTY_VERSION'])):
        exe = Path(tmp) / name
        subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', *defines,
                        '-I', str(root), str(src), str(md5), '-o', str(exe)], check=True)
        results[name] = (subprocess.run([str(exe)], check=True, capture_output=True, text=True, timeout=30).stdout.strip(),
                         subprocess.run([str(exe), 'mods'], check=True, capture_output=True, text=True, timeout=30).stdout.strip())
want = [hashlib.md5(f'{KEY}:SLUS_210.65:{HASH}:{mods}:{VERSION}'.encode()).hexdigest() for mods in ('00', '03')]
assert list(results['key']) == want, (results['key'], want)
assert results['nokey'] == ('none', 'none')
assert results['badver'] == ('none', 'none')
assert results['emptyver'] == ('none', 'none')
print('PASS: the proof is the v2.6.0 md5 with agent version, for each mods value; bad key or version gives no proof')
print('PASS: "RAW1 OK 0 HARDCORE" is told apart from no patches and from a malformed reply')

# The mods are reported as they are: every way RiptOPL changes game memory, and GSM.
system = (root / 'src/platform/system.cpp').read_text(encoding='utf-8')
host = (root / 'src/app/host.cpp').read_text(encoding='utf-8')
mods = body(host, 'static int raLaunchMods(')
for cond in ('config->raPatchCount != 0', 'config->gCheatList != NULL', 'config->gImage != NULL', 'config->pnachBlob != NULL'):
    assert cond in mods, cond
fixture = r'''
#include <cassert>
#include <cstddef>
enum { RA_MOD_PATCHES = 1, RA_MOD_GSM = 2 };
struct EECoreConfig_t {
    unsigned raPatchCount, EnableGSMOp;
    const unsigned *gCheatList, *gImage;
    void *IgrCheats, *pnachBlob;
};
''' + mods + r'''
int main() {
    EECoreConfig_t c = {};
    unsigned codes[2] = {}, image[2] = {};
    assert(raLaunchMods(&c) == 0);
    c.gCheatList = codes; c.gImage = image;
    assert(raLaunchMods(&c) == 0);
    codes[1] = 1; assert(raLaunchMods(&c) == 1); codes[1] = 0;
    codes[0] = 1; assert(raLaunchMods(&c) == 1); codes[0] = 0;
    image[0] = 1; assert(raLaunchMods(&c) == 1); image[0] = 0;
    c.IgrCheats = codes; assert(raLaunchMods(&c) == 1); c.IgrCheats = nullptr;
    c.EnableGSMOp = 1; assert(raLaunchMods(&c) == 2);
    c.pnachBlob = codes; assert(raLaunchMods(&c) == 3); c.pnachBlob = nullptr;
    c.raPatchCount = 1; assert(raLaunchMods(&c) == 3);
}
'''
with tempfile.TemporaryDirectory() as td:
    exe = Path(td) / 'mods'
    subprocess.run(['c++', '-std=c++11', '-Wall', '-Werror', '-x', 'c++', '-', '-o', str(exe)],
                   input=fixture, text=True, check=True)
    subprocess.run([str(exe)], check=True)
launch = system[system.index('snprintf(config->GameID, sizeof(config->GameID), "%s", filename);'):]
assert launch.index('config->raFlush = gRAFlush;') < launch.index('host::launch().raHardcoreProof(config);') < launch.index('config->_CompatMask')
assert 'raAppendProof(config);' in body(host, 'void raHardcoreProof(struct EECoreConfig_t *config) override')
snap = (root / 'modules/network/common/ra_snap.h').read_text(encoding='utf-8')
assert '#define RA_MOD_PATCHES 0x01' in snap and '#define RA_MOD_GSM     0x02' in snap
print('PASS: mods cover xeRAbora patches, cheats, PS2RD images, .pnach and GSM, after every launch field is set')

# The key and generated agent version header never enter the tree, a pull request or a non-RA edition.
gitignore = (root / '.gitignore').read_text(encoding='utf-8').splitlines()
assert 'asm/ra_build_key.h' in gitignore and 'asm/ra_agent_version.h' in gitignore
assert not re.search(r'RA_BUILD_KEY "[^"]', rahash) and '#if __has_include("ra_build_key.h")' in rahash
assets = (root / 'tools/assets.py').read_text(encoding='utf-8')
assert 'os.environ.get("RIPTOPL_RA", "1") == "1"' in assets and r're.fullmatch(r"[A-Za-z0-9]+:[A-Za-z0-9]+", key)' in assets
sys.path.insert(0, str(root / 'tools'))
import assets as assets_mod
ver = assets_mod.ra_agent_version()
assert re.fullmatch(r'[0-9A-Za-z.-]{1,24}', ver), ver
assets_mod.ra_agent_version_header()
assert f'#define RA_AGENT_VERSION "{ver}"' in (root / 'asm/ra_agent_version.h').read_text(encoding='utf-8')
workflow = (root / '.github/workflows/rolling-release.yml').read_text(encoding='utf-8')
secret = "RA_BUILD_KEY: ${{ github.event_name != 'pull_request' && secrets.XERABORA_BUILD_KEY || '' }}"
assert workflow.count(secret) == 2 and workflow.count('XERABORA_BUILD_KEY') == 2
print('PASS: the key comes only from the CI secret, outside pull requests, into an ignored header; agent version is compact and valid')
