#ifndef __OPL_H
#define __OPL_H

#include <tamtypes.h>
#include <kernel.h>
#include <sifrpc.h>
#include <hdd-ioctl.h>
#include "opl-hdd-ioctl.h"
#include <iopcontrol.h>
#include <iopheap.h>
#include <string.h>
#include <loadfile.h>
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdlib.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <sbv_patches.h>
#include <libcdvd.h>
#include <libpad.h>
#include <libmc.h>
// NetMan is a C library; older SDK headers do not supply linkage guards.
#ifdef __cplusplus
extern "C" {
#endif
#include <netman.h>
#ifdef __cplusplus
}
#endif
#include <ps2ips.h>
#include <debug.h>
#include <gsKit.h>
#include <dmaKit.h>
#include <malloc.h>
#include <math.h>
#include <osd_config.h>
#include <libpwroff.h>
#include <usbhdfsd-common.h>
#include <smod.h>
#include <smem.h>
#include <debug.h>
#include <ps2smb.h>
#include "config.h"
#include "fntsys.h"

#include "include/hddsupport.h"
#include "include/supportbase.h"
#include "include/bdmsupport.h"

// Last Played Auto Start
#include <time.h>

// Master password for disabling the parental lock.
#define OPL_PARENTAL_LOCK_MASTER_PASS "989765"

// IO type IDs
#define IO_CUSTOM_SIMPLEACTION  1 // handler for parameter-less actions
#define IO_MENU_UPDATE_DEFFERED 2
#define IO_IDLE_TITLE           3 // background CFG title lookup, separate from foreground actions
// One past the highest id above -- sizes ioman's per-type diagnostic counters. Keep in step if a
// new IO type is ever added, or that type simply goes uncounted (the accessors bounds-check).
#define IO_REQ_TYPE_COUNT       4


#define OPL_VMODE_CHANGE_CONFIRMATION_TIMEOUT_MS 10000

int oplPath2Mode(const char *path);
int oplGetAppImageByMode(int mode, char *folder, int isRelative, char *value, char *suffix, GSTEXTURE *resultTex, short psm);
int oplScanApps(int (*callback)(const char *path, config_set_t *appConfig, void *arg), void *arg);
int oplShouldAppsUpdate(void);
config_set_t *oplGetLegacyAppsConfig(void);
config_set_t *oplGetLegacyAppsInfo(char *name);

void setErrorMessageWithCode(int strId, int error);
void setErrorMessageWithCodeAndDetail(int strId, int error, const char *detail);
void setErrorMessagePathCode(int strId, const char *path, int error);
void appendErrorMessageWithCode(int strId, int error);
// Drop a queued error only when it is the exact condition that subsequently recovered. This avoids
// hiding an unrelated notification merely because a later storage probe happened to succeed.
void clearErrorMessageIf(int strId);
int saveConfig(int types, int showUI);
void applyConfig(int themeID, int langID, int skipDeviceRefresh);
// True only while init() is rendering the initial boot splash. GUI code uses this to keep the
// normal deferred-operation spinner out of the startup presentation without changing runtime UI.
int oplIsBootInProgress(void);
void menuDeferredUpdate(void *data);
void moduleUpdateMenu(int mode, int themeChanged, int langChanged);
void oplBootPageArrived(int mode); // a massN: page became visible; boots onto it when the Default Menu was waiting for it
void handleLwnbdSrv();
void deinit(int exception, int modeSelected);
void deinitTerminal(int exception, int modeSelected);
// External-loader handoff: deinit that can spare a SECOND mode's mounts (for a cross-device
// Neutrino/POPSTARTER ELF) until sysLoadELFKeepIOP has opened the child.
void deinitEx(int exception, int modeSelected, int modeSelected2);
extern int gDeinitTerminal; // ALL/NONE device-cleanup policy; visual transition intent is separate.
extern int gArtAbandoned;   // 1 when cacheEnd() could NOT join the art worker: a thread is still inside a
                            // device read while teardown proceeds. hddCleanUp skips its unmount and
                            // PDIOC_CLOSEALL when set -- see the comment there.
// Enqueue a deferred list rebuild for every enabled page that has a list ring (libViewMarkAllDirty is
// side-effect-free by design; runtime view changes must explicitly queue the rebuilds).
void oplQueueLibraryDeviceUpdates(void);

// Shutdown minimal services initiated for auto loading.
void miniDeinit(config_set_t *configSet);

extern char *gBaseMCDir;

enum NET_ADAPTERS {
    NET_ADAPTER_ETH = 0,
    NET_ADAPTER_USB_RNDIS = 1,

