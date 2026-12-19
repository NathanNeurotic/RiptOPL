"""UDPFS/UDP network-chain hardening (follow-ups to the original's PR #921).

* DEV9: sysInitDev9() reports whether DEV9 loaded, and the three UDP NIC chains (UDPFS Files, and the
  UDPBD/UDPFS-IMG block chain on its on-demand and boot paths) never load SMAP without it.
* IP conflict: the ministack export, the udpfs_ioman devctl and the loader all use one query value,
  the scan only queues the notice, and the menu frame hook shows it on the GUI thread.
* Server address: the udpfs_ioman devctl and the loader's reader agree on the value and the bytes.
* Server filter: both drivers' own start code reads server=A.B.C.D; one that cannot be read lifts no filter.

Ported from the original's test of the same name; RiptOPL already carried these fixes. The
original's Makefile sub-make and RA workflow checks do not apply: RiptOPL builds every IRX from
ps2.yaml and has no RA release workflow yet.
"""
from pathlib import Path
import os
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def body(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}\n", start) + 3]


failures = []


def check(what, ok):
    if not ok:
        failures.append(what)


# --- DEV9 ---
system = read("src/platform/system.cpp")
check("sysInitDev9 returns whether DEV9 loaded", "int sysInitDev9(void)" in system and
      "return dev9Loaded;" in body(system, "int sysInitDev9(void)"))
check("system.h declares the int result", "int sysInitDev9(void);" in read("include/system.h"))

udpfs = read("src/sources/udpfssupport.cpp")
loader = body(udpfs, "static void udpfsLoadModules(void)")
check("UDPFS Files refuses without DEV9 before loading SMAP",
      loader.index("if (!sysInitDev9())") < loader.index("udpfs_smap_irx"))
check("UDPFS Files releases the DEV9 reference it took", "sysShutdownDev9();\n        return;" in loader)
check("UDPFS Files keeps DEV9 and refuses a retry once SMAP is resident",
      loader.index("if (udpfsNicClaimed)") < loader.index("sysInitDev9()") and
      "udpfsNicClaimed = 1;" in loader and "if (!udpfsNicClaimed)\n        sysShutdownDev9();" in loader)


bdm = read("src/sources/bdmsupport.cpp")
check("a partial block chain also keeps the NIC claimed",
      "if (udpbdNicClaimed && !udpbdModLoaded) {" in bdm and "} else if (!udpbdNicClaimed) {" in bdm)
for signature in ("int bdmEnsureNetworkSourceModules(int protocol, u32 timeoutMs)",
                  "if (gEnableUDPBD && !udpbdNicClaimed && !ethGetModulesLoaded() && !udpfsGetModulesLoaded()) {"):
    start = bdm.index(signature)
    chain = bdm[start:bdm.index("smap_udpbd_irx", start)]
    check(f"block chain checks DEV9 first ({signature[:40]})",
          "int dev9Ready = sysInitDev9();" in chain and
          chain.index("if (!dev9Ready)") < chain.index("udpfs_smap_irx"))

# --- IP conflict notice ---
value = "0x55460001"
ioman = read("modules/network/udpfs_ioman/src/udpfs_ioman.c")
check("udpfs_ioman answers the conflict devctl", f"#define UDPFS_DEVCTL_IP_CONFLICT {value}" in ioman and
      "arp_ip_conflict(" in body(ioman, "static int udpfs_devctl("))
check("loader uses the same devctl value", f"#define UDPFS_DEVCTL_IP_CONFLICT {value}" in udpfs)
check("ministack exports arp_ip_conflict in slot 7",
      "DECLARE_EXPORT(arp_ip_conflict)" in read("modules/network/udpfs_ministack/src/exports.tab") and
      "DECLARE_IMPORT(7, arp_ip_conflict)" in read("modules/network/udpfs_ministack/include/mstack.h"))
# Imports bind by slot number, not by name: a wrong one links, then calls another function on the console.
slots = re.findall(r"DECLARE_EXPORT\((\w+)\)", read("modules/network/udpfs_ministack/src/exports.tab"))
imports = re.findall(r"DECLARE_IMPORT\((\d+), (\w+)\)", read("modules/network/udpfs_ministack/include/mstack.h"))
check("every ministack import names the function exported in its slot",
      len(imports) == len(slots) - 4 and all(slots[int(slot)] == name for slot, name in imports))
check("udpfs_ioman imports it", "I_arp_ip_conflict" in read("modules/network/udpfs_ioman/src/imports.lst"))
check("udpfs_bd does not need it", "I_arp_ip_conflict" not in read("modules/network/udpfs_bd/src/imports.lst"))
conflict = body(udpfs, "static void udpfsCheckIpConflict(void)")
check("the scan only queues the notice", "warning(" not in conflict and "udpfsIpConflictNotice = 1;" in conflict)
check("the notice is shown once", "udpfsIpConflictWarned = 1;" in conflict)
check("the GUI frame hook shows it", "udpfsShowPendingNotice();" in body(read("src/app/opl.cpp"), "void menuUpdateHook()"))

