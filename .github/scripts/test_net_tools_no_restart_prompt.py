"""With Connectivity off, Set from Internet and Check for Updates do not trigger the restart prompt.

Compiles the real NetSupport stack (src/sources/netsupport.cpp), netTimeFetch (src/sources/nettime.cpp),
suNetworkUp (src/ui/selfupdate.cpp), guiGetResidentNetProtocol / guiNetProtocolNeedsRestart
(src/ui/guisettings.cpp) and padMenuUp (src/sources/ranet.cpp) against host mocks and checks:
- Set from Internet and Check for Updates with Connectivity off bring up the TCP/IP stack for no
  protocol (NET_PROTO_OFF), so Save Settings does not offer a restart.
- Switching Connectivity to SMB, HTTP or NFS after either tool needs no restart, and the first
  games-list protocol claims the resident stack without reloading IRXs while restoring saved settings.
- Switching Connectivity to UDPBD, UDPFS or UDPFSBD after either tool still offers a restart.
- When a games-list protocol (SMB, HTTP, NFS) is already resident, neither tool clears or overwrites
  it, and protocol changes still offer a restart as before.
- RetroAchievements menu pad bring-up treats an unclaimed stack as not ready for clients so it claims
  the stack with the saved address instead of reusing a temporary DHCP lease.
"""
from pathlib import Path
import os
import re
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def read(rel):
    return (ROOT / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def function(source, signature):
    m = re.search(r'^' + re.escape(signature) + r'\s*\{', source, re.M)
    if m is None:
        sys.exit(f'FAIL: {signature} not found')
    return source[m.start():source.index('\n}', m.start())] + '\n}\n'


def run_cpp(name, code):
    with tempfile.TemporaryDirectory() as d:
        cpp, exe = Path(d) / (name + '.cpp'), Path(d) / name
        cpp.write_text(code, encoding='utf-8')
        cxx = shlex.split(os.environ.get('CXX', 'c++'))
        r = subprocess.run([*cxx, '-std=c++17', '-Wall', '-Wextra', '-Werror',
                            '-Wno-unused-function', '-Wno-unused-parameter', '-Wno-sign-compare',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined',
                            str(cpp), '-o', str(exe)], capture_output=True, text=True)
        if r.returncode:
            sys.exit(f'FAIL: {name} did not compile:\n{r.stderr[:4000]}')
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
        if r.returncode:
            sys.exit(f'FAIL: {name} failed (exit {r.returncode}):\n{r.stderr}{r.stdout}')


header = read('include/netsupport.h')
netsupport_src = read('src/sources/netsupport.cpp')
netsupport_body = netsupport_src[netsupport_src.index('NetSupport gNetSupport;'):]
nettime_src = read('src/sources/nettime.cpp')
selfupdate_src = read('src/ui/selfupdate.cpp')
guisettings_src = read('src/ui/guisettings.cpp')
ranet_src = read('src/sources/ranet.cpp')

net_decls = header[header.index('int netLoadInitModules('):header.index('extern NetSupport gNetSupport;')]

nettime_block = nettime_src[nettime_src.index('int netTimeNicBusy(void)'):]
if 'netTimeHosts' in nettime_block and 'netTimeHosts[]' not in nettime_block:
    nettime_block = 'static const char *const netTimeHosts[] = {"host.test"};\n' + nettime_block
su_net_up = function(selfupdate_src, 'static int suNetworkUp(void)')
gui_resident = function(guisettings_src, 'static int guiGetResidentNetProtocol(void)')
gui_needs_restart = function(guisettings_src, 'int guiNetProtocolNeedsRestart(void)')
ra_pad_up = function(ranet_src, 'static void padMenuUp(void)')

HARNESS = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;

#define LITE_HAS_TCPIP 1
#define LOG(...) ((void)0)

enum {
    NET_PROTO_OFF = 0,
    NET_PROTO_SMB = 1,
    NET_PROTO_UDPFS = 2,
    NET_PROTO_UDPFSBD = 3,
    NET_PROTO_UDPBD = 4,
    NET_PROTO_HTTP = 5,
    NET_PROTO_NFS = 6,
};
enum { NET_BOOT_UDPBD = 0, NET_BOOT_UDPFS = 1 };
enum { NET_ADAPTER_ETH = 0, NET_ADAPTER_USB_RNDIS = 1 };
enum { ETH_OP_MODE_AUTO = 0, ETH_OP_MODE_100M_FDX, ETH_OP_MODE_100M_HDX, ETH_OP_MODE_10M_FDX, ETH_OP_MODE_10M_HDX };
enum {
    ERROR_ETH_NOT_STARTED = -1,
    ERROR_ETH_MODULE_NETIF_FAILURE = 300,
    ERROR_ETH_LINK_FAIL = 301,
    ERROR_ETH_DHCP_FAIL = 302,
};
enum {
    NETMAN_NETIF_IOCTL_GET_LINK_STATUS = 1,
    NETMAN_NETIF_IOCTL_ETH_GET_LINK_MODE = 2,
    NETMAN_NETIF_IOCTL_ETH_SET_LINK_MODE = 3,
    NETMAN_NETIF_ETH_LINK_STATE_UP = 1,
    NETMAN_NETIF_ETH_LINK_MODE_AUTO = 0,
    NETMAN_NETIF_ETH_LINK_MODE_100M_FDX = 1,
    NETMAN_NETIF_ETH_LINK_MODE_100M_HDX = 2,
    NETMAN_NETIF_ETH_LINK_MODE_10M_FDX = 3,
    NETMAN_NETIF_ETH_LINK_MODE_10M_HDX = 4,
    NETMAN_NETIF_ETH_LINK_DISABLE_PAUSE = 0x100,
};
enum { DHCP_STATE_OFF = 0, DHCP_STATE_SELECTING = 1, DHCP_STATE_BOUND = 10 };
enum { NETTIME_OK = 0, NETTIME_ERR_NETBUSY = -1, NETTIME_ERR_NETWORK = -2, NETTIME_ERR_DNS = -3, NETTIME_ERR_SERVER = -4 };
enum { SU_OK = 0, SU_ERR_NETBUSY = 1, SU_ERR_NETWORK = 2 };

struct ip4_addr { u32 addr; };
typedef struct {
    char netif_name[4];
    struct ip4_addr ipaddr, netmask, gw;
    u32 dns_server;
    u32 dhcp_enabled;
    u32 dhcp_status;
    u8 hw_addr[8];
} t_ip_info;

static void IP4_ADDR(struct ip4_addr *ip, int a, int b, int c, int d)
{
    ip->addr = ((u32)a) | ((u32)b << 8) | ((u32)c << 16) | ((u32)d << 24);
}
static void ip4_addr_set_zero(struct ip4_addr *ip) { ip->addr = 0; }
static int ip4_addr_isany_val(struct ip4_addr ip) { return ip.addr == 0; }
static int ip_addr_cmp(const struct ip4_addr *a, const struct ip4_addr *b) { return a->addr == b->addr; }
static void ip_addr_set(struct ip4_addr *dst, const struct ip4_addr *src) { *dst = *src; }
static int ip4_addr1(const struct ip4_addr *ip) { return (int)(ip->addr & 0xff); }
static int ip4_addr2(const struct ip4_addr *ip) { return (int)((ip->addr >> 8) & 0xff); }
static int ip4_addr3(const struct ip4_addr *ip) { return (int)((ip->addr >> 16) & 0xff); }
static int ip4_addr4(const struct ip4_addr *ip) { return (int)((ip->addr >> 24) & 0xff); }

typedef struct { int attr, option, init_count, max_count; } ee_sema_t;
static int semaCount = 1;
static int sbCreateSemaphore() { semaCount = 1; return 1; }
static int CreateSema(ee_sema_t *) { return 2; }
static int DeleteSema(int) { return 0; }
static int WaitSema(int id) { if (id == 1) { assert(semaCount == 1); semaCount = 0; } return 0; }
static int PollSema(int id) { if (id == 1 && semaCount > 0) { semaCount--; return id; } return -1; }
static int SignalSema(int id) { if (id == 1) semaCount++; return 0; }
static int iSignalSema(int) { return 0; }
static int rmGetHsync() { return 1; }
static int SetAlarm(int, void (*cb)(s32, u16, void *), void *arg) { cb(0, 0, arg); return 0; }
static void DelayThread(int) {}

static int gNetworkProtocol = NET_PROTO_OFF;
static int gNetAdapter = NET_ADAPTER_ETH;
static int gNetworkStartup = ERROR_ETH_NOT_STARTED;
static int gETHOpMode = ETH_OP_MODE_AUTO;
static int gSMBDialect = 0;
static int ps2_ip_use_dhcp = 0;
static int ps2_ip[4] = {192, 168, 1, 10};
static int ps2_netmask[4] = {255, 255, 255, 0};
static int ps2_gateway[4] = {192, 168, 1, 1};
static int ps2_dns[4] = {192, 168, 1, 1};
static const int *udp_ip = ps2_ip, *udp_netmask = ps2_netmask, *udp_gateway = ps2_gateway;

static int udpbdLoaded = 0, udpfsLoaded = 0, dev9Up = 0, irxLoads = 0, httpReady = 1;
static int linkState = 1, linkMode = NETMAN_NETIF_ETH_LINK_MODE_AUTO;
static int rpcReady = 0, leaseTicks = 0, netTimeAskResult = 1;
static int netman_irx, smsutils_irx, smap_irx, usbrndis_irx, ps2ip_irx, ps2ips_irx, httpclient_irx;
static int size_netman_irx = 1, size_smsutils_irx = 1, size_smap_irx = 1, size_usbrndis_irx = 1;
static int size_ps2ip_irx = 1, size_ps2ips_irx = 1, size_httpclient_irx = 1;
static t_ip_info liveIp = {};
static struct ip4_addr liveDns = {};

static int bdmIsUDPBDLoaded() { return udpbdLoaded; }
static int udpfsServerIpNeedsRestart() { return 0; }
static int bdmUdpfsServerIpNeedsRestart() { return 0; }
static int udpNetIpTypeNeedsRestart() { return 0; }
static int bdmGetLoadedNetProtocol() { return NET_BOOT_UDPBD; }
static int udpfsGetModulesLoaded() { return udpfsLoaded; }
static int requestedSmbDialect = -1;
static int ethGetRequestedSmbDialect() { return requestedSmbDialect; }
static int ratlsNicBusy() { return udpbdLoaded || udpfsLoaded; }

static int sysInitDev9() { dev9Up = 1; return 1; }
static void sysShutdownDev9() { dev9Up = 0; }
static int sysLoadModuleBuffer(void *, int, int, const char *) { irxLoads++; return 1; }
static int NetManInit() { return 0; }
static void NetManDeinit() {}
static int NetManSetMainIF(const char *) { return 0; }
static int NetManSetLinkMode(int mode) { linkMode = mode; return 0; }
static int NetManIoctl(int cmd, void *in, int, void *out, int)
{
    if (cmd == NETMAN_NETIF_IOCTL_GET_LINK_STATUS)
        return linkState ? NETMAN_NETIF_ETH_LINK_STATE_UP : 0;
    if (cmd == NETMAN_NETIF_IOCTL_ETH_GET_LINK_MODE)
        return linkMode;
    if (cmd == NETMAN_NETIF_IOCTL_ETH_SET_LINK_MODE) {
        linkMode = *(int *)in;
        return 0;
    }
    return 0;
}
static int HttpInit() { return httpReady ? 0 : -1; }
static void HttpDeinit() {}
static int HttpIsInitialized() { return httpReady; }
static void nbnsDeinit() {}

static int ps2ipInitFail = 0;
static int ps2ip_init()
{
    if (ps2ipInitFail)
        return -1;
    rpcReady = 1;
    liveIp = {};
    IP4_ADDR(&liveIp.ipaddr, 192, 168, 0, 80);
    return 0;
}
static void ps2ip_deinit() { rpcReady = 0; }
static int ps2ip_getconfig(const char *, t_ip_info *info)
{
    assert(rpcReady);
    if (liveIp.dhcp_enabled && liveIp.dhcp_status != DHCP_STATE_BOUND) {
        if (leaseTicks > 0)
            leaseTicks--;
        if (leaseTicks == 0) {
            IP4_ADDR(&liveIp.ipaddr, 10, 0, 0, 42);
            liveIp.dhcp_status = DHCP_STATE_BOUND;
        }
    }
    *info = liveIp;
    return 1;
}
static int ps2ip_setconfig(const t_ip_info *info)
{
    assert(rpcReady);
    liveIp = *info;
    liveIp.dhcp_status = liveIp.dhcp_enabled ? DHCP_STATE_SELECTING : DHCP_STATE_OFF;
    return 1;
}
static const struct ip4_addr *dns_getserver(u8) { return &liveDns; }
static void dns_setserver(u8, const struct ip4_addr *dns) { liveDns = *dns; }

static int netTimeAsk(const char *, int t[6])
{
    if (netTimeAskResult > 0) {
        t[0] = 2026; t[1] = 12; t[2] = 15; t[3] = 12; t[4] = 0; t[5] = 0;
        return 1;
    }
    /* When simulating static DNS failure that recovers after DHCP lease: */
    if (netTimeAskResult == -99) {
        if (liveIp.dhcp_enabled) {
            t[0] = 2026; t[1] = 12; t[2] = 15; t[3] = 12; t[4] = 0; t[5] = 0;
            return 1;
        }
        return -1;
    }
    return netTimeAskResult;
}
'''

ETH_SHIMS = r'''
static int ethGetModulesLoaded(void) { return netGetModulesLoaded(); }
static int ethApplyConfig(void) { return netApplyConfig(); }
static int ethGetNetConfig(u8 *ip, u8 *nm, u8 *gw) { return netGetConfig(ip, nm, gw); }
static int ethLoadInitModules(int waitSeconds = 30)
{
    return netLoadInitModules(gNetworkProtocol == NET_PROTO_NFS ? NET_PROTO_NFS : NET_PROTO_SMB, waitSeconds);
}
'''

MAIN = r'''
static u32 ip4(int a, int b, int c, int d) { struct ip4_addr x; IP4_ADDR(&x, a, b, c, d); return x.addr; }

static void resetAll()
{
    netDeinitModules(NULL);
    netTimeForgetDhcp();
    gNetworkProtocol = NET_PROTO_OFF;
    gNetAdapter = NET_ADAPTER_ETH;
    gNetworkStartup = ERROR_ETH_NOT_STARTED;
    gETHOpMode = ETH_OP_MODE_AUTO;
    ps2_ip_use_dhcp = 0;
    udpbdLoaded = udpfsLoaded = dev9Up = irxLoads = 0;
    requestedSmbDialect = -1;
    gSMBDialect = 0;
    httpReady = 1;
    ps2ipInitFail = 0;
    linkState = 1;
    leaseTicks = 0;
    netTimeAskResult = 1;
    liveIp = {};
    liveDns = {};
}

static int needsRestartFor(int proto)
{
    gNetworkProtocol = proto;
    return guiNetProtocolNeedsRestart();
}

int main()
{
    int t[6] = {};

    /* 1. Set from Internet with Connectivity Off: Save Settings must NOT ask for a restart. */
    resetAll();
    assert(netTimeFetch(t) == NETTIME_OK);
    assert(netGetModulesLoaded() == 1);
    assert(netGetResidentProtocol() == NET_PROTO_OFF);
    assert(netGetTcpipReady() == 0);
    assert(needsRestartFor(NET_PROTO_OFF) == 0);
    for (int p : {NET_PROTO_SMB, NET_PROTO_HTTP, NET_PROTO_NFS})
        assert(needsRestartFor(p) == 0);
    for (int p : {NET_PROTO_UDPFS, NET_PROTO_UDPFSBD, NET_PROTO_UDPBD})
        assert(needsRestartFor(p) == 1);

    /* 2. Check for Updates with Connectivity Off: Save Settings must NOT ask for a restart. */
    resetAll();
    assert(suNetworkUp() == SU_OK);
    assert(netGetModulesLoaded() == 1);
    assert(netGetResidentProtocol() == NET_PROTO_OFF);
    assert(netGetTcpipReady() == 0);
    assert(needsRestartFor(NET_PROTO_OFF) == 0);
    for (int p : {NET_PROTO_SMB, NET_PROTO_HTTP, NET_PROTO_NFS})
        assert(needsRestartFor(p) == 0);
    for (int p : {NET_PROTO_UDPFS, NET_PROTO_UDPFSBD, NET_PROTO_UDPBD})
        assert(needsRestartFor(p) == 1);

    /* 3. Set from Internet falls back to DHCP; SMB then claims the stack without reloading IRXs
          and restores the saved static address. */
    resetAll();
    netTimeAskResult = -99; /* static DNS fails, DHCP succeeds */
    assert(netTimeFetch(t) == NETTIME_OK);
    assert(netTimeDhcpInUse() == 1);
    assert(liveIp.dhcp_enabled == 1 && liveIp.ipaddr.addr == ip4(10, 0, 0, 42));
    assert(netGetResidentProtocol() == NET_PROTO_OFF);
    assert(needsRestartFor(NET_PROTO_OFF) == 0);
    const int loadsBefore = irxLoads;
    assert(netLoadInitModules(NET_PROTO_SMB) == 0);
    assert(irxLoads == loadsBefore);
    assert(netGetResidentProtocol() == NET_PROTO_SMB);
    assert(netGetTcpipReady() == 1);
    assert(liveIp.dhcp_enabled == 0 && liveIp.ipaddr.addr == ip4(192, 168, 1, 10));
    /* Once SMB claimed the stack, switching to another active protocol MUST ask for a restart,
       while saving Connectivity Off needs no restart (Off starts no games list). */
    assert(needsRestartFor(NET_PROTO_SMB) == 0);
    assert(needsRestartFor(NET_PROTO_OFF) == 0);
    for (int p : {NET_PROTO_HTTP, NET_PROTO_NFS, NET_PROTO_UDPFS, NET_PROTO_UDPBD})
        assert(needsRestartFor(p) == 1);

    /* 4. Check for Updates then HTTP claims the unclaimed stack; a missing httpclient fails without claiming. */
    resetAll();
    httpReady = 0;
    assert(suNetworkUp() == SU_OK);
    assert(netGetResidentProtocol() == NET_PROTO_OFF);
    assert(netLoadInitModules(NET_PROTO_HTTP) < 0);
    assert(netGetResidentProtocol() == NET_PROTO_OFF);
    resetAll();
    httpReady = 1;
    assert(suNetworkUp() == SU_OK);
    assert(netLoadInitModules(NET_PROTO_HTTP) == 0);
    assert(netGetResidentProtocol() == NET_PROTO_HTTP);
    assert(netGetTcpipReady() == 1);

    /* 5. Already-resident games-list protocol (HTTP or SMB) stays resident across both tools. */
    resetAll();
    assert(netLoadInitModules(NET_PROTO_HTTP) == 0);
    assert(netGetResidentProtocol() == NET_PROTO_HTTP);
    assert(netTimeFetch(t) == NETTIME_OK);
    assert(netGetResidentProtocol() == NET_PROTO_HTTP);
    assert(suNetworkUp() == SU_OK);
    assert(netGetResidentProtocol() == NET_PROTO_HTTP);
    assert(needsRestartFor(NET_PROTO_HTTP) == 0);
    assert(needsRestartFor(NET_PROTO_OFF) == 0);
    assert(needsRestartFor(NET_PROTO_SMB) == 1);

    /* 6. RetroAchievements / NBD raising SMB while Connectivity is Off: saving Off asks for no restart,
          while UDPBD/UDPFS or an SMB dialect change still prompts. */
    resetAll();
    assert(ethLoadInitModules() == 0);
    assert(netGetResidentProtocol() == NET_PROTO_SMB);
    assert(needsRestartFor(NET_PROTO_OFF) == 0);
    assert(needsRestartFor(NET_PROTO_UDPBD) == 1);
    assert(needsRestartFor(NET_PROTO_UDPFS) == 1);
    requestedSmbDialect = 1;
    gSMBDialect = 2;
    assert(needsRestartFor(NET_PROTO_SMB) == 1);
    assert(needsRestartFor(NET_PROTO_OFF) == 0);

    /* 7. UDPBD or UDPFS resident and turned Off MUST still prompt (driver holds the adapter until reboot). */
    resetAll();
    udpbdLoaded = 1;
    assert(needsRestartFor(NET_PROTO_OFF) == 1);
    assert(needsRestartFor(NET_PROTO_SMB) == 1);
    assert(needsRestartFor(NET_PROTO_UDPBD) == 0);
    resetAll();
    udpfsLoaded = 1;
    assert(needsRestartFor(NET_PROTO_OFF) == 1);
    assert(needsRestartFor(NET_PROTO_SMB) == 1);
    assert(needsRestartFor(NET_PROTO_UDPFS) == 0);

    /* 8. Partial unclaimed stack (PS2IPS bind failed while Connectivity is Off): saving Off needs no
          restart, while selecting any active protocol (SMB, HTTP, NFS, UDPBD, UDPFS) MUST prompt. */
    resetAll();
    ps2ipInitFail = 1;
    assert(netTimeFetch(t) == NETTIME_ERR_NETWORK);
    assert(netGetModulesLoaded() == 1);
    assert(netGetResidentProtocol() == NET_PROTO_OFF);
    assert(netGetStackReady() == 0);
    assert(needsRestartFor(NET_PROTO_OFF) == 0);
    for (int p : {NET_PROTO_SMB, NET_PROTO_HTTP, NET_PROTO_NFS, NET_PROTO_UDPBD, NET_PROTO_UDPFS})
        assert(needsRestartFor(p) == 1);

    return 0;
}
'''

run_cpp('net_tools_restart',
        HARNESS + net_decls + netsupport_body + ETH_SHIMS +
        nettime_block + su_net_up + gui_resident + gui_needs_restart + MAIN)

# Also verify padMenuUp (src/sources/ranet.cpp) does not skip ethLoadInitModules on an unclaimed stack.
RA_HARNESS = r'''
#include <cassert>
#include <cstdint>
typedef uint8_t u8;
enum { RA_PAD_MENU_WAIT_S = 5 };
struct Ranet { static int nicReserved() { return 0; } };
static int gPadStop = 0, gPadNetUp = 0, gPadNetTried = 0;
static int loaded = 0, tcpipReady = 0, ethInits = 0, applyCalls = 0;
static int netGetModulesLoaded() { return loaded; }
static int netGetTcpipReady() { return tcpipReady; }
static int ethLoadInitModules(int) { ethInits++; tcpipReady = 1; return 0; }
static int netGetConfig(u8 *ip, u8 *nm, u8 *gw) { ip[0] = 10; ip[1] = 0; ip[2] = 0; ip[3] = 42; nm[0] = gw[0] = 0; return 0; }
static int netGetLinkUp() { return 1; }
static int netApplyConfig(int) { applyCalls++; return 0; }
''' + ra_pad_up + r'''
int main()
{
    /* Stack is loaded for no protocol (Set from Internet / Check for Updates): padMenuUp must claim it
       via ethLoadInitModules so the saved address is applied rather than reusing a temporary DHCP lease. */
    loaded = 1; tcpipReady = 0; gPadNetUp = 0; gPadNetTried = 0; ethInits = 0; applyCalls = 0;
    padMenuUp();
    assert(ethInits == 1 && gPadNetUp == 1 && gPadNetTried == 1);
    return 0;
}
'''

run_cpp('ra_pad_unclaimed', RA_HARNESS)
print('PASS: Set from Internet and Check for Updates leave the TCP/IP stack unclaimed when Connectivity is off')
