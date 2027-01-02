#ifndef __DIALOGS_H
#define __DIALOGS_H

#include "include/dia.h"

enum UI_ITEMS {
    UIID_BTN_CANCEL = 0,
    UIID_BTN_OK,

    UICFG_THEME = 10,
    UICFG_LANG,
    UICFG_SCROLL,
    UICFG_BGCOL,
    UICFG_UICOL,
    UICFG_TXTCOL,
    UICFG_SELCOL,
    UICFG_PLASCOL,  // plasma blend (gradient low end) color picker -- parity-audit #15
    UICFG_TITLECOL, // game-title text, separate from the general Text colour (#464)
    UICFG_RESETCOL,
    UICFG_AUTOSORT,
    UICFG_COVERART,
    UICFG_ENABLE_DISCART,
    UICFG_ENABLE_LOGOART,
    UICFG_ENABLE_BGART,
    UICFG_ENABLE_SAVE_ICONS,
    UICFG_ENABLE_ART_TAR,
    UICFG_ART_DELAY,
    UICFG_WIDESCREEN,
    UICFG_FONT_SIZE, // Interface page font-size percentage picker (50%-150%)
    UICFG_GLYPH_SET, // Interface page Button Glyphs (GLYPH_SET_*)
    UICFG_AUTOREFRESH,
    UICFG_VMODE,
    UICFG_XOFF,
    UICFG_YOFF,
    UICFG_OVERSCAN,
    UICFG_NOTIFICATIONS,
    UICFG_GAMEVIEW,
    UICFG_APPSVIEW,

    CFG_DEBUG,
    CFG_PS2LOGO,
    CFG_APP_HANDOFF_PATH,
    CFG_HDDGAMELISTCACHE,
    CFG_EXITTO,
    CFG_EXITMENU,      // Exit To: console menu, PS2 Browser, or a fixed BOOT ELF on a memory card
    CFG_CUSTOMCFGPATH, // opt-in "Custom Settings Path" (typed)
    CFG_DEFDEVICE,
    CFG_BDMMODE,
    CFG_HDDMODE,
    CFG_APPMODE,
    CFG_MMCEMODE,
    CFG_FAVMODE,
    CFG_ALLGAMES,   // All Games list (RIPPS2): one page for every started source
    CFG_SHOWHIDDEN, // Show Hidden Games (RIPPS2 Hide Game)
    CFG_MMCEPREFIX,
    CFG_MMCEIGRSLOT,
    CFG_MMCE_WAIT_CYCLES,
    CFG_MMCE_USE_ALARMS,
    CFG_MMCEGAMEID,
    CFG_APPLYGAMEID,
    CFG_BDMCACHE,
    CFG_HDDCACHE,
    CFG_SMBCACHE,
    CFG_ENABLEUSB,
    CFG_ENABLEILK,
    CFG_ENABLEMX4SIO,
    CFG_ENABLEPCCF,
    CFG_ENABLEDVR,
    CFG_ENABLEBDMHDD,
    CFG_ENABLEUDPBD,     // legacy: kept as an unused placeholder (superseded by CFG_NETPROTOCOL)
    CFG_NETBOOTPROTOCOL, // legacy: kept as an unused placeholder (superseded by CFG_NETPROTOCOL)
    CFG_NETSTART,        // network start mode row: Off / Manual / Auto (== START_MODE_*)
    CFG_NETPROTOCOL,     // protocol row: SMB / UDPFS / UDPBD / HTTP -- on Network AND Game Sources
    CFG_UDPFSMODE,       // access row: Files (udpfs_ioman filesystem) vs IMG (udpfs_bd block/massN:); locked per protocol
    CFG_SMBDIALECT,      // SMB version row: SMBv1 / SMB2; only enabled while the protocol row is SMB
    CFG_LASTPLAYED,
    CFG_FOLDERNAV,
    CFG_RUMBLE,
    CFG_LBL_AUTOSTARTLAST,
    CFG_AUTOSTARTLAST,
    CFG_SELECTBUTTON,
    CFG_ENWRITEOP,
    CFG_BDMPREFIX,
    CFG_ETHPREFIX,
    CFG_HDDSPINDOWN,

    ABOUT_TITLE,
    ABOUT_BUILD_DETAILS,

    CFG_PARENLOCK_PASSWORD,