    NET_ADAPTER_COUNT
};

enum ETH_OP_MODES {
    ETH_OP_MODE_AUTO = 0,
    ETH_OP_MODE_100M_FDX,
    ETH_OP_MODE_100M_HDX,
    ETH_OP_MODE_10M_FDX,
    ETH_OP_MODE_10M_HDX,

    ETH_OP_MODE_COUNT
};

extern int ps2_ip_use_dhcp;
extern int ps2_ip[4];
extern int ps2_netmask[4];
extern int ps2_gateway[4];
// The PS2's address for UDPFS and UDPBD: the three above, or with DHCP what the router gave (udpNetIpArg).
extern const int *udp_ip, *udp_netmask, *udp_gateway;
extern int ps2_dns[4];
extern int gETHOpMode;  // See ETH_OP_MODES.
extern int gNetAdapter; // See NET_ADAPTERS.
extern int gPCShareAddressIsNetBIOS;
extern int pc_ip[4];
extern int gPCPort;
// Please keep these string lengths in-sync with the limits within CDVDMAN.
extern char gPCShareNBAddress[17];
extern char gPCShareName[32];
// SMB Ember Share, empty by default: a second share on the same server, with the same login, that holds
// EMBER/ (and an ART/ for those games). Connected next to the Share as smb1:; empty, Ember games come
// from the Share.
extern char gPCEmberShareName[32];
extern char gPCUserName[32];
extern char gPCPassword[32];

// HTTP endpoint. Deliberately NOT sharing pc_ip/gPCPort with SMB: those are the SMB server's
// address, nothing else uses them, and coupling them would mean pointing HTTP at a different box
// silently repointed SMB too. The donor's fork went further and cleared the SMB share field when
// its HTTP settings opened; opening one protocol's settings must never touch another's.
#define HTTP_BASE_PATH_MAX 64
extern int gHttpServerIp[4];
extern int gHttpPort;
extern char gHttpBasePath[HTTP_BASE_PATH_MAX]; // leading '/', trailing '/' normalised away
// Optional UDPFS server IP filter. 0.0.0.0 (the default) accepts the first UDPFS server to answer
// discovery; a non-zero address pins udpfs_ioman / udpfs_bd to that server so another UDPFS host on
// the LAN (such as xeRAbora's PC-launch server) cannot hijack discovery.
extern int gUdpfsServerIp[4];

// NFS export. The server is SMB's address row (pc_ip / NetBIOS name); the export has its own
// setting, so switching between SMB and NFS never rewrites the other's share. 127 characters is
// Neutrino's limit (its export=, and FHI_NFS_PATH_MAX for the game's path).
#define NFS_EXPORT_MAX 128
extern char gNfsExport[NFS_EXPORT_MAX];
// NFS Ember Export, empty by default: a second export that holds EMBER/ (and an ART/ for those games), as
// "/export" on the NFS Export's server or "server:/export" (IPv4 or NetBIOS name) on another. Connected next to
// the NFS Export, as nfs:/EMBER/; empty, Ember games come from the NFS Export.
extern char gNfsEmberExport[NFS_EXPORT_MAX];
// NFS Writes, Off by default: Off, the menu connects the export read-only (nfsman refuses every
// change) and keeps per-game settings in its own home folder, as HTTP does. On, as SMB.
extern int gNfsWrites;

//// Settings

// describes what is happening in the network startup thread (>0 means loading, <0 means error)...
extern int gNetworkStartup;
extern int gHDDSpindown;
/// Refer to enum START_MODE within iosupport.h
extern int gBDMStartMode;
extern int gHDDStartMode;
extern int gETHStartMode;
extern int gAPPStartMode;
extern int gMMCEStartMode;
extern int gMMCESlot;
extern int gMMCEIGRSlot;
extern int gMMCEEnableGameID;
extern int gMMCEAckWaitCycles;
extern int gMMCEUseAlarms;
extern int bdmCacheSize;
extern int hddCacheSize;
extern int smbCacheSize;