# --- the server's address, for the check of POPSTARTER's files: the driver's answer read by the loader's code ---
value = "0x55460002"
check("driver and loader use the same server query", f"#define UDPFS_DEVCTL_SERVER_IP {value}" in ioman and
      f"#define UDPFS_DEVCTL_SERVER_IP {value}" in udpfs)
if not failures:
    code = """
#include <cassert>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#define UDPFS_DEVCTL_IP_CONFLICT 0x55460001
#define UDPFS_DEVCTL_SERVER_IP 0x55460002
struct iomanX_iop_file_t { void *privdata; };
#define UDPFS_MAX_HANDLES 8
static struct { int32_t server_handle; int is_dir; uint32_t owner_epoch; } g_fds[UDPFS_MAX_HANDLES];
static int remote_closes;
static uint32_t serverIp;
static volatile uint32_t g_udpfs_owner, g_udpfs_owner_epoch;
static int udpfsIomanModLoaded, calls, fails;
static int arp_ip_conflict(uint8_t *) { return 0; }
static uint32_t udpfs_core_server_ip(void) { return serverIp; }
static int udpfs_core_is_connected(void) { return serverIp != 0; }
static int udpfs_core_close(int32_t) { return ++remote_closes; }
#define M_DEBUG(...) do { } while (0)
%s
%s
%s
%s
%s
static int fileXioDevctl(const char *name, int cmd, void *arg, unsigned int arglen, void *buf, unsigned int buflen)
{
    assert(!strcmp(name, "udpfs:") && ((uintptr_t)buf & 63) == 0); // the IOP writes it by DMA
    ++calls;
    return fails ? -5 : udpfs_devctl(NULL, name, cmd, arg, arglen, buf, buflen);
}
%s
static bool answers(int a, int b, int c, int d)
{
    int ip[4] = {9, 9, 9, 9};
    udpfsConnectedServer(ip);
    return ip[0] == a && ip[1] == b && ip[2] == c && ip[3] == d;
}
int main()
{
    unsigned char small[3];
    serverIp = 0xC0A801C8;
    assert(answers(0, 0, 0, 0) && calls == 0); // no driver, no query
    udpfsIomanModLoaded = 1;
    assert(answers(192, 168, 1, 200));
    serverIp = 0;
    assert(answers(0, 0, 0, 0)); // not connected: not the last answer again
    serverIp = 0x0A0D18C8;
    assert(answers(10, 13, 24, 200));
    fails = 1;
    assert(answers(0, 0, 0, 0));
    assert(udpfs_devctl(NULL, "", UDPFS_DEVCTL_SERVER_IP, NULL, 0, small, sizeof(small)) < 0);
    unsigned char snapshot[8];
    uint32_t epoch;
    g_udpfs_owner = 0x0A0D18C8;
    g_udpfs_owner_epoch = 2;
    serverIp = 0; // disconnected: the last owner is still available to a launch
    assert(udpfs_devctl(NULL, "", UDPFS_DEVCTL_SERVER_IP, NULL, 0, snapshot, 8) == 8);
    memcpy(&epoch, snapshot + 4, 4);
    assert(snapshot[0] == 10 && snapshot[3] == 200 && epoch == 2);
    g_udpfs_owner_epoch = 3; // a preempted publisher must never expose a torn pair
    assert(udpfs_devctl(NULL, "", UDPFS_DEVCTL_SERVER_IP, NULL, 0, snapshot, 8) == -EAGAIN);
    g_udpfs_owner_epoch = 4;
    serverIp = 0x0A0D18C8;
    iomanX_iop_file_t file = {NULL};
    int idx;
    int32_t handle;
    g_fds[0] = {42, 0, 2}; // handle issued by the former server
    assert(_validate_fd(&file, &idx, &handle) == -EBADF);
    assert(udpfs_ioctl2(&file, 0x80, NULL, 0, NULL, 0) == -EBADF);
    assert(udpfs_close(&file) == 0 && g_fds[0].server_handle == -1 && remote_closes == 0);
    g_fds[0] = {42, 0, 4};
    assert(_validate_fd(&file, &idx, &handle) == 0 && idx == 0 && handle == 42);
    assert(udpfs_ioctl2(&file, 0x80, NULL, 0, NULL, 0) == 42);
    assert(udpfs_close(&file) == 0 && remote_closes == 1);
}
""" % (body(ioman, "static void _free_fd("), body(ioman, "static int _validate_fd("),
       body(ioman, "static int udpfs_close("), body(ioman, "static int udpfs_ioctl2("),
       body(ioman, "static int udpfs_devctl("), body(udpfs, "static void udpfsConnectedServer(int ip[4])"))
    with tempfile.TemporaryDirectory() as tmp:
        source, exe = Path(tmp) / "server.cpp", Path(tmp) / "server"
        source.write_text(code, encoding="utf-8")
        subprocess.run([*shlex.split(os.environ.get("CXX", "c++")), "-std=c++17", "-Wall", "-Wextra", "-Wno-unused-parameter",
                        "-Werror", str(source), "-o", str(exe)], check=True)
        check("the loader reads the server's address", subprocess.run([str(exe)]).returncode == 0)

