#ifndef __CONFIG_H
#define __CONFIG_H

// Enum for the different types of config files. Game-specific config files (<game ID>.cfg) will always have an ID of 0.
enum CONFIG_INDEX {
    CONFIG_INDEX_OPL = 0,
    CONFIG_INDEX_LAST,
    CONFIG_INDEX_APPS,
    CONFIG_INDEX_NETWORK,
    CONFIG_INDEX_GAME,

    CONFIG_INDEX_COUNT
};

// Config type bits
#define CONFIG_OPL     (1 << CONFIG_INDEX_OPL)
#define CONFIG_LAST    (1 << CONFIG_INDEX_LAST)
#define CONFIG_APPS    (1 << CONFIG_INDEX_APPS)
#define CONFIG_NETWORK (1 << CONFIG_INDEX_NETWORK)
#define CONFIG_GAME    (1 << CONFIG_INDEX_GAME)
#define CONFIG_ALL     0xFF

// RiptOPL master settings file. Renamed conf_riptopl.cfg -> settings_riptopl.cfg: clearer, and
// namespaced so it won't collide with another app's generic settings.cfg if they ever share a
// folder (e.g. a future $appdir "sidecar" config). configRead() falls back to the legacy name so
// existing installs keep their settings -- the next save writes the new name (auto-migration).
// Keep both as plain string literals so callers can string-concatenate them.
#define CONFIG_OPL_FILENAME        "settings_riptopl.cfg"
#define CONFIG_OPL_FILENAME_LEGACY "conf_riptopl.cfg"

#define CONFIG_SOURCE_DEFAULT 0
#define CONFIG_SOURCE_USER    1
#define CONFIG_SOURCE_DLOAD   2 // Legacy downloaded-defaults marker; retained so old per-game configs still identify/display correctly.

// Items for per-game config files.
#define CONFIG_ITEM_NAME             "#Name"
#define CONFIG_ITEM_LONGNAME         "#LongName"
#define CONFIG_ITEM_SIZE             "#Size"
#define CONFIG_ITEM_PS1_CFG_ID       "#Ps1CfgId" // runtime: serial fallback used when this CFG was populated
#define CONFIG_ITEM_FORMAT           "#Format"
#define CONFIG_ITEM_MEDIA            "#Media"
#define CONFIG_ITEM_SYSTEM           "#System"   // console axis (PS1/PS2); #Media stays the disc axis (CD/DVD) -- FR #49
#define CONFIG_ITEM_DISCTYPE         "#DiscType" // combined console+media token (PS1CD/PS2CD/PS2DVD) so one AttributeImage glyph distinguishes PS1-CD from PS2-CD (both report #Media=CD) -- issue #49
#define CONFIG_ITEM_STARTUP          "#Startup"
#define CONFIG_ITEM_PARENTAL_LOCK    "$ParentalLock"
#define CONFIG_ITEM_ALTSTARTUP       "$AltStartup"
#define CONFIG_ITEM_VMC              "$VMC"
#define CONFIG_ITEM_VMC_DISABLE      "$VMCDisable" // per-slot ("$VMCDisable_0"/"_1"): launch WITHOUT this slot's VMC while keeping its card name configured (Neutrino -mc path only)
#define CONFIG_ITEM_COMPAT           "$Compatibility"
#define CONFIG_ITEM_DMA              "$DMA"
#define CONFIG_ITEM_CORE_LOADER      "$CoreLoader"
#define CONFIG_ITEM_RETROPLORE_CORE  "$retrOPLoreCore"
#define CONFIG_ITEM_RETROPLORE_MODES "$retrOPLoreModes"
#define CONFIG_ITEM_RETROPLORE_ARGS  "$retrOPLoreArgs"
#define CONFIG_ITEM_NEUTRINO_ARGS    "$NeutrinoArgs"
#define CONFIG_ITEM_NEUTRINO_VIDEO   "$NeutrinoVideo"
#define CONFIG_ITEM_NEUTRINO_GSMCOMP "$NeutrinoGsmComp" // -gsm ":c" field-flip half (0=off, 1-3=type); only emitted when $NeutrinoVideo is set
#define CONFIG_ITEM_NEUTRINO_BSDFS   "$NeutrinoBsdfs"   // -bsdfs override (parity-audit #11): 0=Auto, 1=exfat, 2=hdl, 3=bd; block-backed devices only