extern int gApplyGameID; // Display the visual GameID barcode on launch (Pixel FX / RetroGEM HDMI auto-profiles)
extern int gEnableUSB;
// Retired Neutrino Device picker values. The UI/runtime policy is Custom Path -> Game Device ->
// mc0/mc1; these survive only for config migration (configReadNeutrinoGlobals). Memory Card and
// HDD (APA) become the visible full path below and keep their value as a marker while that path is
// untouched: both old pickers probed several case variants on case-sensitive filesystems (mcman,
// PFS), which an exact custom path does not.
enum { NEUTRINO_DEV_AUTO = 0, // game device, then mc0/mc1
       NEUTRINO_DEV_MC,       // mc0: / mc1: -> NEUTRINO_MIGRATED_MC_PATH + marker
       // The device-specific values below were retired to Auto because their launches were not
       // reliable, and they still load as Auto -- except APA, which the runtime still honours.
       NEUTRINO_DEV_USB,       // legacy: BDM "usb"        -> Auto
       NEUTRINO_DEV_MX4SIO,    // legacy: BDM "mx4sio"/sdc -> Auto
       NEUTRINO_DEV_MMCE,      // legacy: mmce0: / mmce1:  -> Auto
       NEUTRINO_DEV_EXFAT_HDD, // legacy: BDM "ata" internal exFAT HDD -> Auto
       NEUTRINO_DEV_APA_HDD,   // legacy: APA data home (pfs0:) -> the migrated hdd:/ path (opl.c) + marker
       NEUTRINO_DEV_GAME,      // legacy: the active game's own device only -> Auto (game device first)
       NEUTRINO_DEV_ILINK };   // legacy: BDM "ilink"      -> Auto
// The APA counterpart lives in opl.c: only the APA-owning sources may spell the raw hdd namespace
// (test_apa_table_safety.py).
#define NEUTRINO_MIGRATED_MC_PATH "mc:/NEUTRINO/neutrino.elf"
extern int gNeutrinoDevice;
extern int gDefaultCoreLoader;
extern int gAutoCreateVmc;
extern int gIgrPowerCombo; // the user's own power-off combo (PAD_* bits), 0: none (default)
extern int gIgrAltCombo;   // the user's own IGR combo: 0 the usual combos (default), 1 the old L3 + R3 toggle, else PAD_* bits
extern int gIgrMenu;       // the in-game menu (ee_core igrmenu.c), off by default
extern int gNeutrinoVideoDefault;
extern int gNeutrinoGsmCompDefault;
extern int gNeutrinoElfArg;
extern int gNeutrinoShowArgs; // show the composed Neutrino argv and ask before each launch
extern char gNeutrinoArgs[256];
extern char gNeutrinoPath[256];
// Default game-list view for VCD-capable device pages.
enum {
    GAME_VIEW_BOTH = 0, // both lists reachable via the per-device L3 toggle (default)
    GAME_VIEW_ISO,      // lock every VCD-capable page to its ISO/disc list
    GAME_VIEW_VCD,      // lock every VCD-capable page to its PS1 list
    // Appended so existing default_game_view values keep their meaning. The UI maps this stored
    // value into the requested Both / Mixed / PS2 / PS1 display order.
    GAME_VIEW_MIXED // combined PS2 + PS1 list; L3 cycles Mixed -> PS2 -> PS1
};
extern int gDefaultGameView;

enum {
    APPS_DISPLAY_MIXED = 0, // all ELFs together; L3 disabled (back-compatible default)
    APPS_DISPLAY_SPLIT      // Apps <-> PS1ELF via L3; [PS1] in the title selects PS1ELF
};
extern int gAppsDisplay;
extern int gAppsHideMultiDisc; // hide apps whose title contains Disc 2+ (multi-disc PS1 ELFs)
// All Games list (RIPPS2): the Favourites page lists every game of every started source, and the
// device tabs whose games it holds step aside. Defined in favsupport.cpp; CONFIG_OPL_ALL_GAMES.
extern int gAllGames;
// Show Hidden Games (RIPPS2 Hide Game): list hidden games anyway. Defined in gamemanage.cpp; CONFIG_OPL_SHOW_HIDDEN.
extern int gShowHidden;
extern int gCfgTitlesInLists; // default-off presentation; identity always stays source-owned
// Interface > PS1 Duplicates: a PS1 game that is both a POPSTARTER VCD and an Ember image (RIPPS2 build 126).
enum { PS1_DUP_BOTH = 0,
       PS1_DUP_EMBER,
       PS1_DUP_POPSTARTER };
extern int gPs1Duplicates;
// Where the main menu's Exit goes (issue #370). CONSOLE: the console's own exit, OSDSYS with the
// card update (FMCB, OSDMenu), as before. BROWSER: ask OSDSYS for the Browser, keeping the card
// update whenever it passes the request on. OSDSYS_SKIPMC: OSDSYS without the card update.
// BOOT2/BOOT: run the named ELF from mc0:/BOOT, falling back to mc1:/BOOT.
// 2 was "Browser, skip the card update": settings that still hold it load as BROWSER.
enum { EXIT_MENU_CONSOLE = 0,
       EXIT_MENU_BROWSER,
       EXIT_MENU_LEGACY_BROWSER_SKIPMC,
       EXIT_MENU_OSDSYS_SKIPMC,
       EXIT_MENU_BOOT2,
       EXIT_MENU_BOOT };
