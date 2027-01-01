"""The PS2's address for the UDPFS and UDPBD drivers (udpNetIpArg). Static: the typed one, at once. DHCP: a module
asks the router, once, while the adapter counts as taken; the answer is kept. Without an answer the typed address
is used and one notice says so. modules/network/udpfs_shared/tests/test_udp_dhcp.c tests the module's side."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def read(path):
    return (ROOT / path).read_text(encoding='utf-8')


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}\n', start) + 3]


udpfs = read('src/sources/udpfssupport.cpp')
ask = function(udpfs, 'void udpNetIpArg(char *arg, size_t size, int *nicClaimed)\n{')
assert ask.count('(unsigned int)answer') == 1

PROGRAM = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
typedef unsigned char u8;
#define LOG(...) ((void)0)
#define _STR_UDP_NO_DHCP 1
#define _STR_UDPFS_IP_CONFLICT 2
static const char *_l(int id) { assert(id == _STR_UDP_NO_DHCP); return "no answer"; }
static int ps2_ip_use_dhcp, ps2_ip[4] = {10, 0, 0, 5}, ps2_netmask[4] = {255, 0, 0, 0}, ps2_gateway[4] = {10, 0, 0, 1};
static const int *udp_ip = ps2_ip, *udp_netmask = ps2_netmask, *udp_gateway = ps2_gateway;
static int udpNetDhcp;
static volatile int udpNetNoDhcpNotice, udpfsIpConflictNotice;
static char udpfsIpConflictText[1];
static int udp_dhcp_irx, size_udp_dhcp_irx = 4321;
static int claimed, asked, synced;
static const u8 *router; /* its answer, or none */
static u8 *target;
static std::string notice;
namespace host { struct Ui { void warning(const char *text, int) { notice += text; } }; static Ui ui() { return Ui(); } }
static unsigned int eeAddress(u8 *buffer) { target = buffer; return 0x01ABCDC0; }
static void SyncDCache(void *start, void *end) { assert((size_t)start % 64 == 0 && (u8 *)end - (u8 *)start == 64); synced++; }
static int sysLoadModuleBuffer(void *module, int size, int length, char *argument) {
    assert(module == &udp_dhcp_irx && size == size_udp_dhcp_irx && length == 9 && !strcmp(argument, "01ABCDC0"));
    assert(claimed == 1 && synced == ++asked);
    for (int i = 0; i < 64; i++) assert(target[i] == 0); /* an earlier answer is not taken for a new one */
    if (router) memcpy(target, router, 16);
    return -2; /* it ran and did not stay */
}
''' + ask.replace('(unsigned int)answer', 'eeAddress(answer)') + \
    function(udpfs, 'int udpNetIpTypeNeedsRestart(void)\n{') + function(udpfs, 'void udpfsShowPendingNotice(void)\n{') + r'''
static std::string load() {
    char arg[24];
    udpNetIpArg(arg, sizeof(arg), &claimed);
    assert(claimed == 0 && !udpNetIpTypeNeedsRestart());
    udpfsShowPendingNotice();
    return arg;
}
static std::string all() {
    std::string text;
    for (const int *part : {udp_ip, udp_netmask, udp_gateway})
        for (int i = 0; i < 4; i++) text += std::to_string(part[i]) + (i < 3 ? "." : " ");
    return text;
}
int main() {
    const u8 first[16] = {192, 168, 0, 42, 255, 255, 254, 0, 192, 168, 0, 1}, second[16] = {172, 16, 9, 200, 255, 255, 255, 0, 172, 16, 9, 1};
    /* Static: no module, and an address typed later counts. */
    assert(load() == "ip=10.0.0.5");
    ps2_ip[3] = 6;
    assert(load() == "ip=10.0.0.6" && asked == 0);
    /* DHCP: the router is asked at the next load, and once only. */
    ps2_ip_use_dhcp = 1; router = first;
    assert(udpNetIpTypeNeedsRestart() && load() == "ip=192.168.0.42" && asked == 1);
    router = second;
    assert(load() == "ip=192.168.0.42" && asked == 1 && all() == "192.168.0.42 255.255.254.0 192.168.0.1 ");
    /* Static again: all three typed ones. */
    ps2_ip_use_dhcp = 0;
    assert(udpNetIpTypeNeedsRestart() && load() == "ip=10.0.0.6" && all() == "10.0.0.6 255.0.0.0 10.0.0.1 ");
    assert(notice.empty());
    /* No answer: the typed one, said once. */
    ps2_ip_use_dhcp = 1; router = nullptr;
    assert(load() == "ip=10.0.0.6" && asked == 2 && notice == "no answer\n10.0.0.6");
    assert(load() == "ip=10.0.0.6" && asked == 2 && notice == "no answer\n10.0.0.6");
    return 0;
}
'''
temporary = ROOT / 'build/test-tmp'
temporary.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=temporary) as directory:
    source, binary = Path(directory) / 'address.cpp', Path(directory) / 'address.exe'
    source.write_text(PROGRAM, encoding='utf-8')
    subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++17', '-Wall', '-Wextra', '-Werror', str(source), '-o', str(binary)],
                   check=True, timeout=60)
    subprocess.run([str(binary)], check=True, timeout=15)

# The module needs DEV9, and the adapter before any driver sits on it.
loader = function(udpfs, 'static void udpfsLoadModules(void)')
call = 'udpNetIpArg(ipArg, sizeof(ipArg), &udpfsNicClaimed);'
assert loader.index('if (!sysInitDev9())') < loader.index(call) < loader.index('&udpfs_smap_irx')
bdm = read('src/sources/bdmsupport.cpp')
call = 'int dev9Ready = sysInitDev9();\n        if (dev9Ready)\n            udpNetIpArg(ipArg, sizeof(ipArg), &udpbdNicClaimed);\n'
for signature in ('int BdmSupport::ensureNetworkSourceModules(int protocol, u32 timeoutMs)', 'void bdmLoadBlockDeviceModules(void)\n{'):
    loader = function(bdm, signature)
    assert loader.index(call) < loader.index('&udpfs_smap_irx') < loader.index('&smap_udpbd_irx')
print('PASS: the address for UDPFS and UDPBD: typed, or asked from the router once; the typed one and one notice without an answer')