// A game's own Ember settings (emberSettings, cuesupport.cpp); 0 = inherit the global one
#define CONFIG_ITEM_EMBER_DEINTERLACE "$EmberDeinterlace"
#define CONFIG_ITEM_EMBER_DEFLICKER   "$EmberDeflicker"
#define CONFIG_ITEM_EMBER_SHADING     "$EmberShading"
#define CONFIG_ITEM_EMBER_DITHER      "$EmberDither"
#define CONFIG_ITEM_EMBER_TIMING      "$EmberTiming"
#define CONFIG_ITEM_EMBER_CONTROLLER  "$EmberController"
#define CONFIG_ITEM_EMBER_MEMORY_CARD "$EmberMemoryCard"
#define CONFIG_ITEM_EMBER_MENU        "$EmberMenu"

#define CONFIG_ITEM_ILINK_ID     "$ILinkID" // Optional native-core console identity, 16 hex digits
#define CONFIG_ITEM_DNAS         "$DNAS"
#define CONFIG_ITEM_RA_DISABLE   "$RADisable"  // RA builds: 1 = launch this game without RetroAchievements; absent = follow the global switch
#define CONFIG_ITEM_ONLINE_PLAY  "$OnlinePlay" // UDPFS on the OPL core: 1 = the game's own network stack shares the adapter, 0 = no adapter; absent = follow udpfs_online_play
#define CONFIG_ITEM_CONFIGSOURCE "$ConfigSource"

#define CONFIG_ITEM_OSD_SETTINGS_LANGID "$CustomLanguageValue"
#define CONFIG_ITEM_OSD_SETTINGS_SOURCE "$CustomLanguageSource"
#define CONFIG_ITEM_OSD_SETTINGS_ENABLE "$OSDSettingsEnable"
#define CONFIG_ITEM_OSD_SETTINGS_TV_ASP "$OSDAspectRatio"
#define CONFIG_ITEM_OSD_SETTINGS_VMODE  "$OSDVideoMode"
// Per-Game GSM keys. -Bat-
#define CONFIG_ITEM_GSMSOURCE           "$GSMSource"
#define CONFIG_ITEM_ENABLEGSM           "$EnableGSM"
#define CONFIG_ITEM_GSMVMODE            "$GSMVMode"
#define CONFIG_ITEM_GSMXOFFSET          "$GSMXOffset"
#define CONFIG_ITEM_GSMYOFFSET          "$GSMYOffset"
#define CONFIG_ITEM_GSMFIELDFIX         "$GSMFIELDFix"

// Per-Game CHEAT keys. -Bat-
#define CONFIG_ITEM_CHEATSSOURCE "$CheatsSource"
#define CONFIG_ITEM_ENABLECHEAT  "$EnableCheat"
#define CONFIG_ITEM_CHEATMODE    "$CheatMode"
#define CONFIG_ITEM_ENABLEIMAGE  "$EnableImage"
#define CONFIG_ITEM_ENABLEPNACH  "$EnablePnach"

// + NNN: the remembered Select-mode cheat picks (cheatconfig.cpp)
#define CONFIG_ITEM_CHEAT_SELECTION_PREFIX "$CheatSel"

#define CONFIG_ITEM_PADEMUSOURCE     "$PADEMUSource"
#define CONFIG_ITEM_ENABLEPADEMU     "$EnablePadEmu"
#define CONFIG_ITEM_PADEMUSETTINGS   "$PadEmuSettings"
#define CONFIG_ITEM_PADMACROSETTINGS "$PadMacroSettings"
#define CONFIG_ITEM_PADMACROSOURCE   "$PadMacroSource"