    CFG_SFX,
    CFG_BOOT_SND,
    CFG_BGM,
    CFG_SFX_VOLUME,
    CFG_BOOT_SND_VOLUME,
    CFG_BGM_VOLUME,
    CFG_DEFAULT_BGM_PATH,
    CFG_DEFAULT_CORE, // global default Loader Core (gDefaultCoreLoader); per-game "Default" follows it
    CFG_AUTO_CREATE_VMC,
    CFG_IGR_MENU,        // the in-game menu (gIgrMenu)
    CFG_IGR_ALT_COMBO,   // the user's own IGR combo (gIgrAltCombo)
    CFG_IGR_POWER_COMBO, // the user's own power-off combo (gIgrPowerCombo)
    CFG_NEUTRINO_ARGS,
    CFG_NEUTRINO_PATH,
    CFG_NEUTRINO_VIDEO,     // global default Neutrino -gsm video mode (gNeutrinoVideoDefault); per-game "Default" follows it
    CFG_NEUTRINO_GSMCOMP,   // global default -gsm ":c" comp half (gNeutrinoGsmCompDefault)
    CFG_NEUTRINO_SHOW_ARGS, // show the composed Neutrino argv and ask before launching
    CFG_NEUTRINO_ELF_ARG,   // auto-supply the game's boot ELF to Neutrino
    CFG_LBL_POPSTARTER_PATH,
    CFG_POPSTARTER_PATH,
    CFG_POPSTARTER_RETROGEM_GAMEID,
    CFG_EMBER_DISPLAY,    // Ember's own display mode, written to its settings.txt at launch
    CFG_EMBER_TIMING,     // Ember settings.txt "timing"
    CFG_EMBER_DITHER,     // Ember settings.txt "dither"
    CFG_EMBER_SHADING,    // Ember settings.txt "shading"
    CFG_EMBER_CONTROLLER, // Ember settings.txt "controller"

    CFG_BDMA_APPLY,
    CFG_LBL_BDMASOURCE,
    CFG_BDMASOURCE,
    CFG_LBL_BDMAMODE,
    CFG_BDMAMODE,
    CFG_LBL_VCD_USB_BDMA,
    CFG_VCD_USB_BDMA,        // USB VCD launches only: Ask every time (default) / pin exFAT / pin fat32
    CFG_VCD_HIDE_GAMEID,     // display-only: hide a leading PS1 game-ID prefix from the VCD list
    CFG_VCD_FIRST_DISC_ONLY, // #118: hide discs 2+ of a multi-disc PS1 set from the device VCD lists
    CFG_VCD_SHOW_PP_POPS,    // enumeration-only: list strict PP.<ID>.POPS.<name> one-game HDD partitions
    CFG_LITEMODE,            // RiptOPLite: Start Mode of the build's one source (Off by default)

    CFG_XSENSITIVITY,
    CFG_YSENSITIVITY,
    CFG_LETTER_MENU_SPEED,
    CFG_LETTER_MENU_STAYS,

