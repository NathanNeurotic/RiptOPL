"""Run the RA build's in-game SMAP transmit wait with a simulated controller.

The transmit semaphore is shared by the stack thread and raudp, so the wait for
the previous frame must end: a stuck controller drops the frame after 100 ms and
releases the semaphore; a normal frame still sees the plain register spin.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
xfer = (root / "modules/network/smap-ingame/xfer.c").read_text()
start = xfer.index("static int SMAPWaitTxIdle(")
wait = xfer[start:xfer.index("\n}", start) + 2]
ticks = re.search(r"#define SMAP_TX_WAIT_TICKS .*", xfer).group(0)

send = xfer[xfer.index("int SMAPSendPacket("):]
failure = send[send.index("if (SMAPWaitTxIdle(emac3_regbase) < 0)"):]
failure = failure[:failure.index("#else")]
assert "SignalSema(smap_tx_sema)" in failure and "return -1;" in failure
assert send.index("WaitSema(smap_tx_sema)") < send.index("SMAPWaitTxIdle(emac3_regbase)")
assert "I_GetSystemTime" in (root / "modules/network/smap-ingame/imports.lst").read_text()

harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef struct { u32 lo, hi; } iop_sys_clock_t;
#define SMAP_R_EMAC3_TxMODE0 0
#define SMAP_E3_TX_GNP_0 1
static int reads, busyReads, clockCalls;
static u32 clock_lo;
#define SMAP_EMAC3_GET(reg) smap_get(emac3_regbase, reg)
static u32 smap_get(volatile u8 *base, int reg)
{
    (void)base;
    (void)reg;
    reads++;
    return (busyReads < 0 || reads <= busyReads) ? SMAP_E3_TX_GNP_0 : 0;
}
static void GetSystemTime(iop_sys_clock_t *t)
{
    clockCalls++;
    clock_lo += 36864; /* 1 ms per check */
    t->lo = clock_lo;
    t->hi = 0;
}
@TICKS@
@WAIT@
static void reset(int busy, u32 clockStart)
{
    reads = clockCalls = 0;
    busyReads = busy;
    clock_lo = clockStart;
}
int main(void)
{
    reset(0, 0);
    assert(SMAPWaitTxIdle(0) == 0 && reads == 1 && clockCalls == 0);
    reset(200, 0);
    assert(SMAPWaitTxIdle(0) == 0 && clockCalls == 0);
    reset(300, 0);
    assert(SMAPWaitTxIdle(0) == 0 && clockCalls > 0);
    reset(-1, 0);
    assert(SMAPWaitTxIdle(0) == -1 && clockCalls >= 100 && clockCalls <= 102);
    reset(-1, 0xFFFFFFFFu - 5 * 36864u); /* the 32-bit clock wraps during the wait */
    assert(SMAPWaitTxIdle(0) == -1 && clockCalls >= 100 && clockCalls <= 102);
    puts("PASS: stuck transmitter released after 100 ms; normal frames unchanged");
}
'''

with tempfile.TemporaryDirectory(prefix="ra-smap-tx-") as temp:
    c = Path(temp) / "test.c"
    exe = Path(temp) / "test"
    c.write_text(harness.replace("@TICKS@", ticks).replace("@WAIT@", wait))
    subprocess.run(["cc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
