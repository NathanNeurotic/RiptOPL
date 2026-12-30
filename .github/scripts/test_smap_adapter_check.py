#!/usr/bin/env python3
"""Every SMAP driver stops at once on an adapter that has no network part.

The adapter names its parts in one register, one bit each. Two drivers looked for a register that is
all 0 instead, so on an adapter with only the hard drive part they went on to a chip that is not there.
Runs the check of each driver against every combination of parts.
"""
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DRIVERS = ['modules/network/smap-ingame/smap.c', 'modules/network/smap_udpbd/src/smap.c',
           'modules/network/udpfs_smap/src/smap.c']
CHECK = re.compile(r'    if \([^\n]*SPD_CAPS_SMAP[^\n]*\n        return -1;\n')
HARNESS = r'''
#include <stdio.h>
#define SPD_R_REV_3 0x04
#define SPD_CAPS_SMAP (1 << 0)
#define SPD_REG16(reg) parts
static unsigned short parts;
static int smap_init(void)
{
%s
    return 0;
}
int main(void)
{
    for (parts = 0; parts < 0x40; parts++)
        if (smap_init() != ((parts & SPD_CAPS_SMAP) ? 0 : -1))
            return printf("wrong answer for an adapter with the parts 0x%%02x\n", parts), 1;
    return 0;
}
'''


def main():
    failures = []
    with tempfile.TemporaryDirectory() as tmp:
        for rel in DRIVERS:
            check, = CHECK.findall((ROOT / rel).read_text(encoding='utf-8'))
            source, program = Path(tmp) / 'check.c', Path(tmp) / 'check'
            source.write_text(HARNESS % check, encoding='utf-8')
            subprocess.run(['cc', str(source), '-o', str(program)], check=True)
            run = subprocess.run([str(program)], capture_output=True, text=True)
            if run.returncode:
                failures.append('%s: %s' % (rel, run.stdout.strip()))
    assert not failures, '\n'.join(failures)


if __name__ == '__main__':
    main()
