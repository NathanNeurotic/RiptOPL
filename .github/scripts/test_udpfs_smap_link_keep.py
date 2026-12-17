"""UDPFS's SMAP driver keeps a link that is already negotiated, and drains a full TX ring.

Starting a game from the PC (xeRAbora 2.7.0, "fix the start of a game from the PC"): the game's IOP
reset loads modules/network/udpfs_smap again, and its InitPHY() reset the PHY the menu's driver had
already negotiated. The reset takes the link down and InitPHY() waits three seconds or more before it
looks at the new one, while smap_transmit() gives the link two. InitPHY() now uses a link that
auto-negotiation completed as it is (LinkIsNegotiated(): BMSR read twice, as its link bit latches a
past drop until read; link, auto-negotiation complete and BMCR ANEN all set). Anything else -- no link,
negotiation not complete, a forced mode, or auto-negotiation off in the driver's configuration -- still
gets the reset and a new negotiation.

smap_transmit() sets GNP again when the TX ring is full while frames are queued, so they are sent and
the ring drains (croissantpigbear/Open-PS2-Loader udpfs 3859fe4a, also in xeRAbora 2.7.0's OPL).

This compiles the real LinkIsNegotiated(), InitPHY() and smap_transmit() (extracted) against a
simulated PHY, EMAC3 and TX ring.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
smap = (root / "modules/network/udpfs_smap/src/smap.c").read_text(encoding="utf-8").replace("\r\n", "\n")
xfer = (root / "modules/network/udpfs_smap/src/xfer.c").read_text(encoding="utf-8").replace("\r\n", "\n")


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}\n", start) + 3]


# The check comes first in InitPHY, before the reset, and its exit is the mode decoding the reset path ends in.
phy = function(smap, "static int InitPHY(")
assert phy.index("LinkIsNegotiated(") < phy.index("SMAP_PHY_BMCR_RST")
assert phy.index("LinkReady:") < phy.index("/* Determine what was negotiated for. */")

HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define M_DEBUG(...) ((void)0)

#define SMAP_DsPHYTER_BMCR 0
#define SMAP_DsPHYTER_BMSR 1
#define SMAP_DsPHYTER_PHYIDR1 2
#define SMAP_DsPHYTER_PHYIDR2 3
#define SMAP_DsPHYTER_ANAR 4
#define SMAP_DsPHYTER_ANLPAR 5
#define SMAP_DsPHYTER_FCSCR 0x14
#define SMAP_DsPHYTER_RECR 0x15
#define SMAP_DsPHYTER_PHYCTRL 0x19
#define SMAP_DsPHYTER_10BTSCR 0x1A
#define SMAP_PHY_BMCR_RST 0x8000
#define SMAP_PHY_BMCR_100M 0x2000
#define SMAP_PHY_BMCR_10M 0
#define SMAP_PHY_BMCR_ANEN 0x1000
#define SMAP_PHY_BMCR_RSAN 0x0200
#define SMAP_PHY_BMCR_DUPM 0x0100
#define SMAP_PHY_BMSR_ANCP 0x0020
#define SMAP_PHY_BMSR_LINK 0x0004
#define SMAP_PHY_IDR1_VAL 0x2000
#define SMAP_PHY_IDR2_VAL 0x5C20
#define SMAP_PHY_IDR2_MSK 0xFFF0
#define SMAP_PHY_IDR2_REV_MSK 0x000F
#define SMAP_PHY_ANAR_TX_FD 0x0100
#define SMAP_PHY_ANAR_TX 0x0080
#define SMAP_PHY_ANAR_10_FD 0x0040
#define SMAP_PHY_ANAR_10 0x0020
#define SMAP_PHY_10BTSCR_LOOPBACK_10_DIS 0x0100
#define SMAP_PHY_10BTSCR_2 0x0004
#define SMAP_R_EMAC3_MODE1 0x02
#define SMAP_R_EMAC3_TxMODE0 0x08
#define SMAP_E3_FDX_ENABLE 0x80000000
#define SMAP_E3_FLOWCTRL_ENABLE 0x10000000
#define SMAP_E3_ALLOW_PF 0x08000000
#define SMAP_E3_TX_GNP_0 0x80000000

struct SmapDriverData
{
    volatile u8 *emac3_regbase;
    int NetDevStopFlag, LinkStatus, LinkMode, SmapIsInitialized;
    unsigned int NumPacketsInTx;
};

static unsigned int EnableVerboseOutput, EnableAutoNegotiation, EnablePinStrapConfig, SmapConfiguration;

/* The PHY: registers, BMSR's link bit latching low until read, and a new negotiation finishing at once. */
static u16 phy[32];
static int latched_drop, link_after_reset, resets, bmsr_reads, phy_writes;
static long delayed_us;
static u32 mode1, gnp;
static int sema_held, tx_calls, tx_full_calls;

static void DelayThread(int us)
{
    delayed_us += us;
    assert(delayed_us < 60L * 1000 * 1000);
}

static u16 _smap_read_phy(volatile u8 *base, unsigned int reg)
{
    (void)base;
    if (reg == SMAP_DsPHYTER_BMSR) {
        bmsr_reads++;
        if (latched_drop) {
            latched_drop = 0;
            return phy[reg] & ~SMAP_PHY_BMSR_LINK;
        }
    }
    return phy[reg];
}

static void _smap_write_phy(volatile u8 *base, unsigned int reg, u16 value)
{
    (void)base;
    phy_writes++;
    if (reg == SMAP_DsPHYTER_BMCR && (value & SMAP_PHY_BMCR_RST)) {
        resets++;
        phy[SMAP_DsPHYTER_BMCR] = SMAP_PHY_BMCR_ANEN; /* reset done at once, default: auto-negotiation */
        phy[SMAP_DsPHYTER_BMSR] &= ~(SMAP_PHY_BMSR_LINK | SMAP_PHY_BMSR_ANCP);
        return;
    }
    if (reg == SMAP_DsPHYTER_BMCR) {
        phy[reg] = value & ~SMAP_PHY_BMCR_RSAN;
        if (link_after_reset)
            phy[SMAP_DsPHYTER_BMSR] |= SMAP_PHY_BMSR_LINK | ((value & SMAP_PHY_BMCR_ANEN) ? SMAP_PHY_BMSR_ANCP : 0);
        return;
    }
    phy[reg] = value;
}

static void RestartAutoNegotiation(volatile u8 *base, u16 bmsr)
{
    (void)bmsr;
    _smap_write_phy(base, SMAP_DsPHYTER_BMCR, SMAP_PHY_BMCR_ANEN | SMAP_PHY_BMCR_RSAN);
}

static u32 emac3_get(volatile u8 *base, int reg)
{
    (void)base;
    return reg == SMAP_R_EMAC3_MODE1 ? mode1 : 0;
}

static void emac3_set(volatile u8 *base, int reg, u32 value)
{
    (void)base;
    if (reg == SMAP_R_EMAC3_MODE1)
        mode1 = value;
    if (reg == SMAP_R_EMAC3_TxMODE0 && value == SMAP_E3_TX_GNP_0) {
        assert(sema_held); /* never behind HandleTxReqs's back */
        gnp++;
    }
}

#define SMAP_EMAC3_GET32(reg) emac3_get(emac3_regbase, (reg))
#define SMAP_EMAC3_SET32(reg, value) emac3_set(emac3_regbase, (reg), (value))
#define USE_SMAP_EMAC3_REGS volatile u8 *emac3_regbase = (volatile u8 *)0

@LINK@
@PHY@

/* The TX side: the ring is full for the first tx_full_calls attempts, then the frame is queued. */
static struct SmapDriverData SmapDriverData;
static int tx_sema;

static void WaitSema(int sema)
{
    (void)sema;
    assert(!sema_held);
    sema_held = 1;
}

static void SignalSema(int sema)
{
    (void)sema;
    assert(sema_held);
    sema_held = 0;
}

static int HandleTxReqs(struct SmapDriverData *d, void *header, uint16_t headersize, const void *data, uint16_t datasize)
{
    (void)header;
    (void)headersize;
    (void)data;
    (void)datasize;
    assert(sema_held);
    if (tx_calls++ < tx_full_calls)
        return -1;
    d->NumPacketsInTx++;
    return 1;
}

@TRANSMIT@

/* A PHY the menu's driver left negotiated: 100 Mbps full duplex with pause, both ends. */
static void negotiated(void)
{
    memset(phy, 0, sizeof(phy));
    phy[SMAP_DsPHYTER_BMCR] = SMAP_PHY_BMCR_ANEN;
    phy[SMAP_DsPHYTER_BMSR] = 0x7809 | SMAP_PHY_BMSR_LINK | SMAP_PHY_BMSR_ANCP;
    phy[SMAP_DsPHYTER_PHYIDR1] = 0x1234; /* not the DP83846A: no chip-specific step */
    phy[SMAP_DsPHYTER_ANAR] = 0x05E1;
    phy[SMAP_DsPHYTER_ANLPAR] = 0x45E1;
    EnableAutoNegotiation = 1;
    EnablePinStrapConfig = 0;
    SmapConfiguration = 0x5E0;
    latched_drop = 0;
    link_after_reset = 1;
    resets = bmsr_reads = phy_writes = 0;
    delayed_us = 0;
    mode1 = 0;
}

static int init(struct SmapDriverData *d)
{
    memset(d, 0, sizeof(*d));
    return InitPHY(d);
}

int main(void)
{
    struct SmapDriverData d;

    /* Kept: no reset, no write to the PHY, no wait; the mode comes from what was negotiated. */
    negotiated();
    assert(init(&d) == 0 && d.LinkStatus == 1 && resets == 0 && phy_writes == 0 && delayed_us == 0);
    assert(d.LinkMode == (8 | 0x40) && (mode1 & SMAP_E3_FDX_ENABLE) && (mode1 & SMAP_E3_FLOWCTRL_ENABLE));

    /* A drop that recovered: the first BMSR read shows the latched drop, the second the link as it is now
       (and a third goes into the register dump). */
    negotiated();
    latched_drop = 1;
    assert(init(&d) == 0 && d.LinkStatus == 1 && resets == 0 && bmsr_reads == 3 && delayed_us == 0);

    /* 10 Mbps half duplex negotiated: the kept link reports what was negotiated, not a default. */
    negotiated();
    phy[SMAP_DsPHYTER_ANAR] = 0x0021;
    phy[SMAP_DsPHYTER_ANLPAR] = 0x0021;
    assert(init(&d) == 0 && resets == 0 && d.LinkMode == 1 && !(mode1 & SMAP_E3_FDX_ENABLE));

    /* No link, negotiation not complete, or a forced mode: the PHY is reset and negotiated, three seconds or more. */
    negotiated();
    phy[SMAP_DsPHYTER_BMSR] &= ~SMAP_PHY_BMSR_LINK;
    assert(init(&d) == 0 && d.LinkStatus == 1 && resets == 1 && delayed_us >= 3000000);
    negotiated();
    phy[SMAP_DsPHYTER_BMSR] &= ~SMAP_PHY_BMSR_ANCP;
    assert(init(&d) == 0 && d.LinkStatus == 1 && resets == 1 && delayed_us >= 3000000);
    negotiated();
    phy[SMAP_DsPHYTER_BMCR] = SMAP_PHY_BMCR_100M | SMAP_PHY_BMCR_DUPM;
    assert(init(&d) == 0 && d.LinkStatus == 1 && resets == 1);

    /* Auto-negotiation off in the driver's configuration: the configured mode is set, as before. */
    negotiated();
    EnableAutoNegotiation = 0;
    SmapConfiguration = 0x100; /* 100 Mbps full duplex */
    assert(init(&d) == 0 && d.LinkStatus == 1 && resets == 1 && d.LinkMode == 8);

    /* TX: a full ring with frames queued gets GNP again on every attempt; a queued frame needs no extra one. */
    SmapDriverData.SmapIsInitialized = 1;
    SmapDriverData.NumPacketsInTx = 3;
    tx_calls = 0;
    tx_full_calls = 4;
    gnp = 0;
    delayed_us = 0;
    assert(smap_transmit(NULL, 0, NULL, 0) == 0 && tx_calls == 5 && gnp == 4 && !sema_held && delayed_us == 400);
    tx_calls = 0;
    tx_full_calls = 0;
    gnp = 0;
    assert(smap_transmit(NULL, 0, NULL, 0) == 0 && tx_calls == 1 && gnp == 0);

    /* Nothing queued (no room for this frame in the buffer alone): no GNP, nothing to send. */
    SmapDriverData.NumPacketsInTx = 0;
    tx_calls = 0;
    tx_full_calls = 2;
    gnp = 0;
    assert(smap_transmit(NULL, 0, NULL, 0) == 0 && tx_calls == 3 && gnp == 0);

    /* The link never came up: fail after two seconds, as before. */
    SmapDriverData.SmapIsInitialized = 0;
    tx_calls = 0;
    delayed_us = 0;
    assert(smap_transmit(NULL, 0, NULL, 0) == -1 && tx_calls == 0 && delayed_us == 2000 * 1000);

    puts("PASS: udpfs_smap keeps a negotiated link (no PHY reset), renegotiates anything else, and re-kicks GNP on a full TX ring");
    return 0;
}
'''

source = (HARNESS.replace("@LINK@", function(smap, "static int LinkIsNegotiated("))
          .replace("@PHY@", phy)
          .replace("@TRANSMIT@", function(xfer, "int smap_transmit(")))

with tempfile.TemporaryDirectory(prefix="udpfs-smap-link-") as temp:
    c = Path(temp) / "test.c"
    exe = Path(temp) / "test"
    c.write_text(source)
    subprocess.run(["cc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-label",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=20)