extern int gExitMenu;
// Date and Time > Time Zone: minutes east of UTC, or CLOCK_ZONE_CONSOLE to follow the console's own zone
// and summer time. gClockSummer adds an hour to a chosen zone.
#define CLOCK_ZONE_CONSOLE 0x7FFF
extern int gClockZone;
extern int gClockSummer;
extern int gClockSync;       // Date and Time > Set at Startup: set the clock from the Internet once per start; default off
extern int gCrtFilter;       // Interface > CRT Filter: scanlines over the menu only (never games); default off
#define SHOW_CLOCK_SECONDS 2 // gShowClock: 0 off, 1 on, 2 on with seconds
extern int gShowTemperature; // Interface > Console Temperature: TemperatureText and the Start menu; default off
extern int gShowClock;       // Interface > Clock on Main Menu: themes' DateTimeText elements draw only when on; default off
extern int gGameTypeLabels;  // optional [PS1]/[PS2] prefixes in game lists; default off
// Interface > List Title and Description (RIPPS2 build 126): the Title and Description from a game's CFG that a
// theme shows on its list pages. Theme: as its list_cfg_text key says. The info page always shows them.
enum { LIST_CFG_TEXT_THEME = 0,
       LIST_CFG_TEXT_ON,
       LIST_CFG_TEXT_OFF };
extern int gListCfgText;
// Ember's own settings, brought into the settings.txt files Ember reads when a game launches
// (cueApplySettings). Each one is EMBER_SETTING_UNSET until the user CHANGES it in RiptOPL: an unset
// setting is never written or removed, so a settings.txt somebody wrote by hand keeps working.
// Changing one back to its Default (0) removes that key again, so Ember's own default applies.
// emberSettings (cuesupport.cpp) has each one's key and values; see docs/EMBER-INTEGRATION-PLAN.md, Part 10.
#define EMBER_SETTING_UNSET -1
#define EMBER_DISPLAY_480P  3 // gEmberSettings[EMBER_DISPLAY]; the older ember_display key only knew 1 and 2
#define EMBER_CARD_MMCE     4 // gEmberSettings[EMBER_MEMORY_CARD]
enum {
    EMBER_DISPLAY = 0,
    EMBER_DEINTERLACE,
    EMBER_DEFLICKER,
    EMBER_SHADING,
    EMBER_DITHER,
    EMBER_TIMING,
    EMBER_CONTROLLER,
    EMBER_MEMORY_CARD,
    EMBER_MENU,
    EMBER_DEBUG,
    EMBER_SETTING_COUNT
};
extern int gEmberSettings[EMBER_SETTING_COUNT];
// The ELF that Exit Game in Ember's menu starts; empty = the PS2 browser. The flag is its "changed here".
extern char gEmberExitPath[256];
extern int gEmberExitPathSet;
extern int gEmberMmceGameID; // an Ember start sends the Game ID to the MMCE cards too (gMMCEEnableGameID); off by default
// Retired POPSTARTER.ELF Device picker values. Older configs are migrated to full-path aliases;
// current runtime policy is Custom Path -> Game Device -> mc0/mc1.
enum { POPS_DEV_DEFAULT = 0, // legacy default value; current runtime ignores the picker
       POPS_DEV_MC,          // mc0: / mc1:
       POPS_DEV_USB,         // BDM "usb"        -> the mounted massN:
       POPS_DEV_MX4SIO,      // BDM "mx4sio"/sdc -> the mounted massN:
       POPS_DEV_MMCE,        // mmce0: / mmce1: (checklist item 1)
       POPS_DEV_EXFAT_HDD,   // BDM "ata" internal exFAT HDD -> the mounted massN:
       POPS_DEV_APA_HDD,     // APA HDD: canonical hdd0:__common/POPS via the native HDD VCD resolver
       POPS_DEV_CUSTOM,      // free-text gPopstarterPath
       POPS_DEV_GAME,        // the VCD's OWN device ONLY
       POPS_DEV_ILINK };     // BDM "ilink" -> mounted massN:; appended to keep every saved value stable
