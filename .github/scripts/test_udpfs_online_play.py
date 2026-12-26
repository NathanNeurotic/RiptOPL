#!/usr/bin/env python3
"""Online play over UDPFS: the game's own network stack shares the adapter with the disc's.

Runs the real frame sorting (udpfs_smap/include/online_mux.h) on frames of every kind, and checks that the
shims are packed and loaded only for a game with Online Play on, and that its SMAP is then not faked.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
failed = []


def read(path):
    return (ROOT / path).read_text(encoding='utf-8').replace('\r\n', '\n')


def check(ok, what):
    if not ok:
        failed.append(what)


HARNESS = r'''
#include <stdio.h>
#include <string.h>
#include "online_mux.h"
#define HOST 0xC0A8010Au /* 192.168.1.10, the UDPFS stack */
#define GAME 0xC0A8010Bu /* 192.168.1.11, the game's own */
static uint8_t f[64];
static int bad;
static void frame(int bcast, unsigned type, uint32_t dst, unsigned proto, unsigned port)
{
    memset(f, 0, sizeof(f));
    memset(f, bcast ? 255 : 2, 6);
    f[12] = type >> 8; f[13] = type; f[14] = 0x45; f[23] = proto;
    f[30] = dst >> 24; f[31] = dst >> 16; f[32] = dst >> 8; f[33] = dst;
    f[36] = port >> 8; f[37] = port;
}
static void want(const char *what, int shared, const uint16_t *ports, unsigned n, unsigned expected)
{
    unsigned got = smap_online_targets(f, 44, HOST, shared, ports, n);
    if (got != expected) { printf("%s: got %u, expected %u\n", what, got, expected); bad = 1; }
}
int main(void)
{
    const uint16_t disc[] = {0xF5F6};
    frame(1, 0x0806, 0, 0, 0);           want("ARP", 0, 0, 0, 3);
    frame(0, 0x0800, HOST, 17, 5000);    want("UDP to the UDPFS address", 0, 0, 0, SMAP_TO_HOST);
    frame(0, 0x0800, HOST, 17, 5000);    want("UDP to an address both use", 1, 0, 0, 3);
    frame(0, 0x0800, HOST, 17, 0xF5F6);  want("the disc's UDP on an address both use", 1, disc, 1, SMAP_TO_HOST);
    frame(0, 0x0800, HOST, 6, 80);       want("TCP to an address both use", 1, disc, 1, 3);
    frame(0, 0x0800, GAME, 17, 0xF5F6);  want("UDP to the game's address", 0, disc, 1, SMAP_TO_GAME);
    frame(0, 0x0800, GAME, 6, 80);       want("TCP to the game's address", 0, 0, 0, SMAP_TO_GAME);
    frame(1, 0x0800, 0xffffffffu, 17, 68); want("DHCP broadcast", 0, disc, 1, 3);
    frame(1, 0x0800, 0xffffffffu, 17, 0xF5F6); want("the disc's broadcast", 0, disc, 1, SMAP_TO_HOST);
    if (smap_online_targets(f, 13, HOST, 0, 0, 0) != 0) { puts("a runt was delivered"); bad = 1; }
    return bad;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / 'mux.c'
    source.write_text(HARNESS)
    subprocess.run(['cc', '-Wall', '-fsanitize=address,undefined', '-I', str(ROOT / 'modules/network/udpfs_smap/include'),
                    str(source), '-o', tmp + '/mux'], check=True)
    run = subprocess.run([tmp + '/mux'], capture_output=True, text=True)
    check(run.returncode == 0, 'online_mux.h: ' + (run.stdout + run.stderr).strip())

# The import declarations name the slots the export table has.
exports = re.findall(r'DECLARE_EXPORT\((\w+)\)', read('modules/network/udpfs_smap/src/exports.tab'))
imports = re.findall(r'DECLARE_IMPORT\((\d+), (\w+)\)', read('modules/network/udpfs_smap/include/smap.h'))
check(len(imports) == 12 and all(exports[int(slot)] == name for slot, name in imports), 'smap.h and exports.tab name the same slots')

system = read('src/platform/system.cpp')
check('if (gSysOnlinePlay && (modules & (CORE_IRX_UDPFS | CORE_IRX_UDPFS_FILES))) {' in system and
      '    gSysOnlinePlay = 0;\n' in system, 'system.cpp: the shims are packed for one UDPFS launch with Online Play')
iopmgr = read('ee_core/src/iopmgr.c')
order = [iopmgr.find(s) for s in ('LoadOPLModule(OPL_MODULE_ID_UDPFS_SMAP,', 'OPL_MODULE_ID_UDPFS_FHI : OPL_MODULE_ID_UDPFS_BD',
                                  'LoadOPLModule(OPL_MODULE_ID_SMAP_INET,', 'LoadOPLModule(OPL_MODULE_ID_SMAP_EENET,')]
check(order[0] >= 0 and order == sorted(order), 'iopmgr.c: the shims load after the UDPFS chain')
for path, condition in (('src/sources/udpfssupport.cpp', 'if (!onlinePlay)'),
                        ('src/sources/bdmlaunch.cpp', 'if (netBlockProtocol != NET_BOOT_UDPFS || !onlinePlay)')):
    source = read(path)
    check(re.search(re.escape(condition) + r'\n\s*settings->common\.fakemodule_flags \|= FAKE_MODULE_FLAG_SMAP;', source) is not None and
          'sysSetOnlinePlay(onlinePlay);' in source, path + ": the game's SMAP is faked unless Online Play is on")
    check(source.find('CONFIG_ITEM_ONLINE_PLAY') < source.find('sysSetOnlinePlay('), path + ': the setting is read before the teardown')

if failed:
    print('UDPFS online play checks FAILED:')
    for what in failed:
        print('  - ' + what)
    sys.exit(1)
print('UDPFS online play: frame sorting, export slots, packing, load order and faking all as intended')