// OPL config keys
#define CONFIG_OPL_THEME                      "theme"
#define CONFIG_OPL_THEME_VIEW                 "theme_view"      // list/coverflow/psbbn/grid; absent = the theme's default view
#define CONFIG_OPL_THEME_ALT_BG               "theme_alt_bg"    // 1 = the theme's alt= background (themeviews.h); absent = its default=
#define CONFIG_OPL_SHOW_LEGEND                "show_legend"     // 0 = no button legend (HintText, InfoHintText); absent = shown
#define CONFIG_OPL_SEL_STYLE                  "sel_style"       // SEL_STYLE_* bits for the selected list row; absent = 7 (all)
#define CONFIG_OPL_WALLPAPER                  "wallpaper"       // 1 = wallpaper.png in the settings folder behind the menus; absent = the theme's
#define CONFIG_OPL_AMBIENT_EFFECTS            "ambient_effects" // 0 = no procedural ambient backdrop; absent = On
// Boot Theme Wait: seconds the intro waits for the saved theme; 0 = off
#define CONFIG_OPL_BOOT_THEME_WAIT            "boot_theme_wait"
#define CONFIG_OPL_LANGUAGE                   "language_text"
#define CONFIG_OPL_SCROLLING                  "scrolling"
#define CONFIG_OPL_LETTER_MENU_SPEED          "letter_menu_speed"
#define CONFIG_OPL_LETTER_MENU_STAYS          "letter_menu_stays"
#define CONFIG_OPL_BGCOLOR                    "bg_color"
#define CONFIG_OPL_TEXTCOLOR                  "text_color"
#define CONFIG_OPL_UI_TEXTCOLOR               "ui_text_color"
#define CONFIG_OPL_TITLECOLOR                 "title_color"
#define CONFIG_OPL_SEL_TEXTCOLOR              "sel_text_color"
#define CONFIG_OPL_PLAS_BLEND_COLOR           "plasma_blend_color" // plasma gradient LOW end (parity-audit #15); doubles as the theme-cfg key
#define CONFIG_OPL_PANEL_COLOR                "panel_color"        // the boxes behind menus and lists; doubles as the theme-cfg key
#define CONFIG_OPL_PANEL_COLOR_SET            "panel_color_set"    // 0: panel_color follows bg_color (the original look)
#define CONFIG_OPL_PANEL_OPACITY              "panel_opacity"      // percent of the boxes' usual opacity; doubles as the theme-cfg key
#define CONFIG_OPL_ENABLE_NOTIFICATIONS       "enable_notifications"
#define CONFIG_OPL_ENABLE_COVERART            "enable_coverart"
#define CONFIG_OPL_ENABLE_DISCART             "enable_discart"
#define CONFIG_OPL_ENABLE_LOGOART             "enable_logoart"
#define CONFIG_OPL_ENABLE_BGART               "enable_bgart"
#define CONFIG_OPL_ENABLE_SAVE_ICONS          "enable_save_icons"
#define CONFIG_OPL_ENABLE_ART_TAR             "enable_art_tar"
#define CONFIG_OPL_ENABLE_ANALOG_NAV          "enable_analog_nav"
#define CONFIG_OPL_ART_DELAY                  "art_delay"
#define CONFIG_OPL_COVER_SHAPE                "cover_shape" // COVER_SHAPE_*: 0 Mixed (absent), 1 PS2, 2 PS1, 3 APP
#define CONFIG_OPL_PS1_ART_NAMING             "ps1_art_naming"
#define CONFIG_OPL_COVER_ART                  "cover_art"       // COVER_ART_*: 0 Normal (absent), 1 PSBBN, 2 Crop
#define CONFIG_OPL_APPS_ART_SOURCE            "apps_art_source" // APPS_ART_SRC_*: 0 the app's own device (absent)
#define CONFIG_OPL_WIDESCREEN                 "wide_screen"
#define CONFIG_OPL_FONT_SIZE                  "font_size" // 50-150% in steps of 5; legacy 0/1/2 migrated (fntsys.h)
#define CONFIG_OPL_GLYPH_SET                  "glyph_set" // GLYPH_SET_* (themes.h); absent = the theme's
#define CONFIG_OPL_DEFAULT_GAME_VIEW          "default_game_view"
#define CONFIG_OPL_APPS_DISPLAY               "apps_display"
#define CONFIG_OPL_APPS_HIDE_MULTIDISC        "apps_hide_multidisc"
#define CONFIG_OPL_CFG_TITLES                 "cfg_titles_in_lists"
#define CONFIG_OPL_PS1_DUPLICATES             "ps1_duplicates"   // PS1_DUP_*: VCD + Ember twins shown once or twice; default both
#define CONFIG_OPL_GAME_TYPE_LABELS           "game_type_labels" // show [PS1]/[PS2] prefixes in game lists; default off
#define CONFIG_OPL_LIST_CFG_TEXT              "list_cfg_text"    // LIST_CFG_TEXT_*: CFG Title/Description on list pages; default the theme's
// Remembered L3 position, one character per IO mode -- see libViewStoreToConfig in src/libview.c.
// Two keys because the Both/Favorites/APPS ring and the device Mixed ring keep separate positions.
// These live in the LAST set, beside "last_played": both are browse position rather than settings,
// and that set is the one already rewritten when a game launches.
#define CONFIG_LAST_LIB_VIEW_RETAINED         "lib_view_retained"
#define CONFIG_LAST_LIB_VIEW_MIXED            "lib_view_mixed"
#define CONFIG_OPL_EMBER_DISPLAY              "ember_display" // LEGACY: read once to migrate, never written
// Ember's global settings (emberSettings, cuesupport.cpp); absent = never changed here
#define CONFIG_OPL_EMBER_DISPLAY_MODE         "ember_display_mode"
#define CONFIG_OPL_EMBER_DEINTERLACE          "ember_deinterlace"
#define CONFIG_OPL_EMBER_DEFLICKER            "ember_deflicker"
#define CONFIG_OPL_EMBER_SHADING              "ember_shading"
#define CONFIG_OPL_EMBER_DITHER               "ember_dither"
#define CONFIG_OPL_EMBER_TIMING               "ember_timing"
#define CONFIG_OPL_EMBER_CONTROLLER           "ember_controller"
#define CONFIG_OPL_EMBER_MEMORY_CARD          "ember_memory_card"
#define CONFIG_OPL_EMBER_MENU                 "ember_menu"
#define CONFIG_OPL_EMBER_DEBUG                "ember_debug"
#define CONFIG_OPL_EMBER_EXIT_PATH            "ember_exit_path"
#define CONFIG_OPL_EMBER_MMCE_GAMEID          "ember_mmce_gameid" // an Ember start sends the Game ID to the MMCE cards too; default off
#define CONFIG_OPL_VMODE                      "vmode"
#define CONFIG_OPL_XOFF                       "xoff"
#define CONFIG_OPL_YOFF                       "yoff"
#define CONFIG_OPL_OVERSCAN                   "overscan"
#define CONFIG_OPL_DISABLE_DEBUG              "disable_debug"
#define CONFIG_OPL_PS2LOGO                    "ps2logo"
#define CONFIG_OPL_APP_HANDOFF_PATH           "app_handoff_path"          // APP_HANDOFF_*: the device spelling in the argv[0] handed to ELF apps
#define CONFIG_OPL_DEFAULT_CORE               "default_core"              // global default Loader Core (0=<OPL>, 1=Neutrino); a game's per-game "$CoreLoader" overrides it, absent = follow this
#define CONFIG_OPL_NEUTRINO_VIDEO             "neutrino_video_default"    // global default Neutrino -gsm video mode (0=Off..5=1080i x3); per-game "$NeutrinoVideo" overrides, absent = follow this
#define CONFIG_OPL_NEUTRINO_GSMCOMP           "neutrino_gsm_comp_default" // global default -gsm ":c" field-flip half (0=off, 1-3=type); per-game "$NeutrinoGsmComp" overrides, absent = follow this
#define CONFIG_OPL_NEUTRINO_ARGS              "neutrino_args"
#define CONFIG_OPL_NEUTRINO_PATH              "neutrino_path"
#define CONFIG_OPL_NEUTRINO_DEVICE            "neutrino_device"            // legacy device-INDEX (mc0/mass0/mmce0); read-only, migrated
#define CONFIG_OPL_NEUTRINO_DEVTYPE           "neutrino_devtype"           // device-TYPE (NEUTRINO_DEV_*); the live key
#define CONFIG_OPL_NEUTRINO_SHOW_ARGS         "neutrino_show_args"         // default-off GUI toggle: show the composed Neutrino argv and ask before each launch
#define CONFIG_OPL_NEUTRINO_ELF_ARG           "neutrino_elf_arg"           // default-on GUI toggle: auto-emit -elf=cdrom0:\<startup>;1 (parity Delta-10)
#define CONFIG_OPL_POPSTARTER_PATH            "popstarter_path"            // free-text custom path (used only when device=Custom)
#define CONFIG_OPL_POPSTARTER_DEVICE          "popstarter_device"          // device TYPE holding POPS/POPSTARTER.ELF (POPS_DEV_*)
#define CONFIG_OPL_POPSTARTER_RETROGEM_GAMEID "popstarter_retrogem_gameid" // RetroGEM Game ID optical barcode for VCD launches