extern int gPopstarterDevice;
extern int gPopstarterRetroGemGameID;
extern char gPopstarterPath[256];
extern int gBdmaSource;        // BDMA SOURCE device family (VCD_BDMA_SRC_*); persisted in conf
extern int gBdmaMode;          // BDMA MODE mirrored from the mc?:/POPSTARTER/ marker (VCD_BDMA_*)
extern int gBdmaApplyOnLaunch; // auto-equip the launched VCD's matching exFAT driver before boot
// POPSTARTER's USB driver for PS1 (VCD) launches off a USB stick. The PS2 cannot detect whether a
// stick is fat32 or exFAT, so the driver is chosen, not detected. ASK reproduces the original
// behaviour exactly (prompt on every USB VCD launch, maintainer directive 2026-08-01); the two pinned
// values skip the prompt. USB VCD launches ONLY -- MX4SIO/iLink/ATA VCDs equip by device type and never ask.
enum VCD_USB_BDMA_MODE {
    VCD_USB_BDMA_ASK = 0,
    VCD_USB_BDMA_EXFAT = 1,
    VCD_USB_BDMA_FAT32 = 2,
};
extern int gVcdUsbBdmaMode;
extern int gVcdHideGameId;    // display-only: hide a leading PS1 game-ID prefix from VCD lists
extern int gVcdShowPpPops;    // enumeration-only: list strict PP.<ID>.POPS.<name> one-game HDD partitions
extern int gVcdFirstDiscOnly; // hide discs 2+ of multi-disc PS1 sets
extern char gBootDir[256];    // boot directory (cwd) OPL launched from; "" if undeterminable
extern int gEnableBGArt;
extern int gEnableSaveIcons; // 3D save icon theme element (SaveIcon)
extern int gEnableArtTar;    // .tar art packs (item 45); OFF until the Artwork UI returns
extern int gArtDelay;        // frames of inactivity before art loads (item 45); safe official-like default until gate D
extern int gEnableFolderNav; // folder browsing in game lists (item 34)
extern unsigned char gDefaultPlasBlendColor[3];
// Colors page: the boxes behind menus and lists. Until the user picks one (gPanelColorSet), they follow the
// background colour as before. gPanelOpacity is a percent of their usual opacity (100, 75, 50 or 25).
extern unsigned char gDefaultPanelColor[3];
extern int gPanelColorSet;
extern int gPanelOpacity;
extern int gEnableILK;
extern int gEnableMX4SIO;
// Experimental PC CARD CompactFlash on early Japanese consoles, default off.
extern int gEnablePCCF;
extern int gEnableDVR; // experimental DESR DVR ISO discovery on the HDD page, default off
extern int gEnableBdmHDD;
extern int gEnableUDPBD; // UDPBD network block device (smap_udpbd); NIC-exclusive with the SMB/ETH stack
// Network-boot transport chosen when gEnableUDPBD is on. Both register the "udp" BDM token and are
// NIC-exclusive with SMB; they differ in wire protocol + which IOP module(s) OPL loads to list games.
enum {
    NET_BOOT_UDPBD = 0, // smap_udpbd monolith (SUDPBDv2); Neutrino launch -bsd=udpbd
    NET_BOOT_UDPFS = 1, // udpfs smap+ministack+udpfs_bd chain (UDPRDMA); Neutrino launch -bsd=udpfsbd
};
extern int gNetBootProtocol; // NET_BOOT_UDPBD | NET_BOOT_UDPFS (legacy shadow, derived from gNetworkProtocol)

