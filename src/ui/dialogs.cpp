#include "include/dialogs.h"
#include "include/drivestatus.h"
#include "include/guifilemgr.h"
#include "include/opl.h"
#include "include/dia.h"
#include "include/lang.h"
#include "include/gui.h"
#include "include/guigame.h"
#include "include/riptlite.h"

#include <stdio.h>

// Storage of the text rows below (struct UIString, include/dia.h): only these rows carry string space.
static struct UIString diaStr_NETCFG_SHARE_NB_ADDR __attribute__((unused)) = {};
static struct UIString diaStr_NETCFG_SHARE_NAME __attribute__((unused)) = {"PS2SMB", "PS2SMB"};
static struct UIString diaStr_NETCFG_SMB_EMBER_SHARE __attribute__((unused)) = {};
static struct UIString diaStr_NETCFG_SHARE_USERNAME __attribute__((unused)) = {"GUEST", "GUEST"};
static struct UIString diaStr_NETCFG_SHARE_PASSWORD __attribute__((unused)) = {};
static struct UIString diaStr_NETCFG_HTTP_BASE __attribute__((unused)) = {"/", "/"};
static struct UIString diaStr_NETCFG_NFS_EXPORT __attribute__((unused)) = {"/", "/"};
static struct UIString diaStr_NETCFG_NFS_EMBER_EXPORT __attribute__((unused)) = {};
static struct UIString diaStr_NETCFG_POPS_SMB_SHARE __attribute__((unused)) = {};
static struct UIString diaStr_NETCFG_POPS_SMB_USER __attribute__((unused)) = {};
static struct UIString diaStr_NETCFG_POPS_SMB_PASS __attribute__((unused)) = {};
static struct UIString diaStr_CFG_EXITTO __attribute__((unused)) = {};
static struct UIString diaStr_CFG_EMBER_EXIT_PATH __attribute__((unused)) = {};
static struct UIString diaStr_CFG_CUSTOMCFGPATH __attribute__((unused)) = {};
static struct UIString diaStr_CFG_POPSTARTER_PATH __attribute__((unused)) = {};
static struct UIString diaStr_CFG_MMCEPREFIX __attribute__((unused)) = {};
static struct UIString diaStr_CFG_NEUTRINO_PATH __attribute__((unused)) = {};
static struct UIString diaStr_CFG_PARENLOCK_PASSWORD __attribute__((unused)) = {};
static struct UIString diaStr_CFG_BDMPREFIX __attribute__((unused)) = {};
static struct UIString diaStr_CFG_ETHPREFIX __attribute__((unused)) = {};
static struct UIString diaStr_COMPAT_GAMEID __attribute__((unused)) = {};
static struct UIString diaStr_COMPAT_ILINK_ID __attribute__((unused)) = {};
static struct UIString diaStr_COMPAT_ALTSTARTUP __attribute__((unused)) = {};
static struct UIString diaStr_VMC_NAME __attribute__((unused)) = {};
static struct UIString diaStr_CFG_DEFAULT_BGM_PATH __attribute__((unused)) = {};
static struct UIString diaStr_NARGS_CWD __attribute__((unused)) = {};
static struct UIString diaStr_NARGS_CFG __attribute__((unused)) = {};
static struct UIString diaStr_NARGS_ELF __attribute__((unused)) = {};
static struct UIString diaStr_NARGS_ATA0 __attribute__((unused)) = {};
static struct UIString diaStr_NARGS_ATA0ID __attribute__((unused)) = {};
static struct UIString diaStr_NARGS_ATA1 __attribute__((unused)) = {};
static struct UIString diaStr_NARGS_EXTRA __attribute__((unused)) = {};

#ifdef RETROACHIEVEMENTS
// RetroAchievements page (RetroAchievements builds only). Telemetry rides whatever SMAP the launch
// loaded, so nothing here depends on the Network page's protocol; only the menu-side check is
// refused under UDPBD/UDPFS, and it says so when asked. The name is a proper noun, shown as is in
// every language. guiShowRAConfig reads and writes these rows through diaRAConfig.
struct UIItem diaRAConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {"RetroAchievements", -1}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_RA_MODE}}},
    {UI_SPACER},
    {UI_ENUM, NETCFG_RA_MODE, 1, 1, _STR_HINT_RA_MODE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_RA_HOST_IP}}},
    {UI_SPACER},
    {UI_INT, NETCFG_RA_HOST_IP_0, 1, 1, _STR_HINT_RA_HOST_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_RA_HOST_IP_1, 1, 1, _STR_HINT_RA_HOST_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_RA_HOST_IP_2, 1, 1, _STR_HINT_RA_HOST_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_RA_HOST_IP_3, 1, 1, _STR_HINT_RA_HOST_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_RA_TELEMETRY}}},
    {UI_SPACER},
    {UI_BOOL, NETCFG_RA_TELEMETRY, 1, 1, _STR_HINT_RA_TELEMETRY, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_RA_BADGES}}},
    {UI_SPACER},
    {UI_BOOL, NETCFG_RA_BADGES, 1, 1, _STR_HINT_RA_BADGES, 0, 0, {.intvalue = {1, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_RA_BADGE_POS}}},
    {UI_SPACER},
    {UI_ENUM, NETCFG_RA_BADGE_SUFFIX, 1, 1, _STR_HINT_RA_BADGE_SUFFIX, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_RA_EXPERIMENTAL_CARDS}}},
    {UI_SPACER},
    {UI_BOOL, NETCFG_RA_EXPERIMENTAL_CARDS, 1, 1, _STR_HINT_RA_EXPERIMENTAL_CARDS, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_RA_NETPAD}}},
    {UI_SPACER},
    {UI_BOOL, NETCFG_RA_NETPAD, 1, 1, _STR_HINT_RA_NETPAD, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_RA_PCGAMES}}},
    {UI_SPACER},
    {UI_BOOL, NETCFG_RA_PCGAMES, 1, 1, _STR_HINT_RA_PCGAMES, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_RA_FLUSH}}},
    {UI_SPACER},
    {UI_BOOL, NETCFG_RA_FLUSH, 1, 1, _STR_HINT_RA_FLUSH, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},

    // end of dialog
    {UI_TERMINATOR}};
#endif

// Network page (settings-layout restructure): POPSTARTER's shared editor entry plus the
// OPL/Neutrino transport and SMB fields live here. The POPSTARTER network state itself remains
// owned by diaPopsNetConfig.
struct UIItem diaNetConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_MENU_NETWORK}}},
    {UI_SPLITTER},

    // Unified network rows (moved from diaDeviceConfig): Protocol (SMB/UDPFS/UDPBD) and Access
    // (Files/IMG) qualify the Game Sources "Network Start Mode" row. netConfigUpdater greys Access
    // for SMB and locks it to IMG for UDPBD (same rules guiDeviceUpdater used to apply).
    // RiptOPLite carries one protocol (include/riptlite.h): no picker, and Access only for UDPFS.
#if !LITE_SINGLE_DEVICE
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NETCFG_PROTOCOL}}},
    {UI_SPACER},
    {UI_ENUM, CFG_NETPROTOCOL, 1, 1, _STR_HINT_NET_PROTOCOL, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif

#if LITE_HAS_UDPFS
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NETCFG_ACCESS}}},
    {UI_SPACER},
    {UI_ENUM, CFG_UDPFSMODE, 1, 1, _STR_HINT_UDPFS_ACCESS, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif

#if LITE_HAS_SMB_SHARE
    {UI_LABEL, NETCFG_LBL_SMBDIALECT, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NETCFG_SMB_VERSION}}},
    {UI_SPACER},
    {UI_ENUM, CFG_SMBDIALECT, 1, 1, _STR_HINT_SMB_VERSION, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SHOW_ADVANCED_OPTS}}},
    {UI_SPACER},
    {UI_BOOL, NETCFG_SHOW_ADVANCED_OPTS, 1, 1, _STR_HINT_NET_ADVANCED, 0, 0, {.intvalue = {1, 0}}}, // RiptOPL: advanced ON by default (port/op-mode editable)
    {UI_BREAK},

    {UI_LABEL, NETCFG_LBL_ADAPTER, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NET_ADAPTER}}},
    {UI_SPACER},
    {UI_ENUM, NETCFG_ADAPTER, 1, 1, _STR_HINT_NET_ADAPTER, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ETH_OPMODE}}},
    {UI_SPACER},
    {UI_ENUM, NETCFG_ETHOPMODE, 1, 1, _STR_HINT_ETH_LINK_MODE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // ---- IP address type ----
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_IP_ADDRESS_TYPE}}},
    {UI_SPACER},
    {UI_ENUM, NETCFG_PS2_IP_ADDR_TYPE, 1, 1, _STR_HINT_IP_ADDR_TYPE_ALL, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // ---- IP address ----
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_IP_ADDRESS}}},
    {UI_SPACER},
    {UI_INT, NETCFG_PS2_IP_ADDR_0, 1, 1, _STR_HINT_PS2_IP, 0, 0, {.intvalue = {192, 192, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_PS2_IP_ADDR_1, 1, 1, _STR_HINT_PS2_IP, 0, 0, {.intvalue = {168, 168, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_PS2_IP_ADDR_2, 1, 1, _STR_HINT_PS2_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_PS2_IP_ADDR_3, 1, 1, _STR_HINT_PS2_IP, 0, 0, {.intvalue = {10, 10, 0, 255}}},
    {UI_BREAK},

    //  ---- Netmask ----
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_MASK}}},
    {UI_SPACER},
    {UI_INT, NETCFG_PS2_NETMASK_0, 1, 1, _STR_HINT_NETMASK, 0, 0, {.intvalue = {255, 255, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_PS2_NETMASK_1, 1, 1, _STR_HINT_NETMASK, 0, 0, {.intvalue = {255, 255, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_PS2_NETMASK_2, 1, 1, _STR_HINT_NETMASK, 0, 0, {.intvalue = {255, 255, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_PS2_NETMASK_3, 1, 1, _STR_HINT_NETMASK, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_BREAK},

    //  ---- Gateway ----
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GATEWAY}}},
    {UI_SPACER},
    {UI_INT, NETCFG_PS2_GATEWAY_0, 1, 1, _STR_HINT_GATEWAY, 0, 0, {.intvalue = {192, 192, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_PS2_GATEWAY_1, 1, 1, _STR_HINT_GATEWAY, 0, 0, {.intvalue = {168, 168, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_PS2_GATEWAY_2, 1, 1, _STR_HINT_GATEWAY, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_PS2_GATEWAY_3, 1, 1, _STR_HINT_GATEWAY, 0, 0, {.intvalue = {1, 1, 0, 255}}},
    {UI_BREAK},

    //  ---- DNS server ----
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_DNS_SERVER}}},
    {UI_SPACER},
    {UI_INT, NETCFG_PS2_DNS_0, 1, 1, _STR_HINT_DNS, 0, 0, {.intvalue = {192, 192, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_PS2_DNS_1, 1, 1, _STR_HINT_DNS, 0, 0, {.intvalue = {168, 168, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_PS2_DNS_2, 1, 1, _STR_HINT_DNS, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_PS2_DNS_3, 1, 1, _STR_HINT_DNS, 0, 0, {.intvalue = {1, 1, 0, 255}}},
    {UI_BREAK},

    //  ---- SMB Server ----
    {UI_HEADER, NETCFG_LBL_SMB_SERVER, 1, 1, -1, 0, 0, {.label = {NULL, _STR_CAT_SMB_SERVER}}},
    {UI_BREAK},

    {UI_LABEL, NETCFG_LBL_SHARE_ADDR_TYPE, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ADDRESS_TYPE}}},
    {UI_SPACER},
    {UI_ENUM, NETCFG_SHARE_ADDR_TYPE, 1, 1, _STR_HINT_SMB_ADDR_TYPE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, NETCFG_LBL_SHARE_ADDRESS, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ADDRESS}}},
    {UI_SPACER},
    {UI_STRING, NETCFG_SHARE_NB_ADDR, 1, 0, _STR_HINT_SMB_ADDRESS, 0, 0, DIA_STRING(diaStr_NETCFG_SHARE_NB_ADDR, NULL)},
    {UI_INT, NETCFG_SHARE_IP_ADDR_0, 1, 1, _STR_HINT_SMB_ADDRESS, 0, 0, {.intvalue = {192, 192, 0, 255}}},
    {UI_LABEL, NETCFG_SHARE_IP_ADDR_DOT_0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_SHARE_IP_ADDR_1, 1, 1, _STR_HINT_SMB_ADDRESS, 0, 0, {.intvalue = {168, 168, 0, 255}}},
    {UI_LABEL, NETCFG_SHARE_IP_ADDR_DOT_1, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_SHARE_IP_ADDR_2, 1, 1, _STR_HINT_SMB_ADDRESS, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, NETCFG_SHARE_IP_ADDR_DOT_2, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_SHARE_IP_ADDR_3, 1, 1, _STR_HINT_SMB_ADDRESS, 0, 0, {.intvalue = {1, 1, 0, 255}}},
    {UI_BREAK},

    {UI_LABEL, NETCFG_LBL_SHARE_PORT, 1, 1, -1, -40, 0, {.label = {NULL, _STR_PORT}}},
    {UI_SPACER},
    {UI_INT, NETCFG_SHARE_PORT, 1, 1, _STR_HINT_SMB_PORT, 0, 0, {.intvalue = {445, 445, 0, 65535}}},
    {UI_BREAK},

    //  ---- SMB share name ----
    {UI_LABEL, NETCFG_LBL_SHARE_NAME, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SHARE}}},
    {UI_SPACER},
    {UI_STRING, NETCFG_SHARE_NAME, 1, 1, _STR_HINT_SHARENAME, 0, 0, DIA_STRING(diaStr_NETCFG_SHARE_NAME, NULL)},
    {UI_BREAK},

    {UI_LABEL, NETCFG_LBL_SMB_EMBER_SHARE, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SMB_EMBER_SHARE}}},
    {UI_SPACER},
    {UI_STRING, NETCFG_SMB_EMBER_SHARE, 1, 1, _STR_HINT_SMB_EMBER_SHARE, 0, 0, DIA_STRING(diaStr_NETCFG_SMB_EMBER_SHARE, NULL)},
    {UI_BREAK},

    {UI_LABEL, NETCFG_LBL_SHARE_USER, 1, 1, -1, -40, 0, {.label = {NULL, _STR_USER}}},
    {UI_SPACER},
    {UI_STRING, NETCFG_SHARE_USERNAME, 1, 1, _STR_HINT_SMB_USER, 0, 0, DIA_STRING(diaStr_NETCFG_SHARE_USERNAME, NULL)},
    {UI_BREAK},

    {UI_LABEL, NETCFG_LBL_SHARE_PASSWORD, 1, 1, -1, -40, 0, {.label = {NULL, _STR_PASSWORD}}},
    {UI_SPACER},
    {UI_PASSWORD, NETCFG_SHARE_PASSWORD, 1, 1, _STR_HINT_GUEST, 0, 0, DIA_STRING(diaStr_NETCFG_SHARE_PASSWORD, NULL)},
    {UI_BREAK},

    //  ---- NFS: the server is the address row above; the export and NFS Writes are NFS's own
    //  settings, so switching protocols never rewrites SMB's share. Hidden unless the protocol is NFS.
    {UI_LABEL, NETCFG_LBL_NFS_EXPORT, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NFS_EXPORT}}},
    {UI_SPACER},
    {UI_STRING, NETCFG_NFS_EXPORT, 1, 1, _STR_HINT_NFS_EXPORT, 0, 0, DIA_STRING(diaStr_NETCFG_NFS_EXPORT, &guiNfsExportHandler)},
    {UI_BREAK},

    {UI_LABEL, NETCFG_LBL_NFS_EMBER_EXPORT, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NFS_EMBER_EXPORT}}},
    {UI_SPACER},
    {UI_STRING, NETCFG_NFS_EMBER_EXPORT, 1, 1, _STR_HINT_NFS_EMBER_EXPORT, 0, 0, DIA_STRING(diaStr_NETCFG_NFS_EMBER_EXPORT, &guiNfsEmberExportHandler)},
    {UI_BREAK},

    {UI_LABEL, NETCFG_LBL_NFS_WRITES, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NFS_WRITES}}},
    {UI_SPACER},
    {UI_BOOL, NETCFG_NFS_WRITES, 1, 1, _STR_HINT_NFS_WRITES, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    //  ---- HTTP endpoint. Its own fields, never SMB's: pointing HTTP at another box must not
    //  silently repoint SMB, and opening this section must not touch SMB's share the way the
    //  donor's fork does. Hidden whole unless the protocol row is HTTP.
    {UI_LABEL, NETCFG_LBL_HTTP_SERVER, 1, 1, -1, -40, 0, {.label = {NULL, _STR_HTTP_SERVER}}},
    {UI_SPACER},
    {UI_INT, NETCFG_HTTP_IP_0, 1, 1, _STR_HINT_HTTP_SERVER, 0, 0, {.intvalue = {192, 192, 0, 255}}},
    {UI_LABEL, NETCFG_HTTP_DOT_0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_HTTP_IP_1, 1, 1, _STR_HINT_HTTP_SERVER, 0, 0, {.intvalue = {168, 168, 0, 255}}},
    {UI_LABEL, NETCFG_HTTP_DOT_1, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_HTTP_IP_2, 1, 1, _STR_HINT_HTTP_SERVER, 0, 0, {.intvalue = {1, 1, 0, 255}}},
    {UI_LABEL, NETCFG_HTTP_DOT_2, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_HTTP_IP_3, 1, 1, _STR_HINT_HTTP_SERVER, 0, 0, {.intvalue = {100, 100, 0, 255}}},
    {UI_BREAK},

    // 1100 is Docmine17's PC server default and therefore what an unconfigured install should try
    // first. Any port is accepted, 80 and 8080 included.
    {UI_LABEL, NETCFG_LBL_HTTP_PORT, 1, 1, -1, -40, 0, {.label = {NULL, _STR_HTTP_PORT}}},
    {UI_SPACER},
    {UI_INT, NETCFG_HTTP_PORT, 1, 1, _STR_HINT_HTTP_PORT, 0, 0, {.intvalue = {1100, 1100, 1, 65535}}},
    {UI_BREAK},

    {UI_LABEL, NETCFG_LBL_HTTP_BASE, 1, 1, -1, -40, 0, {.label = {NULL, _STR_HTTP_BASE_PATH}}},
    {UI_SPACER},
    {UI_STRING, NETCFG_HTTP_BASE, 1, 1, _STR_HINT_HTTP_BASE, 0, 0, DIA_STRING(diaStr_NETCFG_HTTP_BASE, NULL)},
    {UI_BREAK},

    {UI_LABEL, NETCFG_LBL_HTTP_TEST, 1, 1, -1, -40, 0, {.label = {NULL, _STR_HTTP_TEST}}},
    {UI_SPACER},
    {UI_BUTTON, NETCFG_HTTP_TEST, 1, 1, _STR_HINT_HTTP_TEST, 0, 0, {.label = {NULL, _STR_TEST}}},
    {UI_BREAK},

    //  ---- Optional UDPFS server IP filter. 0.0.0.0 discovers automatically; a non-zero address
    //  pins udpfs_ioman / udpfs_bd to that server. Hidden unless the protocol row is UDPFS.
    {UI_LABEL, NETCFG_LBL_UDPFS_SERVER, 1, 1, -1, -40, 0, {.label = {NULL, _STR_UDPFS_SERVER}}},
    {UI_SPACER},
    {UI_INT, NETCFG_UDPFS_IP_0, 1, 1, _STR_HINT_UDPFS_SERVER, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, NETCFG_UDPFS_DOT_0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_UDPFS_IP_1, 1, 1, _STR_HINT_UDPFS_SERVER, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, NETCFG_UDPFS_DOT_1, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_UDPFS_IP_2, 1, 1, _STR_HINT_UDPFS_SERVER, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, NETCFG_UDPFS_DOT_2, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_UDPFS_IP_3, 1, 1, _STR_HINT_UDPFS_SERVER, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_BREAK},
    {UI_LABEL, NETCFG_LBL_UDPFS_ONLINE, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ONLINE_PLAY}}},
    {UI_SPACER},
    {UI_BOOL, NETCFG_UDPFS_ONLINE, 1, 1, _STR_HINT_ONLINE_PLAY_GLOBAL, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // POPSTARTER Network Settings (its own IPCONFIG.DAT / SMBCONFIG.DAT editor) is reached from the
    // POPSTARTER page only: it is POPSTARTER's server setup, not the PS2's network setup.

    // buttons
    {UI_BUTTON, NETCFG_OK, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, NETCFG_LBL_RECONNECT, 1, 1, -1, -40, 0, {.label = {NULL, _STR_RECONNECT}}},
    {UI_SPACER},
    {UI_BUTTON, NETCFG_RECONNECT, 1, 1, -1, 0, 0, {.label = {NULL, _STR_RECONNECT}}},

    // end of dialog
    {UI_TERMINATOR}};

