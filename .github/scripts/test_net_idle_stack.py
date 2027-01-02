"""The menu's TCP/IP stack brought up for no protocol (Date and Time > Set at Startup).

src/sources/netsupport.cpp is compiled whole against a scripted adapter. The stack must hold the adapter against
UDPBD and UDPFS like any other, but belong to no games list until one asks for it: SMB, HTTP, NFS and the
RetroAchievements client then take it over with the saved address. netPollConfig, which puts an idle stack on
the network, never waits, never touches the games list's status and never changes a saved setting.
guisettings.cpp: such a stack asks for a restart only when UDPBD or UDPFS is picked.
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
                                 '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', str(cpp), '-o', str(exe)],
                                capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError('Host test compile failed: ' + result.stderr.replace('\n', ' | ')[:6000])
        subprocess.run([str(exe)], check=True, timeout=20)


header = read('include/netsupport.h')
source = re.sub(r'^#include .*\n', '', read('src/sources/netsupport.cpp'), flags=re.M)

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
enum { NET_ADAPTER_ETH = 0, NET_ADAPTER_USB_RNDIS = 1 };
enum { ERROR_ETH_MODULE_NETIF_FAILURE = 300, ERROR_ETH_LINK_FAIL, ERROR_ETH_DHCP_FAIL };
static int gNetworkStartup = 77;
static int gNetAdapter = NET_ADAPTER_ETH;

/* The saved settings: a fixed address. */
static int gETHOpMode, ps2_ip_use_dhcp;
static int ps2_ip[4] = {192, 168, 1, 10}, ps2_netmask[4] = {255, 255, 255, 0}, ps2_gateway[4] = {192, 168, 1, 1}, ps2_dns[4] = {192, 168, 1, 1};
static const int *udp_ip = ps2_ip, *udp_netmask = ps2_netmask, *udp_gateway = ps2_gateway;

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
static int NetManSetMainIF(const char *) { return 0; }
static int HttpInit() { return 0; }
static void HttpDeinit() {}
static int HttpIsInitialized() { return 1; }
static void nbnsDeinit() {}
static int udpbd, udpfs, dev9;
static int bdmIsUDPBDLoaded() { return udpbd; }
static int udpfsGetModulesLoaded() { return udpfs; }
static int sysInitDev9() { dev9++; return 1; }
static void sysShutdownDev9() { dev9--; }
static int netman_irx, smsutils_irx, smap_irx, usbrndis_irx, ps2ip_irx, ps2ips_irx, httpclient_irx;
static int size_netman_irx, size_smsutils_irx, size_smap_irx, size_usbrndis_irx, size_ps2ip_irx, size_ps2ips_irx, size_httpclient_irx;
static int loaded;
static void *failing;
static int sysLoadModuleBuffer(void *module, int, int, void *) { if (module == failing) return -1; loaded++; return 0; }

enum { DHCP_STATE_OFF = 0, DHCP_STATE_SELECTING = 6, DHCP_STATE_BOUND = 10 };
struct t_ip_info { struct ip4_addr ipaddr, netmask, gw; u32 dhcp_enabled, dhcp_status; }; // u32, as in ps2sdk tcpip.h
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
static u32 address(int a, int b, int c, int d) { struct ip4_addr ip; IP4_ADDR(&ip, a, b, c, d); return ip.addr; }
static void restart()
{
    netDeinitModules(NULL);
    gNetworkStartup = 77;
    gNetAdapter = NET_ADAPTER_ETH;
    gETHOpMode = ETH_OP_MODE_AUTO;
    ps2_ip_use_dhcp = 0;
    link = 1;
    linkModes = linkDropsOnMode = udpbd = udpfs = dev9 = loaded = rpcs = applied = leaseIn = waits = 0;
    failing = NULL;
    liveDns = {};
}

int main()
{
    /* Nothing loaded: nothing to poll. */
    restart();
    assert(netPollConfig(0) == 0 && netPollConfig(1) == 0 && rpcs == 0);

    /* For no protocol: the adapter is taken, but no client may use the stack before it is claimed. */
    restart();
    assert(netEnsureModules(NET_PROTO_OFF) == 0 && loaded == 6 && dev9 == 1);
    assert(netGetModulesLoaded() == 1 && netGetResidentProtocol() == NET_PROTO_OFF && netGetTcpipReady() == 0);

    /* The saved address, once there is a link. No wait, and the games list's status stays. */
    waits = 0;
    link = 0;
    assert(netPollConfig(0) == 0 && applied == 0);
    link = 1;
    assert(netPollConfig(0) == 1 && applied == 1 && live.ipaddr.addr == address(192, 168, 1, 10) && liveDns.addr == address(192, 168, 1, 1));
    assert(netPollConfig(0) == 1 && applied == 1);
    assert(waits == 0 && gNetworkStartup == 77);

    /* Another caller is bringing the network up: come back later. */
    count--;
    rpcs = 0;
    assert(netPollConfig(0) == 0 && netPollConfig(1) == 0 && rpcs == 0 && waits == 0);
    count++;

    /* An address from the router, for this session only. */
    leaseIn = 4;
    assert(netPollConfig(1) == 0 && live.dhcp_enabled == 1 && live.ipaddr.addr == 0);
    for (int i = 0; i < 4 && live.dhcp_status != DHCP_STATE_BOUND; i++)
        assert(netPollConfig(1) == (live.dhcp_status == DHCP_STATE_BOUND));
    assert(netPollConfig(1) == 1 && live.ipaddr.addr == address(10, 0, 0, 23) && applied == 2);
    assert(ps2_ip_use_dhcp == 0 && gNetworkStartup == 77 && waits == 0);

    /* A games list claims the stack: nothing is loaded again, and the saved address is back. */
    assert(netLoadInitModules(NET_PROTO_SMB) == 0 && loaded == 6 && dev9 == 1);
    assert(netGetResidentProtocol() == NET_PROTO_SMB && netGetTcpipReady() == 1);
    assert(live.dhcp_enabled == 0 && live.ipaddr.addr == address(192, 168, 1, 10));
    /* Its address is never taken away. */
    applied = 0;
    assert(netPollConfig(1) == -1 && applied == 0 && live.dhcp_enabled == 0);
    assert(netPollConfig(0) == 1 && applied == 0);
    /* The first one keeps it. */
    assert(netEnsureModules(NET_PROTO_HTTP) == 0 && netGetResidentProtocol() == NET_PROTO_SMB);
    assert(netEnsureModules(NET_PROTO_OFF) == 0 && netGetResidentProtocol() == NET_PROTO_SMB && netGetTcpipReady() == 1);
    restart();
    assert(netEnsureModules(NET_PROTO_OFF) == 0 && netEnsureModules(NET_PROTO_HTTP) == 0 && netGetResidentProtocol() == NET_PROTO_HTTP);

    /* Saved as automatic: up when the lease is there. */
    restart();
    ps2_ip_use_dhcp = 1;
    leaseIn = 3;
    assert(netEnsureModules(NET_PROTO_OFF) == 0 && netPollConfig(0) == 0 && live.dhcp_enabled == 1);
    for (int i = 0; i < 3; i++)
        netPollConfig(0);
    assert(netPollConfig(0) == 1 && live.ipaddr.addr == address(10, 0, 0, 23) && applied == 1);

    /* A link mode that has to be set first drops the link: the address waits for it to come back. */
    restart();
    gETHOpMode = ETH_OP_MODE_100M_FDX;
    assert(netEnsureModules(NET_PROTO_OFF) == 0);
    gETHOpMode = ETH_OP_MODE_100M_HDX;
    linkDropsOnMode = 1;
    assert(netPollConfig(0) == 0 && applied == 0);
    link = 1;
    assert(netPollConfig(0) == 1 && applied == 1);

    /* A stack that stopped part-way has no RPC to poll. */
    restart();
    failing = &ps2ip_irx;
    assert(netEnsureModules(NET_PROTO_OFF) < 0 && netGetModulesLoaded() == 1 && netGetTcpipReady() == 0);
    assert(netPollConfig(0) == 0 && netPollConfig(1) == 0 && rpcs == 0);

    /* UDPBD and UDPFS keep the adapter. */
    for (int *owner : {&udpbd, &udpfs}) {
        restart();
        *owner = 1;
        assert(netEnsureModules(NET_PROTO_OFF) < 0 && netGetModulesLoaded() == 0 && loaded == 0);
    }
    return 0;
}
'''

types = header[header.index('int netLoadInitModules('):header.index('extern NetSupport gNetSupport;')]
run('netsupport', HARNESS + types + source + MAIN)

# The restart offer. A stack of no protocol is in the way of UDPBD and UDPFS only.
gui = read('src/ui/guisettings.cpp')
busy = function(read('src/sources/nettime.cpp'), 'int netTimeNicBusy(void)')
run('restart', r'''
#include <cassert>
#include <initializer_list>
#define LITE_HAS_TCPIP 1
enum { NET_PROTO_OFF, NET_PROTO_SMB, NET_PROTO_UDPFS, NET_PROTO_UDPFSBD, NET_PROTO_UDPBD, NET_PROTO_HTTP, NET_PROTO_NFS };
enum { NET_ADAPTER_ETH = 0, NET_ADAPTER_USB_RNDIS = 1 };
enum { NET_BOOT_UDPBD, NET_BOOT_UDPFS };
static int tcpip, stackReady, resident, udpfs, udpbd, gNetworkProtocol, gSMBDialect, gNetAdapter;
static int ethGetModulesLoaded() { return tcpip; }
static int netGetLoadedAdapter() { return tcpip ? NET_ADAPTER_ETH : -1; }
static int netGetStackReady() { return stackReady; }
static int netGetResidentProtocol() { return resident; }
static int udpfsGetModulesLoaded() { return udpfs; }
static int bdmIsUDPBDLoaded() { return udpbd; }
static int bdmGetLoadedNetProtocol() { return NET_BOOT_UDPBD; }
static int ethGetRequestedSmbDialect() { return -1; }
static int udpfsServerIpNeedsRestart() { return 0; }
static int bdmUdpfsServerIpNeedsRestart() { return 0; }
static int typeChanged; /* Static and DHCP changed places since a UDP driver was loaded */
static int udpNetIpTypeNeedsRestart() { return typeChanged; }
''' + busy + function(gui, 'static int guiGetResidentNetProtocol(void)') + function(gui, 'int guiNetProtocolNeedsRestart(void)') + r'''
static int asks(int protocol) { gNetworkProtocol = protocol; return guiNetProtocolNeedsRestart(); }
int main()
{
    for (int protocol = NET_PROTO_OFF; protocol <= NET_PROTO_NFS; protocol++)
        assert(!asks(protocol)); /* nothing loaded */
    tcpip = 1; stackReady = 1; /* healthy stack for no protocol */
    for (int protocol : {NET_PROTO_OFF, NET_PROTO_SMB, NET_PROTO_HTTP, NET_PROTO_NFS})
        assert(!asks(protocol));
    for (int protocol : {NET_PROTO_UDPFS, NET_PROTO_UDPFSBD, NET_PROTO_UDPBD})
        assert(asks(protocol));
    stackReady = 0; /* partial load that failed before PS2IPS bound */
    assert(!asks(NET_PROTO_OFF));
    for (int protocol : {NET_PROTO_SMB, NET_PROTO_HTTP, NET_PROTO_NFS, NET_PROTO_UDPFS, NET_PROTO_UDPBD})
        assert(asks(protocol));
    stackReady = 1;
    resident = NET_PROTO_SMB; /* menu TCP/IP stack stays usable when saving Off */
    assert(!asks(NET_PROTO_SMB) && asks(NET_PROTO_HTTP) && asks(NET_PROTO_UDPFS) && !asks(NET_PROTO_OFF));
    tcpip = 0; stackReady = 0; resident = NET_PROTO_OFF;
    udpbd = 1;
    assert(!asks(NET_PROTO_UDPBD) && asks(NET_PROTO_SMB) && asks(NET_PROTO_OFF));
    typeChanged = 1; /* the driver keeps the address it was loaded with; TCP/IP takes a new one without a restart */
    assert(asks(NET_PROTO_UDPBD));
    udpbd = 0; udpfs = 1;
    assert(asks(NET_PROTO_UDPFS));
    udpfs = 0;
    assert(!asks(NET_PROTO_UDPFS) && !asks(NET_PROTO_UDPBD)); /* nothing loaded yet */
    tcpip = 1; stackReady = 1; resident = NET_PROTO_SMB;
    assert(!asks(NET_PROTO_SMB));
    return 0;
}
''')
print('PASS: a network stack of no protocol: claimed by the first games list, polled without a wait, restart only for UDPBD and UDPFS')
