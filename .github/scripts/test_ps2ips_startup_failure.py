"""Exercise missing PS2IPS service, partial network initialization and RA socket gating."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}", start) + 2]


def run(language, source):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / ("test." + language)
        exe = Path(tmp) / "test"
        path.write_text(source, encoding="utf-8")
        command = ["cc", "-std=gnu99", "-Wno-pointer-to-int-cast"] if language == "c" else ["c++", "-std=c++17"]
        result = subprocess.run(command + ["-Wall", str(path), "-o", str(exe)], capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError("Host test compile failed: " + result.stderr.replace("\n", " | ")[:6000])
        subprocess.run([str(exe)], check=True, timeout=10)


client = read("modules/network/ps2ips/ps2ipc.c")
run("c", r'''
#include <assert.h>
#include <string.h>
typedef unsigned int u32;
typedef struct { int init_count, max_count; u32 option; int attr; } ee_sema_t;
static struct { void *server; } _ps2ip;
static int lock_sema, calls, delays, available, bind_error, sema_error, initialized;
#define PS2IP_IRX 1
static int HasIopRebootedSinceLastCall(void) { return 0; }
static void ps2ip_deinit(void) { memset(&_ps2ip, 0, sizeof(_ps2ip)); }
static int sceSifBindRpc(void *p, int id, int flags) {
    (void)p; (void)id; (void)flags;
    ++calls;
    if (bind_error) return -1;
    if (available && calls >= available) _ps2ip.server = &_ps2ip;
    return 0;
}
static void DelayThread(int us) { assert(us == 10000); ++delays; }
static int CreateSema(ee_sema_t *s) { (void)s; return sema_error ? -1 : 1; }
static void _ps2sdk_ps2ipc_init(void) { ++initialized; }
''' + function(client, "int ps2ip_init(void)") + r'''
int main(void) {
    assert(ps2ip_init() == -1 && calls == 300 && delays == 300 && !initialized && !_ps2ip.server);
    calls = delays = 0; bind_error = 1;
    assert(ps2ip_init() == -1 && calls == 1 && !delays && !_ps2ip.server);
    bind_error = 0; calls = delays = 0; available = 3; sema_error = 1;
    assert(ps2ip_init() == -1 && calls == 3 && !initialized && !_ps2ip.server);
    calls = delays = 0; sema_error = 0;
    assert(ps2ip_init() == 0 && calls == 3 && delays == 2 && initialized == 1);
    assert(ps2ip_init() == 0 && calls == 3 && initialized == 1);
}
''')

net = read("src/sources/netsupport.cpp")
run("cpp", r'''
#include <cassert>
#include <cstddef>
#include <initializer_list>
#define LOG(...) ((void)0)
enum { NET_PROTO_OFF=0, NET_PROTO_SMB=1, NET_PROTO_HTTP=2, ERROR_ETH_MODULE_NETIF_FAILURE=3 };
enum { NET_ADAPTER_ETH=0, NET_ADAPTER_USB_RNDIS=1 };
static int gNetworkStartup, gNetAdapter = NET_ADAPTER_ETH, dev9 = 1, netman_result, bind_result, bind_calls, http_ready, udp;
static int netman_irx, smsutils_irx, smap_irx, usbrndis_irx, ps2ip_irx, ps2ips_irx, httpclient_irx;
static int size_netman_irx=1, size_smsutils_irx=1, size_smap_irx=1, size_usbrndis_irx=1, size_ps2ip_irx=1, size_ps2ips_irx=1, size_httpclient_irx=1;
static void *fail_module;
static int moduleLoads;
static int sysLoadModuleBuffer(void *p, int, int, void *) { if (p == fail_module) return -400; ++moduleLoads; return 0; }
static int bdmIsUDPBDLoaded() { return udp; }
static int udpfsGetModulesLoaded() { return 0; }
static int sysInitDev9() { return dev9; }
static void sysShutdownDev9() {}
static int NetManInit() { return netman_result; }
static int NetManSetMainIF(const char *) { return 0; }
static int ps2ip_init() { ++bind_calls; return bind_result; }
static int HttpInit() { return http_ready ? 0 : -1; }
static int HttpIsInitialized() { return http_ready; }
struct NetSupport {
    unsigned char modulesLoaded_=0;
    bool resumeOnce_=false;
    bool netmanIrx_=false, smsutilsIrx_=false, smapIrx_=false, usbrndisIrx_=false, ps2ipIrx_=false, ps2ipsIrx_=false, httpIrx_=false;
    bool netmanReady_=false, tcpipReady_=false, tcpipAttempted_=false, dev9Claimed_=false;
    int residentProtocol_=0;
    int loadedAdapter_=-1;
    static int netGetNetIFLinkStatus() { return 1; }
    int applyNetifConfig() { return 0; }
    void allowResumeOnce() { resumeOnce_ = true; }
    bool startNetIf();
    bool startTcpip();
    bool startStack();
    int loadModules(int protocol);
};
''' + function(net, "bool NetSupport::startNetIf()") + function(net, "bool NetSupport::startTcpip()") + function(net, "bool NetSupport::startStack()") + function(net, "int NetSupport::loadModules(int protocol)") + r'''
int main() {
    for (void *module : {static_cast<void *>(&netman_irx), static_cast<void *>(&smsutils_irx), static_cast<void *>(&smap_irx), static_cast<void *>(&ps2ip_irx), static_cast<void *>(&ps2ips_irx)}) {
        NetSupport net;
        fail_module = module; bind_calls=0;
        assert(net.loadModules(NET_PROTO_SMB) < 0 && net.modulesLoaded_ && !net.tcpipReady_ && !bind_calls);
        fail_module = nullptr;
        assert(net.loadModules(NET_PROTO_SMB) < 0 && !bind_calls);
    }
    NetSupport netman; bind_calls=0; netman_result=-1;
    assert(netman.loadModules(NET_PROTO_SMB)<0 && netman.modulesLoaded_ && !netman.tcpipReady_ && !bind_calls);
    netman_result=0;
    NetSupport noDev9; dev9=0;
    assert(noDev9.loadModules(NET_PROTO_SMB)<0 && !noDev9.modulesLoaded_ && !bind_calls);
    dev9=1;
    NetSupport a; bind_calls=0; bind_result=-1;
    assert(a.loadModules(NET_PROTO_SMB) < 0 && a.modulesLoaded_ && !a.tcpipReady_ && bind_calls==1);
    assert(a.loadModules(NET_PROTO_SMB) < 0 && bind_calls==1);
    NetSupport b; bind_result=0; http_ready=0;
    assert(b.loadModules(NET_PROTO_SMB)==0 && b.tcpipReady_);
    assert(b.loadModules(NET_PROTO_HTTP)<0 && b.tcpipReady_);
    http_ready=1;
    assert(b.loadModules(NET_PROTO_HTTP)==0);
    NetSupport d; udp=1;
    assert(d.loadModules(NET_PROTO_SMB)<0 && !d.modulesLoaded_);
    udp=0;
    // A resume asked for once carries on from the failed step and loads no module twice.
    for (void *module : {static_cast<void *>(&netman_irx), static_cast<void *>(&smap_irx), static_cast<void *>(&ps2ips_irx)}) {
        NetSupport r;
        fail_module = module; moduleLoads = 0;
        assert(r.loadModules(NET_PROTO_SMB) < 0 && !r.tcpipReady_);
        const int before = moduleLoads;
        fail_module = nullptr;
        assert(r.loadModules(NET_PROTO_SMB) < 0 && moduleLoads == before); // no resume asked: latched
        r.allowResumeOnce();
        assert(r.loadModules(NET_PROTO_SMB) == 0 && r.tcpipReady_ && moduleLoads == 6);
        assert(!r.resumeOnce_);
    }
    NetSupport e; bind_calls=0; bind_result=-1;
    assert(e.loadModules(NET_PROTO_SMB) < 0 && bind_calls==1);
    bind_result=0; e.allowResumeOnce();
    assert(e.loadModules(NET_PROTO_SMB) == 0 && bind_calls==2 && e.tcpipReady_);

    // USB RNDIS: a failed PS2IPS bind is latched until an explicit resume request.
    gNetAdapter = NET_ADAPTER_USB_RNDIS;
    NetSupport u; bind_calls=0; bind_result=-1;
    assert(u.loadModules(NET_PROTO_SMB) < 0 && u.modulesLoaded_ && !u.tcpipReady_ && bind_calls==1);
    assert(u.loadModules(NET_PROTO_SMB) < 0 && bind_calls==1);
    bind_result=0; u.allowResumeOnce();
    assert(u.loadModules(NET_PROTO_SMB) == 0 && bind_calls==2 && u.tcpipReady_);
    gNetAdapter = NET_ADAPTER_ETH;
}
''')

ra = read("src/sources/ranet.cpp")
socket = function(ra, "int Ranet::openPcSocket(")
assert socket.index("if (!netGetTcpipReady())") < socket.rindex("sock = socket(")
assert "tcpipReady_ ? readNetConfig() : -1" in net
assert "if (tcpipReady_)" in function(net, "void NetSupport::deinitModules(")
print("PASS: PS2IPS missing service and partial network initialization")