// POPStarter -> Network Settings (VCD over SMB). Moved out of diaNetConfig by the settings-layout
// restructure; ids unchanged. POPSLoader-parity flow: these fields show POPSTARTER's OWN
// IPCONFIG.DAT / SMBCONFIG.DAT contents (read on dialog open), NOT OPL's settings. Absent files
// leave the fields blank with the notice visible; only an explicit edit or the Import button
// changes them, and only an actual change is written back on OK (see guiShowPopsNetConfig).
struct UIItem diaPopsUdpfsConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_POPS_UDPFS_SETTINGS}}},
    {UI_SPLITTER},
    {UI_LABEL, NETCFG_POPS_NOTICE, 1, 1, -1, 0, 0, {.label = {NULL, _STR_POPS_NONE_DETECTED}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_POPS_UDPFS_DISCOVERY}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_IP_ADDRESS}}},
    {UI_SPACER},
    {UI_INT, NETCFG_POPS_IP_0, 1, 1, _STR_HINT_POPS_UDPFS_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_IP_1, 1, 1, _STR_HINT_POPS_UDPFS_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_IP_2, 1, 1, _STR_HINT_POPS_UDPFS_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_IP_3, 1, 1, _STR_HINT_POPS_UDPFS_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_MASK}}},
    {UI_SPACER},
    {UI_INT, NETCFG_POPS_MASK_0, 1, 1, _STR_HINT_NETMASK, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_MASK_1, 1, 1, _STR_HINT_NETMASK, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_MASK_2, 1, 1, _STR_HINT_NETMASK, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_MASK_3, 1, 1, _STR_HINT_NETMASK, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GATEWAY}}},
    {UI_SPACER},
    {UI_INT, NETCFG_POPS_GW_0, 1, 1, _STR_HINT_GATEWAY, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_GW_1, 1, 1, _STR_HINT_GATEWAY, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_GW_2, 1, 1, _STR_HINT_GATEWAY, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_GW_3, 1, 1, _STR_HINT_GATEWAY, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ADDRESS}}},
    {UI_SPACER},
    {UI_INT, NETCFG_POPS_SMB_IP_0, 1, 1, -1, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_SMB_IP_1, 1, 1, -1, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_SMB_IP_2, 1, 1, -1, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_SMB_IP_3, 1, 1, -1, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_BREAK},

    // UDPFS Assault's own option file; the rows carry its key names, which are the same in every language.
    {UI_SPLITTER},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"mc?:/POPSTARTER/PATHMAP.INI", -1}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {"GAMEID_DIR", -1}}},
    {UI_SPACER},
    {UI_BOOL, NETCFG_POPS_PATHMAP_0, 1, 1, _STR_HINT_POPS_GAMEID_DIR, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {"DISCS_DIR", -1}}},
    {UI_SPACER},
    {UI_BOOL, NETCFG_POPS_PATHMAP_1, 1, 1, _STR_HINT_POPS_DISCS_DIR, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {"CHEATS_WS", -1}}},
    {UI_SPACER},
    {UI_BOOL, NETCFG_POPS_PATHMAP_2, 1, 1, _STR_HINT_POPS_CHEATS_WS, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_TERMINATOR}};

struct UIItem diaPopsNetConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_NETCONFIG}}},
    {UI_SPLITTER},

    {UI_BUTTON, NETCFG_POPS_UDPFS, 1, 1, -1, 0, 0, {.label = {NULL, _STR_POPS_UDPFS_SETTINGS}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_POPS_SMB_SECTION}}},
    {UI_BREAK},

    {UI_LABEL, NETCFG_POPS_NOTICE, 1, 1, -1, -40, 0, {.label = {NULL, _STR_POPS_NONE_DETECTED}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_BUTTON, NETCFG_POPS_IMPORT, 1, 1, _STR_HINT_POPS_IMPORT, -40, 0, {.label = {NULL, _STR_POPS_IMPORT}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_IP_ADDRESS_TYPE}}},
    {UI_SPACER},
    {UI_ENUM, NETCFG_POPS_IPTYPE, 1, 1, _STR_HINT_POPS_IP_TYPE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_IP_ADDRESS}}},
    {UI_SPACER},
    {UI_INT, NETCFG_POPS_IP_0, 1, 1, _STR_HINT_POPS_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_IP_1, 1, 1, _STR_HINT_POPS_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_IP_2, 1, 1, _STR_HINT_POPS_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_IP_3, 1, 1, _STR_HINT_POPS_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_MASK}}},
    {UI_SPACER},
    {UI_INT, NETCFG_POPS_MASK_0, 1, 1, _STR_HINT_NETMASK, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_MASK_1, 1, 1, _STR_HINT_NETMASK, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_MASK_2, 1, 1, _STR_HINT_NETMASK, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_MASK_3, 1, 1, _STR_HINT_NETMASK, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GATEWAY}}},
    {UI_SPACER},
    {UI_INT, NETCFG_POPS_GW_0, 1, 1, _STR_HINT_GATEWAY, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_GW_1, 1, 1, _STR_HINT_GATEWAY, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_GW_2, 1, 1, _STR_HINT_GATEWAY, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_GW_3, 1, 1, _STR_HINT_GATEWAY, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ADDRESS}}},
    {UI_SPACER},
    {UI_INT, NETCFG_POPS_SMB_IP_0, 1, 1, _STR_HINT_POPS_SMB_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_SMB_IP_1, 1, 1, _STR_HINT_POPS_SMB_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_SMB_IP_2, 1, 1, _STR_HINT_POPS_SMB_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {".", -1}}},
    {UI_INT, NETCFG_POPS_SMB_IP_3, 1, 1, _STR_HINT_POPS_SMB_IP, 0, 0, {.intvalue = {0, 0, 0, 255}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_PORT}}},
    {UI_SPACER},
    {UI_INT, NETCFG_POPS_SMB_PORT, 1, 1, _STR_HINT_POPS_PORT, 0, 0, {.intvalue = {0, 0, 0, 65535}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SHARE}}},
    {UI_SPACER},
    {UI_STRING, NETCFG_POPS_SMB_SHARE, 1, 1, _STR_HINT_POPS_SMB_SHARE, 0, 0, DIA_STRING(diaStr_NETCFG_POPS_SMB_SHARE, NULL)},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_USER}}},
    {UI_SPACER},
    {UI_STRING, NETCFG_POPS_SMB_USER, 1, 1, _STR_HINT_GUEST, 0, 0, DIA_STRING(diaStr_NETCFG_POPS_SMB_USER, NULL)},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_PASSWORD}}},
    {UI_SPACER},
    {UI_PASSWORD, NETCFG_POPS_SMB_PASS, 1, 1, _STR_HINT_GUEST, 0, 0, DIA_STRING(diaStr_NETCFG_POPS_SMB_PASS, NULL)},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},

    // end of dialog
    {UI_TERMINATOR}};