    NETCFG_SHOW_ADVANCED_OPTS,
    NETCFG_PS2_IP_ADDR_TYPE,
    NETCFG_PS2_IP_ADDR_0,
    NETCFG_PS2_IP_ADDR_1,
    NETCFG_PS2_IP_ADDR_2,
    NETCFG_PS2_IP_ADDR_3,
    NETCFG_PS2_NETMASK_0,
    NETCFG_PS2_NETMASK_1,
    NETCFG_PS2_NETMASK_2,
    NETCFG_PS2_NETMASK_3,
    NETCFG_PS2_GATEWAY_0,
    NETCFG_PS2_GATEWAY_1,
    NETCFG_PS2_GATEWAY_2,
    NETCFG_PS2_GATEWAY_3,
    NETCFG_PS2_DNS_0,
    NETCFG_PS2_DNS_1,
    NETCFG_PS2_DNS_2,
    NETCFG_PS2_DNS_3,
    NETCFG_SHARE_ADDR_TYPE,
    NETCFG_SHARE_NB_ADDR,
    NETCFG_SHARE_IP_ADDR_0,
    NETCFG_SHARE_IP_ADDR_1,
    NETCFG_SHARE_IP_ADDR_2,
    NETCFG_SHARE_IP_ADDR_3,
    NETCFG_SHARE_IP_ADDR_DOT_0,
    NETCFG_SHARE_IP_ADDR_DOT_1,
    NETCFG_SHARE_IP_ADDR_DOT_2,
    NETCFG_SHARE_PORT,
    NETCFG_SHARE_NAME,
    NETCFG_SHARE_USERNAME,
    NETCFG_SHARE_PASSWORD,
    NETCFG_POPS_NOTICE,
    NETCFG_POPS_IPTYPE,
    NETCFG_POPS_IP_0,
    NETCFG_POPS_IP_1,
    NETCFG_POPS_IP_2,
    NETCFG_POPS_IP_3,
    NETCFG_POPS_MASK_0,
    NETCFG_POPS_MASK_1,
    NETCFG_POPS_MASK_2,
    NETCFG_POPS_MASK_3,
    NETCFG_POPS_GW_0,
    NETCFG_POPS_GW_1,
    NETCFG_POPS_GW_2,
    NETCFG_POPS_GW_3,
    NETCFG_POPS_SMB_IP_0,
    NETCFG_POPS_SMB_IP_1,
    NETCFG_POPS_SMB_IP_2,
    NETCFG_POPS_SMB_IP_3,
    NETCFG_POPS_SMB_PORT,
    NETCFG_POPS_SMB_SHARE,
    NETCFG_POPS_SMB_USER,
    NETCFG_POPS_SMB_PASS,
    NETCFG_POPS_IMPORT,
    NETCFG_POPS_UDPFS,
    NETCFG_ETHOPMODE,
    NETCFG_RECONNECT,
    NETCFG_OK,
    // Section labels for the SMB-only block, so it can be hidden whole when the selected network
    // protocol is not SMB. Appended here to keep the NETCFG_*_0..N consecutive runs above intact.
    NETCFG_LBL_SMB_SERVER,
    NETCFG_LBL_SHARE_ADDR_TYPE,
    NETCFG_LBL_SHARE_ADDRESS,
    NETCFG_LBL_SHARE_PORT,
    NETCFG_LBL_SHARE_NAME,
    NETCFG_LBL_SHARE_USER,
    NETCFG_LBL_SHARE_PASSWORD,
    NETCFG_LBL_SMBDIALECT,
    // HTTP endpoint rows. Appended, like the SMB section labels above, so every NETCFG_*_0..N
    // consecutive run stays intact -- gui.c indexes those by NETCFG_x_0 + i.
    NETCFG_LBL_HTTP_SERVER,
    NETCFG_HTTP_IP_0,
    NETCFG_HTTP_IP_1,
    NETCFG_HTTP_IP_2,
    NETCFG_HTTP_IP_3,
    NETCFG_LBL_HTTP_PORT,
    NETCFG_HTTP_PORT,
    NETCFG_LBL_HTTP_BASE,
    NETCFG_HTTP_BASE,
    NETCFG_HTTP_TEST,
    NETCFG_HTTP_DOT_0,
    NETCFG_HTTP_DOT_1,
    NETCFG_HTTP_DOT_2,
    NETCFG_LBL_HTTP_TEST,
    // NFS rows (Network Protocol NFS). Appended for the same reason as the HTTP rows.
    NETCFG_LBL_NFS_EXPORT,
    NETCFG_NFS_EXPORT,
    NETCFG_LBL_NFS_WRITES,
    NETCFG_NFS_WRITES,
    // Optional UDPFS server IP filter (Network Protocol UDPFS). Appended so existing runs stay intact.
    NETCFG_LBL_UDPFS_SERVER,
    NETCFG_UDPFS_IP_0,
    NETCFG_UDPFS_IP_1,
    NETCFG_UDPFS_IP_2,
    NETCFG_UDPFS_IP_3,
    NETCFG_UDPFS_DOT_0,
    NETCFG_UDPFS_DOT_1,
    NETCFG_UDPFS_DOT_2,
    // UDPFS Assault PATHMAP.INI options on the POPS UDPFS page, a consecutive run (bit i = _0 + i).
    NETCFG_POPS_PATHMAP_0,
    NETCFG_POPS_PATHMAP_1,
    NETCFG_POPS_PATHMAP_2,
#ifdef RETROACHIEVEMENTS
    // RA rows on the RetroAchievements page. Guarded in lockstep with diaRAConfig --
    // guard one and not the other and the array carries an id the enum does not define.
    NETCFG_RA_MODE,
    NETCFG_RA_HOST_IP_0,
    NETCFG_RA_HOST_IP_1,
    NETCFG_RA_HOST_IP_2,
    NETCFG_RA_HOST_IP_3,
    NETCFG_RA_TELEMETRY,
    NETCFG_RA_BADGES,
    NETCFG_RA_BADGE_SUFFIX,
    NETCFG_RA_EXPERIMENTAL_CARDS,
    NETCFG_RA_NETPAD,
    NETCFG_RA_PCGAMES,
    NETCFG_RA_FLUSH,
#endif

