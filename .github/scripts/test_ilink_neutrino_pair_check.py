"""An i.LINK Neutrino launch notes a Neutrino folder that still holds RiptOPL's former modified pair.

Neutrino's in-game environment loads <install>/modules/iLinkman.irx and IEEE1394_bd_mini.irx after
the game's IOP reset. Kits now keep Neutrino's own (stock) pair; the old kits' modified pair is
recognised by this ELF's embedded fork build or the last pinned kit file. The real helper is
compiled on the host and run against matching, short, long, altered and missing files.
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
src = (ROOT / 'src/sources/bdmlaunch.cpp').read_text(encoding='utf-8')
yaml = (ROOT / 'ps2.yaml').read_text(encoding='utf-8')

# The embedded symbols the check compares with are the fork builds, the pair old kits shipped.
assert 'iLinkman_fork:iLinkman' in yaml and 'IEEE1394_bd_mini_fork:IEEE1394_bd' in yaml

helper = re.search(r'static int neutrinoIlinkModuleIsOurs\(.*?\n}\n', src, re.S).group(0)
# Where Neutrino loads its modules from: the real argument reader and folder resolver, compiled below.
neutrino_src = (ROOT / 'src/platform/sysneutrino.cpp').read_text(encoding='utf-8')
resolver = ''.join(re.search(pattern, neutrino_src, re.S).group(0) for pattern in (
    r'static const char \*sysLastPathSeparator\(.*?\n}\n',
    r'static int neutrinoArgActiveValue\(.*?\n}\n',
    r'int sysNeutrinoWorkDir\(.*?\n}\n'))
launch = src[src.index('int NeutrinoLauncher::tryLaunch('):]
assert launch.index('bdmDriverIsIlink(pDeviceData->bdmDriver)') < launch.index('sysLaunchNeutrino(')
# The per-game arguments are read before the check, so a per-game -cwd= is seen by it.
assert launch.index('CONFIG_ITEM_NEUTRINO_ARGS') < launch.index('sysNeutrinoWorkDir(')
assert '(neutrinoIlinkModuleIsOurs(workDir, "iLinkman.irx"' in launch
assert '!neutrinoIlinkModuleIsOurs(' not in launch  # warn on the old pair, never on another one
assert re.search(r'"iLinkman.irx", \(const unsigned char \*\)iLinkman_irx, size_iLinkman_irx,\s*KIT_ILINKMAN_SIZE, KIT_ILINKMAN_CRC\)', launch)
assert re.search(r'"IEEE1394_bd_mini.irx", \(const unsigned char \*\)IEEE1394_bd_irx, size_IEEE1394_bd_irx,\s*KIT_IEEE1394_BD_SIZE, KIT_IEEE1394_BD_CRC\)', launch)

# The old kits' pinned pair (ship/neutrino-ilink/): the size and CRC-32 the ELF recognises must describe
# those exact files, and the packager no longer writes them into any kit.
import zlib
defines = dict(re.findall(r'#define (KIT_\w+) (0x[0-9a-f]+|\d+)', src))
for name, prefix in (('iLinkman.irx', 'KIT_ILINKMAN'), ('IEEE1394_bd_mini.irx', 'KIT_IEEE1394_BD')):
    data = (ROOT / 'ship/neutrino-ilink' / name).read_bytes()
    assert int(defines[prefix + '_SIZE'], 0) == len(data), name
    assert int(defines[prefix + '_CRC'], 0) == zlib.crc32(data), name

program = r'''
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <zlib.h>
static char gNeutrinoArgs[128] = "";
''' + resolver + helper + r'''
static void put(const char *p, const unsigned char *d, int n, int extra)
{
    FILE *f = fopen(p, "wb");
    fwrite(d, 1, n, f);
    if (extra) fputc(0, f);
    fclose(f);
}
int main(void)
{
    static unsigned char ours[1500];
    for (int i = 0; i < 1500; i++) ours[i] = (unsigned char)(i * 7);
    put("n/modules/same.irx", ours, 1500, 0);
    put("n/modules/short.irx", ours, 1499, 0);
    put("n/modules/long.irx", ours, 1500, 1);
    int ok = neutrinoIlinkModuleIsOurs("n/", "same.irx", ours, 1500, 0, 0) == 1
          && neutrinoIlinkModuleIsOurs("n/", "short.irx", ours, 1500, 0, 0) == 0
          && neutrinoIlinkModuleIsOurs("n/", "long.irx", ours, 1500, 0, 0) == 0
          && neutrinoIlinkModuleIsOurs("n/", "missing.irx", ours, 1500, 0, 0) == 0;
    ours[700] ^= 1;
    ok = ok && neutrinoIlinkModuleIsOurs("n/", "same.irx", ours, 1500, 0, 0) == 0;
    ours[700] ^= 1;
    ok = ok && neutrinoIlinkModuleIsOurs("", "same.irx", ours, 1500, 0, 0) == 0;   // no folder: no note

    // Folder A holds the matching file, folder B an altered one: the answer follows the -cwd Neutrino gets.
    put("A/modules/pair.irx", ours, 1500, 0);
    static unsigned char other[1500];
    memcpy(other, ours, 1500);
    other[3] ^= 1;
    put("B/modules/pair.irx", other, 1500, 0);
    char dir[64];
    ok = ok && sysNeutrinoWorkDir("A/neutrino.elf", "", dir, sizeof(dir)) == 0
            && neutrinoIlinkModuleIsOurs(dir, "pair.irx", ours, 1500, 0, 0) == 1;
    ok = ok && sysNeutrinoWorkDir("A/neutrino.elf", "-cwd=B/", dir, sizeof(dir)) == 0
            && neutrinoIlinkModuleIsOurs(dir, "pair.irx", ours, 1500, 0, 0) == 0;
    strcpy(gNeutrinoArgs, "-cwd=B");        // the global override applies, with no trailing separator
    ok = ok && sysNeutrinoWorkDir("A/neutrino.elf", "", dir, sizeof(dir)) == 0
            && neutrinoIlinkModuleIsOurs(dir, "pair.irx", ours, 1500, 0, 0) == 0;
    ok = ok && sysNeutrinoWorkDir("A/neutrino.elf", "-cwd=A/", dir, sizeof(dir)) == 0   // per-game is read last
            && neutrinoIlinkModuleIsOurs(dir, "pair.irx", ours, 1500, 0, 0) == 1;
    ok = ok && sysNeutrinoWorkDir("A/neutrino.elf", "$-cwd=B/ --b -cwd=B/", dir, sizeof(dir)) == 0
            && neutrinoIlinkModuleIsOurs(dir, "pair.irx", ours, 1500, 0, 0) == 0;      // the global B still holds
    strcpy(gNeutrinoArgs, "");
    ok = ok && sysNeutrinoWorkDir("A/neutrino.elf", "$-cwd=B/", dir, sizeof(dir)) == 0
            && neutrinoIlinkModuleIsOurs(dir, "pair.irx", ours, 1500, 0, 0) == 1;      // a $-prefixed flag is switched off

    // The kit's pinned file is accepted by size and CRC-32 even where this ELF embeds other bytes
    // (a GCC edition), and only when both match.
    static unsigned char kit[900];
    for (int i = 0; i < 900; i++) kit[i] = (unsigned char)(i * 13 + 5);
    put("n/modules/kit.irx", kit, 900, 0);
    unsigned long kitCrc = crc32(0L, kit, 900);
    ok = ok && neutrinoIlinkModuleIsOurs("n/", "kit.irx", ours, 1500, 900, kitCrc) == 1
            && neutrinoIlinkModuleIsOurs("n/", "kit.irx", ours, 1500, 900, kitCrc ^ 1) == 0
            && neutrinoIlinkModuleIsOurs("n/", "kit.irx", ours, 1500, 899, kitCrc) == 0
            && neutrinoIlinkModuleIsOurs("n/", "same.irx", ours, 1500, 900, kitCrc) == 1   // its own build still passes
            && neutrinoIlinkModuleIsOurs("n/", "missing.irx", ours, 1500, 900, kitCrc) == 0;
    return ok ? 0 : 1;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    t = Path(tmp)
    (t / 'n/modules').mkdir(parents=True)
    (t / 'A/modules').mkdir(parents=True)
    (t / 'B/modules').mkdir(parents=True)
    (t / 'h.cpp').write_text(program, encoding='utf-8')
    subprocess.run(['g++', '-Wall', '-Werror', '-o', str(t / 'h'), str(t / 'h.cpp'), '-lz'], check=True)
    subprocess.run([str(t / 'h')], cwd=tmp, check=True)

# The warning's own snprintf must take workDir, the folder that was checked.
warn = re.search(r'snprintf\(ilinkMsg,[^;]*"The Neutrino in %s has RiptOPL\'s older i\.LINK driver[^;]*?,\s*workDir\);', launch)
assert warn, 'the warning must name the Neutrino folder it checked'
print('PASS: i.LINK Neutrino launches note the embedded modified pair or the old kit pair, and nothing else')

# The packager keeps Neutrino's own i.LINK pair in every kit and only checks that it is there.
packager = (ROOT / 'tools/package_edition.py').read_text(encoding='utf-8')
assert 'neutrino-ilink' not in packager and 'write_bytes(pinned)' not in packager
assert 'for module in ("IEEE1394_bd_mini.irx", "iLinkman.irx"):' in packager
print('PASS: kits keep Neutrino\'s own i.LINK pair')