// Settings page (settings-layout restructure): the slim "Settings" category. Debug/PS2-logo/
// default-core/Neutrino/write-ops/rumble/prefix/cache rows moved out to Game Launching, Security,
// Controller, Advanced, POPStarter and MMCE pages; CFG ids unchanged.
struct UIItem diaConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_LASTPLAYED}}},
    {UI_SPACER},
    {UI_BOOL, CFG_LASTPLAYED, 1, 1, _STR_HINT_LASTPLAYED, 0, 0, {.intvalue = {0, 0}}},
    {UI_SPACER},
    {UI_LABEL, CFG_LBL_AUTOSTARTLAST, 1, 1, -1, 0, 0, {.label = {NULL, _STR_AUTOSTARTLAST}}},
    {UI_SPACER},
    {UI_INT, CFG_AUTOSTARTLAST, 1, 1, _STR_HINT_AUTOSTARTLAST, 0, 0, {.intvalue = {0, 0, 0, 9}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_FOLDER_NAV}}},
    {UI_SPACER},
    {UI_BOOL, CFG_FOLDERNAV, 1, 1, _STR_HINT_FOLDER_NAV, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EXITTO}}},
    {UI_SPACER},
    {UI_STRING, CFG_EXITTO, 1, 1, _STR_HINT_EXITPATH, 0, 0, DIA_STRING(diaStr_CFG_EXITTO, &guiExitPathHandler)},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EXIT_MENU}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EXITMENU, 1, 1, _STR_HINT_EXIT_MENU, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_CUSTOM_SETTINGS_PATH}}},
    {UI_SPACER},
    {UI_STRING, CFG_CUSTOMCFGPATH, 1, 1, _STR_HINT_CUSTOM_SETTINGS_PATH, 0, 0, DIA_STRING(diaStr_CFG_CUSTOMCFGPATH, NULL)},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Game Sources page (settings-layout restructure, was Device Settings): device selection + start
// modes. The Protocol/Access/SMB-Version rows moved to the Network page (diaNetConfig); the legacy
// CFG_ENABLEUDPBD/CFG_NETBOOTPROTOCOL ids stay retired placeholders.
struct UIItem diaDeviceConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_GAME_SOURCES}}},
    {UI_SPLITTER},

    // RiptOPLite: no default page or start-mode rows for sources it does not carry. Its one source gets a
    // single Start Mode row (Off by default; liteApplyDeviceMask). The MMCE Settings button stays (Game ID).
#if LITE_SINGLE_DEVICE
#if LITE_HAS_APA
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_HDDMODE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_LITEMODE, 1, 1, _STR_HDD_HINT, 0, 0, {.intvalue = {0, 0}}},
#elif LITE_HAS_MMCE_GAMES
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_MMCEMODE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_LITEMODE, 1, 1, _STR_HINT_MMCE_MODE, 0, 0, {.intvalue = {0, 0}}},
#elif LITE_HAS_NET_SOURCE
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NET_CONNECTIVITY}}},
    {UI_SPACER},
    {UI_ENUM, CFG_LITEMODE, 1, 1, _STR_HINT_NETSTART, 0, 0, {.intvalue = {0, 0}}},
#else
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_BDM_DEVICES_START_MODE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_LITEMODE, 1, 1, _STR_HINT_BDM_START, 0, 0, {.intvalue = {0, 0}}},
#endif
    {UI_BREAK},
#else
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_DEFDEVICE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_DEFDEVICE, 1, 1, _STR_HINT_DEFDEVICE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

#if LITE_HAS_APA
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_HDDMODE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_HDDMODE, 1, 1, _STR_HDD_HINT, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif

#if LITE_HAS_MMCE_GAMES
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_MMCEMODE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_MMCEMODE, 1, 1, _STR_HINT_MMCE_MODE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
#endif

    // Indented under MMCE Start Mode when the menu exposes it.
#if LITE_HAS_MMCE_TOOLS
#if !LITE_SINGLE_DEVICE
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SOURCE_MMCE_SETTINGS}}},
#else
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_MMCE_SETTINGS}}},
#endif
    {UI_SPACER},
    {UI_BUTTON, MMCE_SETTINGS_BUTTON, 1, 1, _STR_HINT_MMCE_SETTINGS_BUTTON, 0, 0, {.label = {NULL, _STR_MODIFY}}},
    {UI_BREAK},
#endif

#if !LITE_SINGLE_DEVICE
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_BDM_DEVICES_START_MODE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_BDMMODE, 1, 1, _STR_HINT_BDM_START, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    // The four transports below are part of BDM, so they are indented under it the same way Protocol
    // sits under Network Connectivity.

#if LITE_HAS_BDMHDD
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SOURCE_BDM_HDD}}},
    {UI_SPACER},
    {UI_BOOL, CFG_ENABLEBDMHDD, 1, 1, _STR_HDD_HINT, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SOURCE_USB}}},
    {UI_SPACER},
    {UI_BOOL, CFG_ENABLEUSB, 1, 1, _STR_HINT_ENABLE_USB, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

#if LITE_HAS_MX4SIO
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SOURCE_MX4SIO}}},
    {UI_SPACER},
    {UI_BOOL, CFG_ENABLEMX4SIO, 1, 1, _STR_HINT_ENABLE_MX4SIO, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
#if LITE_HAS_PCCF
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SOURCE_PCCF}}},
    {UI_SPACER},
    {UI_BOOL, CFG_ENABLEPCCF, 1, 1, _STR_HINT_ENABLE_PCCF, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
#endif
#if LITE_HAS_DVR
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SOURCE_DVR}}},
    {UI_SPACER},
    {UI_BOOL, CFG_ENABLEDVR, 1, 1, _STR_HINT_ENABLE_DVR, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
#if !LITE_SINGLE_DEVICE && LITE_HAS_ILINK
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SOURCE_ILINK}}},
    {UI_SPACER},
    {UI_BOOL, CFG_ENABLEILK, 1, 1, _STR_HINT_ENABLE_ILINK, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif

#if !LITE_SINGLE_DEVICE && LITE_HAS_NET_SOURCE
    // Network Start Mode (Off/Manual/Auto) gates whether/when the stack loads. The indented Protocol
    // row under it is the SAME setting as the Network page's Protocol row (both read and write
    // gNetworkProtocol), shown here so the two network choices sit together; it greys while
    // Connectivity is Off. Access and SMB Version stay on the Network page.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NET_CONNECTIVITY}}},
    {UI_SPACER},
    {UI_ENUM, CFG_NETSTART, 1, 1, _STR_HINT_NETSTART, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SOURCE_NET_PROTOCOL}}},
    {UI_SPACER},
    {UI_ENUM, CFG_NETPROTOCOL, 1, 1, _STR_HINT_NET_PROTOCOL, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_APPS_START_MODE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_APPMODE, 1, 1, _STR_HINT_APPMODE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_FAV_START_MODE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_FAVMODE, 1, 1, _STR_HINT_FAVMODE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ALL_GAMES_LIST}}},
    {UI_SPACER},
    {UI_BOOL, CFG_ALLGAMES, 1, 1, _STR_HINT_ALL_GAMES, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// POPStarter page (settings-layout restructure, was VCD Settings): PS1-via-POPSTARTER launch
// config. The BDMA equip rows, VCD list display options and POPStarter network fields now live in
// the chained sub-dialogs diaBdmaConfig / diaVcdListConfig / diaPopsNetConfig; CFG ids unchanged.
struct UIItem diaVcdConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_POPSTARTER}}},
    {UI_SPLITTER},

    // PS2/PS1 Game Display (UICFG_GAMEVIEW) is on the Interface page only, with the other display rows.

    {UI_LABEL, CFG_LBL_POPSTARTER_PATH, 1, 1, -1, -40, 0, {.label = {NULL, _STR_POPSTARTER_PATH}}},
    {UI_SPACER},
    {UI_STRING, CFG_POPSTARTER_PATH, 1, 1, _STR_HINT_POPSTARTER_PATH, 0, 0, DIA_STRING(diaStr_CFG_POPSTARTER_PATH, &guiPopstarterPathHandler)},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_POPSTARTER_RETROGEM_GAMEID}}},
    {UI_SPACER},
    {UI_BOOL, CFG_POPSTARTER_RETROGEM_GAMEID, 1, 1, _STR_HINT_POPSTARTER_RETROGEM_GAMEID, 0, 0, {.intvalue = {1, 1}}},
    {UI_BREAK},

    // Ember is the OTHER PS1 core, and this page is where the PS1 settings live. Its own settings
    // are deliberately tiny: no device picker (its argument contract makes one impossible), no core
    // selector (the row decides), no enable toggle (the EMBER folder's presence is the switch).
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_DISPLAY}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_DISPLAY, 1, 1, _STR_HINT_EMBER_DISPLAY, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_DEINTERLACE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_DEINTERLACE, 1, 1, _STR_HINT_EMBER_DEINTERLACE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_DEFLICKER}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_DEFLICKER, 1, 1, _STR_HINT_EMBER_DEFLICKER, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_SHADING}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_SHADING, 1, 1, _STR_HINT_EMBER_SHADING, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_DITHER}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_DITHER, 1, 1, _STR_HINT_EMBER_DITHER, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_TIMING}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_TIMING, 1, 1, _STR_HINT_EMBER_TIMING, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_CONTROLLER}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_CONTROLLER, 1, 1, _STR_HINT_EMBER_CONTROLLER, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_MEMORY_CARD}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_MEMORY_CARD, 1, 1, _STR_HINT_EMBER_MEMORY_CARD, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#if LITE_HAS_MMCE_TOOLS
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_MMCE_GAMEID}}},
    {UI_SPACER},
    {UI_BOOL, CFG_EMBER_MMCE_GAMEID, 1, 1, _STR_HINT_EMBER_MMCE_GAMEID, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_MENU}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_MENU, 1, 1, _STR_HINT_EMBER_MENU, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_EXIT_PATH}}},
    {UI_SPACER},
    {UI_STRING, CFG_EMBER_EXIT_PATH, 1, 1, _STR_HINT_EMBER_EXIT_PATH, 0, 0, DIA_STRING(diaStr_CFG_EMBER_EXIT_PATH, &guiEmberExitPathHandler)},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_DEBUG}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_DEBUG, 1, 1, _STR_HINT_EMBER_DEBUG, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},


    // Legacy sub-pages remain callable outside the Settings shell; the peer page skips this row
    // and composes the BDMA fields inline below.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_BDMA_SETTINGS}}},
    {UI_SPACER},
    {UI_BUTTON, VCD_BDMA_BUTTON, 1, 1, _STR_HINT_BDMA_BUTTON, 0, 0, {.label = {NULL, _STR_MODIFY}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_VCD_LIST_SETTINGS}}},
    {UI_SPACER},
    {UI_BUTTON, VCD_LIST_BUTTON, 1, 1, _STR_HINT_VCD_LIST_BUTTON, 0, 0, {.label = {NULL, _STR_MODIFY}}},
    {UI_BREAK},
#if LITE_HAS_TCPIP
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_POPSTARTER_NETWORK_SETTINGS}}},
    {UI_SPACER},
    {UI_BUTTON, VCD_NET_BUTTON, 1, 1, _STR_HINT_POPS_NET_BUTTON, 0, 0, {.label = {NULL, _STR_MODIFY}}},
    {UI_BREAK},
#endif

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},

    // end of dialog
    {UI_TERMINATOR}};

// POPStarter -> BDMA Settings (BDMAssault exFAT-driver equip). Rows moved out of diaVcdConfig.
struct UIItem diaBdmaConfig[] = {
    // A label keeps the section visible when this block is composed into POPSTARTER. The
    // standalone legacy editor still has a readable title without making BDMA a peer page.
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_BDMA_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_BDMA_APPLY}}},
    {UI_SPACER},
    {UI_BOOL, CFG_BDMA_APPLY, 1, 1, _STR_HINT_BDMA_APPLY, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, CFG_LBL_BDMASOURCE, 1, 1, -1, -40, 0, {.label = {NULL, _STR_BDMA_SOURCE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_BDMASOURCE, 1, 1, _STR_HINT_BDMA_SOURCE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, CFG_LBL_BDMAMODE, 1, 1, -1, -40, 0, {.label = {NULL, _STR_BDMA_MODE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_BDMAMODE, 1, 1, _STR_HINT_BDMA_MODE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // USB VCD launches only. The PS2 cannot tell a fat32 stick from an exFAT one, so POPSTARTER's USB
    // driver has to be CHOSEN rather than detected; this row is what that choice defaults to. It sits
    // OUTSIDE the "Apply on Launch" visibility group above on purpose -- it governs the per-launch USB
    // prompt, not the manual SOURCE/MODE equip that those two rows drive.
    {UI_LABEL, CFG_LBL_VCD_USB_BDMA, 1, 1, -1, -40, 0, {.label = {NULL, _STR_VCD_USB_BDMA}}},
    {UI_SPACER},
    {UI_ENUM, CFG_VCD_USB_BDMA, 1, 1, _STR_HINT_VCD_USB_BDMA, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// POPStarter -> Game List Settings (VCD list display options). Rows moved out of diaVcdConfig.
struct UIItem diaVcdListConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_VCD_LIST_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_VCD_HIDE_GAMEID}}},
    {UI_SPACER},
    {UI_BOOL, CFG_VCD_HIDE_GAMEID, 1, 1, _STR_HINT_VCD_HIDE_GAMEID, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_VCD_FIRST_DISC}}},
    {UI_SPACER},
    {UI_BOOL, CFG_VCD_FIRST_DISC_ONLY, 1, 1, _STR_HINT_VCD_FIRST_DISC, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_VCD_SHOW_PP_POPS}}},
    {UI_SPACER},
    {UI_BOOL, CFG_VCD_SHOW_PP_POPS, 1, 1, _STR_HINT_VCD_SHOW_PP_POPS, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// USB VCD launch mode pick: shown on EVERY USB .VCD launch (bdmLaunchVcd). The PS2 cannot detect the
// filesystem a USB stick is actually formatted with, so the user picks the POPSTARTER driver per
// launch -- fat32 (POPSTARTER's built-in USB stack, recommended for non-exFAT users) or exFAT (the
// BDMAssault usbexfat pair). The pressed button's id IS the result; Back cancels the launch.
struct UIItem diaVcdUsbMode[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_VCD_USB_MODE_TITLE}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_VCD_USB_MODE_QUESTION}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_VCD_USB_MODE_HINT}}},
    {UI_BREAK},

    // buttons (each returns its own id from diaExecuteDialog)
    {UI_BUTTON, VCDUSB_BTN_FAT32, 1, 1, -1, 0, 0, {.label = {NULL, _STR_VCD_USB_MODE_FAT32}}},
    {UI_BREAK},
    {UI_BUTTON, VCDUSB_BTN_EXFAT, 1, 1, -1, 0, 0, {.label = {NULL, _STR_VCD_USB_MODE_EXFAT}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Ember Game Settings (PS1 Triangle menu, Ember rows only): every setting Ember accepts in a
// game's own settings.txt. Default means inherit the global Ember value: a row changed back to it is
// stored in the game's CFG as such, so that launch removes the per-game key.
struct UIItem diaEmberGameConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_EMBER_GAME_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_DEINTERLACE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_DEINTERLACE, 1, 1, _STR_HINT_EMBER_DEINTERLACE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_DEFLICKER}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_DEFLICKER, 1, 1, _STR_HINT_EMBER_DEFLICKER, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_SHADING}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_SHADING, 1, 1, _STR_HINT_EMBER_GAME_SETTING, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_DITHER}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_DITHER, 1, 1, _STR_HINT_EMBER_GAME_SETTING, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_TIMING}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_TIMING, 1, 1, _STR_HINT_EMBER_GAME_SETTING, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_CONTROLLER}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_CONTROLLER, 1, 1, _STR_HINT_EMBER_GAME_SETTING, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_MEMORY_CARD}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_MEMORY_CARD, 1, 1, _STR_HINT_EMBER_MEMORY_CARD, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_EMBER_MENU}}},
    {UI_SPACER},
    {UI_ENUM, CFG_EMBER_MENU, 1, 1, _STR_HINT_EMBER_MENU, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},

    // end of dialog
    {UI_TERMINATOR}};