// Unified network-protocol selector. The single NIC (SMAP) carries at most ONE network transport per
// session, so these are mutually exclusive by construction -- one enum instead of the old
// {gETHStartMode, gEnableUDPBD, gNetBootProtocol} trio + interlock. Local devices (USB/HDD) are
// independent. gETHStartMode / gEnableUDPBD / gNetBootProtocol are kept as DERIVED shadows so
// downstream consumers can migrate incrementally.
// USER-FACING picker is Off / SMB / UDPFS / UDPBD. UDPFS is ONE menu entry with a "UDPFS Access"
// sub-mode (Files -> NET_PROTO_UDPFS filesystem / Image -> NET_PROTO_UDPFSBD block), since one udpfs
// protocol serves both (only one IOP backend can bind port 0xF5F6 per boot). UDPBD (SUDPBDv2) is a
// SEPARATE, wire-incompatible protocol (its own server, port 0xBDBD) and stays first-class so users on
// the older udpbd-server are never stranded -- it is neither hidden nor auto-migrated.
// SMB has a dialect sub-row (SMBv1/SMB2, gSMBDialect below): it picks the browse driver (smbman or
// smb2man) and the in-game reader (smb_cdvdman or smb2_cdvdman). SMBv1 stays the default.
enum NETWORK_PROTOCOL {
    NET_PROTO_OFF = 0,     // no NIC device (SMAP idle) -- fork default
    NET_PROTO_SMB = 1,     // SMB/ETH stack (== legacy gETHStartMode > DISABLED)
    NET_PROTO_UDPFS = 2,   // udpfs FILESYSTEM (udpfs_ioman "udpfs:"); loose ISOs -- picker "UDPFS", access=Files
    NET_PROTO_UDPFSBD = 3, // udpfs BLOCK device (udpfs_bd -> massN:, UDPRDMA) -- picker "UDPFS", access=Image
    NET_PROTO_UDPBD = 4,   // smap_udpbd / SUDPBDv2 monolith -- picker "UDPBD"; server = udpbd-server (0xBDBD)
    // Plain LAN HTTP: a games.csv catalog plus byte-range reads of the ISO, over the same menu
    // TCP/IP stack SMB uses. Appended, so every value above keeps the number it was persisted with.
    NET_PROTO_HTTP = 5,
    // NFS 4.0 (nfsman over unfs4) on the menu TCP/IP stack, games through nfs_cdvdman or Neutrino -bsd=nfs. It
    // shares the Network game device (ETH_MODE) with SMB; only the file driver differs. Appended.
    NET_PROTO_NFS = 6,
};
// SMB and NFS: the protocols of the Network game device (ETH_MODE) and its start mode, gETHStartMode.
#define NET_PROTO_IS_ETH(p) ((p) == NET_PROTO_SMB || (p) == NET_PROTO_NFS)
extern int gNetworkProtocol; // enum NETWORK_PROTOCOL -- authoritative backend; the three above are derived shadows
extern int gNetStartMode;    // START_MODE_* -- network start row (Off/Manual/Auto); DISABLED <=> protocol OFF
// The protocol the user last CHOSE -- never OFF. gNetworkProtocol becomes OFF while Connectivity is Off
// (every consumer reads that as "no network"), so this is what the Protocol rows show then, and what
// turning Connectivity back on restores.
extern int gNetProtocolPick;
extern int gUdpfsOnlinePlay; // UDPFS games on the OPL core may use the network adapter for online play (per game: $OnlinePlay)
extern int gUdpfsAccessMode; // UDPFS Files(0)/IMG(1) preference, independent of UDPBD

// SMB dialect, Network page "SMB Version" row. Only these two values ever exist: the config
// loader clamps anything else to SMBv1, so a hand-edited or future value can never select a
// driver this build does not have.
enum SMB_DIALECT {
    SMB_DIALECT_V1 = 0, // smbman (menu) + smb_cdvdman (in game). A config from before the row.
    SMB_DIALECT_V2 = 1, // smb2man (menu, usmb2) + smb2_cdvdman (in game, SMB 2.0.2/2.1). New installs.
};
extern int gSMBDialect;

