"""UDPFS Files games boot the OPL core when their own Loader Core says <OPL>.

The menu opens the ISO on udpfs_ioman, keeps it open across the IOP reset and hands cdvdman the server's
handle for it (ioctl2 0x80). After the reset the EE core loads udpfs_smap, udpfs_ministack and udpfs_fhi,
and udpfs_cdvdman reads the disc through udpfs_fhi's "udpfsfhi" exports. A game's VMCs are opened
read-write and kept open the same way; mmce_mcemu (the MMCE build, which UDPFS shares) moves their pages
through udpfs_cdvdman's udpfs_vmc_read/udpfs_vmc_write, exported at the oplutils ordinals of MMCE's own
page calls. This checks that wiring in the sources, runs the end of the real launch against a session that
moves to another server, and runs the real in-game reader and VMC exports (device-udpfs.c) against a stub
udpfs_fhi.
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


udpfs = read('src/sources/udpfssupport.cpp')
system = read('src/platform/system.cpp')
guigame = read('src/ui/guigame.cpp')
menusys = read('src/ui/menusys.cpp')
iopmgr = read('ee_core/src/iopmgr.c')
core_config = read('ee_core/include/coreconfig.h')
modmgr = read('ee_core/src/modmgr.c')
ps2yaml = read('ps2.yaml')
extern_irx = read('include/extern_irx.h')
cdvd_config = read('modules/iopcore/common/cdvd_config.h')
internal_h = read('modules/iopcore/cdvdman/internal.h')
ioplib = read('modules/iopcore/cdvdman/ioplib_util.c')
device = read('modules/iopcore/cdvdman/device-udpfs.c')
fhi = read('modules/network/udpfs_fhi/src/udpfs_fhi.c')
fhi_exports = read('modules/network/udpfs_fhi/src/exports.tab')
fhi_main = read('modules/network/udpfs_fhi/src/main.c')
cdvd_exports = read('modules/iopcore/cdvdman/exports.tab')
mcemu_h = read('modules/mcemu/mcemu.h')
mcemu_utils = read('modules/mcemu/mcemu_utils.h')
mcemu_imports = read('modules/mcemu/imports.lst')
mcemu_dev = read('modules/mcemu/device-mmce.c')
udpfs_h = read('include/udpfssupport.h')

# 1. The launch: the game's own Loader Core, else the UDPFS default.
launch = function(udpfs, 'void UdpfsSource::launch(item_list_t *itemList, int id, config_set_t *configSet)', 'udpfssupport.cpp')
pick = launch.find('int coreLoader = bdmNetBlockCoreLoader(configSet, NET_BOOT_UDPFS);')
native = launch.find('udpfsLaunchOplCore(itemList, game, configSet);')
scratch = launch.find('sbPrepare(game, configSet, size_smb_cdvdman_irx, smb_cdvdman_irx, &index, 0)')
check(0 <= pick < native < scratch, 'launch: the core is chosen, and the OPL core leg taken, before the Neutrino leg borrows the SMB IRX')
zso = launch.find('!strcasecmp(game->extension, ".zso")')
check(zso > pick and '_STR_NEUTRINO_BAD_FORMAT' in launch[zso:native] and '_STR_NEUTRINO_NOT_FOUND' in launch[zso:native] and
      'const bool requireOplChoice = bdmNetRequiresExplicitOpl(NET_BOOT_UDPFS);' in launch[pick:zso] and
      'if (!coreLoader && requireOplChoice)\n            return;' in launch[zso:native],
      'launch: unsupported files and missing Neutrino stop the launch when OPL requires opt-in')
check('_STR_NET_NEEDS_NEUTRINO' not in udpfs, 'udpfssupport.cpp: UDPFS Files is no longer Neutrino-only')
check(launch.find('GAME_FORMAT_USBLD') < pick, 'launch: a split (UL) game is refused before either core')

leg = function(udpfs, 'static void udpfsLaunchOplCore(', 'udpfssupport.cpp')
order = ['const u32 ownerEpoch = udpfsLaunchServer(&serverBefore);',
         'sysCheckVMC(udpfsPrefix, "/", vmc_name[vmc_id], 0, &vmc_superblock)',
         'sbPrepare(game, configSet, irx_size, static_cast<void **>(irx), &index, 1);',
         'settings = (struct cdvdman_settings_udpfs *)((u8 *)irx + index);',
         'sbEnsureIgrUsbDrivers(compatmask);',
         'settings->common.mediaLsnCount = sbGetMediaLsnCount(partname, isoBytes);',
         'settings->common.layer1_start = layer1_start;',
         'sbCheatsMissingContinue(&settings->common, result)',
         'sbLoadImage(udpfsPrefix, game->startup);',
         'int iso_file = fileXioOpen(partname, 0x1, 0666);',
         'fileXioIoctl2(iso_file, 0x80, NULL, 0, NULL, 0)',
         'settings->iso_handle = iso_handle;',
         'vmc_files[vmc_id] = fileXioOpen(vmc_path, 0x3, 0666);',
         'nativeVmcSlotWord(&mmce_mcemu_irx, size_mmce_mcemu_irx, vmc_id, mmceMcemuSlots, sizeof(udpfs_vmc_infos_t))',
         'udpfsLaunchServer(&serverAfter) != ownerEpoch',
         'mmceSendGameID(game->startup, NULL, vmcMask);',
         'host::app().deinit(NO_EXCEPTION, itemList->mode);',
         'settings->common.fakemodule_flags |= FAKE_MODULE_FLAG_DEV9;',
         'settings->common.fakemodule_flags |= FAKE_MODULE_FLAG_SMAP | FAKE_MODULE_FLAG_NO_NET;',
         'sysLaunchLoaderElf(filename, "UDPFS_MODE", irx_size, static_cast<void **>(irx), size_mcemu_irx, mmce_mcemu_irx, EnablePS2Logo, compatmask);']
at = [leg.find(s) for s in order]
check(all(a >= 0 for a in at) and at == sorted(at),
      'udpfsLaunchOplCore: prepare, size, layer 1, cheats, open the ISO and the VMCs last, keep their handles, tear down, launch UDPFS_MODE '
      '(missing or out of order: %r)' % [s for s, a in zip(order, at) if a < 0])
check('void *irx = &udpfs_cdvdman_irx;' in leg and 'int irx_size = size_udpfs_cdvdman_irx;' in leg,
      'udpfsLaunchOplCore: boots udpfs_cdvdman')
bail = leg[leg.find('if (iso_handle < 0) {'):]
bail = bail[:bail.find('settings->iso_handle')]
check('udpfsCloseFiles(iso_file, vmc_files);' in bail and 'sbUnprepare(&settings->common);' in bail and 'return;' in bail,
      'udpfsLaunchOplCore: an ISO that cannot be opened closes it, restores the patch zone and stays in the menu')
after = leg[leg.find('settings->iso_handle = iso_handle;'):]
vmc_bail = after[after.find('if (vmc_infos[vmc_id].fd < 0) {'):after.find('vmcMask |= 1 << vmc_id;')]
check('fileXioClose(vmc_files[vmc_id]);' in vmc_bail and '_STR_ERR_VMC_CONTINUE' in vmc_bail and
      'udpfsCloseFiles(iso_file, vmc_files);\n                    sbUnprepare(&settings->common);\n                    return;' in vmc_bail,
      'udpfsLaunchOplCore: a VMC the server will not open read-write may be skipped; declining closes everything and stays in the menu')
check(after.count('fileXioClose') == 1 and after.count('udpfsCloseFiles(') == 2,
      'udpfsLaunchOplCore: the ISO and the VMCs stay open across the reset')
pre = leg[:leg.find('compatmask = sbPrepare(')]
check('sysCheckVMC(udpfsPrefix, "/", vmc_name[vmc_id], 0, &vmc_superblock) > 0' in pre and '_STR_ERR_VMC_CONTINUE' in pre,
      'udpfsLaunchOplCore: VMCs are checked before anything is prepared')
check('static_assert(sizeof(udpfs_vmc_infos_t) == sizeof(mmce_vmc_infos_t)' in udpfs and 'if (vmc_infos[vmc_id].active)\n                size_mcemu_irx = size_mmce_mcemu_irx;' in leg,
      'udpfsLaunchOplCore: mcemu goes only with an active card, slots found once (shared with MMCE)')
cleanup = function(udpfs, 'void UdpfsSource::cleanUp(', 'udpfssupport.cpp')
check('udpfsIomanModLoaded = 0' not in cleanup and 'fileXioUmount' not in cleanup,
      'UdpfsSource::cleanUp leaves the udpfs_ioman chain (and the open ISO) alone')

# 2. The menu side resolves the same core everywhere; both cores use the game's VMCs.
check('bdmDefaultCoreForMode(sourceMode)' in guigame and 'bdmDefaultCoreForMode(sourceMode)' in menusys,
      'guigame.cpp / menusys.cpp: the menu resolves the source default')
check('backing->mode == UDPFS_MODE && loader == 0' not in guigame,
      'guiGameAutoCreateVmc: a UDPFS Files game on the OPL core gets its automatic VMC too (mmce_mcemu)')
check('!coreNeverNeutrino && compatDefaultCore == 1 ? "Neutrino" : "<OPL>"' in guigame,
      'compat dialog: the Default label names the resolved source default')
check('} else if (sourceMode == UDPFS_MODE) {' not in guigame, 'compat dialog: the UDPFS Files Loader row is no longer locked')

# 3. The menu packs the in-game chain and treats the mode as a net-block mode (no second SMAP, no RA, static IP).
check('!strcmp(mode_str, "UDPFS_MODE")' in function(system, 'static int sysModeIsNetBlock(', 'system.cpp'),
      'system.cpp: UDPFS_MODE is a net-block mode')
check('else if (!strcmp(mode_str, "UDPFS_MODE"))\n        modules |= CORE_IRX_UDPFS_FILES;' in system,
      'system.cpp: UDPFS_MODE packs CORE_IRX_UDPFS_FILES')
block = system[system.find('if (modules & CORE_IRX_UDPFS_FILES) {'):]
block = block[:block.find('\n    }\n')]
ids = [block.find('SET_OPL_MOD_ID(OPL_MODULE_ID_%s)' % m) for m in ('UDPFS_SMAP', 'UDPFS_MINISTACK', 'UDPFS_FHI')]
check(all(i >= 0 for i in ids) and ids == sorted(ids) and '&udpfs_fhi_irx' in block and 'udpfs_ioman' not in block,
      'system.cpp: UDPFS Files packs udpfs_smap, udpfs_ministack and udpfs_fhi (not udpfs_ioman)')

# 4. The EE core parses the mode and loads the chain in order, every module a required transport.
check(re.search(r'BDM_UFS_MODE,[^\n]*\n\s*UDPFS_FILE_MODE,', core_config) is not None, 'coreconfig.h: UDPFS_FILE_MODE follows BDM_UFS_MODE')
check('{ "UDPFS_MODE", eeCore::UDPFS_FILE_MODE }' in system and
      'config->GameMode = sysCoreGameMode(mode_str);' in system,
      'system.cpp: UDPFS_MODE is handed to the EE core')
case = iopmgr[iopmgr.find('case BDM_UDP_MODE:'):]
case = case[:case.find('break;') + 6]
check('case UDPFS_FILE_MODE: {' in case and
      'LoadOPLModule(config->GameMode == UDPFS_FILE_MODE ? OPL_MODULE_ID_UDPFS_FHI : OPL_MODULE_ID_UDPFS_BD, 0, 0, NULL);' in case,
      'iopmgr.c: UDPFS Files reloads smap and ministack, then udpfs_fhi in place of udpfs_bd')
check('config->GameMode != UDPFS_FILE_MODE && RA_TelemetryWanted(config)' in iopmgr, 'iopmgr.c: no RA stack beside udpfs_fhi')
check('OPL_MODULE_ID_UDPFS_FHI' in function(modmgr, 'static int IsRequiredTransport(int id)', 'modmgr.c'),
      'modmgr.c: udpfs_fhi is a required transport')

# 5. The IOP side: the cdvdman variant, its settings, the SMAP fake, the module and how both are built.
check(re.search(r'struct cdvdman_settings_udpfs\n\{\n\s*struct cdvdman_settings_common common;\n\s*int iso_handle;\n\s*u32 server_ip;[^\n]*\n\} __attribute__\(\(packed\)\);', cdvd_config) is not None,
      'cdvd_config.h: cdvdman_settings_udpfs is the common block, the ISO handle and its server')
check('#elif UDPFS_DRIVER\n#define CDVDMAN_SETTINGS_TYPE cdvdman_settings_udpfs' in internal_h, 'internal.h: UDPFS_DRIVER selects its settings')
check('#if defined(SMB_DRIVER) || defined(HTTP_DRIVER) || defined(USE_BDM_UDP) || defined(UDPFS_DRIVER)\n    {"SMAP.IRX"' in ioplib,
      'ioplib_util.c: udpfs_cdvdman fakes the game\'s SMAP')
target = ps2yaml[ps2yaml.find('  - name: udpfs_cdvdman\n'):]
target = target[:target.find('\n\n')]
check('defines: [UDPFS_DRIVER, __USE_DEV9]' in target and 'modules/iopcore/cdvdman/device-udpfs.c' in target and
      'modules/iopcore/cdvdman/dev9.c' in target and 'libs:' not in target, 'ps2.yaml: udpfs_cdvdman is a DEV9 cdvdman without bdm')
target = ps2yaml[ps2yaml.find('  - name: udpfs_fhi\n'):]
target = target[:target.find('\n\n')]
check('defines: [FEATURE_UDPFS_FHI, UDPRDMA_MAX_SOCKETS=1]' in target and 'modules/network/udpfs_fhi/src/udpfs_fhi.c' in target,
      'ps2.yaml: udpfs_fhi is the FHI build of the shared transport')
check('udpfs_ioman, udpfs_fhi,' in ps2yaml and 'bdm_udp_cdvdman, udpfs_cdvdman,' in ps2yaml, 'ps2.yaml: both IRX are embedded')
check('IMPORT_BIN2C(udpfs_cdvdman_irx);' in extern_irx and 'IMPORT_BIN2C(udpfs_fhi_irx);' in extern_irx, 'extern_irx.h: both IRX are declared')

# The export indices device-udpfs.c reads are the ones the module declares.
exports = re.findall(r'DECLARE_EXPORT\((\w+)\)', fhi_exports)
check('DECLARE_EXPORT_TABLE(udpfsfhi, 1, 1)' in fhi_exports and exports[4:7] == ['udpfs_fhi_read', 'udpfs_fhi_connected', 'udpfs_fhi_write'],
      'udpfs_fhi exports.tab: library "udpfsfhi", [4] read, [5] connected, [6] write')
check('getModInfo("udpfsfhi", &info)' in device and 'fp_udpfs_fhi_read = (void *)info.exports[4];' in device and
      'fp_udpfs_fhi_connected = (void *)info.exports[5];' in device and 'fp_udpfs_fhi_write = (void *)info.exports[6];' in device,
      'device-udpfs.c: binds [4] to [6] of "udpfsfhi"')
write_fn = function(fhi, 'int udpfs_fhi_write(', 'udpfs_fhi.c')
check('WaitSema(g_sema);' in write_fn and 'udpfs_core_bwrite(handle, (uint64_t)sector, buffer, count, 512)' in write_fn,
      'udpfs_fhi_write: locked 512-byte BWRITE of the caller\'s handle')

# The VMC path: udpfs_cdvdman exports its page calls at the oplutils ordinals mmce_cdvdman uses for its
# own, which is what lets UDPFS run mmce_mcemu: an IRX imports by ordinal, never by name.
oplutils = cdvd_exports[cdvd_exports.find('DECLARE_EXPORT_TABLE(oplutils, 1, 2)'):]
oplutils = oplutils[:oplutils.find('END_EXPORT_TABLE')]
check('#ifdef MMCE_DRIVER\n\tDECLARE_EXPORT(mmce_read_offset)\n\tDECLARE_EXPORT(mmce_write_offset)\n#endif\n'
      '#ifdef UDPFS_DRIVER\n\tDECLARE_EXPORT(udpfs_vmc_read)' in oplutils and 'DECLARE_EXPORT(udpfs_vmc_write)' in oplutils
      and oplutils.find('#ifdef MMCE_DRIVER') > oplutils.find('#endif') > oplutils.find('#ifdef BDM_DRIVER'),
      'cdvdman exports.tab: oplutils [6]/[7] are mmce_read_offset/mmce_write_offset with MMCE and udpfs_vmc_read/write with UDPFS')
# The server the handle belongs to: udpfs_cdvdman exports it, udpfs_fhi imports it by ordinal and binds its
# session before the first discovery. A game started from the PC names that PC; a listed game names nobody.
check('DECLARE_EXPORT(udpfs_vmc_write) // MCEMU (mmce_mcemu)\'s mmce_write_offset\n\tDECLARE_EXPORT(udpfs_handle_server)' in oplutils,
      'cdvdman exports.tab: oplutils [8] is udpfs_handle_server with UDPFS')
fhi_oplutils = read('modules/network/udpfs_fhi/include/oplutils.h')
check('DECLARE_IMPORT_TABLE(oplutils, 1, 2)' in fhi_oplutils and 'DECLARE_IMPORT(8, udpfs_handle_server)' in fhi_oplutils and
      'oplutils_IMPORTS_start\nI_udpfs_handle_server\noplutils_IMPORTS_end' in read('modules/network/udpfs_fhi/src/imports.lst'),
      'udpfs_fhi: imports udpfs_handle_server at that ordinal')
fhi_begin = function(fhi, 'void udpfs_fhi_start(', 'udpfs_fhi.c')
check(0 <= fhi_begin.find('udpfs_core_set_server(udpfs_handle_server());') < fhi_begin.find('udpfs_fhi_try_connect();'),
      'udpfs_fhi_start: the server is set before the first discovery')
core_init = function(read('modules/network/udpfs_shared/src/udpfs_core.c'), 'int udpfs_core_init(', 'udpfs_core.c')
check(0 <= core_init.find('udprdma_set_server(g_socket, g_only_server);') < core_init.find('udprdma_discover('),
      'udpfs_core_init: every discovery, reconnects included, obeys it')
pc_launch = function(read('src/sources/pclaunch.cpp'), 'static void pcLaunch(', 'pclaunch.cpp')
check('settings->iso_handle = l->handle;\n    settings->server_ip = raPcLaunchHostIP();' in pc_launch,
      'pclaunch.cpp: the handle goes with the PC that sent it')
# A listed game is pinned to the server its files were opened on. The real launch from its first open to its last,
# with the session moving at each point where it can: with no address set, another server may take it over, and the
# numbers the first one gave are then other files. Such a launch opens nothing in the game and returns to the menu.
first_look = leg[leg.find('    u32 serverBefore;\n'):leg.find('    // VMCs first, before any state is prepared')]
ioman = read('modules/network/udpfs_ioman/src/udpfs_ioman.c')
opens = leg[leg.find('    int iso_file = fileXioOpen('):leg.find('    // MMCE cross-device game-id (#261)')]
server_program = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <initializer_list>
typedef unsigned int u32;
#define LOG(...) do { } while (0)
#define UDPFS_DEVCTL_SERVER_IP 0x55460002
#define UDPFS_DEVCTL_IP_CONFLICT 0x55460001
enum { _STR_ERR_FILE_INVALID, _STR_ERR_VMC_CONTINUE, _STR_UDPFS_SERVER_CHANGED, NOTHING };
static const char *const texts[] = {"invalid", "skip %s in slot %d?", "changed"};
static const char *_l(int id) { return texts[id]; }
struct cdvdman_settings_udpfs { struct { int unused; } common; int iso_handle; u32 server_ip; };
typedef struct { int active, fd, flags, specs; } udpfs_vmc_infos_t;
static u32 mmce_mcemu_irx[sizeof(udpfs_vmc_infos_t) / sizeof(u32)];
static int size_mmce_mcemu_irx, mmceMcemuSlots[2];
static int nativeVmcSlotWord(void *, int, int, int *, unsigned int) { return -1; }

static const int A[4] = {10, 13, 24, 200}, B[4] = {10, 13, 24, 7}, DOWN[4] = {0, 0, 0, 0};
enum { NEVER, WHILE_PREPARING, AFTER_ISO, AFTER_VMC1, AFTER_VMC2, IN_DIALOG };
static const int *session, *moves_to, *moves_again_to;
static int moves_at, moves_again_at;
static int udpfsIomanModLoaded = 1;
static volatile uint32_t g_udpfs_owner, g_udpfs_owner_epoch;
struct iomanX_iop_file_t;
static int arp_ip_conflict(uint8_t *) { return 0; }
static int udpfs_core_init(void) { return session == DOWN ? -1 : 0; }
static uint32_t udpfs_core_server_ip(void)
{
    return ((u32)session[0] << 24) | ((u32)session[1] << 16) | ((u32)session[2] << 8) | (u32)session[3];
}
''' + ''.join(function(ioman, head, 'udpfs_ioman.c') for head in (
    'static void udpfs_connect(void)', 'static int udpfs_devctl(')) + r'''
static void reached(int point)
{
    if (point == moves_at) { session = moves_to; udpfs_connect(); }
    if (point == moves_again_at) { session = moves_again_to; udpfs_connect(); }
}
static int fileXioDevctl(const char *name, int cmd, void *arg, unsigned int arglen, void *buf, unsigned int buflen)
{
    assert(cmd == UDPFS_DEVCTL_SERVER_IP && buflen == 8);
    return udpfs_devctl(NULL, name, cmd, arg, arglen, buf, buflen);
}
static int files, opened, cards_refused, cards_open, unprepared, shown; /* cards: 1 for slot 1, 2 for slot 2, 3 for both */
static const char *second = "CARD2";
static int fileXioOpen(const char *path, int flags, int)
{
    const int card = flags != 3 ? 0 : strstr(path, "CARD1") ? 1 : 2;
    if (card & cards_refused)
        return -13;
    files++;
    reached(AFTER_ISO + opened++);
    return opened;
}
static int fileXioIoctl2(int fd, int cmd, void *, unsigned int, void *, unsigned int) { assert(cmd == 0x80); return 40 + fd; }
static int fileXioClose(int) { return --files; }
static void sbUnprepare(void *) { unprepared++; }
struct Ui {
    void warning(const char *, int) { assert(0); }
    int msgBox(const char *text, int, void *)
    {
        shown = text == texts[_STR_UDPFS_SERVER_CHANGED] ? _STR_UDPFS_SERVER_CHANGED : _STR_ERR_VMC_CONTINUE;
        reached(IN_DIALOG);
        return 1;
    }
};
namespace host { static Ui &ui() { static Ui u; return u; } }
''' + ''.join(function(udpfs, head, 'udpfssupport.cpp') for head in (
    'static void udpfsCloseFiles(', 'static u32 udpfsLaunchServer(')) + r'''
static u32 pinned; /* the server the game is given, as in a sockaddr */
static const u32 not_started = 0xFFFFFFFF;
static void launch(void)
{
    struct cdvdman_settings_udpfs image = {}, *settings = &image;
    char partname[] = "udpfs:DVD/GAME.ISO", vmc_name[2][32] = {"CARD1"};
    const char *udpfsPrefix = "udpfs:";
    int vmc_id, size_mcemu_irx = 0, vmcMask = 0, vmc_files[2] = {-1, -1};
    udpfs_vmc_infos_t vmc_infos[2] = {};
    vmc_infos[0].active = vmc_infos[1].active = 1;
    strcpy(vmc_name[1], second);
    image.server_ip = 0x01020304; /* an earlier launch from the PC that did not boot */
''' + first_look + r'''
    reached(WHILE_PREPARING);
''' + opens + r'''
    assert(settings->iso_handle == 41 && vmcMask == vmc_infos[0].active + 2 * vmc_infos[1].active);
    cards_open = vmcMask;
    (void)size_mcemu_irx;
    pinned = settings->server_ip;
}
static u32 launchWith(const int *from, int point, const int *to, int again = NEVER, const int *again_to = DOWN)
{
    session = from;
    g_udpfs_owner = g_udpfs_owner_epoch = 0;
    udpfs_connect();
    moves_at = point;
    moves_to = to;
    moves_again_at = again;
    moves_again_to = again_to;
    files = opened = unprepared = 0;
    shown = NOTHING;
    pinned = not_started;
    launch();
    if (pinned == not_started)
        assert(files == 0 && unprepared == (from == DOWN ? 0 : 1) && shown == _STR_UDPFS_SERVER_CHANGED);
    else
        assert(files == 1 + (cards_open & 1) + (cards_open >> 1) && unprepared == 0 && shown != _STR_UDPFS_SERVER_CHANGED);
    return pinned;
}
int main(void)
{
    const u32 a = 0xC8180D0A;

    assert(launchWith(A, NEVER, A) == a && cards_open == 3);
    for (int point : {WHILE_PREPARING, AFTER_ISO, AFTER_VMC1, AFTER_VMC2})
        assert(launchWith(A, point, B) == not_started);
    /* A card the server will not open for writing: the question may wait for minutes. */
    cards_refused = 3;
    assert(launchWith(A, NEVER, A) == a && cards_open == 0 && shown == _STR_ERR_VMC_CONTINUE);
    assert(launchWith(A, IN_DIALOG, B) == not_started);
    cards_refused = 0;
    /* "card1" may be the same file: slot 2 has it only when slot 1 could not open its own. */
    second = "card1";
    assert(launchWith(A, NEVER, A) == a && cards_open == 1 && shown == NOTHING);
    cards_refused = 1;
    assert(launchWith(A, NEVER, A) == a && cards_open == 2 && shown == _STR_ERR_VMC_CONTINUE);
    cards_refused = 0;
    second = "CARD2";

    /* A temporary disconnect retains the last owner. A takeover followed by a drop or return
     * to A is still a different generation and must not launch. No known owner is not safe. */
    assert(launchWith(A, AFTER_VMC2, DOWN) == a && opened == 3);
    assert(launchWith(A, WHILE_PREPARING, B, AFTER_VMC1, DOWN) == not_started);
    assert(launchWith(A, AFTER_ISO, B, AFTER_VMC2, A) == not_started && opened == 3);
    assert(launchWith(A, AFTER_ISO, DOWN, AFTER_VMC2, A) == a && opened == 3);
    assert(launchWith(DOWN, NEVER, DOWN) == not_started);
    assert(launchWith(DOWN, WHILE_PREPARING, A) == not_started);
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    cpp, exe = Path(tmp) / 'server.cpp', Path(tmp) / 'server'
    cpp.write_text(server_program, encoding='utf-8')
    built = subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Wno-unused-parameter', '-Werror', str(cpp), '-o', str(exe)], capture_output=True, text=True)
    ran = subprocess.run([str(exe)], capture_output=True, text=True) if built.returncode == 0 else built
    check(ran.returncode == 0, 'udpfsLaunchOplCore: the game is pinned to the one server its files were opened on: ' + ran.stderr[:1500])
check('#define I_mmce_read_offset DECLARE_IMPORT(6, mmce_read_offset)' in mcemu_utils and
      '#define I_mmce_write_offset DECLARE_IMPORT(7, mmce_write_offset)' in mcemu_utils and
      '#ifdef MMCE_DRIVER\nI_mmce_read_offset\nI_mmce_write_offset\n#endif' in mcemu_imports and 'UDPFS_DRIVER' not in mcemu_imports,
      'mcemu: imports the page calls at the ordinals both cdvdman builds export')
check('#ifdef MMCE_DRIVER\n    int fd;' in mcemu_h, 'mcemu.h: the card carries fd (MMCE) or the server handle (UDPFS)')
check(re.search(r'typedef struct\n\{\n\s*int active;[^\n]*\n\s*int fd;[^\n]*\n\s*int flags;[^\n]*\n\s*vmc_spec_t specs;[^\n]*\n\} udpfs_vmc_infos_t;', udpfs_h) is not None,
      'udpfssupport.h: udpfs_vmc_infos_t matches McImageSpec with UDPFS_DRIVER (active, fd, flags, spec)')
check('mmce_write_offset(vmc_fd, offset, vmcSpec[mc_num].cspec.PageSize, buf)' in mcemu_dev and
      'mmce_read_offset(vmc_fd, offset, vmcSpec[mc_num].cspec.PageSize, buf)' in mcemu_dev, 'mcemu device-mmce.c: pages go through oplutils [6]/[7]')
check(not (root / 'modules/mcemu/device-udpfs.c').exists() and
      '  - name: udpfs_mcemu\n' not in ps2yaml and 'udpfs_mcemu' not in extern_irx,
      'mcemu: no separate UDPFS build; mmce_mcemu serves UDPFS')
check(fhi_main.find('udpfs_fhi_init() < 0') < fhi_main.find('RegisterLibraryEntries(&_exp_udpfsfhi)') < fhi_main.find('udpfs_fhi_start();'),
      'udpfs_fhi main.c: create, register, then connect')
start_fn = function(fhi, 'void udpfs_fhi_start(', 'udpfs_fhi.c')
check(0 <= start_fn.find('udpfs_fhi_try_connect();') < start_fn.find('StartThread(g_tid, NULL);'),
      'udpfs_fhi_start: first connect attempt, then the watchdog thread')
cleanup_fn = function(fhi, 'void udpfs_fhi_cleanup(', 'udpfs_fhi.c')
register = fhi_main[fhi_main.find('RegisterLibraryEntries(&_exp_udpfsfhi)'):]
check('DeleteThread(g_tid);' in cleanup_fn and 'DeleteSema(g_sema);' in cleanup_fn and
      0 <= register.find('udpfs_fhi_cleanup();') < register.find('MODULE_NO_RESIDENT_END'),
      'udpfs_fhi main.c: a failed registration frees the semaphore and the watchdog thread')
read_fn = function(fhi, 'int udpfs_fhi_read(', 'udpfs_fhi.c')
check('WaitSema(g_sema);' in read_fn and 'udpfs_core_bread(handle, (uint64_t)sector, buffer, count, 512)' in read_fn,
      'udpfs_fhi_read: locked 512-byte BREAD of the caller\'s handle')
connect = function(fhi, 'static void udpfs_fhi_try_connect(', 'udpfs_fhi.c')
check('WaitSema(g_sema);' in connect and 'udpfs_core_exit' not in fhi, 'udpfs_fhi: discovery under the read lock, socket bound once')

# 6. The in-game reader, compiled against a stub udpfs_fhi.
STUB_INTERNAL = r'''
#pragma once
#include <stdint.h>
#include <string.h>
#include <stdio.h>
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64; typedef int32_t s32;
typedef struct { int attr, option, initial, max; } iop_sema_t;
#define SA_THPRI 1
#define SCECdErNO 0
#define SCECdErREAD 0x30
#define SCECdErTRMOPN 0x31
#define SCECdComplete 2
#define DPRINTF(...) do { } while (0)
struct cdvdman_settings_common { int dummy; };
struct cdvdman_settings_udpfs { struct cdvdman_settings_common common; int iso_handle; u32 server_ip; };
int CreateSema(iop_sema_t *s);
int WaitSema(int s);
int SignalSema(int s);
int DelayThread(int us);
void cdvdman_vmc_io_begin(int is_write);
void cdvdman_vmc_io_end(void);
'''
STUB_IOPLIB = r'''
#pragma once
typedef struct { unsigned short version; void **exports; } modinfo_t;
int getModInfo(char *modname, modinfo_t *info);
'''
STUB_DEVICE = r'''
#pragma once
void DeviceInit(void); void DeviceDeinit(void); int DeviceReady(void); void DeviceFSInit(void);
void DeviceLock(void); void DeviceUnmount(void); void DeviceStop(void);
int DeviceReadSectors(u64 lsn, void *buffer, unsigned int sectors);
int udpfs_vmc_read(int handle, unsigned int offset, unsigned int size, unsigned char *buffer);
int udpfs_vmc_write(int handle, unsigned int offset, unsigned int size, const unsigned char *buffer);
u32 udpfs_handle_server(void);
'''
HARNESS = r'''
#include <assert.h>
#include "internal.h"
#include "device.h"
#include "ioplib_util.h"
struct cdvdman_settings_udpfs cdvdman_settings;
static int resident = 1, connected = 1, connect_after = -1, delays, held, calls, fail_next;
static unsigned char disc[64 * 2048];
static unsigned last_sector, last_count; static int last_handle;
static unsigned char vmc[16 * 512]; static int read_only, vmc_busy, vmc_writes;
void cdvdman_vmc_io_begin(int is_write) { assert(!vmc_busy); vmc_busy = 1; vmc_writes += is_write; }
void cdvdman_vmc_io_end(void) { assert(vmc_busy && !held); vmc_busy = 0; }
int CreateSema(iop_sema_t *s) { (void)s; return 1; }
int WaitSema(int s) { (void)s; assert(!held); held = 1; return 0; }
int SignalSema(int s) { (void)s; assert(held); held = 0; return 0; }
int DelayThread(int us) { (void)us; delays++; if (connect_after >= 0 && delays >= connect_after) connected = 1; return 0; }
static int fhi_read(int handle, void *buffer, u32 sector, u32 count)
{
    calls++; last_handle = handle; last_sector = sector; last_count = count;
    assert(((unsigned long)buffer & 3) == 0);           /* the network path writes words */
    if (!connected) return -5;
    if (fail_next > 0) { fail_next--; connected = 0; return -5; }  /* a dropped session */
    if (handle == 7) memcpy(buffer, vmc + sector * 512, count * 512);
    else memcpy(buffer, disc + sector * 512, count * 512);
    return (int)count;
}
static int fhi_connected(void) { return connected; }
static int fhi_write(int handle, const void *buffer, u32 sector, u32 count)
{
    calls++; last_handle = handle; last_sector = sector; last_count = count;
    assert(((unsigned long)buffer & 3) == 0);
    if (!connected) return -5;
    if (fail_next > 0) { fail_next--; connected = 0; return -5; }
    if (read_only) return -13;                                     /* udpfsd: EACCES */
    memcpy(vmc + sector * 512, buffer, count * 512);
    return (int)count;
}
static void *table[7] = {0, 0, 0, 0, (void *)fhi_read, (void *)fhi_connected, (void *)fhi_write};
int getModInfo(char *modname, modinfo_t *info)
{
    assert(memcmp(modname, "udpfsfhi", 8) == 0);
    if (!resident) return 0;
    info->exports = table;
    return 1;
}
int main(void)
{
    static unsigned char out[4 * 2048] __attribute__((aligned(64)));
    for (unsigned i = 0; i < sizeof(disc); i++) disc[i] = (unsigned char)(i * 7 + i / 2048);
    cdvdman_settings.iso_handle = 42;
    /* The launcher stores the address as in a sockaddr; the transport compares a.b.c.d with a on top. */
    assert(udpfs_handle_server() == 0);
    memcpy(&cdvdman_settings.server_ip, (const u8[]) {192, 168, 1, 20}, 4);
    assert(udpfs_handle_server() == 0xC0A80114);
    DeviceInit();

    /* udpfs_fhi not resident: reads fail fast and never call through a stale pointer. */
    resident = 0; DeviceFSInit();
    assert(DeviceReadSectors(0, out, 1) == SCECdErREAD && calls == 0);

    /* The server never answers at start: a bounded wait, then fail fast until it is back. */
    resident = 1; connected = 0; delays = 0; DeviceFSInit();
    assert(delays == 300);
    assert(DeviceReadSectors(0, out, 1) == SCECdErREAD && calls == 0);
    connected = 1;
    assert(DeviceReadSectors(3, out, 2) == SCECdErNO);  /* a late server recovers on the next read */
    assert(last_handle == 42 && last_sector == 12 && last_count == 8 && !memcmp(out, disc + 3 * 2048, 2 * 2048));

    /* A session that drops mid-read is waited for and the read resumes on the kept handle. */
    calls = 0; delays = 0; fail_next = 1; connect_after = 5;
    assert(DeviceReadSectors(9, out, 4) == SCECdErNO);
    assert(calls == 2 && delays == 5 && !memcmp(out, disc + 9 * 2048, 4 * 2048));

    /* A server that stays away fails the read once the wait runs out, and releases the lock. */
    calls = 0; delays = 0; fail_next = 1; connect_after = -1;
    assert(DeviceReadSectors(1, out, 1) == SCECdErREAD);
    assert(calls == 1 && delays == 300 && !held);

    /* VMC pages: a write lands at its sector of the VMC's own handle and reads back. */
    static unsigned char page[513] __attribute__((aligned(64))), back[512] __attribute__((aligned(64)));
    connected = 1; calls = 0;
    for (int i = 0; i < 512; i++) page[i] = (unsigned char)(i ^ 0x5A);
    assert(udpfs_vmc_write(7, 3 * 512, 512, page) == 1 && last_handle == 7 && last_sector == 3 && last_count == 1);
    assert(!memcmp(vmc + 3 * 512, page, 512) && vmc_writes == 1);
    assert(udpfs_vmc_read(7, 3 * 512, 512, back) == 1 && !memcmp(back, page, 512));
    /* mcemu's page buffer need not be word aligned: it is bounced, both ways. */
    memmove(page + 1, page, 512);
    assert(udpfs_vmc_write(7, 5 * 512, 512, page + 1) == 1 && !memcmp(vmc + 5 * 512, page + 1, 512));
    assert(udpfs_vmc_read(7, 5 * 512, 512, page + 1) == 1 && !memcmp(page + 1, vmc + 5 * 512, 512));
    /* A partial page is refused without touching the server. */
    calls = 0;
    assert(udpfs_vmc_write(7, 100, 512, back) == 0 && udpfs_vmc_read(7, 0, 16, back) == 0 && calls == 0);
    /* A dropped session during a save is waited for and the page written on the kept handle. */
    delays = 0; fail_next = 1; connect_after = 3;
    assert(udpfs_vmc_write(7, 2 * 512, 512, back) == 1 && delays == 3 && !memcmp(vmc + 2 * 512, back, 512));
    /* A read-only share fails the save (mcemu reports it) after its retries, and never hangs. */
    read_only = 1; calls = 0; delays = 0; connect_after = -1;
    assert(udpfs_vmc_write(7, 4 * 512, 512, back) == 0 && calls == 3 && delays == 0 && !held && !vmc_busy);
    /* No server since boot: fail fast. */
    read_only = 0; connected = 0; calls = 0; resident = 1; delays = 0; DeviceFSInit();
    calls = 0; delays = 0;
    assert(udpfs_vmc_read(7, 0, 512, back) == 0 && calls == 0 && delays == 0);
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    (tmp / 'internal.h').write_text(STUB_INTERNAL, encoding='utf-8')
    (tmp / 'ioplib_util.h').write_text(STUB_IOPLIB, encoding='utf-8')
    (tmp / 'device.h').write_text(STUB_DEVICE, encoding='utf-8')
    (tmp / 'device-udpfs.c').write_text(device, encoding='utf-8')
    (tmp / 'harness.c').write_text(HARNESS, encoding='utf-8')
    exe = tmp / ('harness' + ('.exe' if sys.platform == 'win32' else ''))
    build = subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-Wno-pointer-to-int-cast', '-I', str(tmp),
                            str(tmp / 'device-udpfs.c'), str(tmp / 'harness.c'), '-o', str(exe)], capture_output=True, text=True)
    if build.returncode != 0:
        failures.append('device-udpfs.c harness did not compile:\n' + build.stderr)
    elif subprocess.run([str(exe)]).returncode != 0:
        failures.append('device-udpfs.c: the in-game reader misbehaved against the stub udpfs_fhi')

if failures:
    print('UDPFS Files OPL core checks FAILED:')
    for f in failures:
        print('  - ' + f)
    sys.exit(1)
print('UDPFS Files OPL core: core picker, launch leg, module packing, EE chain, cdvdman variant and in-game reader OK')