// POPSTARTER overwrite confirmation: shown when POPSTARTER Network Settings would
// overwrite existing resolved mc0:/ or mc1:/POPSTARTER/*.DAT files. Keep = preserve existing files
// (no write, return to editor); Replace = overwrite with current dialog values;
// Cancel/Back = abort the save and return to the editor. Uses existing dialog
// conventions - two explicit buttons plus the standard Back/Cancel.
struct UIItem diaPopsOverwrite[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_POPS_OVERWRITE_TITLE}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_POPS_OVERWRITE_MSG}}},
    {UI_BREAK},
    {UI_BREAK},

    {UI_BUTTON, POPS_OVERWRITE_KEEP, 1, 1, -1, 0, 0, {.label = {NULL, _STR_POPS_KEEP_EXISTING}}},
    {UI_BREAK},
    {UI_BUTTON, POPS_OVERWRITE_REPLACE, 1, 1, -1, 0, 0, {.label = {NULL, _STR_POPS_REPLACE}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// MMCE page (settings-layout restructure, was MMCE Settings): SD2PSX / MemCard PRO2 tuning.
// Communication tuning and the path prefix are composed inline from diaMmceCommConfig /
// diaMmcePathConfig; CFG ids unchanged.
struct UIItem diaMmceConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_MMCE}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_MMCEIGR_SLOT}}},
    {UI_SPACER},
    {UI_ENUM, CFG_MMCEIGRSLOT, 1, 1, _STR_HINT_MMCEIGR_SLOT, 0, 0, {.intvalue = {0, 0, 0, 1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_MMCE_SEND_GAMEID}}},
    {UI_SPACER},
    {UI_ENUM, CFG_MMCEGAMEID, 1, 1, _STR_HINT_MMCE_GAMEID, 0, 0, {.intvalue = {0, 0, 0, 1}}},
    {UI_BREAK},

    // Legacy action rows. The Settings page skips these and composes both editors inline below.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_COMM_SETTINGS}}},
    {UI_SPACER},
    {UI_BUTTON, MMCE_COMM_BUTTON, 1, 1, _STR_HINT_MMCE_COMM_BUTTON, 0, 0, {.label = {NULL, _STR_MODIFY}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_PATH_SETTINGS}}},
    {UI_SPACER},
    {UI_BUTTON, MMCE_PATH_BUTTON, 1, 1, _STR_HINT_MMCE_PATH_BUTTON, 0, 0, {.label = {NULL, _STR_MODIFY}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// MMCE -> Communication Settings (ACK wait / alarm tuning). Kept as a standalone definition for
// legacy callers; the Settings shell composes these fields into MMCE Settings.
struct UIItem diaMmceCommConfig[] = {
    // A label keeps this section visible when composed into MMCE Settings. The standalone legacy
    // editor remains readable without a separate peer-page title.
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_COMM_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_MMCE_WAIT_CYCLES}}},
    {UI_SPACER},
    {UI_ENUM, CFG_MMCE_WAIT_CYCLES, 1, 1, _STR_HINT_MMCE_WAIT_CYCLES, 0, 0, {.intvalue = {0, 0, 0, 1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_MMCE_USE_ALARMS}}},
    {UI_SPACER},
    {UI_ENUM, CFG_MMCE_USE_ALARMS, 1, 1, _STR_HINT_MMCE_USE_ALARMS, 0, 0, {.intvalue = {0, 0, 0, 1}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Menu language has one home (original #1043). The game-facing OSD defaults keep their own editor.
struct UIItem diaLanguageConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_LANGUAGE}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_LANGUAGE}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_LANG, 1, 1, _STR_HINT_LANGUAGE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_OSD_DEFAULTS}}},
    {UI_SPACER},
    {UI_BUTTON, LAUNCH_OSD_DEFAULTS_BUTTON, 1, 1, _STR_HINT_OSD_DEFAULTS_BUTTON, 0, 0, {.label = {NULL, _STR_MODIFY}}},
    {UI_BREAK},

    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},
    {UI_TERMINATOR}};

// Date and Time edits the console clock in the chosen time zone (the console's own by default).
struct UIItem diaDateTimeConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_DATE_TIME}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_DATE}}},
    {UI_SPACER},
    {UI_INT, DATETIME_YEAR, 1, 1, _STR_HINT_DATE_TIME, 0, 0, {.intvalue = {2026, 2026, 2000, 2099}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"-", -1}}},
    {UI_INT, DATETIME_MONTH, 1, 1, _STR_HINT_DATE_TIME, 0, 0, {.intvalue = {1, 1, 1, 12}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"-", -1}}},
    {UI_INT, DATETIME_DAY, 1, 1, _STR_HINT_DATE_TIME, 0, 0, {.intvalue = {1, 1, 1, 31}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_TIME}}},
    {UI_SPACER},
    {UI_INT, DATETIME_HOUR, 1, 1, _STR_HINT_DATE_TIME, 0, 0, {.intvalue = {0, 0, 0, 23}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {":", -1}}},
    {UI_INT, DATETIME_MINUTE, 1, 1, _STR_HINT_DATE_TIME, 0, 0, {.intvalue = {0, 0, 0, 59}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_TIME_ZONE}}},
    {UI_SPACER},
    {UI_ENUM, DATETIME_ZONE, 1, 1, _STR_HINT_TIME_ZONE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, DATETIME_SUMMER_LBL, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SUMMER_TIME}}},
    {UI_SPACER},
    {UI_BOOL, DATETIME_SUMMER, 1, 1, _STR_HINT_SUMMER_TIME, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

#if LITE_HAS_TCPIP
    {UI_LABEL, DATETIME_AUTO_LBL, 1, 1, -1, -40, 0, {.label = {NULL, _STR_DATE_TIME_AUTO}}},
    {UI_SPACER},
    {UI_BOOL, DATETIME_AUTO, 1, 1, _STR_HINT_DATE_TIME_AUTO, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_BUTTON, DATETIME_SYNC, 1, 1, _STR_HINT_DATE_TIME_SYNC, 0, 0, {.label = {NULL, _STR_DATE_TIME_SYNC}}},
    {UI_BREAK},
#endif

    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},
    {UI_TERMINATOR}};

// MMCE -> Path Settings (library prefix). Kept as a standalone definition for legacy callers; the
// Settings shell composes this field into MMCE Settings.
struct UIItem diaMmcePathConfig[] = {
    // A label keeps this section visible when composed into MMCE Settings. The standalone legacy
    // editor remains readable without a separate peer-page title.
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_PATH_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_MMCE_PREFIX}}},
    {UI_SPACER},
    {UI_STRING, CFG_MMCEPREFIX, 1, 1, _STR_HINT_MMCE_PREFIX, 0, 0, DIA_STRING(diaStr_CFG_MMCEPREFIX, NULL)},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Interface page (settings-layout restructure, was Display Settings): high-level view/video choice,
// then theme/list behavior, then menu video geometry and the GameID barcode. Artwork, Coverflow and
// Colors are chained sub-dialogs. This table is the whole page (the separate diaDisplayConfig and
// its standalone editor are gone). VCD Games List Settings is on POPSTARTER. Ids unchanged.
struct UIItem diaUIConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_INTERFACE_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GAME_VIEW_MODE}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_GAMEVIEW, 1, 1, _STR_HINT_GAME_VIEW_MODE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_APPS_DISPLAY}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_APPSVIEW, 1, 1, _STR_HINT_APPS_DISPLAY, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_APPS_HIDE_MULTIDISC}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_APPS_HIDE_MULTIDISC, 1, 1, _STR_HINT_APPS_HIDE_MULTIDISC, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_VMODE}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_VMODE, 1, 1, _STR_HINT_MENU_VMODE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // Pages (a tab per device) or All Games (one list) -- the same all_games setting as Game Sources.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_LIBRARY}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_LIBRARY, 1, 1, _STR_HINT_LIBRARY, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // Lists the games hidden with Hide Game (Library > Lists). Was on the Game Sources page.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SHOW_HIDDEN_GAMES}}},
    {UI_SPACER},
    {UI_BOOL, CFG_SHOWHIDDEN, 1, 1, _STR_HINT_SHOW_HIDDEN_GAMES, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // The button legend at the bottom of the menu and the info page, in every theme (Berion's request).
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SHOW_LEGEND}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_SHOW_LEGEND, 1, 1, _STR_HINT_SHOW_LEGEND, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_FONT_SIZE}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_FONT_SIZE, 1, 1, _STR_HINT_FONT_SIZE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ENABLE_NOTIFICATIONS}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_NOTIFICATIONS, 1, 1, _STR_HINT_NOTIFICATIONS, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_AUTOSORT}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_AUTOSORT, 1, 1, _STR_HINT_AUTOSORT, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_AUTOREFRESH}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_AUTOREFRESH, 1, 1, _STR_HINT_AUTOREFRESH, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_CFG_TITLES}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_CFG_TITLES, 1, 1, _STR_HINT_CFG_TITLES_RENAME, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_PS1_DUPLICATES}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_PS1_DUPLICATES, 1, 1, _STR_HINT_PS1_DUPLICATES, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GAME_TYPE_LABELS}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_GAME_TYPE_LABELS, 1, 1, _STR_HINT_GAME_TYPE_LABELS, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // Menu video geometry and the GameID barcode, once the separate diaDisplayConfig section of this
    // page. Video Mode itself is near the top. GSM Defaults (the video mode games launch in) is on
    // Game Launching.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_WIDE_SCREEN}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_WIDESCREEN, 1, 1, _STR_HINT_WIDESCREEN, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_XOFFSET}}},
    {UI_SPACER},
    {UI_INT, UICFG_XOFF, 1, 1, _STR_HINT_XOFF, 0, 0, {.intvalue = {0, 0, -300, 300}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_YOFFSET}}},
    {UI_SPACER},
    {UI_INT, UICFG_YOFF, 1, 1, _STR_HINT_YOFF, 0, 0, {.intvalue = {0, 0, -300, 300}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_OVERSCAN}}},
    {UI_SPACER},
    {UI_INT, UICFG_OVERSCAN, 1, 1, _STR_HINT_MENU_OVERSCAN, 0, 0, {.intvalue = {0, 0, 0, 100}}},
    {UI_BREAK},

    // Scanlines over the menu, for LCD screens (septo's request). Games are never filtered.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_CRT_FILTER}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_CRT_FILTER, 1, 1, _STR_HINT_CRT_FILTER, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_APPLYGAMEID_BARCODE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_APPLYGAMEID, 1, 1, _STR_HINT_APPLYGAMEID, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

