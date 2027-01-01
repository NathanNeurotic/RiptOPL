"""Execute the production ORBIT Neutrino RA handoff with deterministic filesystem/network failures.

Ported from the original's test_neutrino_ra.py. Additions: the runtime marker must match in full (the
original compared 26 of its 28 bytes, so "v1" also accepted "v12"), the flat layout (no config/ folder)
writes next to neutrino.elf, and the RA files land beside the cheats file.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hostmap  # noqa: F401,E402  (host::ui().warningId -> guiWarning(_l(...)))

root = Path(__file__).resolve().parents[2]
platform = (root / "src/platform/sysneutrino.cpp").read_text(encoding="utf-8")
sources = (root / "src/sources/supportbase.cpp").read_text(encoding="utf-8")


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}", start) + 2]


functions = "\n".join([function(platform, s) for s in (
    "static const char *sysLastPathSeparator(",
    "static int neutrinoArgHasActiveFlag(",
    "static int neutrinoArgActiveValue(",
    "static int sysNeutrinoCheatPath(",
    "static int sysNeutrinoCfgNameSafe(",
    "static int sysNeutrinoRADir(",
    "static int sysNeutrinoPathOnNetwork(",
    "static int sysNeutrinoRADirOnNetwork(",
    "int sysNeutrinoRARuntime(",
    "static int sysNeutrinoRAWrite(",
    "static bool sysNeutrinoHasConfig(",
    "int sysNeutrinoHandRA(",
)] + [function(sources, "void sbNeutrinoPrepareRA(")])
limit = re.search(r"^#define RA_ORBIT_SNAPSHOT_MAX .*$", sources, re.M).group(0)

harness = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include "modules/network/common/ra_watch.h"
#define NEUTRINO_CHEAT_CFG "riptopl-cheats"
#define RA_MODE_XERABORA 0
#define RA_MODE_CADUCEUS 1
#define _STR_RA_NEUTRINO_UNTRACKED 1
#define _STR_RA_NEUTRINO_HDL_UNTRACKED 2
#define LOG(...) ((void)0)
@LIMIT@
static char gNeutrinoArgs[256], sysNeutrinoCheatArg[24], sysNeutrinoCheatStartup[32];
static char sysNeutrinoRAArg[336], sysNeutrinoRAStartup[32];
static int sysNeutrinoRANetworkGame, sysNeutrinoRAHddGame;
static void (*netDownSet)(void);
static void ethDeinitModules(void){}
static void sysNeutrinoSetRANetDown(void (*f)(void)){netDownSet=f;}
static int gRATelemetry=1, gRAMode, gRAHostIp[4]={192,168,1,2}, ps2_ip[4]={192,168,1,10}, ps2_ip_use_dhcp;
static unsigned char udpLeaseIp[4];
static int udpHasLease;
static void udpNetGetActiveConfig(unsigned char ip[4], unsigned char mask[4], unsigned char gw[4]) {
    for (int i = 0; i < 4; i++) {
        if (ip) ip[i] = udpHasLease ? udpLeaseIp[i] : (unsigned char)ps2_ip[i];
        if (mask) mask[i] = 255;
        if (gw) gw[i] = 1;
    }
}
static int count=2, bytes=5, warning, networkCalls, writes, missingMarker, failWrite, failClose, flat;
static int nicBusy, sessionFail, noAtaNet, beta6; /* noAtaNet: the kit has no bsd-ata-net.toml. beta6: it has the dev9-*.toml of v1.9.0-beta6 instead */ /* a resident UDP transport; a Caduceus bridge reporting OFFLINE */
static const char *marker="RiptOPL ORBIT RA handoff v1\nORBIT credits\n";
static unsigned int entries[2]={RA_WATCH_PACK(0x100000,4),RA_WATCH_PACK(0x100004,1)};
static char cfg[2048], watch[128], tomlPath[512], wlPath[512];
static int watchLen;
static int fake_open(const char *path,int flags,...) {
    if (flags & O_WRONLY) {
        writes++;
        snprintf(strstr(path,".wl") ? wlPath : tomlPath, 512, "%s", path);
        return strstr(path,".wl") ? 3 : 4;
    }
    if (strstr(path,"ORBIT-RA.txt")) return missingMarker ? -1 : 1;
    if (flat && strstr(path,"system.toml")) return -1;
    if ((noAtaNet || beta6) && strstr(path,"bsd-ata-net.toml")) return -1;
    if (!beta6 && strstr(path,"dev9-share.toml")) return -1;
    return 2;
}
static int fake_read(int fd,void *out,int size) {
    (void)fd; int n=strlen(marker); if(n>size)n=size; memcpy(out,marker,n);return n;
}
static int fake_write(int fd,const void *in,int size) {
    if(failWrite)return size-1;
    if(fd==3) { assert(size<128); memcpy(watch,in,size);watchLen=size; }
    else { assert(size<2048);memcpy(cfg,in,size);cfg[size]=0; }
    return size;
}
static int fake_close(int fd) { return failClose && fd>=3 ? -1 : 0; }
static int fake_unlink(const char *path) { (void)path;return 0; }
#define open fake_open
#define read fake_read
#define write fake_write
#define close fake_close
#define unlink fake_unlink
static int sbReadWatchList(const char *prefix,const char *startup) { assert(prefix); return strcmp(startup,"SLUS_123.45") ? 0 : count; }
#define HASH "0123456789abcdef0123456789ABCDEF"
static const char *hash=HASH;
static const char *GetWatchHash(void){return hash;}
static int GetWatchCount(void){return count;}
static int GetWatchBytes(void){return bytes;}
static unsigned int *GetWatchList(void){return entries;}
static int raNetNicBusy(void){return nicBusy;}
/* The production raLaunchNetworkUp clears the list and shows its own notice on a failed session. */
static void raLaunchNetworkUp(void){networkCalls++; if(sessionFail) count=0;}
static int ethGetNetConfig(unsigned char *ip,unsigned char *mask,unsigned char *gateway) {
    (void)mask;(void)gateway;for(int i=0;i<4;i++)ip[i]=ps2_ip[i];return 0;
}
/* The link test is the only way a peer appears here: it verifies linkPeer (0 = no PC answered). */
static int linkTests;static unsigned int linkPeer,verifiedPeer;
static unsigned int raNetPeerIP(void){return verifiedPeer;}
/* The launch-time link test runs with the short first-contact wait, and only it does. */
static int quickContact;
static void raNetQuickFirstContact(int on){assert(quickContact!=on);quickContact=on;}
static int raNetTestLink(char *a,int an,char *b,int bn){(void)an;(void)bn;a[0]=b[0]=0;assert(quickContact);linkTests++;verifiedPeer=linkPeer;return linkPeer!=0;}
static const char *_l(int x){(void)x;return "untracked";}
static void guiWarning(const char *s,int seconds){(void)s;(void)seconds;warning++;}
@FUNCTIONS@
static void prepare(const char *driver,const char *args) {
    writes=networkCalls=warning=0;watchLen=0;
    sbNeutrinoPrepareRA("mmce1:/Games/","SLUS_123.45",driver,"mmce1:/neutrino/neutrino.elf",args);
    assert(!quickContact);
}
int main(void) {
    prepare("mmce", "-cfg=mine");
    assert(netDownSet==ethDeinitModules); /* the sources layer hands over the network shutdown */
    assert(sysNeutrinoRAArg[0]);assert(networkCalls==1 && writes==2 && !warning);
    assert(!strcmp(sysNeutrinoRAArg,"-ra=config/ript-ra.wl"));
    assert(!strcmp(wlPath,"mmce1:/neutrino/config/ript-ra.wl") && !strcmp(tomlPath,"mmce1:/neutrino/config/ript-ra.toml"));
    assert(strstr(cfg,"depends = [\"i_dev9_hidden\", \"mine\"]"));assert(strstr(cfg,"file = \"smap.irx\""));
    assert(strstr(cfg,"args = [\"ip=192.168.1.10\"]"));
    struct ra_watch_file h;memcpy(&h,watch,sizeof(h));
    assert(h.magic==RA_WATCH_MAGIC && h.version==RA_WATCH_VERSION && h.count==2 && h.bytes==5);
    assert(watchLen==(int)sizeof(h)+8 && !memcmp(watch+sizeof(h),entries,8));
    assert(!sysNeutrinoRANetworkGame);
    assert(strstr(cfg,"\"hash=" HASH "\""));
    prepare("udpfs", "");
    assert(sysNeutrinoRAArg[0] && networkCalls==0 && strstr(cfg,"depends = []") && sysNeutrinoRANetworkGame);
    assert(!strstr(cfg,"smap.irx") && !strstr(cfg,"ministack.irx") && strstr(cfg,"load_order = 30"));
    assert(strstr(cfg,"srv=192.168.1.2") && strstr(cfg,"me=192.168.1.10"));
    assert(strstr(cfg,"args = [\"srv=192.168.1.2\", \"me=192.168.1.10\", \"hash=" HASH "\"]"));
    assert(watchLen==(int)sizeof(h)+8 && !memcmp(watch+sizeof(h),entries,8));
    hash="";prepare("udpfs", "");
    assert(strstr(cfg,"args = [\"srv=192.168.1.2\", \"me=192.168.1.10\"]") && !strstr(cfg,"hash="));
    hash=HASH;gRAMode=RA_MODE_CADUCEUS;prepare("usb", "");
    assert(sysNeutrinoRAArg[0] && !strstr(cfg,"hash="));gRAMode=RA_MODE_XERABORA;
    prepare("udpfs", "-cfg=mine");assert(strstr(cfg,"depends = [\"mine\"]"));
    prepare("usb", "-cwd=mass1:/custom");
    assert(!strcmp(sysNeutrinoRAArg,"-ra=config/ript-ra.wl"));
    strcpy(sysNeutrinoCheatArg,"-cfg=riptopl-cheats");strcpy(sysNeutrinoCheatStartup,"SLUS_123.45");
    prepare("usb", "-cfg=mine");assert(strstr(cfg,"\"riptopl-cheats\""));
    /* Cheats written for another game are not this launch's: depend on the user's config instead. */
    strcpy(sysNeutrinoCheatStartup,"SLUS_999.99");
    prepare("usb", "-cfg=mine");assert(strstr(cfg,"\"mine\"") && !strstr(cfg,"riptopl-cheats"));
    sysNeutrinoCheatArg[0]=0;
    /* Flat layout: no config/system.toml, so Neutrino reads its configs beside neutrino.elf. */
    flat=1;writes=networkCalls=warning=0;
    sbNeutrinoPrepareRA("mmce1:/Games/","SLUS_123.45","usb","mass0:/neutrino.elf","");
    assert(!strcmp(sysNeutrinoRAArg,"-ra=ript-ra.wl") && !strcmp(wlPath,"mass0:/ript-ra.wl") && !strcmp(tomlPath,"mass0:/ript-ra.toml") && !warning);flat=0;
    bytes=RA_ORBIT_SNAPSHOT_MAX+1;prepare("usb", "");assert(!sysNeutrinoRAArg[0] && !writes && warning);
    bytes=RA_ORBIT_SNAPSHOT_MAX;prepare("usb", "");assert(sysNeutrinoRAArg[0] && !warning);bytes=5;
    /* A resident UDP transport owns the NIC: untracked with the notice, without raising the network. */
    nicBusy=1;prepare("usb", "");assert(!sysNeutrinoRAArg[0] && !writes && warning && !networkCalls);nicBusy=0;
    missingMarker=1;prepare("usb", "");assert(!sysNeutrinoRAArg[0] && !writes && warning);missingMarker=0;
    /* A game with no watch list launches quietly, even where the RA runtime is absent. */
    missingMarker=1;warning=0;sbNeutrinoPrepareRA("mmce1:/Games/","SLUS_999.99","usb","mmce1:/neutrino/neutrino.elf","");
    assert(!sysNeutrinoRAArg[0] && !warning);missingMarker=0;
    marker="not a supported runtime";prepare("usb", "");assert(!sysNeutrinoRAArg[0] && !writes && warning);
    marker="RiptOPL ORBIT RA handoff v12\n";prepare("usb", "");assert(!sysNeutrinoRAArg[0] && !writes && warning);
    marker="RiptOPL ORBIT RA handoff v1\n";prepare("usb", "");assert(sysNeutrinoRAArg[0]);
    /* UDPFS with DHCP hands over the menu's leased IP (no extra menu network start needed). */
    ps2_ip_use_dhcp=1;udpHasLease=1;udpLeaseIp[0]=192;udpLeaseIp[1]=168;udpLeaseIp[2]=0;udpLeaseIp[3]=42;
    prepare("udpfs", "");assert(sysNeutrinoRAArg[0] && writes && !networkCalls && !warning && strstr(cfg,"me=192.168.0.42"));
    udpHasLease=0;ps2_ip_use_dhcp=0;
    failWrite=1;prepare("usb", "");assert(!sysNeutrinoRAArg[0] && warning);failWrite=0;
    failClose=1;prepare("usb", "");assert(!sysNeutrinoRAArg[0] && warning);failClose=0;
    prepare("usb", "-cwd=hdd0:");assert(!sysNeutrinoRAArg[0] && !writes && warning);
    prepare("usb", "-cwd=mass0:\\neutrino");assert(!sysNeutrinoRAArg[0] && !writes && warning);
    prepare("usb", "-cfg=bad\"name");assert(!sysNeutrinoRAArg[0] && warning);
    prepare("usb", "-cfg=ript-ra");assert(!sysNeutrinoRAArg[0] && warning);
    gRAHostIp[0]=0;gRAHostIp[1]=0;gRAHostIp[2]=0;gRAHostIp[3]=0;
    /* No companion IP and no PC found this boot (Auto Loading): the link test runs; no answer is untracked. */
    linkTests=0;prepare("udpfs", "");assert(!sysNeutrinoRAArg[0] && warning && linkTests==1);
    /* The link test finds the PC: tracked, sent to the PC that answered. */
    linkPeer=0x0501A8C0;linkTests=0;prepare("usb", "");
    assert(sysNeutrinoRAArg[0] && !warning && linkTests==1 && strstr(cfg,"srv=192.168.1.5"));
    /* A PC already verified this boot is used as it is. */
    linkTests=0;prepare("usb", "");assert(sysNeutrinoRAArg[0] && linkTests==0);linkPeer=verifiedPeer=0;
    gRAHostIp[0]=127;prepare("udpfs", "");assert(!sysNeutrinoRAArg[0] && warning);
    gRAHostIp[0]=224;prepare("udpfs", "");assert(!sysNeutrinoRAArg[0] && warning);
    gRAHostIp[0]=192;gRAHostIp[1]=168;gRAHostIp[2]=1;gRAHostIp[3]=2;
    ps2_ip[0]=0;ps2_ip[1]=0;ps2_ip[2]=0;ps2_ip[3]=0;
    prepare("udpfs", "");assert(!sysNeutrinoRAArg[0] && warning);
    ps2_ip[0]=192;ps2_ip[1]=168;ps2_ip[2]=1;ps2_ip[3]=10;
    gRATelemetry=0;prepare("usb", "");assert(!sysNeutrinoRAArg[0] && !writes && !warning && !networkCalls);gRATelemetry=1;
    gRAMode=RA_MODE_CADUCEUS;prepare("usb", "");
    assert(sysNeutrinoRAArg[0] && networkCalls==1 && writes==2 && !warning);
    assert(strstr(cfg,"srv=192.168.1.2") && strstr(cfg,"raagent.irx"));
    prepare("udpfs", "");assert(sysNeutrinoRAArg[0] && networkCalls==0);
    sessionFail=1;prepare("usb", "");
    assert(!sysNeutrinoRAArg[0] && !writes && !warning); /* raLaunchNetworkUp already gave the notice */
    sessionFail=0;count=2;
    gRAMode=2;prepare("usb", "");assert(!sysNeutrinoRAArg[0] && !writes && !warning); /* unknown mode */
    /* The pre-handoff network shutdown is skipped while Neutrino's own files come over the network. */
    assert(!sysNeutrinoRADirOnNetwork("mass0:/neutrino/neutrino.elf",""));
    assert(!sysNeutrinoRADirOnNetwork("pfs0:/neutrino/neutrino.elf",""));
    assert(sysNeutrinoRADirOnNetwork("smb0:/neutrino/neutrino.elf",""));
    assert(sysNeutrinoRADirOnNetwork("nfs:/neutrino/neutrino.elf",""));
    assert(sysNeutrinoRADirOnNetwork("udpfs:/neutrino/neutrino.elf",""));
    assert(sysNeutrinoRADirOnNetwork("mass0:/neutrino/neutrino.elf","-cwd=smb0:/n"));
    /* A network-hosted neutrino.elf with a local -cwd: the handoff still loads the ELF over the network. */
    assert(sysNeutrinoRADirOnNetwork("smb0:/neutrino/neutrino.elf","-cwd=mass0:/neutrino"));
    assert(sysNeutrinoRADirOnNetwork("udpfs:/neutrino.elf","-cwd=mass0:/neutrino"));
    assert(sysNeutrinoRADirOnNetwork("neutrino.elf",""));
    gRAMode=RA_MODE_XERABORA;count=2;
    /* No achievements through Neutrino for HD Loader games (NULD parity), SMB and NFS, with their own notice. */
    static const char *const untracked[] = {"apa", "smb", "nfs"};
    for (const char *driver : untracked) {
        prepare(driver, "");assert(!sysNeutrinoRAArg[0] && !writes && !networkCalls && warning==1);
    }
    /* HDD (exFAT on ata): Neutrino's HDD-plus-network DEV9 and the game's network drivers faked. */
    prepare("ata", "");
    assert(sysNeutrinoRAArg[0] && sysNeutrinoRAHddGame && !warning && strstr(cfg,"depends = [\"i_dev9_ns\"]"));
    assert(!strstr(cfg,"i_dev9_hidden") && strstr(cfg,"file = \"SMAP.IRX\"") && strstr(cfg,"file = \"ENT_SMAP.IRX\""));
    assert(strstr(cfg,"file = \"smap.irx\"") && strstr(cfg,"raagent.irx"));
    prepare("ata", "-cfg=mine");assert(strstr(cfg,"depends = [\"i_dev9_ns\", \"mine\"]"));
    /* A kit without bsd-ata-net.toml keeps the hidden DEV9 and -bsd=ata, as before. */
    noAtaNet=1;prepare("ata", "");assert(sysNeutrinoRAArg[0] && !sysNeutrinoRAHddGame && !warning && strstr(cfg,"\"i_dev9_hidden\"") && !strstr(cfg,"[[fake]]"));noAtaNet=0;
    /* The user's own -bsd= comes after ours and wins, so its DEV9 stays. */
    prepare("ata", "-bsd=ata");assert(sysNeutrinoRAArg[0] && !sysNeutrinoRAHddGame && strstr(cfg,"\"i_dev9_hidden\"") && !strstr(cfg,"[[fake]]"));
    snprintf(gNeutrinoArgs,sizeof(gNeutrinoArgs),"-bsd=ata");prepare("ata", "");assert(sysNeutrinoRAArg[0] && !sysNeutrinoRAHddGame);gNeutrinoArgs[0]=0;
    /* A virtual hard drive: the game may see the DEV9 it needs for it. Not when it runs from the real drive. */
    prepare("usb", "-ata0=HDD/hdd0.img");assert(sysNeutrinoRAArg[0] && !sysNeutrinoRAHddGame && strstr(cfg,"depends = [\"i_dev9_ns\"]") && strstr(cfg,"file = \"ENT_SMAP.IRX\""));
    prepare("usb", "-ata0=no");assert(strstr(cfg,"\"i_dev9_hidden\"") && !strstr(cfg,"[[fake]]"));
    noAtaNet=1;prepare("ata", "-ata0=HDD/hdd0.img");assert(strstr(cfg,"\"i_dev9_hidden\"") && !strstr(cfg,"[[fake]]"));noAtaNet=0;
    /* Neutrino v1.9.0-beta6: its own names, and it chooses the DEV9 of an HDD game itself. The game's network drivers stay faked. */
    beta6=1;prepare("ata", "");
    assert(sysNeutrinoRAArg[0] && !sysNeutrinoRAHddGame && !warning && strstr(cfg,"depends = []") && !strstr(cfg,"dev9"));
    assert(strstr(cfg,"file = \"SMAP.IRX\"") && strstr(cfg,"file = \"ENT_SMAP.IRX\"") && strstr(cfg,"file = \"smap.irx\""));
    prepare("ata", "-bsd=ata -cfg=mine");assert(strstr(cfg,"depends = [\"mine\"]") && strstr(cfg,"file = \"SMAP.IRX\""));
    prepare("usb", "");assert(strstr(cfg,"depends = [\"dev9-hide\"]") && !strstr(cfg,"[[fake]]"));
    prepare("usb", "-ata0=HDD/hdd0.img -cfg=mine");assert(strstr(cfg,"depends = [\"dev9-share\", \"mine\"]") && strstr(cfg,"file = \"ENT_SMAP.IRX\""));
    prepare("udpfs", "");assert(strstr(cfg,"depends = []") && !strstr(cfg,"dev9"));beta6=0;
    /* Every other device keeps the hidden DEV9, as before. */
    prepare("usb", "");assert(sysNeutrinoRAArg[0] && !sysNeutrinoRAHddGame && strstr(cfg,"\"i_dev9_hidden\"") && !strstr(cfg,"[[fake]]"));
    puts("ORBIT handoff: device paths, network ownership, config/cheats, watch limits and failures passed");
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    c = Path(tmp) / "handoff.cpp"
    exe = Path(tmp) / "handoff.exe"
    c.write_text(harness.replace("@FUNCTIONS@", functions).replace("@LIMIT@", limit))
    result = subprocess.run(["g++", "-x", "c++", "-Wall", "-Werror", "-Wno-unused-function", "-I", str(root), str(c), "-o", str(exe)],
                            capture_output=True, text=True)
    assert result.returncode == 0, result.stderr
    subprocess.run([str(exe)], check=True)

for name in ("bdmlaunch.cpp", "mmcesupport.cpp", "hddsupport.cpp", "udpfssupport.cpp", "ethsupport.cpp"):
    leg = (root / "src/sources" / name).read_text(encoding="utf-8")
    call = leg.index("sbNeutrinoPrepareRA(")
    assert leg.rfind("#ifdef RETROACHIEVEMENTS", 0, call) > leg.rfind("#endif", 0, call), name
    assert call < leg.index("sysNeutrinoArgsPreflight(") < leg.index("sysLaunchNeutrino("), name
print("PASS: every launch leg prepares RA before argument-budget validation and teardown")

# NULD parity (launcher.c launch(): ra_prepare, net_down(), then the loader): an RA launch releases the
# menu's network stack right before the keep-IOP handoff; a launch without RA is untouched.
launch = function(platform, "static int sysRunNeutrinoLaunch(")
handoff = launch.index("sysLoadELFKeepIOP(neutrinoPath")
down = launch.rfind("sysNeutrinoRANetDown();", 0, handoff)
assert down > launch.index("if (checkOnly)"), "network shutdown must run only on the real launch"
gate = launch.rfind("#ifdef RETROACHIEVEMENTS", 0, down)
assert gate > launch.rfind("#endif", 0, down), "network shutdown must be RA-only"
cond = launch[gate:down]
for need in ("sysNeutrinoRANetDown != NULL", "sysNeutrinoRAArg[0]", "sysNeutrinoRAStartup", "!sysNeutrinoRANetworkGame",
             "!sysNeutrinoRADirOnNetwork("):
    assert need in cond, need
assert "sysShutdownDev9(" not in launch[gate:handoff]
assert "ethDeinitModules" not in platform, "the platform layer must not name the sources-layer network stack"
print("PASS: RA launches release the menu network before the Neutrino handoff (NULD parity); others unchanged")

# An RA launch of an HDD (ata) game asks Neutrino for its HDD-plus-network driver set; nothing else changes.
cut = launch.index('snprintf(bsd, sizeof(bsd), "-bsd=%s", deviceName);')
ra_bsd = launch[cut:launch.index("argv[argc++] = bsd;", cut)]
for need in ("#ifdef RETROACHIEVEMENTS", "sysNeutrinoRAHddGame", "sysNeutrinoRAStartup", '!strcmp(deviceName, "ata")', '"-bsd=ata-net"'):
    assert need in ra_bsd, need
print("PASS: HD Loader games stay untracked; HDD games use bsd-ata-net with RA (NULD and Neutrino parity)")

# Run the actual polling loop with a mock mailbox and transport. A restarted companion
# loses its previous mapping while the paused game keeps the same snapshot.
agent = (root / "third_party/orbit-neutrino/raagent/main.c").read_text()
program = r'''
#include <assert.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "modules/network/common/ra_snap.h"
#define HASH "0123456789abcdef0123456789ABCDEF"
#define CLIENT_PORT 18194
#define AGENT_PORT 18195
#define AGENT_BYTES 1216
static char image_hash[RA_HASH_LEN+1], me[16];
static uint32_t rx, note_n, mbox, torn;
static unsigned char snap[RA_SNAP_TOTAL_FOR(AGENT_BYTES)] __attribute__((aligned(64))), stage[AGENT_BYTES];
static int answered, polls, announcements, snapshots;
static jmp_buf done;
#define udp_packet_init(...) ((void)0)
static void mbox_write(void) {}
static void send_text(const char *t) {
    if (!strncmp(t,"RAP1 ",5)) { answered=1; return; }
    assert(!strcmp(t,"RAI1 SLUS_123.45 " HASH));
    assert(polls==2+250*announcements);
    if (++announcements == 1) {
        /* Simulate EE DMA replacing the live frame during the first blocking send. */
        struct ra_snap *live=(struct ra_snap *)snap;
        live->seq=2; live->bytes=AGENT_BYTES+1;
        strcpy(live->game_id,"SLES_567.89");
        snap[RA_SNAP_HDR]=99;
    }
}
static void send_snapshot(const struct ra_snap *s, uint32_t nb) {
    assert(s->seq==1 && nb==1 && announcements==1);
    assert(!strcmp(s->game_id,"SLUS_123.45") && s->bytes==1 && stage[0]==42);
    snapshots++;
}
static void DelayThread(int us) {
    assert(us==4000);
    if (++polls==2) *(uint32_t *)(snap+RA_SNAP_TRAILER_OFF(1))=1;
    /* The second announcement falls on an oversize frame, the third on
       a torn frame and the fourth on an unchanged, paused frame. */
    struct ra_snap *live=(struct ra_snap *)snap;
    if (polls==502) live->bytes=1;
    if (polls==503) live->seq=1;
    if (polls==753) longjmp(done,1);
}
@FUNCTIONS@
int main(void) {
    struct ra_snap *s=(struct ra_snap *)snap;
    s->magic=RA_SNAP_MAGIC; s->seq=1; s->bytes=1;
    strcpy(s->game_id,"SLUS_123.45");
    snap[RA_SNAP_HDR]=42;
    identify(s,0);
    set_hash(HASH "0"); assert(!image_hash[0]);
    set_hash("bad"); assert(!image_hash[0]);
    set_hash("x123456789abcdef0123456789ABCDEF"); assert(!image_hash[0]);
    set_hash(HASH);
    if (!setjmp(done)) agent_thread(NULL);
    assert(torn==2 && snapshots==1 && announcements==4);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "agent"
    body = "\n".join(function(agent, "static void " + name + "(")
                     for name in ("set_hash", "identify", "agent_thread"))
    subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-I", str(root), "-x", "c", "-", "-o", str(exe)],
                   input=program.replace("@FUNCTIONS@", body), text=True, check=True)
    subprocess.run([str(exe)], check=True, timeout=5)
print("PASS: Neutrino snapshots survive concurrent DMA and identity repeats across oversize, torn and paused frames")
