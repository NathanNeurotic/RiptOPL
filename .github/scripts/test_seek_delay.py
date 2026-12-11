"""The seek delay gamefix: Tales of the Abyss waits as long as a disc seek before a non-contiguous read (#185).

From a hard drive the game's reads come back too soon and its SPU2 synthesizer module crashes the IOP
walking onto the field from Kaitzur; 100 ms before each non-contiguous read fixed it on a real console.
Compiles the real delay lines from cdvdman_read_sectors() against a fake DelayThread and checks which
reads wait: reads more than 32 sectors from the previous end in either direction, and none while the
flag is off. Then checks the flag bit, placement after the media trim and before the read loop, and
activation by Mode 9 or the title list.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
failures = []


def read(rel):
    return (root / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def function(src, signature, name):
    match = re.search(signature, src, re.M)
    if match is None:
        sys.exit('%s: %s not found' % (name, signature))
    return src[match.start():src.index('\n}', match.start()) + 3]


config = read('modules/iopcore/common/cdvd_config.h')
cdvdman = read('modules/iopcore/cdvdman/cdvdman.c')
support = read('src/sources/supportbase.cpp')

flags = {name: int(value, 16) for name, value in re.findall(r'#define (IOPCORE_\w+)\s+(0x[0-9A-Fa-f]+)', config)}
if 'IOPCORE_COMPAT_SEEK_DELAY' not in flags:
    sys.exit('cdvd_config.h: IOPCORE_COMPAT_SEEK_DELAY not defined')
seek = flags['IOPCORE_COMPAT_SEEK_DELAY']
if seek > 0xFFFF:
    failures.append('cdvd_config.h: IOPCORE_COMPAT_SEEK_DELAY does not fit the u16 flags field')
for name, value in flags.items():
    if name != 'IOPCORE_COMPAT_SEEK_DELAY' and value & seek:
        failures.append('cdvd_config.h: IOPCORE_COMPAT_SEEK_DELAY shares a bit with %s' % name)

read_fn = function(cdvdman, r'^static int cdvdman_read_sectors\(u32 lsn, unsigned int sectors, void \*buf\)\s*\{', 'cdvdman.c')
delay = re.search(r'\n(    if \(cdvdman_settings\.common\.flags & IOPCORE_COMPAT_SEEK_DELAY\).*?\n    SeekNextLsn = lsn \+ sectors;)\n', read_fn, re.S)
if delay is None:
    sys.exit('cdvdman.c: the seek delay block is not in cdvdman_read_sectors')
if not (read_fn.index('sectors = mediaLsnCount - lsn;') < delay.start() < read_fn.index('for (ptr = buf, remaining = sectors;')):
    failures.append('cdvdman.c: the seek delay must come after the end-of-media trim and before the read loop')
if not re.search(r'^static u32 SeekNextLsn = 0;', cdvdman, re.M):
    failures.append('cdvdman.c: SeekNextLsn must be a static u32 starting at 0')

HARNESS = r'''
#include <stdio.h>
typedef unsigned int u32;
#define IOPCORE_COMPAT_SEEK_DELAY %(seek)s
static struct { struct { unsigned short flags; } common; } cdvdman_settings;
static u32 SeekNextLsn = 0;
static int waited;
static void DelayThread(int usec) { waited += usec; }
static void read_sectors(u32 lsn, unsigned int sectors)
{
%(delay)s
}
static void run(u32 lsn, unsigned int sectors)
{
    waited = 0;
    read_sectors(lsn, sectors);
    printf("%%d\n", waited);
}
int main(void)
{
    cdvdman_settings.common.flags = IOPCORE_COMPAT_SEEK_DELAY;
    run(1000, 16);  /* first read, far from 0: seek */
    run(1016, 16);  /* follows the last one: no seek */
    run(1064, 8);   /* 32 sectors past the end: still contiguous */
    run(1105, 8);   /* 33 sectors past the end: seek */
    run(1113, 0);   /* nothing to read, follows: no seek */
    run(1081, 8);   /* 32 sectors behind the end: no seek */
    run(1056, 8);   /* 33 sectors behind the end: seek */
    run(0xFFFFFFF0u, 8); /* far ahead: seek */
    run(0xFFFFFFFAu, 1); /* 2 sectors ahead near the unsigned limit: no seek */
    run(0xFFFFFFF8u, 1); /* 3 sectors back near the unsigned limit: no seek */
    run(1, 1);           /* far back near the unsigned limit: seek */
    cdvdman_settings.common.flags = 0;
    run(5, 1);      /* flag off: never waits */
    run(900000, 1);
    return 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'seek.c'
    exe = Path(tmp) / 'seek'
    src.write_text(HARNESS % {'seek': hex(seek), 'delay': delay.group(1)}, encoding='utf-8')
    subprocess.run(['cc', '-std=gnu99', '-Wall', '-Werror', '-o', str(exe), str(src)], check=True)
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.split('\n')

expected = ['100000', '0', '0', '100000', '0', '0', '100000', '100000', '0', '0', '100000', '0', '0']
for i, want in enumerate(expected):
    if out[i] != want:
        failures.append('seek delay case %d: waited %s us, want %s' % (i, out[i], want))

titles = re.search(r'sbSeekDelayTitles\[\] = \{(.*?)\};', support, re.S)
if titles is None:
    sys.exit('supportbase.cpp: sbSeekDelayTitles not found')
listed = re.findall(r'"([A-Z]{4}_\d{3}\.\d{2})"', titles.group(1))
if listed != ['SLUS_213.86']:
    failures.append('supportbase.cpp: sbSeekDelayTitles is %s; add a title only with a console report behind it' % listed)
prepare = function(support, r'^int sbPrepare\(', 'supportbase.cpp')
if not re.search(r'if \(\(compatmask & COMPAT_MODE_9\) \|\| sbNeedsSeekDelay\(configSet\)\) \{\s*settings->flags \|= IOPCORE_COMPAT_SEEK_DELAY;', prepare):
    failures.append('supportbase.cpp: sbPrepare must set IOPCORE_COMPAT_SEEK_DELAY from Mode 9 or the title list')
if prepare.index('settings->flags = 0;') > prepare.index('IOPCORE_COMPAT_SEEK_DELAY'):
    failures.append('supportbase.cpp: the seek delay flag is set before settings->flags is cleared')
if prepare.count('IOPCORE_COMPAT_SEEK_DELAY') != 1:
    failures.append('supportbase.cpp: only Mode 9 and the title list may set IOPCORE_COMPAT_SEEK_DELAY')

# Mode 9 is the user's switch for the same delay on any game, OPL core only.
iosupport = (root / 'include/iosupport.h').read_text(encoding='utf-8')
if not re.search(r'#define COMPAT_MODE_9\s+0x100\b', iosupport) or not re.search(r'#define COMPAT_MODE_COUNT (9|1\d)\b', iosupport):
    failures.append('iosupport.h: COMPAT_MODE_9 must be 0x100 and COMPAT_MODE_COUNT at least 9, or the screen drops Mode 9')
if '{UI_BOOL, COMPAT_MODE_BASE + 8, 1, 1, _STR_HINT_MODE9,' not in (root / 'src/ui/dialogs.cpp').read_text(encoding='utf-8'):
    failures.append('dialogs.cpp: the Compatibility screen has no Mode 9 checkbox')
def _core_mask(name):
    import re as _re
    hdr = read('include/iosupport.h') if 'read' in globals() else (root / 'include/iosupport.h').read_text(encoding='utf-8')
    m = _re.search(r'#define ' + name + r'\s+\(([^\n]*)\)\n', hdr)
    return set(_re.findall(r'COMPAT_MODE_(\d+)', m.group(1))) if m else set()
if ('9' not in _core_mask('COMPAT_MODES_OPL') or '9' in _core_mask('COMPAT_MODES_NEUTRINO')
        or '(COMPAT_MODES_FOR_CORE(neutrino) >> i) & 1' not in (root / 'src/ui/guigame.cpp').read_text(encoding='utf-8')):
    failures.append('guigame.cpp: Mode 9 must grey out under Neutrino (only the OPL core has the delay)')
labels = re.findall(r'^- label: (\S+)', (root / 'lng/tmpl/_base.yml').read_text(encoding='utf-8'), re.M)
if 'MODE9' not in labels or labels[labels.index('MODE9') + 1] != 'HINT_MODE9':
    failures.append('lng/tmpl/_base.yml: MODE9 and HINT_MODE9 must be appended together')

if failures:
    print('\n'.join(failures))
    sys.exit(1)
print('test_seek_delay: all checks passed')
