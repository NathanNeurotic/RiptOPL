"""Exercise the actual in-game PHY negotiation function with a simulated adapter.

Only the optional RA link policy may give up after its existing negotiation
attempts; required storage/debug networking retains its retry behavior.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
smap = (root / "modules/network/smap-ingame/smap.c").read_text()
start = smap.index("static int InitPHY(")
phy = smap[start:smap.index("\n}", start) + 2]
init = smap[smap.index("int smap_init("):]
preflight = init.index("if (OptionalRALink)")
assert preflight < init.index("SpdRegisterIntrHandler")
assert preflight < init.index("dev9RegisterPreDmaCb")
assert 'strcmp("-ra_optional", *argv)' in init
# The real tail of smap_init, from the optional preflight to its return, runs below.
tail = init[preflight:init.index("\n}", preflight) + 2]

harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
struct SmapDriverData { volatile u8 *emac3_regbase; int NetDevStopFlag, LinkStatus, LinkMode; };
static unsigned EnableAutoNegotiation, EnablePinStrapConfig, SmapConfiguration;
static int OptionalRALink, polls, delays, linkAfter, recovery, scenario;
#define DEBUG_PRINTF(...) ((void)0)
#define SMAP_DsPHYTER_BMCR 0
#define SMAP_DsPHYTER_BMSR 1
#define SMAP_DsPHYTER_PHYIDR1 2
#define SMAP_DsPHYTER_PHYIDR2 3
#define SMAP_DsPHYTER_ANAR 4
#define SMAP_DsPHYTER_ANLPAR 5
#define SMAP_DsPHYTER_FCSCR 6
#define SMAP_DsPHYTER_RECR 7
#define SMAP_DsPHYTER_10BTSCR 8
#define SMAP_DsPHYTER_PHYCTRL 9
#define SMAP_PHY_BMCR_RST 0x8000
#define SMAP_PHY_BMCR_ANEN 0x1000
#define SMAP_PHY_BMCR_RSAN 0x0200
#define SMAP_PHY_BMCR_10M 0
#define SMAP_PHY_BMCR_100M 0x2000
#define SMAP_PHY_BMCR_DUPM 0x0100
#define SMAP_PHY_BMSR_LINK 4
#define SMAP_PHY_BMSR_ANCP 0x20
#define SMAP_PHY_IDR1_VAL 0x2000
#define SMAP_PHY_IDR2_VAL 0x5c20
#define SMAP_PHY_IDR2_MSK 0xfff0
#define SMAP_PHY_IDR2_REV_MSK 0x000f
#define SMAP_R_EMAC3_MODE1 0
#define SMAP_E3_FDX_ENABLE 1
#define SMAP_E3_FLOWCTRL_ENABLE 2
#define SMAP_E3_ALLOW_PF 4
#define SMAP_EMAC3_GET32(reg) ((void)emac3_regbase, 0u)
#define SMAP_EMAC3_SET32(reg, value) ((void)emac3_regbase, (void)(value))
static void DelayThread(int us) { (void)us; assert(++delays < 500); }
static void _smap_write_phy(volatile u8 *r, unsigned addr, u16 value)
{ (void)r; (void)addr; (void)value; }
static u16 _smap_read_phy(volatile u8 *r, unsigned addr)
{
    (void)r;
    if (addr == SMAP_DsPHYTER_BMSR) {
        polls++;
        if (scenario == 2) return SMAP_PHY_BMSR_ANCP | SMAP_PHY_BMSR_LINK;
        return (linkAfter >= 0 && polls >= linkAfter) ? SMAP_PHY_BMSR_LINK : 0;
    }
    if (scenario == 2 && addr == SMAP_DsPHYTER_PHYIDR1) return SMAP_PHY_IDR1_VAL;
    if (scenario == 2 && addr == SMAP_DsPHYTER_PHYIDR2) return SMAP_PHY_IDR2_VAL | 1;
    if (scenario == 2 && addr == SMAP_DsPHYTER_RECR) { recovery++; return 1; }
    return 0;
}
static void RestartAutoNegotiation(volatile u8 *r, unsigned short bmsr)
{ (void)r; (void)bmsr; }
@PHY@
static struct SmapDriverData SmapDriverData;
static volatile u8 *emac3_regbase;
static int registered;
static int Dev9IntrCb(int flag) { return flag; }
static void Dev9PreDmaCbHandler(int bcr, int dir) { (void)bcr; (void)dir; }
static void Dev9PostDmaCbHandler(int bcr, int dir) { (void)bcr; (void)dir; }
static void SpdRegisterIntrHandler(int intr, int (*cb)(int)) { (void)intr; (void)cb; registered++; }
static void dev9RegisterPreDmaCb(int ctrl, void (*cb)(int, int)) { (void)ctrl; (void)cb; registered++; }
static void dev9RegisterPostDmaCb(int ctrl, void (*cb)(int, int)) { (void)ctrl; (void)cb; registered++; }
static int smap_init_tail(void)
{
@TAIL@
static void reset(int optional, int automatic, int after, int which)
{
    OptionalRALink=optional; EnableAutoNegotiation=automatic; EnablePinStrapConfig=0;
    SmapConfiguration=0x5e0; polls=delays=recovery=0; linkAfter=after; scenario=which;
}
int main(void)
{
    struct SmapDriverData d={0};
    reset(1,0,-1,0);
    assert(InitPHY(&d)<0 && d.LinkStatus==0 && polls==20);
    reset(1,0,8,0);
    assert(InitPHY(&d)==0 && d.LinkStatus==1);
    reset(0,0,25,0);
    assert(InitPHY(&d)==0 && d.LinkStatus==1 && polls>=25);
    reset(1,1,-1,0);
    assert(InitPHY(&d)<0 && d.LinkStatus==0 && delays<100);
    reset(1,1,1,2);
    assert(InitPHY(&d)<0 && d.LinkStatus==0 && recovery==4);
    reset(1,0,-1,0); registered=0; SmapDriverData=(struct SmapDriverData){0};
    assert(smap_init_tail()<0 && registered==0 && SmapDriverData.LinkStatus==0);
    reset(1,0,0,0); registered=0; SmapDriverData=(struct SmapDriverData){0}; SmapDriverData.NetDevStopFlag=1;
    assert(smap_init_tail()<0 && registered==0 && SmapDriverData.LinkStatus==0);
    reset(1,0,8,0); registered=0; SmapDriverData=(struct SmapDriverData){0};
    assert(smap_init_tail()==0 && registered==4 && SmapDriverData.LinkStatus==1);
    reset(0,0,-1,0); registered=0; SmapDriverData=(struct SmapDriverData){0};
    assert(smap_init_tail()==0 && registered==4 && polls==0);
    puts("PASS: bounded optional PHY waits; late required link still allowed; no callbacks after a failed optional preflight");
}
'''

with tempfile.TemporaryDirectory(prefix="ra-smap-phy-") as temp:
    c = Path(temp) / "test.c"
    exe = Path(temp) / "test"
    c.write_text(harness.replace("@PHY@", phy).replace("@TAIL@", tail))
    subprocess.run(["cc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