struct UIItem diaThemeConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_THEME_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_THEME}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_THEME, 1, 1, _STR_HINT_THEME, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // Multi-view themes: the look a theme draws (List, Coverflow (3), Coverflow (5), PSBBN Flow, Grid, Grid (7x2)). Holding L3 cycles it too.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_THEME_VIEW}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_THEME_VIEW, 1, 1, _STR_HINT_THEME_VIEW, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // Theme-specific presentation controls stay together.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_LAYOUT_SETTINGS}}},
    {UI_SPACER},
    {UI_BUTTON, UICFG_COVERFLOW_BUTTON, 1, 1, _STR_HINT_LAYOUT_SETTINGS, 0, 0, {.label = {NULL, _STR_MODIFY}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_COVERART}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_COVERART, 1, 1, _STR_HINT_COVERART, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // One box for every cover (FifthFox's idea): Mixed keeps each kind's own; PS2, PS1 or APP crops the art to that box.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_COVER_SHAPE}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_COVER_SHAPE, 1, 1, _STR_HINT_COVER_SHAPE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_COVER_ART_SOURCE}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_COVER_ART, 1, 1, _STR_HINT_COVER_ART_SOURCE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_PS1_ART_NAMING}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_PS1_ART_NAMING, 1, 1, _STR_HINT_PS1_ART_NAMING, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_APPS_ART_SOURCE}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_APPS_ART_SOURCE, 1, 1, _STR_HINT_APPS_ART_SOURCE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_DISCART}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_ENABLE_DISCART, 1, 1, _STR_HINT_DISCART, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_LOGOART}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_ENABLE_LOGOART, 1, 1, _STR_HINT_LOGOART, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_BGART}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_ENABLE_BGART, 1, 1, _STR_HINT_BGART, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SAVE_ICONS}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_ENABLE_SAVE_ICONS, 1, 1, _STR_HINT_SAVE_ICONS, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ENABLE_ART_TAR}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_ENABLE_ART_TAR, 1, 1, _STR_HINT_ART_TAR, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ART_DELAY}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_ART_DELAY, 1, 1, _STR_HINT_ART_DELAY, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // The theme's alt= background instead of its default one (KrahJohlito's idea). Themes without alt= ignore it.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ALT_BACKGROUND}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_THEME_ALT_BG, 1, 1, _STR_HINT_ALT_BACKGROUND, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // wallpaper.png from the settings folder behind the main pages, whatever the theme (Berion's request).
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_WALLPAPER}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_WALLPAPER, 1, 1, _STR_HINT_WALLPAPER, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_AMBIENT_EFFECTS}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_AMBIENT_EFFECTS, 1, 1, _STR_HINT_AMBIENT_EFFECTS, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // How a List shows its selected row; all three on is the original look.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SEL_COLORED}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_SEL_COLOR, 1, 1, _STR_HINT_SEL_COLORED, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SEL_CURSOR}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_SEL_CURSOR, 1, 1, _STR_HINT_SEL_CURSOR, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SEL_HIGHLIGHT}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_SEL_HIGHLIGHT, 1, 1, _STR_HINT_SEL_HIGHLIGHT, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_COLORS_SETTINGS}}},
    {UI_SPACER},
    {UI_BUTTON, UICFG_COLORS_BUTTON, 1, 1, _STR_HINT_COLORS_BUTTON, 0, 0, {.label = {NULL, _STR_MODIFY}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GLYPH_SET}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_GLYPH_SET, 1, 1, _STR_HINT_GLYPH_SET, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_LIST_CFG_TEXT}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_LIST_CFG_TEXT, 1, 1, _STR_HINT_LIST_CFG_TEXT, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SHOW_CLOCK_MENUS}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_SHOW_CLOCK, 1, 1, _STR_HINT_SHOW_CLOCK_MENUS, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SHOW_TEMPERATURE}}},
    {UI_SPACER},
    {UI_BOOL, UICFG_SHOW_TEMPERATURE, 1, 1, _STR_HINT_SHOW_TEMPERATURE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // Seconds the start-up screen waits for a saved theme whose drive is still coming up (RIPPS2 build 125 used 6). 0 = off.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_BOOT_THEME_WAIT}}},
    {UI_SPACER},
    {UI_INT, UICFG_BOOT_THEME_WAIT, 1, 1, _STR_HINT_BOOT_THEME_WAIT, 0, 0, {.intvalue = {0, 0, 0, 10}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Theme Settings -> Colors.
struct UIItem diaColorsConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_COLORS_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_COLOR_SCHEME}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_COLOR_SCHEME, 1, 1, _STR_HINT_COLOR_SCHEME, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_TXTCOLOR}}},
    {UI_SPACER},
    {UI_COLOUR, UICFG_TXTCOL, 1, 1, _STR_HINT_TXTCOLOR, -10, 17, {.colourvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_SELCOLOR}}},
    {UI_SPACER},
    {UI_COLOUR, UICFG_SELCOL, 1, 1, _STR_HINT_SELCOLOR, -10, 17, {.colourvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_UICOLOR}}},
    {UI_SPACER},
    {UI_COLOUR, UICFG_UICOL, 1, 1, _STR_HINT_UICOLOR, -10, 17, {.colourvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_TITLECOLOR}}},
    {UI_SPACER},
    {UI_COLOUR, UICFG_TITLECOL, 1, 1, _STR_HINT_TITLECOLOR, -10, 17, {.colourvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_BGCOLOR}}},
    {UI_SPACER},
    {UI_COLOUR, UICFG_BGCOL, 1, 1, _STR_HINT_BGCOLOR, -10, 17, {.colourvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_PLASCOLOR}}},
    {UI_SPACER},
    {UI_COLOUR, UICFG_PLASCOL, 1, 1, _STR_HINT_PLASCOLOR, -10, 17, {.colourvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_PANELCOLOR}}},
    {UI_SPACER},
    {UI_COLOUR, UICFG_PANELCOL, 1, 1, _STR_HINT_PANELCOLOR, -10, 17, {.colourvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_PANEL_OPACITY}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_PANEL_OPACITY, 1, 1, _STR_HINT_PANEL_OPACITY, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_BUTTON, UICFG_RESETCOL, 1, 1, _STR_HINT_RESETCOLOR, 0, 0, {.label = {NULL, _STR_RESETCOLOR}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Game Launching page: launch-time behavior and the global Neutrino/GSM defaults. The game-facing
// OSD defaults are reached from the Language page.
struct UIItem diaLaunchConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_GAME_LAUNCHING}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_PS2LOGO}}},
    {UI_SPACER},
    {UI_BOOL, CFG_PS2LOGO, 1, 1, _STR_HINT_PS2LOGO, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_APP_HANDOFF_PATH}}},
    {UI_SPACER},
    {UI_ENUM, CFG_APP_HANDOFF_PATH, 1, 1, _STR_HINT_APP_HANDOFF_PATH, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_DEFAULT_CORE}}},
    {UI_SPACER},
    {UI_ENUM, CFG_DEFAULT_CORE, 1, 1, _STR_HINT_DEFAULT_CORE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_AUTO_CREATE_VMC}}},
    {UI_SPACER},
    {UI_BOOL, CFG_AUTO_CREATE_VMC, 1, 1, _STR_HINT_AUTO_CREATE_VMC, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

#ifdef IGR_MENU // not in the IGS and freeze-report configurations (no room in ee_core)
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_IGR_MENU}}},
    {UI_SPACER},
    {UI_BOOL, CFG_IGR_MENU, 1, 1, _STR_HINT_IGR_MENU, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_IGR_ALT_COMBO}}},
    {UI_SPACER},
    {UI_BUTTON, CFG_IGR_ALT_COMBO, 1, 1, _STR_HINT_IGR_ALT_COMBO, 0, 0, {.label = {NULL, -1}}}, // -1: show the combo (diaSetLabel)
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_IGR_POWER_COMBO}}},
    {UI_SPACER},
    {UI_BUTTON, CFG_IGR_POWER_COMBO, 1, 1, _STR_HINT_IGR_POWER_COMBO, 0, 0, {.label = {NULL, -1}}}, // -1: show the combo or Off
    {UI_BREAK},

    // Neutrino's fields are composed below; the Settings shell skips this legacy button.
    {UI_BUTTON, LAUNCH_NEUTRINO_DEFAULTS_BUTTON, 1, 1, _STR_HINT_NEUTRINO_DEFAULTS_BUTTON, 0, 0, {.label = {NULL, _STR_NEUTRINO_DEFAULTS}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GSM_DEFAULTS}}},
    {UI_SPACER},
    {UI_BUTTON, LAUNCH_GSM_DEFAULTS_BUTTON, 1, 1, _STR_HINT_GSM_DEFAULTS_BUTTON, 0, 0, {.label = {NULL, _STR_MODIFY}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Game Launching -> Neutrino Defaults: the global Neutrino device/video/gsm-comp defaults (games
// whose per-game picker is "Default" follow these) + the structured Advanced Arguments editor.
// Rows moved out of the old General Settings (diaConfig).
struct UIItem diaNeutrinoDefaults[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_NEUTRINO_DEFAULTS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NEUTRINO_PATH}}},
    {UI_SPACER},
    {UI_STRING, CFG_NEUTRINO_PATH, 1, 1, _STR_HINT_NEUTRINO_PATH, 0, 0, DIA_STRING(diaStr_CFG_NEUTRINO_PATH, &guiNeutrinoPathHandler)},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NEUTRINO_VIDEO}}},
    {UI_SPACER},
    {UI_ENUM, CFG_NEUTRINO_VIDEO, 1, 1, _STR_HINT_NEUTRINO_VIDEO, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NEUTRINO_GSM_COMP}}},
    {UI_SPACER},
    {UI_ENUM, CFG_NEUTRINO_GSMCOMP, 1, 1, _STR_HINT_NEUTRINO_GSM_COMP, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NEUTRINO_AUTO_ELF}}},
    {UI_SPACER},
    {UI_BOOL, CFG_NEUTRINO_ELF_ARG, 1, 1, _STR_HINT_NEUTRINO_AUTO_ELF, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NEUTRINO_SHOW_ARGS}}},
    {UI_SPACER},
    {UI_BOOL, CFG_NEUTRINO_SHOW_ARGS, 1, 1, _STR_HINT_NEUTRINO_SHOW_ARGS, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NEUTRINO_ADV_ARGS}}},
    {UI_SPACER},
    {UI_BUTTON, CFG_NEUTRINO_ARGS, 1, 1, _STR_HINT_NEUTRINO_ARGS, 0, 0, {.label = {NULL, _STR_MODIFY}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Security page (settings-layout restructure): write-operations gate + the Parental Lock password.
// These remain direct controls when composed into General & System; the separate password editor is
// retained for legacy callers.
struct UIItem diaSecurityConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_SECURITY_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ENABLE_WRITE}}},
    {UI_SPACER},
    {UI_BOOL, CFG_ENWRITEOP, 1, 1, _STR_HINT_ENWRITEOP, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_PARENLOCK_PASSWORD}}},
    {UI_SPACER},
    {UI_PASSWORD, CFG_PARENLOCK_PASSWORD, 1, 1, _STR_PARENLOCK_PASSWORD_HINT, 0, 0, DIA_STRING(diaStr_CFG_PARENLOCK_PASSWORD, NULL)},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Advanced page (settings-layout restructure): debug display, path prefixes and storage/cache as
// direct controls. The separate legacy editors remain available to older callers.
struct UIItem diaAdvancedConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_ADVANCED_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_DEBUG}}},
    {UI_SPACER},
    {UI_BOOL, CFG_DEBUG, 1, 1, _STR_HINT_DEBUG, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_BDM_PREFIX}}},
    {UI_SPACER},
    {UI_STRING, CFG_BDMPREFIX, 1, 1, _STR_HINT_BDMPREFIX, 0, 0, DIA_STRING(diaStr_CFG_BDMPREFIX, NULL)},
    {UI_BREAK},
#if LITE_HAS_TCPIP
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ETH_PREFIX}}},
    {UI_SPACER},
    {UI_STRING, CFG_ETHPREFIX, 1, 1, _STR_HINT_ETHPREFIX, 0, 0, DIA_STRING(diaStr_CFG_ETHPREFIX, NULL)},
    {UI_BREAK},
#endif

#if !defined(RIPTOPLITE_MODULAR) || LITE_HAS_APA
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ADV_HDD_SPINDOWN}}},
    {UI_SPACER},
    {UI_INT, CFG_HDDSPINDOWN, 1, 1, _STR_HINT_SPINDOWN, 0, 0, {.intvalue = {20, 20, 0, 20}}},
    {UI_BREAK},
#endif

    {UI_BREAK},

    // Remember Game List: one row per device, indented under this heading. The APA HDD row keeps its own
    // key (hdd_game_list_cache); the others are game_list_cache bits. All off by default.
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_CACHE_GAME_LIST}}},
    {UI_BREAK},
#if !defined(RIPTOPLITE_MODULAR) || LITE_HAS_APA
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GLC_HDD_APA}}},
    {UI_SPACER},
    {UI_BOOL, CFG_HDDGAMELISTCACHE, 1, 1, _STR_HINT_HDDGAMELISTCACHE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
#if LITE_HAS_BDMHDD
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SOURCE_BDM_HDD}}},
    {UI_SPACER},
    {UI_BOOL, CFG_GLC_BDMHDD, 1, 1, _STR_HINT_GAMELISTCACHE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
#if LITE_HAS_USB
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SOURCE_USB}}},
    {UI_SPACER},
    {UI_BOOL, CFG_GLC_USB, 1, 1, _STR_HINT_GAMELISTCACHE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
#if LITE_HAS_MX4SIO
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SOURCE_MX4SIO}}},
    {UI_SPACER},
    {UI_BOOL, CFG_GLC_MX4SIO, 1, 1, _STR_HINT_GAMELISTCACHE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
#if LITE_HAS_PCCF
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SOURCE_PCCF}}},
    {UI_SPACER},
    {UI_BOOL, CFG_GLC_PCCF, 1, 1, _STR_HINT_GAMELISTCACHE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
#if LITE_HAS_ILINK
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SOURCE_ILINK}}},
    {UI_SPACER},
    {UI_BOOL, CFG_GLC_ILINK, 1, 1, _STR_HINT_GAMELISTCACHE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
#if LITE_HAS_UDPBD
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GLC_UDPBD}}},
    {UI_SPACER},
    {UI_BOOL, CFG_GLC_UDPBD, 1, 1, _STR_HINT_GAMELISTCACHE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
#if LITE_HAS_MMCE_GAMES
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GLC_MMCE}}},
    {UI_SPACER},
    {UI_BOOL, CFG_GLC_MMCE, 1, 1, _STR_HINT_GAMELISTCACHE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
#if LITE_HAS_SMB || LITE_HAS_NFS
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GLC_NETWORK}}},
    {UI_SPACER},
    {UI_BOOL, CFG_GLC_ETH, 1, 1, _STR_HINT_GAMELISTCACHE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif
#if LITE_HAS_UDPFS
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GLC_UDPFS}}},
    {UI_SPACER},
    {UI_BOOL, CFG_GLC_UDPFS, 1, 1, _STR_HINT_GAMELISTCACHE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#endif

    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_GAME_READ_BUFFER}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ADV_BDM_CACHE}}},
    {UI_SPACER},
    {UI_INT, CFG_BDMCACHE, 1, 1, _STR_HINT_BDMCACHE, 0, 0, {.intvalue = {16, 8, 0, 32, NULL}}},
    {UI_BREAK},

#if !defined(RIPTOPLITE_MODULAR) || LITE_HAS_APA
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ADV_HDD_CACHE}}},
    {UI_SPACER},
    {UI_INT, CFG_HDDCACHE, 1, 1, _STR_HINT_HDDCACHE, 0, 0, {.intvalue = {8, 0, 0, 32, NULL}}},
    {UI_BREAK},
#endif

#if LITE_HAS_TCPIP
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ADV_SMB_CACHE}}},
    {UI_SPACER},
    {UI_INT, CFG_SMBCACHE, 1, 1, _STR_HINT_SMBCACHE, 0, 0, {.intvalue = {16, 4, 0, 32, NULL}}},
    {UI_BREAK},
