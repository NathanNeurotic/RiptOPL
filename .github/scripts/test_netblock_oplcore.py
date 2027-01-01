"""UDPBD and UDPFS IMG games boot either core, by the same Loader Core rule as every device (YAOPL b3ff109).

The udp BDM device used to be Neutrino-only. Now the native launch picks a ninth CDVDMAN variant
(bdm_udp_cdvdman, which exports dev9 and bdm), hands the EE core BDM_UDP_MODE or BDM_UFS_MODE, and the
EE core reloads the block chain the menu used after the IOP reset. This checks that wiring end to end
in the sources, runs the real core picker (bdmNetBlockCoreLoader) against every config state, and follows
a UDPFS server's address from the menu's driver into the game's copy of it.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
failures = []


def read(rel):
    return (root / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def check(cond, msg):
    if not cond:
        failures.append(msg)


def function(text, head, where):
    i = text.find(head)
    if i < 0:
        failures.append('%s: %s not found' % (where, head))
        return ''
    return text[i:text.index('\n}\n', i) + 3]


def between(text, start, end, where):
    i = text.find(start)
    j = text.find(end, i)
    if i < 0 or j < 0:
        failures.append('%s: %s ... %s not found' % (where, start, end))
        return ''
    return text[i:j + len(end)]


bdm = read('src/sources/bdmsupport.cpp')
launch = read('src/sources/bdmlaunch.cpp')
system = read('src/platform/system.cpp')
iopmgr = read('ee_core/src/iopmgr.c')
core_config = read('ee_core/include/coreconfig.h')
modules_h = read('ee_core/include/modules.h')
ioplib = read('modules/iopcore/cdvdman/ioplib_util.c')
ps2yaml = read('ps2.yaml')
extern_irx = read('include/extern_irx.h')
menusys = read('src/ui/menusys.cpp')
guigame = read('src/ui/guigame.cpp')

# 1. The core picker and source defaults in RA and standard builds, compiled from production.
picker = '\n'.join(function(bdm, signature, 'src/sources/bdmsupport.cpp') for signature in (
    'bool bdmNetRequiresExplicitOpl(int protocol)',
    'int bdmNetBlockCoreLoader(config_set_t *configSet, int protocol)',
    'int bdmDefaultCoreForMode(int mode)',
))
harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#define CONFIG_ITEM_CORE_LOADER "$CoreLoader"
enum { NET_BOOT_UDPBD, NET_BOOT_UDPFS };
enum { UDPFS_MODE, BDM_MODE, USB_MODE };
static int gDefaultCoreLoader = 0;
static int loadedProtocol;
static int bdmModeIsUDPBD(int mode) { return mode == BDM_MODE; }
static int bdmGetLoadedNetProtocol(void) { return loadedProtocol; }
typedef struct { int present, value; } config_set_t;
static int configGetInt(config_set_t *c, const char *key, int *v)
{
    (void)key;
    if (!c->present) return 0;
    *v = c->value;
    return 1;
}
@PICKER@
int main(void)
{
    config_set_t c = {0, 0};
    for (int g = 0; g <= 1; g++) {
        gDefaultCoreLoader = g;
        assert(bdmDefaultCoreForMode(USB_MODE) == g);
        for (loadedProtocol = NET_BOOT_UDPBD; loadedProtocol <= NET_BOOT_UDPFS; loadedProtocol++) {
            bool requireOplChoice = false;
            int filesDefault = g;
#ifdef RETROACHIEVEMENTS
            requireOplChoice = loadedProtocol == NET_BOOT_UDPFS;
            filesDefault = 1;
#endif
            const int expected = requireOplChoice ? 1 : g;
            assert(bdmNetRequiresExplicitOpl(loadedProtocol) == requireOplChoice);
            assert(bdmDefaultCoreForMode(UDPFS_MODE) == filesDefault);
            assert(bdmDefaultCoreForMode(BDM_MODE) == expected);
            c.present = 0;
            assert(bdmNetBlockCoreLoader(NULL, loadedProtocol) == expected);
            assert(bdmNetBlockCoreLoader(&c, loadedProtocol) == expected);
            c.present = 1;
            c.value = 2;
            assert(bdmNetBlockCoreLoader(&c, loadedProtocol) == expected);
            c.value = 1;
            assert(bdmNetBlockCoreLoader(&c, loadedProtocol) == 1);
            c.value = 0;
            assert(bdmNetBlockCoreLoader(&c, loadedProtocol) == 0);
        }
    }
    return 0;
}
'''.replace('@PICKER@', picker)
if picker:
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / 'picker.c'
        exe = Path(tmp) / ('picker' + ('.exe' if sys.platform == 'win32' else ''))
        c.write_text(harness, encoding='utf-8')
        for defines in ([], ['-DRETROACHIEVEMENTS']):
            build = subprocess.run(['gcc', '-std=c99', '-Wall', '-Wextra', '-Werror', *defines, str(c), '-o', str(exe)],
                                   capture_output=True, text=True)
            if build.returncode != 0:
                failures.append('core picker harness did not compile:\n' + build.stderr)
            elif subprocess.run([str(exe)]).returncode != 0:
                failures.append(f'core picker: wrong core for a config state with {defines}')

# 2. Every place that resolves the core of a udp game uses the picker (UDPFS Files too, since its OPL
# core leg; test_udpfs_files_oplcore.py checks that leg).
neutrino = function(launch, 'int NeutrinoLauncher::tryLaunch(', 'src/sources/bdmlaunch.cpp')
check('const int netProtocol = isUdp ? bdmGetLoadedNetProtocol() : -1;' in neutrino and
      'coreLoader = bdmNetBlockCoreLoader(configSet, netProtocol);' in neutrino,
      'NeutrinoLauncher::tryLaunch: the udp core picker uses the resident protocol')
check('const int failResult = bdmNetRequiresExplicitOpl(netProtocol);' in neutrino and
      neutrino.count('return abortLaunch(failResult, configSet);') == 2,
      'NeutrinoLauncher::tryLaunch: missing or unsupported Neutrino aborts when OPL requires opt-in')
for name in ('BAD_FORMAT', 'NOT_FOUND'):
    check(re.search(r'if \(failResult\)[^\n]*\n\s+host::ui\(\)\.msgBox\(_l\(_STR_RA_UDPFS_NEUTRINO_%s\), 0, NULL\);\n\s+else\n'
                    r'\s+host::ui\(\)\.warning\(_l\(_STR_NEUTRINO_%s\), 6\);' % (name, name), neutrino),
          'NeutrinoLauncher::tryLaunch: a refused start waits for a button, a fallback only flashes (%s)' % name)
check('return abortLaunch(isUdp ? 1 : failResult, configSet);' in neutrino,
      'Neutrino leg: a failed preflight (bsd toml) on udp aborts, as its toast says')
check('_STR_NET_NEEDS_NEUTRINO' not in neutrino,
      'NeutrinoLauncher::tryLaunch: udp games are no longer Neutrino-only')
check('bdmDefaultCoreForMode(sourceMode)' in menusys and 'bdmDefaultCoreForMode(sourceMode)' in guigame,
      'menusys.cpp / guigame.cpp: the settings use the same source default as launch')

# 3. The native launch: the udp CDVDMAN variant, DEV9/SMAP faked, the mode chosen from the resident chain.
check('irx = &bdm_udp_cdvdman_irx;' in launch and 'irx_size = size_bdm_udp_cdvdman_irx;' in launch,
      'bdmLaunchGame (bdmlaunch.cpp): the udp device takes bdm_udp_cdvdman')
check('!bdmDriverIsUDPBD(pDeviceData->bdmDriver) && pDeviceData->bdmDeviceType != BDM_TYPE_PCCF' in launch,
      'bdmLaunchGame (bdmlaunch.cpp): the native guard admits the udp device')
read_at = launch.find('int netBlockProtocol = bdmGetLoadedNetProtocol();')
teardown = launch.find('host::app().deinit(NO_EXCEPTION, itemList->mode);', read_at)
check(read_at >= 0 and teardown > read_at,
      'bdmLaunchGame (bdmlaunch.cpp): the resident protocol is read before the teardown')
native = function(launch, 'void BdmLauncher::launch(', 'src/sources/bdmlaunch.cpp')
steps = ['bdmGetLoadedUdpfsServerIp(udpfsServerIp)', 'USBMASS_IOCTL_GET_FRAGLIST', 'bdmCheckNativeVmcLayout(',
         'sbCheatsMissingContinue(', 'sbLoadPnachPatches(', 'bdmGetLoadedUdpfsServerIp(now)', 'if (gRememberLastPlayed)',
         'host::app().deinit(']
at = [native.find(s) for s in steps]
check(all(a >= 0 for a in at) and at == sorted(at),
      'BdmLauncher::launch: the UDPFS server is read before the first file is mapped and again after the last question '
      '(missing or out of order: %r)' % [s for s, a in zip(steps, at) if a < 0])
branch = launch[launch.find('} else if (bdmDriverIsUDPBD(bdmCurrentDriver)) {'):]
branch = branch[:branch.find('\n    }\n')]
check('FAKE_MODULE_FLAG_DEV9' in branch and 'FAKE_MODULE_FLAG_SMAP' in branch,
      'bdmLaunchGame (bdmlaunch.cpp): the game\'s own DEV9 and SMAP are faked on udp')
check('netBlockProtocol == NET_BOOT_UDPFS ? "BDM_UFS_MODE" : "BDM_UDP_MODE"' in branch,
      'bdmLaunchGame (bdmlaunch.cpp): UDPFS IMG launches BDM_UFS_MODE, UDPBD launches BDM_UDP_MODE')

# 4. The CDVDMAN variant: BDM driver with DEV9, fakes SMAP, built and embedded.
check('#if defined(SMB_DRIVER) || defined(HTTP_DRIVER) || defined(USE_BDM_UDP)' in ioplib,
      'ioplib_util.c: the udp variant fakes the game\'s SMAP like SMB and HTTP')
target = ps2yaml[ps2yaml.find('  - name: bdm_udp_cdvdman\n'):]
target = target[:target.find('\n\n')]
check('defines: [BDM_DRIVER, USE_BDM_UDP, __USE_DEV9]' in target and 'libs: [bdm]' in target and
      'modules/iopcore/cdvdman/device-bdm.c' in target and 'modules/iopcore/cdvdman/dev9.c' in target,
      'ps2.yaml: bdm_udp_cdvdman is a BDM cdvdman with dev9 and bdm')
check('bdm_ata_cdvdman, bdm_udp_cdvdman, udpfs_cdvdman, pccf_cdvdman' in ps2yaml, 'ps2.yaml: bdm_udp_cdvdman is embedded')
check('IMPORT_BIN2C(bdm_udp_cdvdman_irx);' in extern_irx, 'extern_irx.h: bdm_udp_cdvdman_irx is declared')

# 5. The EE core: both modes parsed and their chains reloaded in order with the static IP.
check(re.search(r'BDM_CF_MODE = 32,\n\s*BDM_UDP_MODE,[^\n]*\n\s*BDM_UFS_MODE,', core_config) is not None,
      'coreconfig.h: BDM_UDP_MODE and BDM_UFS_MODE follow BDM_CF_MODE')
for mode in ('BDM_UDP_MODE', 'BDM_UFS_MODE'):
    check('{ "%s", eeCore::%s }' % (mode, mode) in system and
          'config->GameMode = sysCoreGameMode(mode_str);' in system,
          'system.cpp: %s is handed to the EE core' % mode)
check(re.search(r'OPL_MODULE_ID_PCCF = 60,\n(?:\s*//[^\n]*\n|\s*\n)*\s*OPL_MODULE_ID_SMAP_UDPBD,\n\s*OPL_MODULE_ID_UDPFS_SMAP,\n'
                r'\s*OPL_MODULE_ID_UDPFS_MINISTACK,\n\s*OPL_MODULE_ID_UDPFS_BD,\n\s*OPL_MODULE_ID_UDPFS_FHI,[^\n]*\n(?:\s*//[^\n]*\n)*\s*OPL_MODULE_ID_SMAP_INET,[^\n]*\n\s*OPL_MODULE_ID_SMAP_EENET,[^\n]*\n\s*OPL_MODULE_ID_COUNT', modules_h) is not None,
      'modules.h: the network block IDs are appended after PCCF')
case = iopmgr[iopmgr.find('case BDM_UDP_MODE:'):]
case = case[:case.find('break;') + 6]
check('case BDM_UFS_MODE:\n        case UDPFS_FILE_MODE: {' in case and '_strcpy(&ipArg[3], config->g_ps2_ip);' in case,
      'iopmgr.c: both modes pass ip=<static PS2 IP>')
check('LoadOPLModule(OPL_MODULE_ID_SMAP_UDPBD, 0, strlen(ipArg) + 1, ipArg);' in case,
      'iopmgr.c: UDPBD reloads smap_udpbd with its IP')
smap = case.find('LoadOPLModule(OPL_MODULE_ID_UDPFS_SMAP, 0, 0, NULL) > 0')
stack = case.find('LoadOPLModule(OPL_MODULE_ID_UDPFS_MINISTACK, 0, strlen(ipArg) + 1, ipArg) > 0')
bd = case.find('LoadOPLModule(config->GameMode == UDPFS_FILE_MODE ? OPL_MODULE_ID_UDPFS_FHI : OPL_MODULE_ID_UDPFS_BD, 0, 0, NULL);')
check(0 <= smap < stack < bd, 'iopmgr.c: UDPFS reloads smap, then ministack (with IP), then udpfs_bd, each after the one before')
check('config->GameMode != BDM_UDP_MODE &&\n        config->GameMode != BDM_UFS_MODE && config->GameMode != UDPFS_FILE_MODE && RA_TelemetryWanted(config)' in iopmgr,
      'iopmgr.c: no RA SMAP/SMSTCPIP beside the block driver')

modmgr = read('ee_core/src/modmgr.c')
required = function(modmgr, 'static int IsRequiredTransport(int id)', 'ee_core/src/modmgr.c')
start_failed = function(modmgr, 'static int RequiredTransportStartFailed(int id)', 'ee_core/src/modmgr.c')
check(all(m in required for m in ('OPL_MODULE_ID_PCCF', 'OPL_MODULE_ID_SMAP_UDPBD', 'OPL_MODULE_ID_UDPFS_SMAP',
                                  'OPL_MODULE_ID_UDPFS_MINISTACK', 'OPL_MODULE_ID_UDPFS_BD', 'OPL_MODULE_ID_SMBINIT')),
      'modmgr.c: required network-block and SMB startup modules are classified')
check('return id == OPL_MODULE_ID_SMBINIT ? moduleStartResult < 0 : moduleStartResult != 0;' in start_failed,
      'modmgr.c: successful non-resident smbinit is accepted, but a negative start result fails')
check('\n    if (IsRequiredTransport(id) && (result < 1 || RequiredTransportStartFailed(id)))\n        RequiredTransportFailed();' in modmgr,
      'modmgr.c: a required transport that loads but does not stay resident halts visibly')
check(modmgr.count('RequiredTransportFailed();') == 1,
      'modmgr.c: one check halts failed, empty, unpacked and non-resident required transports '
      '(test_ilink_game_transport.py plays each one through the real LoadOPLModule)')

# 6. The menu packs the right modules and nothing else that would take the adapter.
check('static int sysModeIsNetBlock(const char *mode_str)' in system and
      'return !strcmp(mode_str, "BDM_UDP_MODE") || !strcmp(mode_str, "BDM_UFS_MODE") || !strcmp(mode_str, "UDPFS_MODE");' in system,
      'system.cpp: both net-block modes are recognised')
check('modules &= ~(CORE_IRX_ETH | CORE_IRX_SMB | CORE_IRX_DECI2);' in system,
      'system.cpp: sendIrxKernelRAM never packs a second SMAP stack for net-block modes')
check('modules &= ~(CORE_IRX_ETH | CORE_IRX_DECI2);\n#ifdef TTY_UDP\n        modules &= ~CORE_IRX_DEBUG;\n#endif' in system,
      'system.cpp: sysLaunchLoaderElf strips udptty/DECI2 (not the PPC UART tty) for net-block modes')
check('SET_OPL_MOD_ID(OPL_MODULE_ID_SMAP_UDPBD)' in system and 'SET_OPL_MOD_ID(OPL_MODULE_ID_UDPFS_SMAP)' in system and
      'SET_OPL_MOD_ID(OPL_MODULE_ID_UDPFS_MINISTACK)' in system and 'SET_OPL_MOD_ID(OPL_MODULE_ID_UDPFS_BD)' in system,
      'system.cpp: the block chain modules are packed under their IDs')
check('sysHandOffAddress(config, mode_str, local_ip_address, local_netmask, local_gateway);' in system,
      'system.cpp: the launch hands the EE core its address through sysHandOffAddress')

# The address the game gets, through the production cache (NetSupport::getConfig) and the production handoff.
# The cache outlives lwIP: a PC launch tears lwIP down and still needs its DHCP lease, but once a UDP chain
# owns the adapter, only the static address that chain was loaded with is right.
netsupport = read('src/sources/netsupport.cpp')
address_program = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <string>
typedef unsigned char u8;
struct ip4_addr { unsigned int addr; };
#define ip4_addr1(a) ((u8)((a)->addr))
#define ip4_addr2(a) ((u8)((a)->addr >> 8))
#define ip4_addr3(a) ((u8)((a)->addr >> 16))
#define ip4_addr4(a) ((u8)((a)->addr >> 24))
static int udpbd, udpfs, lwipResult;
static struct ip4_addr live[3];
static int ps2_ip[4] = {10, 0, 0, 5}, ps2_netmask[4] = {255, 0, 0, 0}, ps2_gateway[4] = {10, 0, 0, 1};
static int udpHasLease;
static u8 udpLease[3][4];
static void udpNetGetActiveConfig(u8 ip[4], u8 mask[4], u8 gw[4]) {
    for (int i = 0; i < 4; i++) {
        if (ip) ip[i] = udpHasLease ? udpLease[0][i] : (u8)ps2_ip[i];
        if (mask) mask[i] = udpHasLease ? udpLease[1][i] : (u8)ps2_netmask[i];
        if (gw) gw[i] = udpHasLease ? udpLease[2][i] : (u8)ps2_gateway[i];
    }
}
static int bdmIsUDPBDLoaded(void) { return udpbd; }
static int udpfsGetModulesLoaded(void) { return udpfs; }
struct NetSupport {
    bool tcpipReady_;
    struct ip4_addr lastIP_, lastNM_, lastGW_;
    int readNetConfig(void) { lastIP_ = live[0]; lastNM_ = live[1]; lastGW_ = live[2]; return lwipResult; }
    int getConfig(u8 *ip_address, u8 *netmask, u8 *gateway);
};
struct EECoreConfig_t { char g_ps2_ip[16], g_ps2_netmask[16], g_ps2_gateway[16]; };
''' + function(netsupport, 'int NetSupport::getConfig(u8 *ip_address, u8 *netmask, u8 *gateway)', 'src/sources/netsupport.cpp') + '''
''' + function(system, 'static int sysModeIsNetBlock(const char *mode_str)', 'src/platform/system.cpp') + '''
''' + function(system, 'static void sysHandOffAddress(struct EECoreConfig_t *config, const char *mode_str, const u8 *ip, const u8 *netmask, const u8 *gateway)', 'src/platform/system.cpp') + r'''
static NetSupport net;
static int result;
static std::string launch(const char *mode) {
    u8 ip[4], mask[4], gw[4];
    struct EECoreConfig_t config;
    result = net.getConfig(ip, mask, gw);
    sysHandOffAddress(&config, mode, ip, mask, gw);
    return std::string(config.g_ps2_ip) + " " + config.g_ps2_netmask + " " + config.g_ps2_gateway;
}
int main(void) {
    const std::string lease = "192.168.1.50 255.255.255.0 192.168.1.1", fixed = "10.0.0.5 255.0.0.0 10.0.0.1", none = "0.0.0.0 0.0.0.0 0.0.0.0";
    const struct ip4_addr leased[3] = {{0x3201A8C0}, {0x00FFFFFF}, {0x0101A8C0}};
    const char *blocks[] = {"UDPFS_MODE", "BDM_UFS_MODE", "BDM_UDP_MODE"};

    /* lwIP never ran: the chain's static address, and nothing for a game with no network. */
    for (const char *mode : blocks)
        assert(launch(mode) == fixed);
    assert(launch("BDM_USB_MODE") == none);

    /* lwIP is up with a lease. */
    memcpy(live, leased, sizeof(live));
    net.tcpipReady_ = true;
    assert(launch("UDPFS_MODE") == lease && result >= 0 && launch("BDM_USB_MODE") == lease);
    /* A PC launch took lwIP down just before the handoff: the lease still holds. */
    net.tcpipReady_ = false;
    assert(launch("UDPFS_MODE") == lease && result < 0 && launch("ETH_MODE") == lease);

    /* Then a UDP chain took the adapter: the old lease is not its address. Still no lwIP to use. */
    for (int owner = 0; owner < 2; owner++) {
        udpbd = owner == 0;
        udpfs = owner == 1;
        for (const char *mode : blocks)
            assert(launch(mode) == fixed && result < 0);
        assert(launch("BDM_USB_MODE") == fixed && result < 0);
    }
    udpbd = udpfs = 0;

    /* A lease without a gateway is complete: no gateway from the other network. */
    net.tcpipReady_ = true;
    live[2].addr = 0;
    assert(launch("UDPFS_MODE") == "192.168.1.50 255.255.255.0 0.0.0.0");
    /* Up, but no address yet: all of the static one. */
    live[0].addr = 0;
    assert(launch("UDPFS_MODE") == fixed);

    /* Ministack DHCP lease overrides static fallback for all UDP modes. */
    net.tcpipReady_ = false;
    udpHasLease = 1;
    udpLease[0][0] = 192; udpLease[0][1] = 168; udpLease[0][2] = 0; udpLease[0][3] = 42;
    udpLease[1][0] = 255; udpLease[1][1] = 255; udpLease[1][2] = 255; udpLease[1][3] = 0;
    udpLease[2][0] = 192; udpLease[2][1] = 168; udpLease[2][2] = 0; udpLease[2][3] = 1;
    for (const char *mode : blocks)
        assert(launch(mode) == "192.168.0.42 255.255.255.0 192.168.0.1");
    udpHasLease = 0;
    return 0;
}
'''
with tempfile.TemporaryDirectory() as directory:
    cpp, exe = Path(directory) / 'address.cpp', Path(directory) / 'address'
    cpp.write_text(address_program, encoding='utf-8')
    built = subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', str(cpp), '-o', str(exe)], capture_output=True, text=True)
    ran = subprocess.run([str(exe)], capture_output=True, text=True) if built.returncode == 0 else built
    check(ran.returncode == 0, 'the address handed to the game: ' + ran.stderr[:1500])
# 7. UDPFS IMG: the game's udpfs_bd is pinned to the server the menu's device comes from, also when no address is set
# and the menu took the first server to answer. The production steps in order: the driver's record and the mstack:
# device that answers for it, the loader's query, the launch's two looks at it, its packing and the patch into the
# embedded module. A server that took the device over while the game's files were mapped stops the launch.
xchg = read('modules/network/udpfs_ministack/src/ministack_xchg.c')
server_program = r'''
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "modules/network/udpfs_ministack/include/mstack_xchg.h"
typedef uint32_t u32;
struct iomanX_iop_file_t;
static uint32_t ms_ip_get_ip(void) { return 0xC0A8010A; }
int mstack_xchg(const mstack_xchg_req_t *, mstack_xchg_reply_t *) { return -EIO; }
''' + between(xchg, 'static volatile uint32_t xchg_udpfs_server', 'xchg_dhcp_state = MSTACK_NET_STATIC;', 'ministack_xchg.c') + '\n' + \
    function(xchg, 'void mstack_set_udpfs_server(uint32_t ip)', 'ministack_xchg.c') + \
    function(xchg, 'static int xchg_devctl(', 'ministack_xchg.c') + r'''
enum { NET_BOOT_UDPBD, NET_BOOT_UDPFS };
static int udpbdModLoaded, udpbdNicClaimed, gUdpfsServerIp[4];
static struct { int loadedNetProtocol() { return NET_BOOT_UDPFS; } } gBdmSupport;
static int fileXioDevctl(const char *name, int cmd, void *arg, unsigned int arglen, void *buf, unsigned int buflen)
{
    assert(!strcmp(name, "mstack:") && ((uintptr_t)buf & 63) == 0); // the IOP writes it by DMA
    return udpbdModLoaded ? xchg_devctl(NULL, "", cmd, arg, arglen, buf, buflen) : -ENODEV;
}
''' + function(bdm, 'unsigned int bdmGetLoadedUdpfsServerIp(int ip[4])', 'src/sources/bdmsupport.cpp') + \
    'static u32 gSysUdpfsBdServerIp;\n' + function(system, 'void sysSetUdpfsBdServerIp(u32 ip)', 'src/platform/system.cpp') + \
    between(read('modules/network/udpfs_bd/src/main.c'), 'static volatile struct\n{', '0u};', 'udpfs_bd/src/main.c') + r'''
static u32 udpfs_bd_irx[64];
static int size_udpfs_bd_irx = sizeof(udpfs_bd_irx);
#define LOG(...) do { } while (0)
enum { _STR_UDPFS_SERVER_CHANGED = 7 };
static int _l(int id) { return id; }
static int unprepared, told;
static void sbUnprepare(void *) { unprepared++; }
struct Ui { void msgBox(int text, int, void *) { told = text; } };
namespace host { static Ui &ui() { static Ui u; return u; } }
static int loadedProtocol = NET_BOOT_UDPFS;
static int bdmGetLoadedNetProtocol(void) { return loadedProtocol; }
static struct { char bdmDriver[8]; } device = {"udp"}, *pDeviceData = &device;
static int bdmDriverIsUDPBD(const char *driver) { return !strcmp(driver, "udp"); }
static bool started;        /* the launch went on ... */
static int launchServer[4]; /* ... with this server */
/* The launch's two looks at the server. In between it maps the game's files, and another server may take over. */
static void map_files(u32 takes_over, u32 returns_to)
{
    struct { struct { int unused; } common; } image = {}, *settings = &image;
''' + between(native, '    int netBlockProtocol = bdmGetLoadedNetProtocol();', '\n    }\n', 'src/sources/bdmlaunch.cpp') + r'''
    if (takes_over)
        mstack_set_udpfs_server(takes_over);
    if (returns_to)
        mstack_set_udpfs_server(returns_to);
''' + between(native, '    if (udpfsImage) {\n        int now[4];', '\n    }\n', 'src/sources/bdmlaunch.cpp') + r'''
    started = true;
    memcpy(launchServer, udpfsServerIp, sizeof(launchServer));
}
static bool starts(u32 takes_over, u32 returns_to = 0)
{
    started = false;
    unprepared = told = 0;
    const bool known = udpbdModLoaded && xchg_udpfs_server != 0;
    map_files(takes_over, returns_to);
    assert(started ? unprepared == 0 && told == 0 : unprepared == (known ? 1 : 0) && told == _STR_UDPFS_SERVER_CHANGED);
    return started;
}
/* What the game's udpfs_bd starts with: the menu's copy, as the launch leaves it. */
static u32 launch(void)
{
    const size_t at = 37, words_in = sizeof(udpfs_bd_default_server) / sizeof(u32);
    u32 before[64];
    int udpfsServerIp[4];
    assert(starts(0));
    memcpy(udpfsServerIp, launchServer, sizeof(udpfsServerIp));
    {
        ''' + between(launch, 'u32 serverIp = ', 'sysSetUdpfsBdServerIp(serverIp);', 'src/sources/bdmlaunch.cpp') + r'''
    }
    memset(udpfs_bd_irx, 0x55, sizeof(udpfs_bd_irx));
    memcpy(&udpfs_bd_irx[at], (const void *)&udpfs_bd_default_server, sizeof(udpfs_bd_default_server));
    memcpy(before, udpfs_bd_irx, sizeof(before));
    {
        ''' + between(system, 'u32 serverIp = gSysUdpfsBdServerIp;', 'break;\n            }\n        }', 'src/platform/system.cpp') + r'''
    }
    for (size_t i = 0; i < 64; i++) // only the address, the struct's last word, may change
        assert(i == at + words_in - 1 || udpfs_bd_irx[i] == before[i]);
    return udpfs_bd_irx[at + words_in - 1];
}
static void address(int ip[4], u32 value)
{
    for (int i = 0; i < 4; i++)
        ip[i] = (value >> (24 - 8 * i)) & 0xFF;
}
int main(void)
{
    const u32 menu = 0x0A0D18C8, other = 0x0A0D1807;

    /* With no verified device owner, do not hand an unpinned fragment map to the game. */
    udpbdNicClaimed = udpbdModLoaded = 1;
    assert(!starts(0));
    mstack_set_udpfs_server(menu);
    assert(launch() == menu);
    /* An address saved since, its restart declined, does not move the device. */
    address(gUdpfsServerIp, other);
    assert(launch() == menu);
    mstack_set_udpfs_server(other); // a reconnect found another server
    assert(launch() == other);
    /* Another one answers while the files are mapped: those sectors are not on its image. The next launch is fine. */
    assert(!starts(menu) && launch() == menu);
    assert(starts(menu)); // the same server after a short break
    assert(!starts(other, menu)); // an intervening owner is not hidden by equal endpoints
    assert(launch() == menu);
    /* No other device cares: a UDPBD one, or USB while the UDPFS driver is loaded. */
    loadedProtocol = NET_BOOT_UDPBD;
    assert(starts(other));
    loadedProtocol = NET_BOOT_UDPFS;
    strcpy(device.bdmDriver, "usb");
    assert(starts(menu));
    strcpy(device.bdmDriver, "udp");

    /* A missing owner or failed query cannot prove the fragment map belongs to the configured server. */
    xchg_udpfs_server = xchg_udpfs_epoch = 0;
    assert(!starts(0));
    udpbdModLoaded = 0;
    assert(!starts(0));
    return 0;
}
'''
with tempfile.TemporaryDirectory() as directory:
    cpp, exe = Path(directory) / 'server.cpp', Path(directory) / 'server'
    cpp.write_text(server_program, encoding='utf-8')
    built = subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I' + str(root), str(cpp), '-o', str(exe)],
                           capture_output=True, text=True)
    ran = subprocess.run([str(exe)], capture_output=True, text=True) if built.returncode == 0 else built
    check(ran.returncode == 0, 'the UDPFS server the game is pinned to: ' + ran.stderr[:1500])
check('cfMode ? 0 : host::launch().raWorkBytes(' not in system and 'if (sysModeHasNoRATelemetry(mode_str)) {' in system,
      'system.cpp: every RA gate goes through sysModeHasNoRATelemetry')

if failures:
    print('Net-block OPL core checks FAILED:')
    for f in failures:
        print('  - ' + f)
    sys.exit(1)
print('net-block OPL core: picker, launch, CDVDMAN variant, EE reload, module packing and UDPFS server all wired')
