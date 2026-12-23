#!/usr/bin/env python3
"""Every region of Ratchet & Clank: Up Your Arsenal gets the IOP buffer patch.

The game hands its iop_stash_daemon a hard-coded pointer to IOP memory. Without the patch the pointer is wrong
under the OPL core and the game freezes after the first cutscene. The place to patch differs per disc, so a disc
that is missing from patch_list runs unpatched. Official OPL #1780 (gnaomo) added the Japanese and Korean discs.

Compiles the real patch_list, RnC3_UYA_patches() and apply_patches() from ee_core/src/patches.c, records what is
written where, and checks each disc on USB, HDD and SMB: the call at the disc's address, the shift eight bytes
later, nothing for any other ELF on the disc, and nothing for another game.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / 'ee_core/src/patches.c').read_text(encoding='utf-8').replace('\r\n', '\n')

# Disc, address of the call in the game's main ELF.
DISCS = {
    'SCUS_973.53': 0x0084c645,  # NTSC-U/C
    'SCES_524.56': 0x0084c726,  # PAL
    'SCPS_150.84': 0x00851883,  # NTSC-J
    'SCKA_200.37': 0x0086cf08,  # NTSC-K
}
SLL_1, SLL_2 = 0x00021840, 0x00021880  # sll $v1, $v0, 1 (SMB) and 2 (everything else)


def cut(start, end):
    if start not in SOURCE:
        sys.exit('ee_core/src/patches.c: %r not found' % start)
    at = SOURCE.index(start)
    return SOURCE[at:SOURCE.index(end, at) + len(end)]


table = cut('#define ALL_MODE -1', '\n};\n')
uya = cut('static void RnC3_UYA_patches(void *address)', '\n}\n')
apply = cut('void apply_patches(const char *path)', '\n}\n')
jal = cut('#define JAL(addr)', '\n')
others = sorted(set(re.findall(r'\b(\w+)\(', apply)) - {
    'apply_patches', 'if', 'for', 'switch', 'defined', 'sizeof', 'RnC3_UYA_patches', '_strcmp', '_strncmp', '_lw', '_sw',
    'Skip_BIK_Videos'})

HARNESS = r'''
#include <stdio.h>
#include <stdint.h>
#include <string.h>
typedef unsigned int u32;
typedef unsigned char u8;
typedef signed char s8;
enum { HDD_MODE = 1, ETH_MODE, USB_MODE, DISC_MODE, COMPAT_MODE_4 = 8 };
static struct { int GameMode; char GameID[16]; } cfg;
#define USE_LOCAL_EECORE_CONFIG __typeof__(cfg) *config = &cfg
#define _strcmp strcmp
#define _strncmp strncmp
#define _lw(address) 0u
#define _sw(value, address) ((void)0)
#define Skip_BIK_Videos() 0
static int g_compat_mask;
void RnC3_AlwaysAllocMem(void) {}
static void record(uintptr_t to, const void *from, unsigned int size)
{
    u32 word = 0;
    memcpy(&word, from, size);
    printf(" %08x=%08x", (u32)to, word);
}
@OTHERS@
@TABLE@
@JAL@
#define memcpy(to, from, size) record((uintptr_t)(to), from, size)
@UYA@
#undef memcpy
@APPLY@

int main(int argc, char **argv)
{
    int i;
    printf("call %08x\n", JAL((unsigned int)(uintptr_t)&RnC3_AlwaysAllocMem));
    for (i = 1; i + 2 < argc; i += 3) {
        strcpy(cfg.GameID, argv[i]);
        cfg.GameMode = !strcmp(argv[i + 1], "smb") ? ETH_MODE : !strcmp(argv[i + 1], "hdd") ? HDD_MODE : USB_MODE;
        printf("wrote");
        apply_patches(argv[i + 2]);
        printf("\n");
    }
    return 0;
}
'''

source = HARNESS.replace('@OTHERS@', '\n'.join('#define %s(...) ((void)0)' % n for n in others))
for mark, text in (('@TABLE@', table), ('@JAL@', jal), ('@UYA@', uya), ('@APPLY@', apply)):
    source = source.replace(mark, text)

runs = []
for disc in list(DISCS) + ['SLUS_201.74']:
    for device in ('usb', 'hdd', 'smb'):
        for elf in (disc, 'I5BOOTN.ELF'):
            runs.append((disc, device, 'cdrom0:\\%s;1' % elf))

with tempfile.TemporaryDirectory() as tmp:
    c, exe = Path(tmp) / 'uya.c', Path(tmp) / 'uya'
    c.write_text(source, encoding='utf-8')
    built = subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Wno-unused-variable', '-Wno-pointer-to-int-cast', '-o', str(exe),
                            str(c)], capture_output=True, text=True)
    if built.returncode != 0:
        sys.exit('the patches.c harness did not compile:\n' + built.stderr)
    out = subprocess.run([str(exe)] + [a for r in runs for a in r], capture_output=True, text=True, check=True).stdout

lines = out.splitlines()
call = lines.pop(0).split()[1]
failures = []
for (disc, device, path), line in zip(runs, lines):
    got = line.split()[1:]
    want = []
    if disc in DISCS and disc in path:
        at = DISCS[disc]
        want = ['%08x=%s' % (at, call), '%08x=%08x' % (at + 8, SLL_1 if device == 'smb' else SLL_2)]
    if got != want:
        failures.append('%s from %s, %s: wrote %s, want %s' % (disc, device, path, got or 'nothing', want or 'nothing'))
if len(lines) != len(runs):
    failures.append('the harness ran %d of %d cases' % (len(lines), len(runs)))

if failures:
    print('\n'.join('FAIL: ' + f for f in failures))
    sys.exit(1)
print('Up Your Arsenal: %d discs patched on USB, HDD and SMB; other ELFs and other games untouched' % len(DISCS))