#endif

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Per-Game Modes Menu (row order per the settings-layout restructure tree: Loader Core, DMA,
// Game ID, Alternate Startup, Modes 1-7, then the Neutrino overrides)
struct UIItem diaCompatConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_COMPAT_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_CORE_LOADER}}},
    {UI_SPACER},
    {UI_ENUM, COMPAT_LOADER, 1, 1, _STR_HINT_CORE_LOADER, 0, 0, {.intvalue = {0, 0}}},
    {UI_SPACER},
    {UI_BUTTON, COMPAT_RETROPLORE_SETTINGS, 1, 0, _STR_HINT_RETROPLORE_SETTINGS, 0, 0, {.label = {NULL, _STR_RETROPLORE_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_DMA_MODE}}},
    {UI_SPACER},
    {UI_ENUM, COMPAT_DMA, 1, 1, _STR_HINT_DMA_MODE, 0, 0, {.intvalue = {0, 0}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_DNAS_ID}}},
    {UI_SPACER},
    {UI_STRING, COMPAT_GAMEID, 1, 1, _STR_HINT_DNAS_GAMEID, 0, 0, DIA_STRING(diaStr_COMPAT_GAMEID, NULL)},
    {UI_SPACER},
    {UI_BUTTON, COMPAT_LOADFROMDISC, 1, 1, _STR_HINT_LOAD_FROM_DISC, 0, 0, {.label = {NULL, _STR_LOAD_FROM_DISC}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_CONSOLE_ILINK_ID}}},
    {UI_SPACER},
    {UI_STRING, COMPAT_ILINK_ID, 1, 1, _STR_HINT_CONSOLE_ILINK_ID, 0, 0, DIA_STRING(diaStr_COMPAT_ILINK_ID, NULL)},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_ALTSTARTUP}}},
    {UI_SPACER},
    {UI_STRING, COMPAT_ALTSTARTUP, 1, 1, _STR_HINT_ALTSTARTUP, 0, 0, DIA_STRING(diaStr_COMPAT_ALTSTARTUP, &guiGameAltStartupNameHandler)},
    {UI_SPLITTER},
    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_PARENLOCK_GAME}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_PARENTAL_LOCK, 1, 1, _STR_PARENLOCK_GAME_HINT, 0, 0, {.intvalue = {0, 0}}},
    {UI_SPLITTER},
    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_ONLINE_PLAY}}},
    {UI_SPACER},
    {UI_ENUM, COMPAT_ONLINE_PLAY, 1, 1, _STR_HINT_ONLINE_PLAY, 0, 0, {.intvalue = {0, 0}}},
    {UI_SPLITTER},
#ifdef RETROACHIEVEMENTS
    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_RA_GAME_OFF}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_RA_DISABLE, 1, 1, _STR_HINT_RA_GAME_OFF, 0, 0, {.intvalue = {0, 0}}},
    {UI_SPLITTER},
#endif

    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_MODE1}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_MODE_BASE, 1, 1, _STR_HINT_MODE1, -10, 0, {.intvalue = {0, 0}}},
    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_MODE2}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_MODE_BASE + 1, 1, 1, _STR_HINT_MODE2, -10, 0, {.intvalue = {0, 0}}},
    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_MODE3}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_MODE_BASE + 2, 1, 1, _STR_HINT_MODE3, -10, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_MODE4}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_MODE_BASE + 3, 1, 1, _STR_HINT_MODE4, -10, 0, {.intvalue = {0, 0}}},
    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_MODE5}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_MODE_BASE + 4, 1, 1, _STR_HINT_MODE5, -10, 0, {.intvalue = {0, 0}}},
    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_MODE6}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_MODE_BASE + 5, 1, 1, _STR_HINT_MODE6, -10, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_MODE7}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_MODE_BASE + 6, 1, 1, _STR_HINT_MODE7, -10, 0, {.intvalue = {0, 0}}},
    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_MODE8}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_MODE_BASE + 7, 1, 1, _STR_HINT_MODE8, -10, 0, {.intvalue = {0, 0}}},
    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_MODE9}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_MODE_BASE + 8, 1, 1, _STR_HINT_MODE9, -10, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_MODE10}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_MODE_BASE + 9, 1, 1, _STR_HINT_MODE10, -10, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_BUTTON, COMPAT_NEUTRINO_ARGS, 1, 1, _STR_HINT_NEUTRINO_ARGS, 0, 0, {.label = {NULL, _STR_NEUTRINO_ARGS}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_NEUTRINO_VIDEO}}},
    {UI_SPACER},
    {UI_ENUM, COMPAT_NEUTRINO_VIDEO, 1, 1, _STR_HINT_NEUTRINO_VIDEO, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_NEUTRINO_GSM_COMP}}},
    {UI_SPACER},
    {UI_ENUM, COMPAT_NEUTRINO_GSMCOMP, 1, 1, _STR_HINT_NEUTRINO_GSM_COMP, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_NEUTRINO_BSDFS}}},
    {UI_SPACER},
    {UI_ENUM, COMPAT_NEUTRINO_BSDFS, 1, 1, _STR_HINT_NEUTRINO_BSDFS, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_NEUTRINO_HDD}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_NEUTRINO_HDD, 1, 1, _STR_HINT_NEUTRINO_HDD, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Per-Game VMC Menu
