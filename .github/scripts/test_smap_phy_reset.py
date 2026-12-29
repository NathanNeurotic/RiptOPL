#!/usr/bin/env python3
"""Every SMAP driver waits for the network chip to finish its reset, and gives up on one that never does.

IEEE 802.3 allows a PHY half a second. The loop gave up at the first look when the reset was still
running, so the network stayed off. Runs the loop of each driver against a chip that needs some time.
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DRIVERS = ['modules/network/smap-ingame/smap.c', 'modules/network/smap_udpbd/src/smap.c',
           'modules/network/udpfs_smap/src/smap.c']
RESET = '    _smap_write_phy(SmapDrivPrivData->emac3_regbase, SMAP_DsPHYTER_BMCR, SMAP_PHY_BMCR_RST);\n'
HARNESS = r'''
#include <stdio.h>
#define SMAP_DsPHYTER_BMCR 0
#define SMAP_PHY_BMCR_RST 0x8000
#define M_DEBUG(...)
#define DEBUG_PRINTF(...)
static struct { void *emac3_regbase; int NetDevStopFlag; } priv, *SmapDrivPrivData = &priv;
static int now, ready; /* milliseconds */
static void _smap_write_phy(void *base, int reg, int value) { (void)base, (void)reg, (void)value; now = 0; }
static int _smap_read_phy(void *base, int reg) { (void)base, (void)reg; return now < ready ? SMAP_PHY_BMCR_RST : 0; }
static void DelayThread(int us) { now += us / 1000; }
static int reset_phy(void)
{
    int i;
%s
    return 1;
}
int main(void)
{
    static const int wait[] = {0, 1, 20, 500};
    for (unsigned int i = 0; i < 4; i++) {
        ready = wait[i];
        if (reset_phy() != 1)
            return printf("gives up on a chip that is ready after %%d ms\n", ready), 1;
    }
    ready = 1000000;
    if (reset_phy() != -1 || now > 1000)
        return printf("waits %%d ms for a chip that never gets ready\n", now), 1;
    priv.NetDevStopFlag = 1;
    if (reset_phy() != 0)
        return printf("does not stop when the driver is stopped\n"), 1;
    return 0;
}
'''


def main():
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        for rel in DRIVERS:
            text = (ROOT / rel).read_text(encoding='utf-8')
            start = text.index(RESET)
            loop = text[start:text.index('\n    }\n', start) + 7]
            source, program = Path(tmp) / 'reset.c', Path(tmp) / 'reset'
            source.write_text(HARNESS % loop, encoding='utf-8')
            subprocess.run([os.environ.get('CC', 'cc'), '-std=gnu99', '-Wall', '-Werror', str(source), '-o', str(program)], check=True)
            run = subprocess.run([str(program)], capture_output=True, text=True)
            if run.returncode:
                print('FAIL: %s %s' % (rel, run.stdout.strip()))
                failures += 1
    if not failures:
        print('SMAP reset: %d drivers wait for the chip' % len(DRIVERS))
    return failures != 0


if __name__ == '__main__':
    sys.exit(main())