#define CONFIG_OPL_BDMA_SOURCE          "bdma_source"
#define CONFIG_OPL_BDMA_APPLY           "bdma_apply_launch"
#define CONFIG_OPL_VCD_USB_BDMA         "vcd_usb_bdma"        // VCD_USB_BDMA_*: POPSTARTER USB driver for USB VCD launches (Ask/exFAT/fat32)
#define CONFIG_OPL_VCD_HIDE_GAMEID      "vcd_hide_gameid"     // display-only: hide a leading PS1 game-ID prefix from the VCD list
#define CONFIG_OPL_VCD_FIRST_DISC_ONLY  "vcd_first_disc_only" // #118: hide discs 2+ of a multi-disc PS1 set from the device VCD lists
#define CONFIG_OPL_VCD_SHOW_PP_POPS     "vcd_show_pp_pops"    // enumeration-only: list strict PP.<ID>.POPS.<name> one-game HDD partitions as VCDs
#define CONFIG_OPL_HDD_GAME_LIST_CACHE  "hdd_game_list_cache"
#define CONFIG_OPL_GAME_LIST_CACHE      "game_list_cache" // Cache Game List for the other devices: one bit each (GLC_*)
#define CONFIG_OPL_EXIT_PATH            "exit_path"
#define CONFIG_OPL_CLOCK_ZONE           "clock_zone"       // minutes east of UTC, or CLOCK_ZONE_CONSOLE (default)
#define CONFIG_OPL_CLOCK_SUMMER         "clock_summer"     // 1 adds an hour; used only with a chosen clock_zone
#define CONFIG_OPL_CLOCK_SYNC           "clock_sync"       // 1 sets the clock from the Internet at every start; default 0
#define CONFIG_OPL_SHOW_CLOCK           "show_clock"       // 1 draws the theme's DateTimeText (main-menu clock); default 0
#define CONFIG_OPL_SHOW_TEMPERATURE     "show_temperature" // 1 shows the console temperature (TemperatureText, Start menu); default 0
#define CONFIG_OPL_CRT_FILTER           "crt_filter"       // 1 draws scanlines over the menu (never games); default 0
#define CONFIG_OPL_EXIT_MENU            "exit_menu"        // EXIT_MENU_*; default the console's own exit
// Opt-in user override for WHERE settings are stored. Empty = the normal boot-dir/discovery home.
// Bootstrapped by the cwd "config.path" redirect, because this key lives INSIDE the config that
// the path points at -- see readConfigPathRedirect() in opl.c.
#define CONFIG_OPL_CUSTOM_SETTINGS_PATH "custom_settings_path"
#define CONFIG_OPL_AUTO_SORT            "autosort"
#define CONFIG_OPL_AUTO_REFRESH         "autorefresh"
#define CONFIG_OPL_DEFAULT_DEVICE       "default_device"
#define CONFIG_OPL_AUTO_CREATE_VMC      "auto_create_vmc"
#define CONFIG_OPL_IGR_MENU             "igr_menu"        // the in-game menu (ee_core igrmenu.c): 0 off, 1 on
#define CONFIG_OPL_IGR_POWER_COMBO      "igr_power_combo" // the user's own power-off combo (PAD_* bits); 0 none
#define CONFIG_OPL_IGR_ALT_COMBO        "igr_alt_combo"   // the user's own IGR combo (PAD_* bits); 1: the old L1+L2+R1+R2+L3+R3 toggle (#416)
#define CONFIG_OPL_ENABLE_WRITE         "enable_delete_rename"
#define CONFIG_OPL_HDD_SPINDOWN         "hdd_spindown"
#define CONFIG_OPL_BDM_PREFIX           "usb_prefix" // Leave this "usb" for compatibility
#define CONFIG_OPL_ETH_PREFIX           "eth_prefix"
#define CONFIG_OPL_REMEMBER_LAST        "remember_last"
#define CONFIG_OPL_FOLDER_NAV           "folder_nav"
#define CONFIG_OPL_RUMBLE               "enable_rumble"
#define CONFIG_OPL_AUTOSTART_LAST       "autostart_last"
#define CONFIG_OPL_BDM_MODE             "usb_mode" // Leave this "usb" for compatibility
#define CONFIG_OPL_HDD_MODE             "hdd_mode"
#define CONFIG_OPL_LITE_START_MODE      "lite_start_mode" // RiptOPLite only: its own source, kept apart from the full build's
#define CONFIG_OPL_ETH_MODE             "eth_mode"
#define CONFIG_OPL_APP_MODE             "app_mode"
#define CONFIG_OPL_FAV_MODE             "fav_mode"
#define CONFIG_OPL_ALL_GAMES            "all_games"
#define CONFIG_OPL_SHOW_HIDDEN          "show_hidden"
#define CONFIG_OPL_MMCE_MODE            "mmce_mode"
#define CONFIG_OPL_BDM_CACHE            "bdm_cache"
#define CONFIG_OPL_HDD_CACHE            "hdd_cache"
#define CONFIG_OPL_SMB_CACHE            "smb_cache"
#define CONFIG_OPL_MMCE_PREFIX          "mmce_prefix"
#define CONFIG_OPL_MMCE_SLOT            "mmce_slot"
#define CONFIG_OPL_MMCEIGR_SLOT         "mmceigr_slot"
#define CONFIG_OPL_MMCE_GAMEID          "mmce_gameid"
#define CONFIG_OPL_MMCE_GAMEID_MIGR     "mmce_gameid_slot_migrated"
#define CONFIG_OPL_APPLY_GAMEID         "apply_gameid"
#define CONFIG_OPL_MMCE_WAIT_CYCLES     "mmce_wait_cycles"
#define CONFIG_OPL_MMCE_USE_ALARMS      "mmce_use_alarms"
#define CONFIG_OPL_MMCE_PACING_MIGR     "mmce_pacing_migrated"
#define CONFIG_OPL_ENABLE_USB           "enable_usb"
#define CONFIG_OPL_ENABLE_ILINK         "enable_ilink"
#define CONFIG_OPL_ENABLE_MX4SIO        "enable_mx4sio"
#define CONFIG_OPL_ENABLE_DVR           "enable_dvr"
#define CONFIG_OPL_ENABLE_PCCF          "enable_pccf"
#define CONFIG_OPL_ENABLE_BDMHDD        "enable_bdm_hdd"
#define CONFIG_OPL_ENABLE_UDPBD         "enable_udpbd"
#define CONFIG_OPL_NET_BOOT_PROTOCOL    "net_boot_protocol"
#define CONFIG_OPL_NETWORK_PROTOCOL     "network_protocol"
#define CONFIG_OPL_NET_START_MODE       "net_start_mode"
#define CONFIG_OPL_NET_PROTOCOL_PICK    "net_protocol_pick" // last protocol chosen (never Off); kept while Connectivity is Off
#define CONFIG_OPL_UDPFS_ONLINE_PLAY    "udpfs_online_play" // UDPFS games on the OPL core: online play for those that follow the global setting; default off
#define CONFIG_OPL_UDPFS_ACCESS         "udpfs_access"      // UDPFS-specific Files(0)/IMG(1), independent of UDPBD
#define CONFIG_OPL_SMB_DIALECT          "smb_dialect"
#define CONFIG_OPL_SWAP_SEL_BUTTON      "swap_select_btn"
#define CONFIG_OPL_PARENTAL_LOCK_PWD    "parental_lock_password"
#define CONFIG_OPL_SFX                  "enable_sfx"
#define CONFIG_OPL_BOOT_SND             "enable_boot_snd"
#define CONFIG_OPL_BGM                  "enable_bgm"
#define CONFIG_OPL_SFX_VOLUME           "sfx_volume"
#define CONFIG_OPL_BOOT_SND_VOLUME      "boot_snd_volume"
#define CONFIG_OPL_BGM_VOLUME           "bgm_volume"
#define CONFIG_OPL_DEFAULT_BGM_PATH     "default_bgm_path"
#define CONFIG_OPL_XSENSITIVITY         "x_sensitivity"
#define CONFIG_OPL_YSENSITIVITY         "y_sensitivity"
#define CONFIG_OPL_COVERFLOW_COUNT      "coverflow_count"
#define CONFIG_OPL_COVERFLOW_SCALE      "coverflow_scale"
#define CONFIG_OPL_COVERFLOW_ANIM       "coverflow_anim"
#define CONFIG_OPL_COVERFLOW_DIM        "coverflow_dim"
#define CONFIG_OPL_GRID_LAYOUT          "grid_layout"
#define CONFIG_OPL_GRID_COMPACT         "grid_compact" // 1: the Grid view draws as Grid (7x2); absent = 0, the Grid pick