extern int gAutosort; // AUTOSORT_*
enum AUTOSORT_MODES {
    AUTOSORT_OFF = 0,
    AUTOSORT_AZ,          // by title (the old "Sort Games Alphabetically": on)
    AUTOSORT_LAST_PLAYED, // recents.bin order first, then the rest by title
    AUTOSORT_COUNT
};
extern int gAutoRefresh;
extern int gEnableNotifications;
#ifdef RETROACHIEVEMENTS
// RA master switch. Off (the default) means the in-game network stack is never forced into a
// launch, so an RA build with telemetry off costs a launch exactly what the default build does.
extern int gRATelemetry;
// List badges and the cover mark. Cosmetic, and subordinate to gRATelemetry: badges advertise a
// feature, so they stay dark while the feature is switched off.
extern int gRABadges;
// RA mark placement: 0 = "RA " before the name, 1 = " [RA]" after it. Display only: rows keep
// their source name and sort by the clean title.
extern int gRABadgeSuffix;
// The PC service protocol. Any stored value but Caduceus reads as Xerabora.
#define RA_MODE_XERABORA 0
#define RA_MODE_CADUCEUS 1
extern int gRAMode;
// Optional dedicated companion PC (IPv4). 0.0.0.0 keeps the SMB-host / broadcast fallback.
extern int gRAHostIp[4];
// Caduceus title/points cards drawn over the game by GIF DMA. Experimental, default Off: may flicker or freeze games.
extern int gRAExperimentalCards;
// xeRAbora 2.3.0 network gamepad: the PC client's PAD tab presses buttons in the menu and, in
// tracked games after the 30 s hold-off, on port 1. Experimental, default Off.
extern int gRANetPad;
// xeRAbora 2.6.0 PC games: the menu listener accepts RAL1 launch requests from xeRAbora on the PC
// and boots them over UDPFS. Default Off.
extern int gRAPcGames;
// RA exact memory read (xeRAbora 2.5.0's ra_flush): ee_core writes the data cache back before every snapshot,
// so a value the game just wrote is read at once. Can cost speed. Default Off.
extern int gRAFlush;
#endif
extern int gEnableArt;
extern int gEnableDiscArt; // ItemIcon/ICO disc artwork; independent of cover art
extern int gEnableLogoArt; // per-game LGO logo artwork; independent of cover, disc and boot logo
extern int gWideScreen;
extern int gFontSize;             // persisted percentage, 50-150% (fntsys.h)
extern int gGlyphSet;             // GLYPH_SET_* (themes.h); GLYPH_SET_THEME follows the theme
extern int gThemeAltBackground;   // Alternate Background: the theme's alt= pictures (thmApplyAltBackground)
extern int gBootThemeWait;        // Boot Theme Wait: seconds the intro holds for the saved theme (0 = off)
extern int gShowLegend;           // Show Legend: 0 hides the theme's button legend (HintText, InfoHintText)
extern int gSelStyle;             // Selection: SEL_STYLE_* bits for how a List draws its selected row
#define SEL_STYLE_COLOR     1     // the theme's selected text color
#define SEL_STYLE_CURSOR    2     // the small bar at the row's left edge
#define SEL_STYLE_HIGHLIGHT 4     // the bar (or the theme's line) behind the row
extern int gThemeWallpaper;       // User Wallpaper: wallpaper.png from the settings folder behind the main pages
extern int gEnableAmbientEffects; // Ambient Effects: Crystal orbs, pointed caps and glints over the built-in/settings backdrops
extern int gVMode;                // 0 - Auto, 1 - PAL, 2 - NTSC
extern int gXOff;
extern int gYOff;
extern int gOverscan;
// The screen position (H-POS, V-POS, Overscan) is kept for each video mode (RIPPS2 build 124, AK).
void screenPosStore(int vmode);                                     // remember the current position as vmode's
void screenPosRecall(int vmode);                                    // bring back vmode's position, if it has one
void screenPosModeChanged(int oldMode, int x, int y, int overscan); // a dialog switched gVMode away from oldMode
void screenPosLoad(config_set_t *configOPL);
void screenPosSave(config_set_t *configOPL);
void screenPosReset(void);
extern int gSelectButton;
extern int gHDDGameListCache;
extern int gGameListCache; // Cache Game List bits for every device but the APA HDD (GLC_* in supportbase.h)

extern int gEnableSFX;
extern int gEnableRumble;
extern int gEnableBootSND;
extern int gEnableBGM;
extern int gSFXVolume;
extern int gBootSndVolume;
extern int gBGMVolume;
extern char gDefaultBGMPath[128];

extern int gXSensitivity;
extern int gYSensitivity;

extern int gCheatSource;
extern int gGSMSource;
extern int gPadEmuSource;

extern int gOSDLanguageValue;
extern int gOSDTVAspectRatio;
extern int gOSDVideOutput;
extern int gOSDLanguageEnable;
extern int gOSDLanguageSource;

extern int showCfgPopup;

#ifdef IGS
#define IGS_VERSION "0.1"
#endif

// ------------------------------------------------------------------------------------------------------------------------

#ifdef PADEMU
extern int gEnablePadEmu;
extern int gPadEmuSettings;
// Pad emulator source, the low byte of gPadEmuSettings: 0 USB, 1 Bluetooth, 2 the RA network gamepad.
constexpr int PADEMU_SOURCE_NET = 2;
extern int gPadMacroSource;
extern int gPadMacroSettings;
#endif

// ------------------------------------------------------------------------------------------------------------------------

// 0,1,2 scrolling speed
extern int gScrollSpeed;
extern int gLetterMenuSpeed;
extern int gLetterMenuStays;
// Exit path
extern char gExitPath[256];
// Opt-in "Custom Settings Path" (General Settings). Empty = unset. Typed by the user, so it may name
// a device that is not mounted yet -- the load/save paths lazy-load it via bdmResolveBootDir().
extern char gCustomSettingsPath[64];
// Enable Debug Colors
extern int gEnableDebug;

extern int gPS2Logo;
#define APP_HANDOFF_LEGACY 0 // BDM ELF app argv[0] keeps its shared mass<N>:/... path; other sources unaffected
#define APP_HANDOFF_TYPED  1 // eligible BDM ELF app argv[0] uses usbN:/ataN:/ilinkN:/mx4sioN:/...; ELF load remains mass<N>:
extern int gAppHandoffPath;  // global BDM ELF-app argv[0] spelling; Legacy default, Typed opt-in; not a global filesystem alias