    CHTCFG_CHEATSOURCE,
    CHTCFG_ENABLECHEAT,
    CHTCFG_CHEATMODE,
    CHTCFG_ENABLEIMAGE,
    CHTCFG_ENABLEPNACH,

    GSMCFG_GSMSOURCE,
    GSMCFG_ENABLEGSM,
    GSMCFG_GSMVMODE,
    GSMCFG_GSMXOFFSET,
    GSMCFG_GSMYOFFSET,
    GSMCFG_GSMFIELDFIX,

    UICFG_COVERFLOW_BUTTON,
    COVERFLOW_CFG_SCALE,
    COVERFLOW_CFG_ANIM,
    COVERFLOW_CFG_DIM,
    COVERFLOW_CFG_GRID_LAYOUT,

    NARGS_QB,
    NARGS_CWD,
    NARGS_CFG,
    NARGS_ELF,
    NARGS_ATA0,
    NARGS_ATA0ID,
    NARGS_ATA1,
    NARGS_EXTRA,
    NARGS_DBC,
    NARGS_LOGO,
    NARGS_DEV9,
    NARGS_LOG_UDP,

    COMPAT_DMA = 100,
    COMPAT_ALTSTARTUP,
    COMPAT_PARENTAL_LOCK,
    COMPAT_GAMEID,
    // Retired Download Defaults button slot. Preserve later per-game dialog IDs.
    COMPAT_RETIRED_DOWNLOAD_DEFAULTS,
    COMPAT_LOADER,
    COMPAT_NEUTRINO_ARGS,
    COMPAT_RETROPLORE_SETTINGS,
    COMPAT_NEUTRINO_VIDEO,
    COMPAT_NEUTRINO_GSMCOMP,
    COMPAT_NEUTRINO_BSDFS,
    COMPAT_NEUTRINO_HDD,

    COMPAT_LOADFROMDISC_ID,

    COMPAT_VMC1_ACTION_ID,
    COMPAT_VMC2_ACTION_ID,
    COMPAT_VMC1_DEFINE_ID,
    COMPAT_VMC2_DEFINE_ID,
    COMPAT_VMC1_DISABLE, // UI_BOOL rows (read via diaGetInt, not dialog results -- no _ID/NOEXIT pair needed)
    COMPAT_VMC2_DISABLE,

    VMC_NAME,
    VMC_SIZE,
    VMC_BUTTON_CREATE,
    VMC_BUTTON_DELETE,
    VMC_STATUS,
    VMC_PROGRESS,
    VMC_REFRESH,
    VMC_BUTTON_REBUILD,
    VMC_BUTTON_SAVES,
    VMC_KIND,

    VMCSAVES_CARD,
    VMCSAVES_FREE,
    VMCSAVES_FOLDER,
    VMCSAVES_PATH,
    VMCSAVES_EXPORT,
    VMCSAVES_IMPORT,
    VMCSAVES_DELETE,
    VMCSAVES_EXPORT_PSU,

    OSD_LANGUAGE_SOURCE,
    OSD_LANGUAGE_ENABLE,
    OSD_LANGUAGE_VALUE,
    OSD_TVASPECT_VALUE,
    OSD_VMODE_VALUE,

    VCDUSB_BTN_FAT32,
    VCDUSB_BTN_EXFAT,

    POPS_OVERWRITE_KEEP,
    POPS_OVERWRITE_REPLACE,