# --- optional server=A.B.C.D IP filter on udpfs_ioman and udpfs_bd ---
ioman_main = read("modules/network/udpfs_ioman/src/main.c")
bd_main = read("modules/network/udpfs_bd/src/main.c")
parse = body(ioman_main, "static int parse_server_ip(")
check("udpfs_ioman and udpfs_bd parse server= identically", parse == body(bd_main, "static int parse_server_ip("))
check("udpfsLoadModules passes server= when gUdpfsServerIp is non-zero",
      'snprintf(serverArg, sizeof(serverArg), "server=%d.%d.%d.%d"' in body(udpfs, "static void udpfsLoadModules("))
check("bdmsupport passes server= to udpfs_bd when gUdpfsServerIp is non-zero",
      bdm.count('snprintf(serverArg, sizeof(serverArg), "server=%d.%d.%d.%d"') == 2)
if not failures:
    # The address a launch writes into udpfs_bd's image, then each driver's start code with a loader's arguments.
    written = bd_main[bd_main.index("static volatile struct\n"):bd_main.index("0u};") + len("0u};")]
    for feature, main in (("FEATURE_UDPFS_IOMAN", ioman_main), ("FEATURE_UDPFS_BD", bd_main)):
        start_code = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#include <initializer_list>
enum { MODULE_RESIDENT_END };
static uint32_t filter; /* what the transport is told: 0 = any server */
static void udpfs_core_set_server(uint32_t ip) { filter = ip; }
#ifdef FEATURE_UDPFS_BD
static int udpfs_bd_init() { return 0; }
''' + written + r'''
#else
static int udpfs_init() { return 0; }
#endif
''' + parse + body(main, "int _start(int argc, char *argv[])") + r'''
static uint32_t start(std::initializer_list<const char *> arguments)
{
    char *argv[4] = {};
    int argc = 1;
    for (const char *argument : arguments)
        argv[argc++] = const_cast<char *>(argument);
    filter = 0;
    _start(argc, argv);
    return filter;
}
int main()
{
    uint32_t ip;
    assert(parse_server_ip("192.168.185.10", &ip) && ip == 0xC0A8B90Au);
    assert(parse_server_ip("0.0.0.0", &ip) && ip == 0u);
    assert(parse_server_ip("255.255.255.255", &ip) && ip == 0xFFFFFFFFu);
    ip = 7;
    for (const char *bad : {"", "192.168.1", "192.168.1.1.1", "192.168.1.256", "192..1.1", ".1.2.3", "1.2.3.", "192.168.1.a"})
        assert(!parse_server_ip(bad, &ip) && ip == 7);

    assert(start({}) == 0 && start({"ip=10.0.0.1"}) == 0 && start({"server=192.168.1.256"}) == 0);
    assert(start({"server=192.168.185.10"}) == 0xC0A8B90Au);
    assert(start({"server=192.168.185.10", "server="}) == 0xC0A8B90Au);
#ifdef FEATURE_UDPFS_BD
    /* The game's copy: pinned by the launch, unless an argument names another server, or any. */
    udpfs_bd_default_server.server_ip = 0x0A0D18C8u;
    assert(start({}) == 0x0A0D18C8u && start({"server=10.13.24.2000"}) == 0x0A0D18C8u);
    assert(start({"server=192.168.185.10"}) == 0xC0A8B90Au && start({"server=0.0.0.0"}) == 0);
#endif
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            source, exe = Path(tmp) / "start.cpp", Path(tmp) / "start"
            source.write_text(start_code, encoding="utf-8")
            subprocess.run([*shlex.split(os.environ.get("CXX", "c++")), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-D" + feature, str(source), "-o", str(exe)], check=True)
            check(f"{feature}: server= sets the filter, and one that cannot be read leaves it alone",
                  subprocess.run([str(exe)], check=False).returncode == 0)

if failures:
    raise SystemExit("FAIL:\n  " + "\n  ".join(failures))
print("PASS: DEV9-gated UDP chains, IP-conflict notice and server address query")