struct UIItem diaVMCConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_VMC_SCREEN}}},
    {UI_SPLITTER},

    // VMC
    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_VMC_SLOT1}}},
    {UI_SPACER},
    {UI_BUTTON, COMPAT_VMC1_DEFINE, 1, 1, _STR_HINT_VMC_DEFINE, 0, 0, {.label = {NULL, -1}}},
    {UI_SPACER},
    {UI_BUTTON, COMPAT_VMC1_ACTION, 1, 1, _STR_HINT_VMC_ACTION, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_VMC_SLOT2}}},
    {UI_SPACER},
    {UI_BUTTON, COMPAT_VMC2_DEFINE, 1, 1, _STR_HINT_VMC_DEFINE, 0, 0, {.label = {NULL, -1}}},
    {UI_SPACER},
    {UI_BUTTON, COMPAT_VMC2_ACTION, 1, 1, _STR_HINT_VMC_ACTION, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_SPLITTER},

    // Per-slot disable (parity-audit #14): launch without a slot's VMC while keeping its card
    // configured. Consulted by the Neutrino -mc builder only; OPL-core mcemu ignores it.
    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_VMC_SLOT1_DISABLE}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_VMC1_DISABLE, 1, 1, _STR_HINT_VMC_SLOT_DISABLE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -30, 0, {.label = {NULL, _STR_VMC_SLOT2_DISABLE}}},
    {UI_SPACER},
    {UI_BOOL, COMPAT_VMC2_DISABLE, 1, 1, _STR_HINT_VMC_SLOT_DISABLE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Per-Game Game Settings > VMC Menu
struct UIItem diaVMC[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_VMC_SCREEN}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -20, 0, {.label = {NULL, _STR_VMC_NAME}}},
    {UI_SPACER},
    {UI_STRING, VMC_NAME, 1, 1, _STR_HINT_VMC_NAME, 0, 0, DIA_STRING(diaStr_VMC_NAME, &guiGameVmcNameHandler)},
    {UI_BREAK},

    // Who shares the card, from its name: the game's series, the game alone, or every generic user.
    {UI_LABEL, VMC_KIND, 0, 0, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -20, 0, {.label = {NULL, _STR_SIZE}}},
    {UI_SPACER},
    {UI_ENUM, VMC_SIZE, 1, 1, _STR_HINT_VMC_SIZE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -20, 0, {.label = {NULL, _STR_VMC_STATUS}}},
    {UI_SPACER},
    {UI_LABEL, VMC_STATUS, 0, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -20, 0, {.label = {NULL, _STR_VMC_PROGRESS}}},
    {UI_SPACER},
    {UI_INT, VMC_PROGRESS, 0, 1, -1, 0, 0, {.intvalue = {0, 0, 0, 100}}},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"%", -1}}},
    {UI_BREAK},

    // buttons
    {UI_BUTTON, VMC_BUTTON_CREATE, 1, 1, _STR_HINT_VMC_CREATE, 0, 0, {.label = {NULL, -1}}},
    {UI_SPACER},
    {UI_BUTTON, VMC_BUTTON_DELETE, 1, 1, _STR_HINT_VMC_DELETE, 0, 0, {.label = {NULL, _STR_DELETE}}},
    {UI_SPACER},
    {UI_BUTTON, VMC_BUTTON_REBUILD, 0, 0, _STR_HINT_VMC_REBUILD, 0, 0, {.label = {NULL, _STR_VMC_REBUILD}}},
    {UI_SPACER},
    {UI_BUTTON, VMC_BUTTON_SAVES, 0, 0, _STR_HINT_VMC_SAVES, 0, 0, {.label = {NULL, _STR_VMC_SAVES}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Per-Game Game Settings > VMC Menu > Saves (RIPPS2, akilluminati47): the card's saves beside a folder of saves
struct UIItem diaVMCSaves[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_VMC_SAVES}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -20, 0, {.label = {NULL, _STR_VMC_ON_CARD}}},
    {UI_SPACER},
    {UI_ENUM, VMCSAVES_CARD, 1, 1, _STR_HINT_VMC_ON_CARD, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -20, 0, {.label = {NULL, _STR_VMC_FREE}}},
    {UI_SPACER},
    {UI_LABEL, VMCSAVES_FREE, 0, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},

    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -20, 0, {.label = {NULL, _STR_VMC_IN_FOLDER}}},
    {UI_SPACER},
    {UI_ENUM, VMCSAVES_FOLDER, 1, 1, _STR_HINT_VMC_IN_FOLDER, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -20, 0, {.label = {NULL, _STR_VMC_FOLDER}}},
    {UI_SPACER},
    {UI_LABEL, VMCSAVES_PATH, 0, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},

    {UI_BREAK},

    // buttons
    {UI_BUTTON, VMCSAVES_EXPORT, 1, 1, _STR_HINT_VMC_EXPORT, 0, 0, {.label = {NULL, _STR_VMC_EXPORT}}},
    {UI_SPACER},
    {UI_BUTTON, VMCSAVES_EXPORT_PSU, 1, 1, _STR_HINT_VMC_EXPORT_PSU, 0, 0, {.label = {NULL, _STR_VMC_EXPORT_PSU}}},
    {UI_BREAK},
    {UI_BUTTON, VMCSAVES_IMPORT, 1, 1, _STR_HINT_VMC_IMPORT, 0, 0, {.label = {NULL, _STR_VMC_IMPORT}}},
    {UI_SPACER},
    {UI_BUTTON, VMCSAVES_DELETE, 1, 1, _STR_HINT_VMC_SAVE_DELETE, 0, 0, {.label = {NULL, _STR_DELETE}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Per-Game Game Settings > GSM Menu (--Bat--)
struct UIItem diaGSConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_GSM_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SETTINGS_SOURCE}}},
    {UI_SPACER},
    {UI_ENUM, GSMCFG_GSMSOURCE, 1, 1, _STR_HINT_SETTINGS_SOURCE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ENABLEGSM}}},
    {UI_SPACER},
    {UI_BOOL, GSMCFG_ENABLEGSM, 1, 1, _STR_HINT_ENABLEGSM, 0, 0, {.intvalue = {1, 1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_VMODE}}},
    {UI_SPACER},
    {UI_ENUM, GSMCFG_GSMVMODE, 1, 1, _STR_HINT_GSMVMODE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_XOFFSET}}},
    {UI_SPACER},
    {UI_INT, GSMCFG_GSMXOFFSET, 1, 1, _STR_HINT_XOFFSET, -5, 0, {.intvalue = {0, 0, -100, 100}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_YOFFSET}}},
    {UI_SPACER},
    {UI_INT, GSMCFG_GSMYOFFSET, 1, 1, _STR_HINT_YOFFSET, -5, 0, {.intvalue = {0, 0, -100, 100}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GSM_FIELD_FIX}}},
    {UI_SPACER},
    {UI_BOOL, GSMCFG_GSMFIELDFIX, 1, 1, _STR_HINT_GSM_FIELD_FIX, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Per Game Settings > Cheat Menu --Bat--
struct UIItem diaCheatConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_CHEAT_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SETTINGS_SOURCE}}},
    {UI_SPACER},
    {UI_ENUM, CHTCFG_CHEATSOURCE, 1, 1, _STR_HINT_SETTINGS_SOURCE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ENABLECHEAT}}},
    {UI_SPACER},
    {UI_BOOL, CHTCFG_ENABLECHEAT, 1, 1, _STR_HINT_ENABLECHEAT, 0, 0, {.intvalue = {1, 1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_CHEATMODE}}},
    {UI_SPACER},
    {UI_ENUM, CHTCFG_CHEATMODE, 1, 1, _STR_HINT_CHEATMODE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ENABLEIMAGE}}},
    {UI_SPACER},
    {UI_BOOL, CHTCFG_ENABLEIMAGE, 1, 1, _STR_HINT_ENABLEIMAGE, 0, 0, {.intvalue = {1, 1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ENABLEPNACH}}},
    {UI_SPACER},
    {UI_BOOL, CHTCFG_ENABLEPNACH, 1, 1, _STR_HINT_ENABLEPNACH, 0, 0, {.intvalue = {1, 1}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

#ifdef PADEMU
struct UIItem diaPadEmuConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_PADEMU_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -50, 0, {.label = {NULL, _STR_SETTINGS_SOURCE}}},
    {UI_SPACER},
    {UI_ENUM, PADCFG_PADEMU_SOURCE, 1, 1, _STR_HINT_SETTINGS_SOURCE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -50, 0, {.label = {NULL, _STR_PADEMU_ENABLE}}},
    {UI_SPACER},
    {UI_BOOL, PADCFG_PADEMU_ENABLE, 1, 1, _STR_HINT_PADEMU_ENABLE, 0, 0, {.intvalue = {1, 1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -50, 0, {.label = {NULL, _STR_PADEMU_MODE}}},
    {UI_SPACER},
    {UI_ENUM, PADCFG_PADEMU_MODE, 1, 1, _STR_HINT_PADEMU_MODE, 0, 0, {.intvalue = {1, 1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -50, 0, {.label = {NULL, _STR_MTAP_ENABLE}}},
    {UI_SPACER},
    {UI_BOOL, PADCFG_PADEMU_MTAP, 1, 1, _STR_HINT_MTAP_ENABLE, 0, 0, {.intvalue = {1, 1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -50, 0, {.label = {NULL, _STR_MTAP_PORT}}},
    {UI_SPACER},
    {UI_INT, PADCFG_PADEMU_MTAP_PORT, 1, 1, _STR_HINT_MTAP_PORT, 0, 0, {.intvalue = {1, 1, 1, 2}}},
    {UI_BREAK},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -50, 0, {.label = {NULL, _STR_PADPORT}}},
    {UI_SPACER},
    {UI_ENUM, PADCFG_PADPORT, 1, 1, _STR_HINT_PAD_PORT, 0, 0, {.intvalue = {1, 1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -50, 0, {.label = {NULL, _STR_PADEMU_PORT}}},
    {UI_SPACER},
    {UI_BOOL, PADCFG_PADEMU_PORT, 1, 1, _STR_HINT_PADEMU_PORT, 0, 0, {.intvalue = {1, 1}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -50, 0, {.label = {NULL, _STR_PADEMU_VIB}}},
    {UI_SPACER},
    {UI_BOOL, PADCFG_PADEMU_VIB, 1, 1, _STR_HINT_PADEMU_VIB, 0, 0, {.intvalue = {1, 1}}},
    {UI_BREAK},
    {UI_LABEL, PADCFG_PADEMU_DS4CLONE_STR, 1, 1, -1, -50, 0, {.label = {NULL, _STR_PADEMU_DS4_CLONE}}},
    {UI_SPACER},
    {UI_BOOL, PADCFG_PADEMU_DS4CLONE, 1, 1, _STR_HINT_PADEMU_DS4_CLONE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_SPLITTER},
    {UI_BREAK},

    {UI_LABEL, PADCFG_USBDG_MAC_STR, 1, 1, -1, -50, 0, {.label = {NULL, _STR_USBDG_MAC}}},
    {UI_SPACER},
    {UI_LABEL, PADCFG_USBDG_MAC, 1, 1, -1, 0, 0, {.label = {"", -1}}},
    {UI_BREAK},
    {UI_LABEL, PADCFG_PAD_MAC_STR, 1, 1, -1, -50, 0, {.label = {NULL, _STR_PAD_MAC}}},
    {UI_SPACER},
    {UI_LABEL, PADCFG_PAD_MAC, 1, 1, -1, 0, 0, {.label = {"", -1}}},
    {UI_BREAK},

    {UI_LABEL, PADCFG_PAIR_STR, 1, 1, -1, -50, 0, {.label = {NULL, _STR_PAIR_PAD}}},
    {UI_SPACER},
    {UI_BUTTON, PADCFG_PAIR, 1, 1, _STR_HINT_PAIRPAD, 0, 0, {.label = {NULL, _STR_PAIR}}},
    {UI_BREAK},

    {UI_LABEL, PADCFG_PADEMU_WORKAROUND_STR, 1, 1, -1, -50, 0, {.label = {NULL, _STR_PADEMU_WORKAROUND}}},
    {UI_SPACER},
    {UI_BOOL, PADCFG_PADEMU_WORKAROUND, 1, 1, _STR_HINT_PADEMU_WORKAROUND, 0, 0, {.intvalue = {1, 1}}},
    {UI_BREAK},

    {UI_BREAK},
    {UI_BUTTON, PADCFG_BTINFO, 1, 1, _STR_HINT_BTINFO, 0, 0, {.label = {NULL, _STR_BTINFO}}},
    {UI_BREAK},

    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},

    // end of dialog
    {UI_TERMINATOR}};

struct UIItem diaPadEmuInfo[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_BTINFO}}}, {UI_SPACER},

    {UI_SPLITTER},
    {UI_LABEL, 0, 1, 1, -1, -45, 0, {.label = {"VID:", -1}}},
    {UI_LABEL, PADCFG_VID, 1, 1, -1, -45, 0, {.label = {"", -1}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -45, 0, {.label = {"PID:", -1}}},
    {UI_LABEL, PADCFG_PID, 1, 1, -1, -45, 0, {.label = {"", -1}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -45, 0, {.label = {"REV:", -1}}},
    {UI_LABEL, PADCFG_REV, 1, 1, -1, -45, 0, {.label = {"", -1}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -45, 0, {.label = {NULL, _STR_HCIVER}}},
    {UI_LABEL, PADCFG_HCIVER, 1, 1, -1, -45, 0, {.label = {"", -1}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -45, 0, {.label = {NULL, _STR_LMPVER}}},
    {UI_LABEL, PADCFG_LMPVER, 1, 1, -1, -45, 0, {.label = {"", -1}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -45, 0, {.label = {NULL, _STR_MANUFACTURER}}},
    {UI_LABEL, PADCFG_MANID, 1, 1, -1, -45, 0, {.label = {"", -1}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -45, 0, {.label = {NULL, _STR_SUPFEATURES}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"00.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 0, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"08.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 8, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"16.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 16, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"24.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 24, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"32.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 32, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"40.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 40, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"48.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 48, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"56.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 56, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"01.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 1, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"09.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 9, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"17.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 17, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"25.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 25, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"33.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 33, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"41.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 41, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"49.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 49, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"57.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 57, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"02.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 2, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"10.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 10, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"18.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 18, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"26.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 26, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"34.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 34, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"42.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 42, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"50.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 50, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"58.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 58, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"03.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 3, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"11.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 11, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"19.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 19, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"27.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 27, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"35.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 35, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"43.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 43, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"51.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 51, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"59.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 59, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"04.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 4, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"12.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 12, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"20.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 20, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"28.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 28, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"36.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 36, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"44.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 44, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"52.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 52, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"60.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 60, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"05.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 5, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"13.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 13, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"21.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 21, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"29.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 29, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"37.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 37, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"45.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 45, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"53.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 53, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"61.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 61, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"06.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 6, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"14.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 14, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"22.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 22, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"30.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 30, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"38.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 38, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"46.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 46, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"54.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 54, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"62.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 62, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"07.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 7, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"15.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 15, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"23.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 23, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"31.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 31, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"39.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 39, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"47.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 47, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"55.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 55, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_LABEL, 0, 1, 1, -1, -4, 0, {.label = {"63.", -1}}},
    {UI_LABEL, PADCFG_FEAT_START + 63, 0, 1, -1, -7, 0, {.label = {"", -1}}},
    {UI_BREAK},
    {UI_BREAK},

    {UI_LABEL, PADCFG_BT_SUPPORTED, 1, 1, -1, -45, 0, {.label = {"", -1}}},
    {UI_BREAK},
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},

    // end of dialog
    {UI_TERMINATOR}};

struct UIItem diaPadMacroConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_PADMACRO_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -50, 0, {.label = {NULL, _STR_SETTINGS_SOURCE}}},
    {UI_SPACER},
    {UI_ENUM, PADMACRO_CFG_SOURCE, 1, 1, _STR_HINT_SETTINGS_SOURCE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_PADMACRO_SLOWDOWN}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -20, 0, {.label = {NULL, _STR_LEFT_ANALOG}}},
    {UI_ENUM, PADMACRO_SLOWDOWN_L, 1, 1, _STR_HINT_PADMACRO_SLOWDOWN_AXIS, -20, 0, {.intvalue = {0, 0}}},
    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, -20, 0, {.label = {NULL, _STR_RIGHT_ANALOG}}},
    {UI_ENUM, PADMACRO_SLOWDOWN_R, 1, 1, _STR_HINT_PADMACRO_SLOWDOWN_AXIS, -20, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_ENUM, PADMACRO_SLOWDOWN_TOGGLE_L, 1, 1, _STR_HINT_PADMACRO_TOGGLE, -40, 0, {.intvalue = {0, 0}}},
    {UI_SPACER},
    {UI_ENUM, PADMACRO_SLOWDOWN_TOGGLE_R, 1, 1, _STR_HINT_PADMACRO_TOGGLE, -40, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_PADMACRO_INVERT_AXIS}}},
    {UI_BREAK},
    {UI_LABEL, 0, 1, 1, -1, -10, 0, {.label = {"LX:", -1}}},
    {UI_BOOL, PADMACRO_INVERT_LX, 1, 1, _STR_HINT_PADMACRO_INVERT_AXIS, -10, 0, {.intvalue = {0, 0}}},
    {UI_LABEL, 0, 1, 1, -1, -10, 0, {.label = {"LY:", -1}}},
    {UI_BOOL, PADMACRO_INVERT_LY, 1, 1, _STR_HINT_PADMACRO_INVERT_AXIS, -10, 0, {.intvalue = {0, 0}}},
    {UI_LABEL, 0, 1, 1, -1, -10, 0, {.label = {"RX:", -1}}},
    {UI_BOOL, PADMACRO_INVERT_RX, 1, 1, _STR_HINT_PADMACRO_INVERT_AXIS, -10, 0, {.intvalue = {0, 0}}},
    {UI_LABEL, 0, 1, 1, -1, -10, 0, {.label = {"RY:", -1}}},
    {UI_BOOL, PADMACRO_INVERT_RY, 1, 1, _STR_HINT_PADMACRO_INVERT_AXIS, -10, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -20, 0, {.label = {NULL, _STR_TURBO_SPEED}}},
    {UI_SPACER},
    {UI_INT, PADMACRO_TURBO_SPEED, 1, 1, _STR_HINT_TURBO_SPEED, -10, 0, {.intvalue = {4, 3, 1, 4}}},
    {UI_BREAK},

    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};
#endif

// File Manager (main menu; after RIPPS2's Memory Files browser by akilluminati47): one button per entry on the
// page, set by guifilemgr.cpp; rows past the folder's end are hidden and take no room
struct UIItem diaFileManager[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_FILE_MANAGER}}},
    {UI_SPLITTER},

    {UI_LABEL, FM_PATH, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, FM_STATUS, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_SPLITTER},

    {UI_BUTTON, FM_ROW_FIRST + 0, 1, 1, _STR_HINT_FM_ROW, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_BUTTON, FM_ROW_FIRST + 1, 1, 1, _STR_HINT_FM_ROW, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_BUTTON, FM_ROW_FIRST + 2, 1, 1, _STR_HINT_FM_ROW, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_BUTTON, FM_ROW_FIRST + 3, 1, 1, _STR_HINT_FM_ROW, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_BUTTON, FM_ROW_FIRST + 4, 1, 1, _STR_HINT_FM_ROW, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_BUTTON, FM_ROW_FIRST + 5, 1, 1, _STR_HINT_FM_ROW, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_BUTTON, FM_ROW_FIRST + 6, 1, 1, _STR_HINT_FM_ROW, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_BUTTON, FM_ROW_FIRST + 7, 1, 1, _STR_HINT_FM_ROW, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_BUTTON, FM_ROW_FIRST + 8, 1, 1, _STR_HINT_FM_ROW, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_BUTTON, FM_ROW_FIRST + 9, 1, 1, _STR_HINT_FM_ROW, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_BUTTON, FM_ROW_FIRST + 10, 1, 1, _STR_HINT_FM_ROW, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_BUTTON, FM_ROW_FIRST + 11, 1, 1, _STR_HINT_FM_ROW, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},

    {UI_SPLITTER},
    {UI_BUTTON, FM_PASTE_BTN, 1, 1, _STR_HINT_FM_PASTE, 0, 0, {.label = {NULL, _STR_FM_PASTE}}},
    {UI_SPACER},
    {UI_BUTTON, FM_PASTE_PSU_BTN, 1, 1, _STR_HINT_FM_PASTE_PSU, 0, 0, {.label = {NULL, _STR_FM_PASTE_PSU}}},
    {UI_SPACER},
    {UI_BUTTON, FM_NEW_FOLDER_BTN, 1, 1, _STR_HINT_FM_NEW_FOLDER, 0, 0, {.label = {NULL, _STR_FM_NEW_FOLDER}}},
    {UI_BREAK},

    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// What can be done with one File Manager entry (Triangle on a row, or Cross on a file); the title is the entry
struct UIItem diaFileActions[] = {
    {UI_HEADER, FMA_TITLE, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_SPLITTER},

    {UI_BUTTON, FMA_OPEN, 1, 1, _STR_HINT_FM_OPEN, 0, 0, {.label = {NULL, _STR_FM_OPEN}}},
    {UI_BREAK},
    {UI_BUTTON, FMA_RUN, 1, 1, _STR_HINT_FM_RUN, 0, 0, {.label = {NULL, _STR_RUN}}},
    {UI_BREAK},
    {UI_BUTTON, FMA_MARK, 1, 1, _STR_HINT_FM_MARK, 0, 0, {.label = {NULL, _STR_FM_MARK}}},
    {UI_BREAK},
    {UI_BUTTON, FMA_COPY, 1, 1, _STR_HINT_FM_COPY, 0, 0, {.label = {NULL, _STR_FM_COPY}}},
    {UI_BREAK},
    {UI_BUTTON, FMA_CUT, 1, 1, _STR_HINT_FM_CUT, 0, 0, {.label = {NULL, _STR_FM_CUT}}},
    {UI_BREAK},
    {UI_BUTTON, FM_PASTE_BTN, 1, 1, _STR_HINT_FM_PASTE, 0, 0, {.label = {NULL, _STR_FM_PASTE}}},
    {UI_BREAK},
    {UI_BUTTON, FMA_RENAME, 1, 1, _STR_HINT_FM_RENAME, 0, 0, {.label = {NULL, _STR_RENAME}}},
    {UI_BREAK},
    {UI_BUTTON, FMA_DELETE, 1, 1, _STR_HINT_FM_DELETE, 0, 0, {.label = {NULL, _STR_DELETE}}},
    {UI_BREAK},
    {UI_BUTTON, FMA_UNPACK, 1, 1, _STR_HINT_FM_UNPACK_PSU, 0, 0, {.label = {NULL, _STR_FM_UNPACK_PSU}}},
    {UI_BREAK},

    // end of dialog
    {UI_TERMINATOR}};

// Drive Status (main menu; RIPPS2 build 114 by akilluminati47). Each section reuses the same labels.
struct UIItem diaDriveStatus[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_DRIVE_STATUS}}},
    {UI_SPLITTER},

    {UI_ENUM, DSTAT_SECTION, 1, 1, _STR_HINT_DIAGNOSTICS_SECTION, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_SPLITTER},
    {UI_LABEL, DSTAT_LINE_FIRST + 0, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 1, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 2, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 3, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 4, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 5, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 6, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 7, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 8, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 9, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 10, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 11, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 12, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 13, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 14, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},
    {UI_LABEL, DSTAT_LINE_FIRST + 15, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},

    {UI_SPLITTER},
    {UI_BUTTON, DSTAT_SAVE_DIAG, 1, 1, _STR_HINT_SAVE_DIAGNOSTICS, 0, 0, {.label = {NULL, _STR_SAVE_DIAGNOSTICS}}},
    {UI_BREAK},

    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},

    {UI_TERMINATOR}};

