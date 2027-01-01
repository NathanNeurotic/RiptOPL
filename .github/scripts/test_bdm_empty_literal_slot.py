"""The settings home when the stick RiptOPL runs from has another number than in the launcher.

A launcher hands over "mass0:/APPS" (its own numbering), but after the IOP reset the stick it
booted from registers as another slot. The named slot is empty then ("could not write settings ...
(error 12)": bdmfs_fatfs's open returns the negated FatFs result, and FR_NOT_ENABLED is 12, shown as
an errno, "out of memory"), or a second stick has it: defaults, and the saves on the wrong stick.
The one other slot that holds the booted ELF is the home, unless the named slot holds it too.

Production functions are compiled as they are: bdmPickBootElfSlot, movedBootSlot and bdmFatfsOpenErrno.
"""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def function(path, signature):
    source = (ROOT / path).read_text()
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2]


boot = (ROOT / 'src/sources/bdmboot.cpp').read_text()
# Only an unidentified home may move, and only with an ELF name: a slot identified earlier keeps failing visibly.
assert "if (knownType == BDM_TYPE_UNKNOWN && *ioBdmType != BDM_TYPE_UDPBD && elfName != NULL && elfName[0] != '\\0')" in boot
util = (ROOT / 'src/platform/util.cpp').read_text()
assert 'int savedErrno = errno != 0 ? bdmFatfsOpenErrno(fpath, errno) : EIO;' in util

production = function('src/sources/bdmboot.cpp', 'static int bdmPickBootElfSlot(')
moved = function('src/sources/bdmboot.cpp', 'int BdmBoot::movedBootSlot(').replace('BdmBoot::', '')
production += function('src/platform/util.cpp', 'int bdmFatfsOpenErrno(')
program = r'''
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
@PRODUCTION@
static int has(int slot, void *ctx) { return (*(unsigned *)ctx >> slot) & 1; }

#define MAX_BDM_DEVICES 10
typedef unsigned int u32;
typedef struct { const char *tail, *elfName; } BootElfProbe;
static unsigned sticks; /* bit n: massn: holds the booted ELF */
static int waits, late; /* the stick with the ELF comes up as mass1: after this many waits */
static int stumble;     /* so many reads of the named stick fail first */
static int bootElfPresent(int slot, const char *tail, const char *elfName) { (void)tail; (void)elfName; return stumble-- <= 0 && ((sticks >> slot) & 1); }
static int bootElfProbe(int slot, void *ctx) { (void)ctx; return (sticks >> slot) & 1; }
static void DelayThread(int usec) { assert(usec == 100 * 1000); if (++waits == late) sticks = 1u << 1; }
@MOVED@
static int home(unsigned with, u32 budget, int comes) {
    sticks = with; waits = 0; late = comes;
    return movedBootSlot(0, "/APPS", "RIPTOPL.ELF", budget);
}
int main(void) {
    unsigned elf;
    assert(home(1u << 0, 1500, 0) == -1 && waits == 0);               /* the named slot is right: no wait */
    assert(home(1u << 1, 1500, 0) == 1 && waits == 1);                /* two sticks swapped their numbers */
    assert(home(0, 1500, 7) == 1 && waits == 8);                      /* the right stick is still mounting */
    assert(home((1u << 0) | (1u << 1), 1500, 0) == -1 && waits == 0); /* a copy on each: the launcher's word counts */
    stumble = 1;
    assert(home((1u << 0) | (1u << 1), 1500, 0) == -1 && waits == 1); /* the same, and its first read fails */
    stumble = 0;
    assert(home((1u << 1) | (1u << 2), 1500, 0) == -1 && waits == 15); /* two others: no guess */
    assert(home(0, 1500, 0) == -1 && waits == 15);                    /* nothing proves another one */
    assert(home(0, 0, 0) == -1 && waits == 0);                        /* an empty slot has waited already */

    elf = 1u << 0; assert(bdmPickBootElfSlot(1, 10, has, &elf) == 0); /* launcher said mass1, stick is mass0 */
    elf = 1u << 3; assert(bdmPickBootElfSlot(0, 10, has, &elf) == 3);
    elf = 0;       assert(bdmPickBootElfSlot(0, 10, has, &elf) == -1); /* nothing proves a home */
    elf = (1u << 0) | (1u << 2);
    assert(bdmPickBootElfSlot(1, 10, has, &elf) == -1);               /* two copies: no guess */
    elf = 1u << 1; assert(bdmPickBootElfSlot(1, 10, has, &elf) == -1); /* the literal slot is never a candidate */
    elf = 1u << 9; assert(bdmPickBootElfSlot(0, 9, has, &elf) == -1);  /* bounded by the slot count */

    assert(bdmFatfsOpenErrno("mass0:/APPS/conf_opl.cfg", 12) == ENXIO); /* the reported "(error 12)" */
    assert(bdmFatfsOpenErrno("mass1:/x", 11) == ENXIO);
    assert(bdmFatfsOpenErrno("mass1:/x", 13) == ENXIO);
    assert(bdmFatfsOpenErrno("mass0:/x", 4) == ENOENT);
    assert(bdmFatfsOpenErrno("mass0:/x", 5) == ENOENT);
    assert(bdmFatfsOpenErrno("mass0:/x", 7) == EACCES);
    assert(bdmFatfsOpenErrno("mass0:/x", 10) == EROFS);
    assert(bdmFatfsOpenErrno("mass0:/x", 24) == 24);  /* a real -EMFILE from the driver */
    assert(bdmFatfsOpenErrno("mc0:/OPL/x", 12) == 12); /* other devices keep their own codes */
    assert(bdmFatfsOpenErrno("pfs0:/x", 5) == 5);
    assert(bdmFatfsOpenErrno(NULL, 12) == 12);
    puts("PASS: the settings home follows the booted ELF to its slot; leaked FatFs codes named");
    return 0;
}
'''.replace('@PRODUCTION@', production).replace('@MOVED@', moved)
with tempfile.TemporaryDirectory() as directory:
    source, binary = Path(directory) / 'slot.c', Path(directory) / 'slot'
    source.write_text(program)
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', str(source), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True, timeout=5)
