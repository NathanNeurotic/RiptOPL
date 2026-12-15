"""Network Connectivity Off, then Date and Time > Set from Internet or Check for Updates: no restart prompt.

Both tools raise the menu's TCP/IP stack through ethLoadInitModules() (src/sources/ethsupport.cpp), which
makes it resident for SMB (or NFS). The next Save Settings compared the saved OFF with that resident SMB and
asked for a restart that nothing needs: with Connectivity Off no games list starts, and the Network tab is
already hidden without one.

src/sources/netsupport.cpp and ethLoadInitModules are compiled whole against a scripted adapter, together with
guiGetResidentNetProtocol and guiNetProtocolNeedsRestart from src/ui/guisettings.cpp:

- Off + Set from Internet, Off + Check for Updates: no restart prompt;
- the stack those tools leave behind still holds the adapter: UDPBD and UDPFS picked afterwards still prompt;
- a saved SMB <-> UDPBD change still prompts, both ways, and so does a changed SMB dialect;
- UDPBD or UDPFS resident with Connectivity Off still prompts, as before (their drivers keep the adapter).

The two tools are pinned to that load path in src/sources/nettime.cpp and src/ui/selfupdate.cpp.
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def read(rel):
    return (ROOT / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 3]


def run(name, source):
    with tempfile.TemporaryDirectory() as tmp:
        cpp, exe = Path(tmp) / (name + '.cpp'), Path(tmp) / name
        cpp.write_text(source, encoding='utf-8')
        result = subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-Wno-unused-function',
                                 '-Wno-unused-variable', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', str(cpp),
                                 '-o', str(exe)],
                                capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError('Host test compile failed: ' + result.stderr.replace('\n', ' | ')[:6000])
        subprocess.run([str(exe)], check=True, timeout=20)


# The two tools reach the stack through ethLoadInitModules, the call modelled below.
nettime = function(read('src/sources/nettime.cpp'), 'int netTimeFetch(int t[6])')
update = function(read('src/ui/selfupdate.cpp'), 'static int suNetworkUp(void)')
for name, body in (('netTimeFetch', nettime), ('suNetworkUp', update)):
    assert 'ethLoadInitModules()' in body, name + ' no longer raises the stack through ethLoadInitModules'

header = read('include/netsupport.h')
source = re.sub(r'^#include .*\n', '', read('src/sources/netsupport.cpp'), flags=re.M)
eth = read('src/sources/ethsupport.cpp')
gui = read('src/ui/guisettings.cpp')

HARNESS = r'''
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
#define LOG(...) ((void)0)
#define LITE_HAS_TCPIP 1
enum { NET_PROTO_OFF, NET_PROTO_SMB, NET_PROTO_UDPFS, NET_PROTO_UDPFSBD, NET_PROTO_UDPBD, NET_PROTO_HTTP, NET_PROTO_NFS };
enum { ERROR_ETH_MODULE_NETIF_FAILURE = 300, ERROR_ETH_LINK_FAIL, ERROR_ETH_DHCP_FAIL };
static int gNetworkStartup = 77;

/* The saved settings: a fixed address. */
static int gETHOpMode, ps2_ip_use_dhcp;
static int ps2_ip[4] = {192, 168, 1, 10}, ps2_netmask[4] = {255, 255, 255, 0}, ps2_gateway[4] = {192, 168, 1, 1}, ps2_dns[4] = {192, 168, 1, 1};

/* lwIP's address helpers. */
struct ip4_addr { u32 addr; };
#define IP4_ADDR(p, a, b, c, d) ((p)->addr = (u32)(a) | (u32)(b) << 8 | (u32)(c) << 16 | (u32)(d) << 24)
#define ip4_addr_set_zero(p)    ((p)->addr = 0)
#define ip4_addr_isany_val(a)   ((a).addr == 0)
#define ip_addr_set(to, from)   ((to)->addr = (from)->addr)
#define ip_addr_cmp(a, b)       ((a)->addr == (b)->addr)
#define ip4_addr1(p) ((p)->addr & 0xFF)
#define ip4_addr2(p) ((p)->addr >> 8 & 0xFF)
#define ip4_addr3(p) ((p)->addr >> 16 & 0xFF)
#define ip4_addr4(p) ((p)->addr >> 24)

/* Semaphores: one lock at a time is enough here. */
struct ee_sema_t { int option, attr, init_count, max_count; };
static int count = 1, waits, created = 4;
static int sbCreateSemaphore() { count = 1; return ++created; }
static int CreateSema(ee_sema_t *) { return 100; }
static int DeleteSema(int) { return 0; }
static int WaitSema(int id) { waits++; if (id != 100) count--; return id; }
static int PollSema(int id) { if (count <= 0) return -1; count--; return id; }
static int SignalSema(int id) { count++; return id; }
static void iSignalSema(int) {}
static int rmGetHsync() { return 15; }
static int SetAlarm(int, void (*)(s32, u16, void *), void *) { return 1; }
static void DelayThread(int) {}

/* The adapter and the IOP side of the stack. */
#define NETMAN_NETIF_IOCTL_GET_LINK_STATUS 1
#define NETMAN_NETIF_ETH_LINK_STATE_UP 1
enum { NETMAN_NETIF_ETH_LINK_MODE_AUTO, NETMAN_NETIF_ETH_LINK_MODE_100M_FDX, NETMAN_NETIF_ETH_LINK_MODE_100M_HDX, NETMAN_NETIF_ETH_LINK_MODE_10M_FDX, NETMAN_NETIF_ETH_LINK_MODE_10M_HDX };
enum { ETH_OP_MODE_AUTO, ETH_OP_MODE_100M_FDX, ETH_OP_MODE_100M_HDX, ETH_OP_MODE_10M_FDX, ETH_OP_MODE_10M_HDX };
static int link = 1, linkModes, linkDropsOnMode;
static int NetManIoctl(int, void *, int, void *, int) { return link; }
static int NetManSetLinkMode(int) { linkModes++; if (linkDropsOnMode) link = 0; return 0; }
static int NetManInit() { return 0; }
static void NetManDeinit() {}
static int HttpInit() { return 0; }
static void HttpDeinit() {}
static int HttpIsInitialized() { return 1; }
static void nbnsDeinit() {}
static int udpbd, udpfs, dev9;
static int bdmIsUDPBDLoaded() { return udpbd; }
static int udpfsGetModulesLoaded() { return udpfs; }
static int sysInitDev9() { dev9++; return 1; }
static void sysShutdownDev9() { dev9--; }
static int netman_irx, smsutils_irx, smap_irx, ps2ip_irx, ps2ips_irx, httpclient_irx;
static int size_netman_irx, size_smsutils_irx, size_smap_irx, size_ps2ip_irx, size_ps2ips_irx, size_httpclient_irx;
static int loaded;
static void *failing;
static int sysLoadModuleBuffer(void *module, int, int, void *) { if (module == failing) return -1; loaded++; return 0; }

enum { DHCP_STATE_OFF = 0, DHCP_STATE_SELECTING = 6, DHCP_STATE_BOUND = 10 };
struct t_ip_info { struct ip4_addr ipaddr, netmask, gw; int dhcp_enabled, dhcp_status; };
static t_ip_info live;
static struct ip4_addr liveDns;
static int rpcReady, rpcs, applied, leaseIn;
static int ps2ip_init() { rpcReady = 1; live = {}; IP4_ADDR(&live.ipaddr, 192, 168, 0, 80); return 0; } /* ps2ip's own start-up address */
static void ps2ip_deinit() { rpcReady = 0; }
static int ps2ip_getconfig(const char *, t_ip_info *info)
{
    assert(rpcReady);
    rpcs++;
    if (live.dhcp_enabled && live.dhcp_status != DHCP_STATE_BOUND && leaseIn > 0 && --leaseIn == 0) {
        IP4_ADDR(&live.ipaddr, 10, 0, 0, 23);
        live.dhcp_status = DHCP_STATE_BOUND;
    }
    *info = live;
    return 1;
}
static int ps2ip_setconfig(const t_ip_info *info)
{
    assert(rpcReady);
    applied++;
    live = *info;
    live.dhcp_status = live.dhcp_enabled ? DHCP_STATE_SELECTING : DHCP_STATE_OFF;
    return 1;
}
static const struct ip4_addr *dns_getserver(u8) { return &liveDns; }
static void dns_setserver(u8, const struct ip4_addr *dns) { liveDns = *dns; }
'''
MAIN = r'''
enum { NET_BOOT_UDPBD, NET_BOOT_UDPFS };
static int gNetworkProtocol = NET_PROTO_OFF, gSMBDialect, requestedDialect = -1, udpfsbd;
int ethLoadInitModules(int waitSeconds = 30);
static int ethGetRequestedSmbDialect() { return requestedDialect; }
static int bdmGetLoadedNetProtocol() { return udpfsbd ? NET_BOOT_UDPFS : NET_BOOT_UDPBD; }
''' + function(eth, 'int ethLoadInitModules(int waitSeconds)') + function(eth, 'int ethGetModulesLoaded(void)') + \
    function(gui, 'static int guiGetResidentNetProtocol(void)') + function(gui, 'int guiNetProtocolNeedsRestart(void)') + r'''
static void restart()
{
    netDeinitModules(NULL);
    gNetworkProtocol = NET_PROTO_OFF;
    gNetworkStartup = 77;
    gETHOpMode = ETH_OP_MODE_AUTO;
    ps2_ip_use_dhcp = 0;
    link = 1;
    linkModes = linkDropsOnMode = udpbd = udpfs = udpfsbd = dev9 = loaded = rpcs = applied = leaseIn = waits = 0;
    requestedDialect = -1;
    failing = NULL;
    liveDns = {};
}
static int saves(int protocol) { gNetworkProtocol = protocol; return guiNetProtocolNeedsRestart(); }

int main()
{
    /* Connectivity Off, nothing loaded: nothing to restart for. */
    restart();
    assert(!saves(NET_PROTO_OFF));

    /* Off + Date and Time > Set from Internet (netTimeFetch), then Save Settings. */
    restart();
    assert(ethLoadInitModules() == 0 && netGetModulesLoaded() == 1);
    assert(!saves(NET_PROTO_OFF));

    /* Off + Check for Updates (suNetworkUp), then Save Settings; and both tools in one session. */
    restart();
    assert(ethLoadInitModules() == 0 && !saves(NET_PROTO_OFF));
    assert(ethLoadInitModules() == 0 && !saves(NET_PROTO_OFF) && loaded == 6);

    /* The stack they left still holds the adapter: UDPBD or UDPFS picked now waits for a restart. */
    for (int protocol : {NET_PROTO_UDPBD, NET_PROTO_UDPFS, NET_PROTO_UDPFSBD})
        assert(saves(protocol));
    assert(!saves(NET_PROTO_SMB));
    assert(!saves(NET_PROTO_OFF)); /* and turned Off again before saving */

    /* A saved SMB <-> UDPBD change still prompts. */
    restart();
    gNetworkProtocol = NET_PROTO_SMB;
    assert(ethLoadInitModules() == 0 && netGetResidentProtocol() == NET_PROTO_SMB);
    assert(!saves(NET_PROTO_SMB) && saves(NET_PROTO_UDPBD));
    restart();
    udpbd = 1;
    assert(!saves(NET_PROTO_UDPBD) && saves(NET_PROTO_SMB));
    /* UDPBD or UDPFS resident and Connectivity Off: their drivers keep the adapter, as before. */
    assert(saves(NET_PROTO_OFF));
    restart();
    udpfs = 1;
    assert(!saves(NET_PROTO_UDPFS) && saves(NET_PROTO_SMB) && saves(NET_PROTO_OFF));

    /* A changed SMB dialect on a live SMB stack still prompts. */
    restart();
    gNetworkProtocol = NET_PROTO_SMB;
    assert(ethLoadInitModules() == 0);
    requestedDialect = 1;
    gSMBDialect = 0;
    assert(saves(NET_PROTO_SMB));
    return 0;
}
'''

types = header[header.index('int netLoadInitModules('):header.index('extern NetSupport gNetSupport;')]
run('netofftools', HARNESS + types + source + MAIN)
print('PASS: Connectivity Off + Set from Internet / Check for Updates: no restart prompt; SMB <-> UDPBD/UDPFS still prompts')