// About Menu
struct UIItem diaAbout[] = {
    {UI_HEADER, ABOUT_TITLE, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_SPLITTER},

    // The links first, right under the page header. The labels' width lines their values up in every language.
    {UI_LABEL, 0, 1, 1, -1, 170, 0, {.label = {NULL, _STR_FORUM_DETAILS}}},
    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"psx-place.com", -1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, 170, 0, {.label = {"Discord:", -1}}},
    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"discord.gg/xQhac7aRaB", -1}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, 170, 0, {.label = {NULL, _STR_PROJECT_HOME}}},
    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"github.com/NathanNeurotic/RiptOPL", -1}}},
    {UI_BREAK},

    // Build Options
    {UI_LABEL, 0, 1, 1, -1, 170, 0, {.label = {NULL, _STR_BUILD_DETAILS}}},
    {UI_SPACER},
    {UI_LABEL, ABOUT_BUILD_DETAILS, 1, 1, -1, 0, 0, {.label = {NULL, -1}}},
    {UI_BREAK},

    {UI_SPLITTER},

    // One wall of names, no headings: everyone CREDITS, README, CHANGELOG and the docs name, in every build.
    // A to Z, nobody first. Each row takes as many names as fit in 56 characters, so it stays whole on a 4:3 SD
    // screen up to font size 120%; CREDITS and README say what each person did.
    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"AcidReach - AdityaKumar7209 - Aerosol - Aislinn", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"Akilluminati47 - AKuHAK - algol - AndrewBento", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"BatRastard - bbsan2k - belek666 - belomaxorka - Berion", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"Blade1984 - bodvenomz - classiphil - CosmicScale", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"crazyc - croissantpigbear - danielnuld - darkladark", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"Davood TiTaN - dlanor - Docmine17 - doctorxyz - El_Patas", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"eliminator1403 - EP - Eric Young - Ethyls", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"Eugene Plotnikov - FifthFox - fjtrujy - freergam3r", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"Gageformer - GDX-X - gledson999 - gnaomo - hacan359", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"hominem.te.esse - icyson55 - ifcaro - Immersion95", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"Irfanlesnar - israpps - izdubar - Jay-Jay-OPL", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"jennyjan107-web - jimmikaelkael - Joivsami - jolek", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"Kev-J - kr_ps2 - KrahJohlito - krHACKen", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"L. Peter Deutsch - lee4 - LocalH - lucaslmgv - Luden", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"Marcus R. Brown - masoodskio - matcxz - Maximus32", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"mihhru - misfire - mistys13 - MrSlopster - mystyq", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"NathanNeurotic - nuno6573 - Okeanos - oMrRexD - pcm720", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"Pentaa555 - Polo35 - RandQalan - reprep - Rmarinho01", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"Rob1ts - sahlberg - saildot4k - seaweedflow - shaan", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"ShaolinAssassin - SP193 - techwritescode", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"TheRealNextria - TnA - V3ditata - Vapor - volca", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"Volventura - vruss - Windows10User2 - WizardDeliki", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"Wolf3s - yoshi314 - YouKnow-sys - zackcage6 - zero35", -1}}},
    {UI_BREAK},

    {UI_SPACER},
    {UI_LABEL, 0, 1, 1, -1, 0, 15, {.label = {"zokzot", -1}}},
    {UI_BREAK},

    // no buttons: any button closes the page (diaShowPage)

    // end of dialog
    {UI_TERMINATOR}};

// Audio Settings Menu
struct UIItem diaAudioConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_AUDIO_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SFX}}},
    {UI_SPACER},
    {UI_BOOL, CFG_SFX, 1, 1, _STR_HINT_SFX, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_BOOT_SND}}},
    {UI_SPACER},
    {UI_BOOL, CFG_BOOT_SND, 1, 1, _STR_HINT_BOOT_SND, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_BGM}}},
    {UI_SPACER},
    {UI_BOOL, CFG_BGM, 1, 1, _STR_HINT_BGM, 0, 0, {.intvalue = {0, 0}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SFX_VOLUME}}},
    {UI_SPACER},
    {UI_INT, CFG_SFX_VOLUME, 1, 1, _STR_HINT_SFX_VOLUME, 0, 0, {.intvalue = {0, 0, 0, 100}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_BOOT_SND_VOLUME}}},
    {UI_SPACER},
    {UI_INT, CFG_BOOT_SND_VOLUME, 1, 1, _STR_HINT_BOOT_SND_VOLUME, 0, 0, {.intvalue = {0, 0, 0, 100}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_BGM_VOLUME}}},
    {UI_SPACER},
    {UI_INT, CFG_BGM_VOLUME, 1, 1, _STR_HINT_BGM_VOLUME, 0, 0, {.intvalue = {0, 0, 0, 100}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_DEF_BGM_PATH}}},
    {UI_SPACER},
    {UI_STRING, CFG_DEFAULT_BGM_PATH, 1, 1, _STR_DEF_BGM_PATH_HINT, 0, 0, DIA_STRING(diaStr_CFG_DEFAULT_BGM_PATH, NULL)},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    // end of dialog
    {UI_TERMINATOR}};

// Controller Settings Menu
struct UIItem diaControllerConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_CONTROLLER_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SCROLLING}}},
    {UI_SPACER},
    {UI_ENUM, UICFG_SCROLL, 1, 1, _STR_HINT_SCROLL, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_LETTER_MENU_SPEED}}},
    {UI_SPACER},
    {UI_INT, CFG_LETTER_MENU_SPEED, 1, 1, _STR_HINT_LETTER_MENU_SPEED, 0, 0, {.intvalue = {3, 3, 1, 20}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_LETTER_MENU_STAYS}}},
    {UI_SPACER},
    {UI_BOOL, CFG_LETTER_MENU_STAYS, 1, 1, _STR_HINT_LETTER_MENU_STAYS, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SELECTBUTTON}}},
    {UI_SPACER},
    {UI_ENUM, CFG_SELECTBUTTON, 1, 1, _STR_HINT_SELECTBUTTON, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_XSENSITIVITY}}},
    {UI_SPACER},
    {UI_ENUM, CFG_XSENSITIVITY, 1, 1, _STR_HINT_XSENSITIVITY, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_YSENSITIVITY}}},
    {UI_SPACER},
    {UI_ENUM, CFG_YSENSITIVITY, 1, 1, _STR_HINT_YSENSITIVITY, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // NOTE(rebuild): checklist item 44 ("Left Stick Navigation") is deliberately NOT re-added -- the
    // analog stick always merges into the d-pad and the REAL control is the X/Y Sensitivity rows
    // above (Off = a 128 deadzone, which is what actually disables stick navigation). The boolean
    // was dead in the fork too: gEnableAnalogNav has no reader anywhere and its checkbox was never
    // synced in the UI page, so the row rendered as a flippable control wired to nothing. Removed
    // rather than greyed, because unlike MMCE/rumble this feature is never coming back.

    // Menu Rumble moved here from the old General Settings (diaConfig) by the layout restructure.
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_RUMBLE}}},
    {UI_SPACER},
    {UI_BOOL, CFG_RUMBLE, 1, 1, _STR_HINT_RUMBLE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
#ifdef PADEMU
    {UI_BUTTON, PADEMU_GLOBAL_BUTTON, 1, 1, _STR_HINT_PADEMU_GLOBAL, 0, 0, {.label = {NULL, _STR_CONTROLLER_EMULATION}}},
    {UI_BREAK},
    {UI_BUTTON, PADMACRO_GLOBAL_BUTTON, 1, 1, _STR_HINT_PADMACRO_GLOBAL, 0, 0, {.label = {NULL, _STR_CONTROLLER_MACROS}}},
    {UI_BREAK},
#endif
    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    // end of dialog
    {UI_TERMINATOR}};

struct UIItem diaCoverflowConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_LAYOUT_SETTINGS}}},
    {UI_SPLITTER},

    // The cover count is a Theme View now: Coverflow (3) or Coverflow (5).
    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_COVERFLOW_SCALE}}},
    {UI_SPACER},
    {UI_ENUM, COVERFLOW_CFG_SCALE, 1, 1, _STR_HINT_COVERFLOW_SCALE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_COVERFLOW_ANIM}}},
    {UI_SPACER},
    {UI_ENUM, COVERFLOW_CFG_ANIM, 1, 1, _STR_HINT_COVERFLOW_ANIM, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_COVERFLOW_DIM}}},
    {UI_SPACER},
    {UI_BOOL, COVERFLOW_CFG_DIM, 1, 1, _STR_HINT_COVERFLOW_DIM, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_GRID_LAYOUT}}},
    {UI_SPACER},
    {UI_ENUM, COVERFLOW_CFG_GRID_LAYOUT, 1, 1, _STR_HINT_GRID_LAYOUT, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},
    // end of dialog
    {UI_TERMINATOR}};

struct UIItem diaNeutrinoArgs[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_NEUTRINO_ARGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NARGS_QB}}},
    {UI_SPACER},
    {UI_BOOL, NARGS_QB, 1, 1, _STR_HINT_NARGS_QB, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NARGS_DBC}}},
    {UI_SPACER},
    {UI_BOOL, NARGS_DBC, 1, 1, _STR_HINT_NARGS_DBC, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NARGS_LOGO}}},
    {UI_SPACER},
    {UI_BOOL, NARGS_LOGO, 1, 1, _STR_HINT_NARGS_LOGO, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NARGS_DEV9}}},
    {UI_SPACER},
    {UI_ENUM, NARGS_DEV9, 1, 1, _STR_HINT_NARGS_DEV9_ONLINE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NARGS_LOG_UDP}}},
    {UI_SPACER},
    {UI_ENUM, NARGS_LOG_UDP, 1, 1, _STR_HINT_NARGS_LOG_UDP, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NARGS_CWD}}},
    {UI_SPACER},
    {UI_STRING, NARGS_CWD, 1, 1, _STR_HINT_NARGS_CWD, 0, 0, DIA_STRING(diaStr_NARGS_CWD, &guiNeutrinoArgsCwdHandler)},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NARGS_CFG}}},
    {UI_SPACER},
    {UI_STRING, NARGS_CFG, 1, 1, _STR_HINT_NARGS_CFG, 0, 0, DIA_STRING(diaStr_NARGS_CFG, &guiNeutrinoArgsCfgHandler)},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NARGS_ELF}}},
    {UI_SPACER},
    {UI_STRING, NARGS_ELF, 1, 1, _STR_HINT_NARGS_ELF, 0, 0, DIA_STRING(diaStr_NARGS_ELF, &guiNeutrinoArgsElfHandler)},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NARGS_ATA0}}},
    {UI_SPACER},
    {UI_STRING, NARGS_ATA0, 1, 1, _STR_HINT_NARGS_ATA0, 0, 0, DIA_STRING(diaStr_NARGS_ATA0, &guiNeutrinoArgsAta0Handler)},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NARGS_ATA0ID}}},
    {UI_SPACER},
    {UI_STRING, NARGS_ATA0ID, 1, 1, _STR_HINT_NARGS_ATA0ID, 0, 0, DIA_STRING(diaStr_NARGS_ATA0ID, &guiNeutrinoArgsAta0idHandler)},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NARGS_ATA1}}},
    {UI_SPACER},
    {UI_STRING, NARGS_ATA1, 1, 1, _STR_HINT_NARGS_ATA1, 0, 0, DIA_STRING(diaStr_NARGS_ATA1, &guiNeutrinoArgsAta1Handler)},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NARGS_EXTRA}}},
    {UI_SPACER},
    {UI_STRING, NARGS_EXTRA, 1, 1, _STR_HINT_NARGS_EXTRA, 0, 0, DIA_STRING(diaStr_NARGS_EXTRA, &guiNeutrinoArgsExtraHandler)},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_NARGS_AUTO_NOTE}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},
    // end of dialog
    {UI_TERMINATOR}};

struct UIItem diaOSDConfig[] = {
    {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OSD_SETTINGS}}},
    {UI_SPLITTER},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_SETTINGS_SOURCE}}},
    {UI_SPACER},
    {UI_ENUM, OSD_LANGUAGE_SOURCE, 1, 1, _STR_HINT_SETTINGS_SOURCE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -40, 0, {.label = {NULL, _STR_ENABLE_LNG}}},
    {UI_SPACER},
    {UI_BOOL, OSD_LANGUAGE_ENABLE, 1, 1, _STR_HINT_OSD_ENABLE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -41, 0, {.label = {NULL, _STR_OSD_SETTINGS_LNG}}},
    {UI_SPACER},
    {UI_ENUM, OSD_LANGUAGE_VALUE, 1, 1, _STR_HINT_OSD_SETTINGS_LNG, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -41, 0, {.label = {NULL, _STR_OSD_SETTINGS_TVASPECT}}},
    {UI_SPACER},
    {UI_ENUM, OSD_TVASPECT_VALUE, 1, 1, _STR_HINT_OSD_TVASPECT, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    {UI_LABEL, 0, 1, 1, -1, -41, 0, {.label = {NULL, _STR_OSD_SETTINGS_VMODE}}},
    {UI_SPACER},
    {UI_ENUM, OSD_VMODE_VALUE, 1, 1, _STR_HINT_OSD_VMODE, 0, 0, {.intvalue = {0, 0}}},
    {UI_BREAK},

    // buttons
    {UI_OK, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
    {UI_BREAK},
    // end of dialog
    {UI_TERMINATOR}};
