#!/usr/bin/env python3
"""ee_core finds a game's patches by disc and device, and an entry of the table takes 24 bytes.

The table has over a hundred entries and lies in ee_core, between 0x84000 and 0x97000, where every byte is taken
from the stack. The disc's ID and the mode are therefore stored in the entry, not behind a pointer.

Compiles the real patch_list and apply_patches() from ee_core/src/patches.c and asks for every disc of the table
on every kind of device: exactly the entries the source lists for it are applied, a disc in the drive only gets
the three kinds of patch meant for it, and an ID that is unknown, shorter or longer gets none.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / 'ee_core/src/patches.c').read_text(encoding='utf-8').replace('\r\n', '\n')


def cut(start, end):
    if start not in SOURCE:
        sys.exit('ee_core/src/patches.c: %r not found' % start)
    at = SOURCE.index(start)
    return SOURCE[at:SOURCE.index(end, at) + len(end)]


table = cut('#define ALL_MODE -1', '\n};\n')
apply = cut('void apply_patches(const char *path)', '\n}\n')
calls = sorted(set(re.findall(r'\b(\w+)\(', apply)) - {
    'apply_patches', 'if', 'for', 'switch', 'defined', 'sizeof', '_strcmp', '_strncmp', '_lw', '_sw'})

# Called after the table has been searched, for every game.
OTHERS = ('Skip_BIK_Videos', 'Skip_Videos_sceMpegIsEnd', 'apply_pnach_patches')

HARNESS = r'''
#include <stdio.h>
#include <string.h>
typedef unsigned int u32;
typedef unsigned char u8;
typedef signed char s8;
enum { HDD_MODE = 1, ETH_MODE, USB_MODE, DISC_MODE, COMPAT_MODE_4 = 8 };
#define PADEMU
static struct { int GameMode; char GameID[16]; } cfg;
#define USE_LOCAL_EECORE_CONFIG __typeof__(cfg) *config = &cfg
static int g_compat_mask;
@STRINGS@
@TABLE@
/* Whatever a patch does, note which entry asked for it. */
static void applied(const patchlist_t *p) { printf(" %d", (int)(p - patch_list)); }
#define _lw(address) (p->patch.check)
#define _sw(value, address) applied(p)
@CALLS@
@APPLY@

_Static_assert(sizeof(patch_list[0].game) == 11, "the disc's ID is not in the entry itself");
_Static_assert(sizeof(patchlist_t) == 24, "an entry of patch_list does not take 24 bytes");

int main(int argc, char **argv)
{
    int i;
    for (i = 1; i + 1 < argc; i += 2) {
        char path[32];
        cfg.GameMode = argv[i][0] == 'H' ? HDD_MODE : argv[i][0] == 'E' ? ETH_MODE : argv[i][0] == 'D' ? DISC_MODE : USB_MODE;
        /* What an earlier, longer ID left behind the terminator must not matter. */
        memset(cfg.GameID, 'Z', sizeof(cfg.GameID));
        strcpy(cfg.GameID, argv[i + 1]);
        snprintf(path, sizeof(path), "cdrom0:\\%s;1", argv[i + 1]);
        printf("%s %s:", argv[i], argv[i + 1]);
        apply_patches(path);
        printf("\n");
    }
    return 0;
}
'''


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}\n', start) + 3]


util = (ROOT / 'ee_core/src/util.c').read_text(encoding='utf-8').replace('\r\n', '\n')
strings = function(util, 'int _strncmp(') + function(util, 'int _strcmp(')
code = (HARNESS.replace('@STRINGS@', strings).replace('@TABLE@', table)
        .replace('@CALLS@', '\n'.join('#define %s(...) %s' % (name, '0' if name in OTHERS else 'applied(p)') for name in calls))
        .replace('@APPLY@', apply))

# The table as the source writes it: disc, mode, kind of patch.
entries = re.findall(r'^\s*\{"([^"]+)", (\w+), \{(\w+),', table, re.M)
if len(entries) < 100:
    sys.exit('only %d entries found in patch_list' % len(entries))
if any(len(disc) != 11 for disc, _, _ in entries):
    sys.exit('a disc ID in patch_list does not have 11 characters')

queries, expected = [], []
discs = sorted({disc for disc, _, _ in entries})
strangers = ['SLUS_999.99', 'SLUS_213.1', 'SLUS_213.177', 'SLUS_213.17A', 'slus_213.17', 'S', '']
for device, mode in (('HDD', 'HDD_MODE'), ('ETH', 'ETH_MODE'), ('USB', 'BDM_MODE'), ('DISC', 'BDM_MODE')):
    for disc in discs + strangers:
        hits = [index for index, (known, listed, kind) in enumerate(entries)
                if known == disc and listed in ('ALL_MODE', mode) and
                (device != 'DISC' or kind in ('PATCH_EUTECHNYX_WU_TID', 'PATCH_PRO_SNOWBOARDER', 'PATCH_DOT_HACK'))]
        queries += [device, disc]
        expected.append('%s %s:%s' % (device, disc, ''.join(' %d' % hit for hit in hits)))

with tempfile.TemporaryDirectory() as tmp:
    source, binary = Path(tmp, 'patches.c'), Path(tmp, 'patches')
    source.write_text(code, encoding='utf-8')
    build = subprocess.run(['gcc', '-std=gnu11', '-O1', '-Wall', '-Wno-unused', '-fsanitize=address,undefined',
                            '-fno-sanitize-recover=all', str(source), '-o', str(binary)], capture_output=True, text=True)
    if build.returncode:
        sys.exit(build.stderr)
    found = subprocess.run([str(binary)] + queries, check=True, capture_output=True, text=True).stdout.splitlines()

wrong = ['expected "%s", got "%s"' % pair for pair in zip(expected, found) if pair[0] != pair[1]]
if wrong or len(found) != len(expected):
    sys.exit('\n'.join(wrong[:20]) or 'the harness stopped early')
print('patch list: OK (%d entries)' % len(entries))