    // Settings-layout restructure: sub-page buttons (chained dialogs, goto-reshow pattern)
    UICFG_COLORS_BUTTON,
    LAUNCH_NEUTRINO_DEFAULTS_BUTTON,
    LAUNCH_OSD_DEFAULTS_BUTTON,
    VCD_BDMA_BUTTON,
    VCD_LIST_BUTTON,
    VCD_NET_BUTTON,
    MMCE_COMM_BUTTON,
    MMCE_PATH_BUTTON,
    MMCE_SETTINGS_BUTTON,
    UICFG_CFG_TITLES,
    UICFG_PS1_DUPLICATES, // PS1 Duplicates: Both, Ember, POPSTARTER (RIPPS2 build 126)
    UICFG_GAME_TYPE_LABELS,
    UICFG_LIST_CFG_TEXT, // List Title and Description: Theme, On, Off (RIPPS2 build 126)
    LAUNCH_GSM_DEFAULTS_BUTTON,
    UICFG_THEME_VIEW,
    UICFG_LIBRARY,
    UICFG_THEME_ALT_BG,
    UICFG_BOOT_THEME_WAIT,
    UICFG_SHOW_LEGEND,
    UICFG_WALLPAPER,
    UICFG_AMBIENT_EFFECTS,
    UICFG_COVER_SHAPE,
    UICFG_COVER_ART,
    UICFG_PS1_ART_NAMING,
    UICFG_APPS_ART_SOURCE,
    UICFG_APPS_HIDE_MULTIDISC,
    UICFG_SEL_COLOR, // Selection: Colored, Cursor, Highlight -- kept in SEL_STYLE_* bit order
    UICFG_SEL_CURSOR,
    UICFG_SEL_HIGHLIGHT,
    DATETIME_YEAR,
    DATETIME_MONTH,
    DATETIME_DAY,
    DATETIME_HOUR,
    DATETIME_MINUTE,
    DATETIME_SYNC, // Date and Time: Set from Internet
    DATETIME_ZONE, // Time Zone: Console, then guiClockZones
    DATETIME_SUMMER_LBL,
    DATETIME_SUMMER,
    DATETIME_AUTO_LBL,
    DATETIME_AUTO, // Set at Startup

#ifdef PADEMU
    PADEMU_GLOBAL_BUTTON,
    PADCFG_PADEMU_SOURCE,
    PADCFG_PADEMU_ENABLE,
    PADCFG_PADEMU_MODE,
    PADCFG_PADEMU_PORT,
    PADCFG_PADEMU_VIB,
    PADCFG_PADPORT,
    PADCFG_USBDG_MAC,
    PADCFG_USBDG_MAC_STR,
    PADCFG_PAD_MAC,
    PADCFG_PAD_MAC_STR,
    PADCFG_PAIR,
    PADCFG_PAIR_STR,
    PADCFG_BTINFO,
    PADCFG_VID,
    PADCFG_PID,
    PADCFG_REV,
    PADCFG_HCIVER,
    PADCFG_LMPVER,
    PADCFG_MANID,
    PADCFG_FEAT_START,
    PADCFG_FEAT_END = PADCFG_FEAT_START + 64,
    PADCFG_BT_SUPPORTED,
    PADCFG_PADEMU_MTAP,
    PADCFG_PADEMU_MTAP_PORT,
    PADCFG_PADEMU_WORKAROUND,
    PADCFG_PADEMU_WORKAROUND_STR,
    PADCFG_PADEMU_DS4CLONE,
    PADCFG_PADEMU_DS4CLONE_STR,

    PADMACRO_GLOBAL_BUTTON,
    PADMACRO_CFG_SOURCE,
    PADMACRO_SLOWDOWN_L,
    PADMACRO_SLOWDOWN_TOGGLE_L,
    PADMACRO_SLOWDOWN_R,
    PADMACRO_SLOWDOWN_TOGGLE_R,
    PADMACRO_INVERT_LX,
    PADMACRO_INVERT_LY,
    PADMACRO_INVERT_RX,
    PADMACRO_INVERT_RY,
    PADMACRO_TURBO_SPEED,

    COMPAT_MODE_BASE = 250,
#else
    COMPAT_MODE_BASE = 200,
#endif
    COMPAT_ILINK_ID = 280, // Reserved beyond the compatibility-mode rows; preserve existing IDs.
    COMPAT_RA_DISABLE,     // 281, RA builds: RetroAchievements off for this game ($RADisable)

    // Advanced page, Cache Game List rows (one per device; game_list_cache bits). Appended last so no
    // earlier id moves.
    CFG_GLC_BDMHDD,
    CFG_GLC_USB,
    CFG_GLC_MX4SIO,
    CFG_GLC_PCCF,
    CFG_GLC_ILINK,
    CFG_GLC_UDPBD,
    CFG_GLC_MMCE,
    CFG_GLC_ETH,
    CFG_GLC_UDPFS,

