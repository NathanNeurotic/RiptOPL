"""The seek delay gamefix: Tales of the Abyss waits as long as a disc seek before a non-contiguous read (#185).

From a hard drive the game's reads come back too soon and its SPU2 synthesizer module crashes the IOP
walking onto the field from Kaitzur; waiting like a disc seek before each non-contiguous read fixed it on a
real console. The wait is Neutrino's seek model (ps2max32/neutrino PR #262): DVD 59 ms + 2.0 ms * cbrt(d),
CD 14.9 ms + 4.41 ms * cbrt(d), +50 ms for a change of layer, d measured within each layer (PTP).
Compiles the real delay lines and helpers from cdvdman.c against a fake DelayThread and checks how long
each read waits: none for a read that starts at most 31 sectors after the previous end, the model's time
for any other (behind it, or further ahead), none for the one sector just read, read again (cdrom0 keeps that
sector, as SCE CDVDMAN does), and none while the flag is off. Then checks the flag bit, placement after the
media trim and before the read loop, and activation by Mode 9 or the title list.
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
delay = re.search(r'\n(    if \(!\(sectors == 1 && lsn == SeekLastLsn && SeekNextLsn == lsn \+ 1\)\) \{\n.*?IOPCORE_COMPAT_SEEK_DELAY.*?\n        SeekNextLsn = lsn \+ sectors;\n    \})\n', read_fn, re.S)
if delay is None:
    sys.exit('cdvdman.c: the seek delay block is not in cdvdman_read_sectors')
if not (read_fn.index('sectors = mediaLsnCount - lsn;') < delay.start() < read_fn.index('for (ptr = buf, remaining = sectors;')):
    failures.append('cdvdman.c: the seek delay must come after the end-of-media trim and before the read loop')
helpers = re.search(r'\n(#define SEEK_READ_AHEAD_SECTORS 32\n.*?\nstatic u32 seek_delay_usec\(u32 from, u32 to\)\n\{.*?\n\})\n', cdvdman, re.S)
if helpers is None:
    sys.exit('cdvdman.c: the seek model (SEEK_READ_AHEAD_SECTORS .. seek_delay_usec) not found')
if not re.search(r'^static u32 SeekNextLsn = 0;', cdvdman, re.M):
    failures.append('cdvdman.c: SeekNextLsn must be a static u32 starting at 0')
if not re.search(r'^static u32 SeekLastLsn = 0;', cdvdman, re.M):
    failures.append('cdvdman.c: SeekLastLsn must be a static u32 starting at 0')

HARNESS = r'''
#include <stdio.h>
typedef unsigned int u32;
#define IOPCORE_COMPAT_SEEK_DELAY %(seek)s
static struct { struct { unsigned char media; unsigned short flags; u32 layer1_start; } common; } cdvdman_settings;
static u32 SeekNextLsn = 0;
static u32 SeekLastLsn = 0;
static int waited;
static void DelayThread(int usec) { waited += usec; }
%(helpers)s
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
    cdvdman_settings.common.media = 0x14; /* PS2 DVD, one layer */
    cdvdman_settings.common.flags = IOPCORE_COMPAT_SEEK_DELAY;
    run(1000, 16);  /* first read, 1000 from 0: seek */
    run(1016, 16);  /* follows the last one: no seek */
    run(1063, 8);   /* 31 sectors past the end: read ahead */
    run(1103, 8);   /* 32 sectors past the end: seek */
    run(1111, 0);   /* nothing to read, follows: no seek */
    run(1110, 8);   /* 1 sector behind the end: seek */
    run(2098270, 8); /* about 2M sectors ahead: a long seek */
    run(0xFFFFFFF0u, 8); /* far ahead: the distance is capped */
    run(0xFFFFFFFAu, 1); /* 2 sectors ahead near the unsigned limit: no seek */
    run(1, 1);           /* far back: capped */
    cdvdman_settings.common.layer1_start = 2000000; /* a DVD9 */
    run(2000100, 1); /* layer 0 at 2 to layer 1 at 100: 98 within the layers, + a layer change */
    run(5000, 1);    /* back to layer 0: 4899, + a layer change */
    run(1999990, 8); /* to the end of layer 0 */
    run(2000005, 1); /* 7 past the end but on layer 1: no read-ahead, a seek of 1999993 to its sector 5 + a layer change */
    run(1999999, 1); /* last sector on layer 0 */
    run(1999999, 1); /* repeated read stays on layer 0 */
    run(2000000, 1); /* first sector on layer 1, even though the LSN is contiguous */
    run(2000005, 1); /* ordinary read-ahead on layer 1 */
    run(5000, 1);    /* back to layer 0 at 5000 (from layer 1 at 6): 4994, + a layer change */
    cdvdman_settings.common.media = 0x12; /* PS2 CD */
    cdvdman_settings.common.layer1_start = 0;
    run(5000 + 1 + 1000, 1); /* 1000 ahead on a CD */
    run(6001, 1);    /* the same sector again (cdrom0: the rest of a sector, dread): kept, no seek */
    run(6001, 1);    /* and again: the drive has not moved */
    run(6000, 1);    /* the sector before: a seek of 2 back from the end */
    run(6000, 2);    /* two sectors from the last one's start: a real read, a seek of 1 back */
    run(7000, 16);   /* 998 ahead */
    run(7005, 1);    /* one sector inside that 16-sector read: not kept, a seek of 11 back */
    cdvdman_settings.common.flags = 0;
    run(5, 1);      /* flag off: never waits */
    run(900000, 1);
    return 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'seek.c'
    exe = Path(tmp) / 'seek'
    src.write_text(HARNESS % {'seek': hex(seek), 'helpers': helpers.group(1), 'delay': delay.group(1)}, encoding='utf-8')
    subprocess.run(['cc', '-std=gnu99', '-Wall', '-Werror', '-o', str(exe), str(src)], check=True)
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.split('\n')



def model(dist, cd=False, layers=False):
    # The model in exact integers, as cdvdman.c computes it: 4 * cbrt(dist), rounded down
    dist = min(dist, 0x3FFFFFF)
    c4 = 0
    while (c4 + 1) ** 3 <= dist * 64:
        c4 += 1
    usec = 14900 + (4406 * c4) // 4 if cd else 59000 + (2004 * c4) // 4
    return usec + (50000 if layers else 0)


expected = [model(1000), 0, 0, model(32), 0, model(1), model(2098270 - 1118), model(0x3FFFFFF), 0, model(0x3FFFFFF),
            model(98, layers=True), model(4899, layers=True), model(1999990 - 5001),
            model(1999998 - 5, layers=True), model(1999999 - 6, layers=True), 0,
            model(1999999, layers=True), 0, model(4994, layers=True), model(1000, cd=True),
            0, 0, model(2, cd=True), model(1, cd=True), model(998, cd=True),
            model(11, cd=True), 0, 0]
expected = [str(x) for x in expected]
# Sanity: the model's DVD times the console reports were measured against
if not (79000 < model(1024) < 80000 and 314000 < model(2097152) < 316000):
    failures.append('seek model: %d us for 1024 sectors, %d us for 2M: not 59 ms + 2.0 ms * cbrt(d)' % (model(1024), model(2097152)))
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
if 'diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + 8, !neutrino);' not in (root / 'src/ui/guigame.cpp').read_text(encoding='utf-8'):
    failures.append('guigame.cpp: Mode 9 must grey out under Neutrino (only the OPL core has the delay)')
labels = re.findall(r'^- label: (\S+)', (root / 'lng/tmpl/_base.yml').read_text(encoding='utf-8'), re.M)
if 'MODE9' not in labels or labels[labels.index('MODE9') + 1] != 'HINT_MODE9':
    failures.append('lng/tmpl/_base.yml: MODE9 and HINT_MODE9 must be appended together')

if failures:
    print('\n'.join(failures))
    sys.exit(1)
print('test_seek_delay: all checks passed')