// RetroAchievements keys. Placed AFTER the block above, not inside it: an #ifdef in the middle
// of a run of #defines splits clang-format's alignment group and reflows every line above it.
#ifdef RETROACHIEVEMENTS
#define CONFIG_OPL_RA_TELEMETRY          "ra_telemetry"
#define CONFIG_OPL_RA_BADGES             "ra_badges"
#define CONFIG_OPL_RA_BADGE_SUFFIX       "ra_badge_suffix"
#define CONFIG_OPL_RA_MODE               "ra_mode"
#define CONFIG_OPL_RA_HOST_IP            "ra_host_ip"
#define CONFIG_OPL_RA_EXPERIMENTAL_CARDS "ra_experimental_cards"
#define CONFIG_OPL_RA_NETPAD             "ra_netpad"
#define CONFIG_OPL_RA_PCGAMES            "ra_pc_games"
#define CONFIG_OPL_RA_FLUSH              "ra_flush"
#endif

// Network config keys
#define CONFIG_NET_ETH_LINKM          "eth_linkmode"
#define CONFIG_NET_ADAPTER            "net_adapter"
#define CONFIG_NET_PS2_DHCP           "ps2_ip_use_dhcp"
#define CONFIG_NET_PS2_IP             "ps2_ip_addr"
#define CONFIG_NET_PS2_NETM           "ps2_netmask"
#define CONFIG_NET_PS2_GATEW          "ps2_gateway"
#define CONFIG_NET_PS2_DNS            "ps2_dns"
#define CONFIG_NET_SMB_NB_ADDR        "smb_share_nb_addr"
#define CONFIG_NET_SMB_IP_ADDR        "smb_ip"
#define CONFIG_NET_SMB_NBNS           "smb_share_use_nbns"
#define CONFIG_NET_SMB_SHARE          "smb_share"
#define CONFIG_NET_SMB_EMBER_SHARE    "smb_ember_share"
#define CONFIG_NET_SMB_USER           "smb_user"
#define CONFIG_NET_SMB_PASSW          "smb_pass"
#define CONFIG_NET_SMB_PORT           "smb_port"
#define CONFIG_NET_HTTP_IP_ADDR       "http_ip"
#define CONFIG_NET_HTTP_PORT          "http_port"
#define CONFIG_NET_HTTP_BASE_PATH     "http_base_path"
#define CONFIG_NET_UDPFS_IP_ADDR      "udpfs_ip"
#define CONFIG_NET_NFS_EXPORT         "nfs_export"
#define CONFIG_NET_NFS_EMBER_EXPORT   "nfs_ember_export"
#define CONFIG_NET_NFS_WRITES         "nfs_writes"
#define CONFIG_NET_NBD_DEFAULT_EXPORT "nbd_default_export"