    UICFG_COLOR_SCHEME, // Colors page: a colour scheme for all six colours. Appended last so no earlier id moves.
    // Network page, NFS: the optional Ember export (gNfsEmberExport). Appended last so no earlier id moves.
    NETCFG_LBL_NFS_EMBER_EXPORT,
    NETCFG_NFS_EMBER_EXPORT,
    // Network page, SMB: the optional Ember share (gPCEmberShareName). Appended last so no earlier id moves.
    NETCFG_LBL_SMB_EMBER_SHARE,
    NETCFG_SMB_EMBER_SHARE,
    NETCFG_LBL_RECONNECT,
    // Interface page. Appended last so no earlier id moves.
    UICFG_SHOW_CLOCK,       // Clock on Main Menu and Start menu (themes' DateTimeText)
    UICFG_CRT_FILTER,       // CRT Filter (menu scanlines)
    UICFG_SHOW_TEMPERATURE, // Console Temperature (TemperatureText, Start menu)
    // Colors page: the boxes behind menus and lists. Appended last so no earlier id moves.
    UICFG_PANELCOL,
    UICFG_PANEL_OPACITY,
    CFG_EMBER_MMCE_GAMEID, // PS1 Games page, Ember. Appended last so no earlier id moves.
    COMPAT_ONLINE_PLAY,    // A game's own settings, Modes page ($OnlinePlay). Appended last so no earlier id moves.
    // Network page, UDPFS: online play for all of its games (gUdpfsOnlinePlay). Appended last so no earlier id moves.
    NETCFG_LBL_UDPFS_ONLINE,
    NETCFG_UDPFS_ONLINE,
    // PS1 Games page and Ember Game Settings: the rest of Ember's settings.txt. Appended last so no earlier id moves.
    CFG_EMBER_DEINTERLACE,
    CFG_EMBER_DEFLICKER,
    CFG_EMBER_MEMORY_CARD,
    CFG_EMBER_MENU,
    CFG_EMBER_DEBUG,
    CFG_EMBER_EXIT_PATH,
    // Network page: Ethernet vs USB Tethering (RNDIS). Appended last so no earlier id moves.
    NETCFG_LBL_ADAPTER,
    NETCFG_ADAPTER,
};

constexpr int COMPAT_NOEXIT = 0x70000000;
#define COMPAT_LOADFROMDISC (COMPAT_LOADFROMDISC_ID | COMPAT_NOEXIT)

#define COMPAT_VMC1_ACTION (COMPAT_VMC1_ACTION_ID | COMPAT_NOEXIT)
#define COMPAT_VMC2_ACTION (COMPAT_VMC2_ACTION_ID | COMPAT_NOEXIT)
#define COMPAT_VMC1_DEFINE (COMPAT_VMC1_DEFINE_ID | COMPAT_NOEXIT)
#define COMPAT_VMC2_DEFINE (COMPAT_VMC2_DEFINE_ID | COMPAT_NOEXIT)

#ifdef PADEMU
extern struct UIItem diaPadEmuConfig[];
extern struct UIItem diaPadMacroConfig[];
extern struct UIItem diaPadEmuInfo[];
#endif

extern struct UIItem diaNetConfig[];
#ifdef RETROACHIEVEMENTS
extern struct UIItem diaRAConfig[];
#endif
extern struct UIItem diaUIConfig[];
extern struct UIItem diaThemeConfig[];
extern struct UIItem diaLanguageConfig[];
extern struct UIItem diaDateTimeConfig[];
extern struct UIItem diaAudioConfig[];
extern struct UIItem diaControllerConfig[];
extern struct UIItem diaCompatConfig[];
extern struct UIItem diaVMCConfig[];
extern struct UIItem diaGSConfig[];
extern struct UIItem diaCheatConfig[];

extern struct UIItem diaConfig[];
extern struct UIItem diaAbout[];
extern struct UIItem diaDriveStatus[];
extern struct UIItem diaFileManager[];
extern struct UIItem diaFileActions[];
extern struct UIItem diaVMC[];
extern struct UIItem diaVMCSaves[];

extern struct UIItem diaOSDConfig[];
extern struct UIItem diaCoverflowConfig[];
extern struct UIItem diaNeutrinoArgs[];
extern struct UIItem diaDeviceConfig[];
extern struct UIItem diaVcdConfig[];
extern struct UIItem diaMmceConfig[];
extern struct UIItem diaVcdUsbMode[];
extern struct UIItem diaColorsConfig[];
extern struct UIItem diaLaunchConfig[];
extern struct UIItem diaNeutrinoDefaults[];
extern struct UIItem diaBdmaConfig[];
extern struct UIItem diaVcdListConfig[];
extern struct UIItem diaPopsUdpfsConfig[];
extern struct UIItem diaPopsNetConfig[];
extern struct UIItem diaPopsOverwrite[];
extern struct UIItem diaEmberGameConfig[];
extern struct UIItem diaMmceCommConfig[];
extern struct UIItem diaMmcePathConfig[];
extern struct UIItem diaSecurityConfig[];
extern struct UIItem diaAdvancedConfig[];

#endif