// Default device
extern int gDefaultDevice;

extern int gEnableWrite;

// These prefixes are relative to the device's name (meaning that they do not include the device name).
extern char gBDMPrefix[32];
extern char gETHPrefix[32];
extern char gMMCEPrefix[32];

extern int gRememberLastPlayed;

// Last Played Auto Start
extern int KeyPressedOnce;
extern int gAutoStartLastPlayed;
extern int RemainSecs, DisableCron;
extern clock_t CronStart;

extern unsigned char gDefaultBgColor[3];
// RiptOPL's plasma: near-black to deep blue. Official OPL's light cyan (0x28C5F9 over black) made the
// menu read as stock OPL. bgColor is the plasma's bright end and is used for nothing else.
#define RIPTOPL_PLASMA_BG_R    0x0C
#define RIPTOPL_PLASMA_BG_G    0x3A
#define RIPTOPL_PLASMA_BG_B    0xA8
#define RIPTOPL_PLASMA_BLEND_R 0x00
#define RIPTOPL_PLASMA_BLEND_G 0x02
#define RIPTOPL_PLASMA_BLEND_B 0x0A
extern unsigned char gDefaultTextColor[3];
extern unsigned char gDefaultSelTextColor[3];
extern unsigned char gDefaultUITextColor[3];
extern unsigned char gDefaultTitleColor[3];

// Launching games with args
extern hdl_game_info_t *gAutoLaunchGame;
extern base_game_info_t *gAutoLaunchBDMGame;
extern bdm_device_data_t *gAutoLaunchDeviceData;
extern char *gHDDPrefix;
extern char gOPLPart[128];

// Conventional built-in-theme BGM location. This is a single resolved path, not a search.
int oplGetDefaultThemeBgmPath(char *path, int pathSize);

void initSupport(item_list_t *itemList, int mode, int force_reinit);

void setDefaultColors(void);

#define MENU_ITEM_HEIGHT (fntScaleFontSize(FNTSYS_DEFAULT_SIZE) + 2)

#include "include/menusys.h"

typedef struct
{
    item_list_t *support;

    /// menu item used with this list support
    menu_item_t menuItem;

    /// submenu list
    submenu_list_t *subMenu;
} opl_io_module_t;

// Favourites accessor: keep list_support[] file-static, but let favsupport.c reach a
// module through this thin wrapper.
opl_io_module_t *oplGetModule(int mode);

/*
BLURT output char blurttext[128];
#define BLURT                                                                           \
    snprintf(blurttext, sizeof(blurttext), "%s\\%s(%d)", __FILE__, __func__, __LINE__); \
    delay(10);
#define BLURT snprintf(blurttext, sizeof(blurttext), "%s(%d)", blurttext, __LINE__);
*/
// Cover Shape: 0 Mixed (each cover in its own kind's box), else every cover in one box, its art cropped to it.
#define COVER_SHAPE_MIXED 0
#define COVER_SHAPE_PS2   1
#define COVER_SHAPE_PS1   2
#define COVER_SHAPE_APP   3
extern int gCoverShape;
// PS1 device-list artwork key selection (not a game identity or launch setting).
#define PS1_ART_AUTO 0
#define PS1_ART_ID   1
#define PS1_ART_NAME 2
extern int gPs1ArtNaming;
// Cover Art: Normal (ART/<id>_COV), PSBBN (ART/PSBBN/<id>, the square PSBBN Art Database pictures LUNA uses, the Normal
// cover when a game has none) or Crop (FifthFox: every Normal cover with its logo strip cut off, in one box a little
// shorter than a PS2 case, whatever Cover Shape says).
#define COVER_ART_NORMAL 0
#define COVER_ART_PSBBN  1
#define COVER_ART_CROP   2
extern int gCoverArt;
// Apps Art Source (#585): where the APPS rows read their pictures. App Device (the default) is the device the app
// is on, as before the setting existed. Any other choice reads every app's art from that device's ART folder, and
// starts that device the first time an app picture is asked for when its page is Manual and not started yet. A
// device whose page is Off is never started: the app's own device is used instead.
#define APPS_ART_SRC_APP   0
#define APPS_ART_SRC_USB   1
#define APPS_ART_SRC_HDD   2
#define APPS_ART_SRC_SMB   3
#define APPS_ART_SRC_UDPFS 4
#define APPS_ART_SRC_MMCE  5
#define APPS_ART_SRC_COUNT 6
extern int gAppsArtSource;

#endif