// 48, not OPL's 32: a multi-view theme prefixes blocks with a view name (coverflow.main2_type), and the
// longest per-family theme key (favsVcdMain12_reflection_offset) already used 31 of the 31 usable bytes.
// The longest view prefix is 10 ("coverflow."), so 41 + NUL fits. Costs 16 bytes per loaded config entry.
#define CONFIG_KEY_NAME_LEN  48
#define CONFIG_KEY_VALUE_LEN 256

// On-disk syntax of a config file. We support BOTH as first-class citizens and NEVER convert a user's
// file from one to the other -- whatever format we read is the format we write back (see configWrite).
// wOPL migrated to libconfig (their PR #286) and rewrites shared files IN PLACE, so a user who has run
// wOPL once has libconfig where we expect key=value. Honouring their layout is the whole point: we do
// not force ours on top of an existing setup.
#define CFG_FMT_LEGACY    0 // "key=value\r\n" -- OPL's own syntax; also what OPL-Launcher/SAS/XMB read
#define CFG_FMT_LIBCONFIG 1 // "key = value;" -- wOPL/libconfig, groups as "name : { ... };"

#ifdef __cplusplus
class ConfigSet;
typedef ConfigSet config_set_t;
#else
typedef struct ConfigSet config_set_t;
#endif

void configInit(const char *prefix);
void configSetMove(const char *prefix);
void configSetMoveTypes(const char *prefix, int types);
void configEnd();
config_set_t *configAlloc(int type, config_set_t *configSet, const char *fileName);
void configFree(config_set_t *configSet);
// Deep-copy a config set into a fresh standalone (heap) set, NOT registered in configFiles[].
// Used for transient "test launch" so dialog edits never touch the live config. Free with configFree().
config_set_t *configClone(config_set_t *src);
config_set_t *configGetByType(int type);


int configRead(config_set_t *configSet);
int configReadBuffer(config_set_t *configSet, const void *buffer, int size);
int configReadMulti(int types);
int configReadLegacyIPFrom(const char *path);
// A previous home -- a directory ending in '/' or ':' -- whose global files (RiptOPL's master settings,
// conf_game/last/apps/network.cfg) are read, read-only, whenever the current home lacks that file
// ("" or NULL disables). configOplIsCarryOver() is 1 when the master set was last filled that way.
// It never decides where RiptOPL saves; the first save writes to the home.
void configSetCarryOverDir(const char *dir);
int configOplIsCarryOver(void);
int configWrite(config_set_t *configSet);
int configWriteMulti(int types);


char *configGetDir(void);
// Full settings-home directory, not just its device. See src/config.c.
const char *configGetHomePath(void);
char *configGetLoadDir(void);
// Full folder of the last master read, before recovery moves the save home. Empty on a miss.
const char *configGetLoadHome(void);
void configPrepareNotifications(const char *prefix);


#ifdef __cplusplus
#include "configset.h"
// Free-function API kept for the many call sites; the work lives in ConfigSet.
inline int configSetStr(config_set_t *s, const char *key, const char *value) { return s != NULL ? s->setStr(key, value) : 0; }
inline int configGetStr(config_set_t *s, const char *key, const char **value) { return s != NULL ? s->getStr(key, value) : 0; }
inline int configGetStrCopy(config_set_t *s, const char *key, char *value, int length) { return s != NULL ? s->getStrCopy(key, value, length) : 0; }
inline int configSetInt(config_set_t *s, const char *key, const int value) { return s != NULL ? s->setInt(key, value) : 0; }
inline int configGetInt(config_set_t *s, const char *key, int *value) { return s != NULL ? s->getInt(key, value) : 0; }
inline int configSetColor(config_set_t *s, const char *key, unsigned char *color) { return s != NULL ? s->setColor(key, color) : 0; }
inline int configGetColor(config_set_t *s, const char *key, unsigned char *color) { return s != NULL ? s->getColor(key, color) : 0; }
inline int configRemoveKey(config_set_t *s, const char *key) { return s != NULL ? s->removeKey(key) : 0; }
inline void configMerge(config_set_t *dest, const config_set_t *source)
{
    if (dest != NULL && source != NULL)
        dest->merge(*source);
}
inline void configGetDiscIDBinary(config_set_t *s, void *dst)
{
    if (s != NULL)
        s->getDiscIDBinary(dst);
}
inline void configClear(config_set_t *s)
{
    if (s != NULL)
        s->clear();
}
inline void configGetVMC(config_set_t *s, char *vmc, int length, int slot, bool once = false)
{
    if (s != NULL)
        s->getVMC(vmc, length, slot, once);
}
inline void configSetVMC(config_set_t *s, const char *vmc, int slot)
{
    if (s != NULL)
        s->setVMC(vmc, slot);
}
inline void configRemoveVMC(config_set_t *s, int slot)
{
    if (s != NULL)
        s->removeVMC(slot);
}
inline void configGetVMCDisable(config_set_t *s, int slot, int *disabled)
{
    if (s != NULL)
        s->getVMCDisable(slot, disabled);
}
inline void configSetVMCDisable(config_set_t *s, int slot, int disabled)
{
    if (s != NULL)
        s->setVMCDisable(slot, disabled);
}
inline void configRemoveVMCDisable(config_set_t *s, int slot)
{
    if (s != NULL)
        s->removeVMCDisable(slot);
}
#endif

#endif
