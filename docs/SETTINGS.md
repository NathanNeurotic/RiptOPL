# Where every setting lives

This page lists the **Settings** screen (Start in the main menu) tab by tab: each row as the screen
shows it, what it does, and the key it is saved under. Fresh defaults are in
[DEFAULTS.md](DEFAULTS.md). Per-game settings (a game's Triangle menu) are listed at the end.

Unless a row says otherwise, keys are in the master configuration `settings_riptopl.cfg`
(older builds wrote `conf_riptopl.cfg`; it is still read). Network keys marked *(net)* are in
`conf_network.cfg`. Every key is defined in `include/config.h` and loaded and saved through the
table in `src/core/settings.cpp` or through `src/app/settingsio.cpp`.

## How the screen works

* Settings is one screen: ten categories in a list on the left, the selected category's rows on
  the right, and under the rows a line or more on what the selected row does. The running
  RiptOPL version is next to the title. A category with many rows splits them into tabs. This page
  has a chapter for each category and a table for each tab.
* On the category list, Up and Down pick a category, L1 and R1 pick a tab, and Cross (or Circle, if
  swapped) or Right moves into the rows. In the rows, Up and Down pick a row, Cross changes it,
  L1 and R1 change tab, and Circle goes back to the category list. Start saves from anywhere;
  Circle on the category list leaves Settings.
* Once something has changed and is not saved yet, **Unsaved changes** and a count show at the
  top right. The count is of changed rows; a "+" after it means a sub-page (a *Modify* button)
  changed something too.
* Sub-pages opened by a *Modify* button (MMCE Settings, Layout Settings, Colors, GSM Defaults,
  OSD Defaults, Neutrino Advanced Arguments, Controller Emulation, Controller Macros, VCD Games
  List Settings, POPSTARTER Network Settings) fill the whole screen.
* Most changes take effect when you leave the tab: Back to the category list, L1/R1, or Start. The
  Sound rows and the screen position, overscan, widescreen and Font Size rows apply as you change them.
  Nothing is written to the memory card or device until **Save Changes**, except for the list below.
* Leaving Settings with unsaved changes asks whether to save, exit without saving, or keep editing,
  and lists the rows that changed.
  Exit without saving restores the device choices (default menu, start modes, device switches,
  Library and Show Hidden Games, network protocol, SMB Version and UDPFS Access, MMCE options) as
  they were when Settings opened or at the last Save Changes inside it, and drops an unsaved HDD
  home-folder pick. It does not restore any
  other setting: those stay in effect for this session and are included in a later save.
* These write to the memory card at once, without Save Changes, and leaving Settings without saving
  does not undo them:
  * accepting the restart offered after a network protocol, SMB Version or UDPFS server change that
    needs one: this saves every setting, including other unsaved changes, then restarts RiptOPL;
  * POPSTARTER Network Settings, on **OK** (POPSTARTER's own `IPCONFIG.DAT` and `SMBCONFIG.DAT`);
  * its POPS UDPFS Network Settings sub-page, on **OK** (`SYS-CONF/IPCONFIG.DAT` and
    `UDPFSCONFIG.DAT`, and `POPSTARTER/PATHMAP.INI` when one of its three switches changed);
  * PS1 Games → Drivers, when you leave it with a changed BDMA Mode, or a changed BDMA Source while
    the mode is not FAT32: this equips or removes the BDMA driver files
    on the card. Equipping UDPFS also copies `IPCONFIG.DAT` and `UDPFSCONFIG.DAT` into `SYS-CONF`
    from the driver's POPS folder, each file on its own and only when the card lacks it and the
    folder has it; an existing file is left alone;
  * starting a PS1 game over UDPFS in POPSTARTER, on **Yes** when RiptOPL asks to put its own network address
    or its server's address in those two files (see [VCD.md](VCD.md)).
* Each setting has one row in one place; only the network Protocol and Access rows are on two tabs of
  Network. A button marked *Modify* opens a sub-page and returns to the tab that opened it.
* Some rows exist only in some editions: modular RiptOPLite builds carry USB plus the optional
  feature codes built into that loader (see [RIPTOPLITE.md](RIPTOPLITE.md)), the
  [RetroAchievements](https://retroachievements.org/) rows are only in RA editions, Controller Emulation and Macros only where
  PADEMU is built in, and the IGR menu only where it fits in the core.

## Library

### Lists

| Row | What it does | Key |
| --- | --- | --- |
| PS2/PS1 Game Display | Both (L3 switches), Mixed, PS2 or PS1 on each device page. See [VCD.md](VCD.md). | `default_game_view` |
| Applications Display | How the Applications page lists apps. | `apps_display` |
| Hide Multi-Disc Apps (Disc 2+) | Hides secondary discs such as `Game (Disc 2)` and `Game [CD 3]` from the Apps list. Off by default. Favourites stay visible. | `apps_hide_multidisc` |
| Library | Pages: a page for each device. All Games: one list of every game. | `all_games` |
| Show Hidden Games | Lists games you hid. | `show_hidden` |
| Sort Games | Off, A to Z or Last played. | `autosort` |
| Automatic Refresh | Re-reads game lists while the menu is open. | `autorefresh` |
| Show CFG Titles in Game Lists | Uses the title from a game's CFG file. Rename then changes that title; a game without one gets another file name, or a title where its file cannot be renamed. See [CFG-TITLES.md](CFG-TITLES.md). | `cfg_titles_in_lists` |
| PS1 Duplicates | A PS1 game found for both cores: Both, Ember or POPSTARTER. | `ps1_duplicates` |
| Show [PS1]/[PS2] Labels | Marks each row with its system. | `game_type_labels` |

### Start-up

| Row | What it does | Key |
| --- | --- | --- |
| Remember Last Played Game | Selects the last game you started when the menu opens. | `remember_last` |
| Auto Start | Seconds before the remembered game starts by itself (shown when the row above is on). | `autostart_last` |
| Browse Folders in Game List | Shows games in their folders instead of one flat list. | `folder_nav` |

### Saved Lists

| Row | What it does | Key |
| --- | --- | --- |
| Remember Game List: Internal HDD (APA) | Off by default. On: the APA drive opens with the game list it saved last time instead of reading every game partition. SELECT (Refresh) reads the drive again. | `hdd_game_list_cache` |
| Remember Game List *(one row for each other device: Internal HDD (exFAT), USB, MX4SIO, PC CARD CF, iLink, UDPBD, MMCE, Network (SMB/NFS), UDPFS)* | Off for every device by default. On: the first time a device's page lists its PS2 games after start-up, it shows the list saved in that device's `CD/games.bin` and `DVD/games.bin` without reading the CD and DVD folders. SELECT (Refresh), a replug, a reconnect, or a delete or rename reads the folders again. A game added or removed on a PC shows only after SELECT. It is not used while Browse Folders in Game List is on, except on the Network page, which has no folder browsing. PS1 lists independently use `ps1games.bin` in the PS1 library root, including any configured Network prefix on their first read when enabled (except unsupported PC CARD CF PS1 and split SMB Ember shares). Subsequent PS1 refreshes scan normally; incomplete scans never replace the saved list. L3 view changes can reuse a complete PS1 list already held for the connected device, even with Remember Game List off; SELECT forces a refresh of the active library, and failed scans, device changes and settings changes prevent stale in-memory reuse. Read-only sources can read but cannot update the cache. PS1 filter and sorting changes invalidate incompatible saved lists; the versioned cache verifies its checksum and length, and unchanged complete scans skip rewriting it. The device still reads `ul.cfg` for PS2. UDPFS shares one root directory walk for artwork, theme and language discovery, independently of this cache option. | `game_list_cache` (one bit per device: exFAT HDD 8, USB 1, iLink 2, MX4SIO 4, UDPBD 16, PC CARD CF 32, MMCE 64, Network 128, UDPFS 256) |

## Devices

### Start modes

| Row | What it does | Key |
| --- | --- | --- |
| Default Menu | The page the menu opens on. | `default_device` |
| HDD (APA) Start Mode | When the internal HDD (APA/PFS) page starts: Off, Manual or Auto. | `hdd_mode` |
| MMCE Start Mode | When the MMCE (SD2PSX, MemCard PRO2) page starts. | `mmce_mode` |
| &nbsp;&nbsp;MMCE Settings *(Modify)* | IGR bootcard targets, Game ID targets, communication and path settings (see below). | |
| BDM Devices Start Mode | When the block-device pages (the indented rows below) start. | `usb_mode` |
| &nbsp;&nbsp;Internal HDD (exFAT) | Lists games from an exFAT internal HDD. | `enable_bdm_hdd` |
| &nbsp;&nbsp;USB | Lists games from USB mass storage. | `enable_usb` |
| &nbsp;&nbsp;MX4SIO | Lists games from an MX4SIO SD adapter. | `enable_mx4sio` |
| &nbsp;&nbsp;PC CARD CF (experimental) | Lists games from a CompactFlash card in a PC Card adapter. | `enable_pccf` |
| &nbsp;&nbsp;DESR DVR (experimental) | Lists ISOs on a PSX DESR's DVR partition. | `enable_dvr` |
| &nbsp;&nbsp;iLink | Lists games from an i.LINK (FireWire) drive. | `enable_ilink` |
| Network Connectivity | When the network page starts: Off, Manual or Auto. | `net_start_mode` |
| Applications Page Start Mode | When the Applications page starts. | `app_mode` |
| Favorites Page Start Mode | When the Favorites page starts. | `fav_mode` |

**MMCE Settings** covers IGR Bootcard Slot(s) (`mmceigr_slot`), Send GameID on Launch
(`mmce_gameid`), Wait cycles after /ACK low (`mmce_wait_cycles`), Use timeout alarms
(`mmce_use_alarms`) and MMCE Prefix Path (`mmce_prefix`). Each detected MMCE has its own library page.
Choose **1** for Slot 1 (`mmce0:`), **2** for Slot 2 (`mmce1:`), **Both** or **Off** for each action.
**Send GameID on Launch** selects the physical cards to notify when starting a PS2 game
(**Both** on a fresh install, the same as **IGR Bootcard Slot(s)**),
including direct game launches from PSBBN. Ember games send it only with **Ember GameID to
MMCE** on ([Ember](#ember)). POPSTARTER games do not send it, because POPSTARTER loads its
drivers from the memory card.
**IGR Bootcard Slot(s)** selects the cards to return to their boot card on an OPL-core
reset. **Load MMCE BootCard** in the Start menu does that right away, for the same
cards, or for both while **IGR Bootcard Slot(s)** is **Off**. A Neutrino software VMC reserves
its slot and suppresses the direct GameID command for that slot. This includes
active `-mc0=` and `-mc1=` paths in Extra Args. A card whose own `mc0:` or `mc1:` holds
Neutrino, its working directory (`-cwd=`) or a VMC file is not switched either: Neutrino
still has to load them. RiptOPL shows a message then.

The Pixel FX GameID barcode controls display profiles. Some cards also detect games
by watching the PS2 history file on the first formatted card. That can switch a card
even when **Send GameID on Launch** is **Off**.

### Folders

| Row | What it does | Key |
| --- | --- | --- |
| BDM Prefix Path | A folder on BDM devices that holds the game folders. A device that has no game there but some at its root is used from its root. With Browse Folders in Game List on, a folder there counts as a game. | `usb_prefix` |
| ETH Prefix Path | A folder on the SMB share or NFS export that holds the game folders. | `eth_prefix` |

### Drives

| Row | What it does | Key |
| --- | --- | --- |
| HDD Spindown | Minutes before the internal HDD spins down (0 = never). | `hdd_spindown` |
| In-Game Read Buffer: USB, MX4SIO, iLink, UDPBD | Only while a game runs; nothing to do with game lists. The game's small disc reads come from a buffer of this many 2 KB blocks (default 16 = 32 KB, 0 turns it off). Also used for Internal HDD (exFAT), PC CARD CF and UDPFS. | `bdm_cache` |
| In-Game Read Buffer: Internal HDD (APA) | The same for the APA drive (default 8 = 16 KB). | `hdd_cache` |
| In-Game Read Buffer: Network (SMB/NFS) | The same for a network share (default 16 = 32 KB). | `smb_cache` |
| Write Operations | Allows RiptOPL to write to game devices (rename, delete, VMC, art). | `enable_delete_rename` |

## Network

Rows of a protocol appear only while that protocol is selected. See [HTTP.md](HTTP.md) for HTTP.

### Connection

| Row | What it does | Key |
| --- | --- | --- |
| Protocol | SMB, UDPFS, UDPBD, HTTP or NFS. | `network_protocol`, `net_protocol_pick` |
| Access | UDPFS only: Files (filesystem share) or IMG (block image). | `udpfs_access` |
| SMB Version | SMB only: SMB2/3 (new installs) or SMBv1. | `smb_dialect` |
| Advanced Options | On when Network Settings opens; turning it off locks Ethernet Link Mode and the SMB port. Not saved. | |
| Ethernet Link Mode | Auto or a fixed speed and duplex. Leave it on Auto unless the link keeps dropping: most routers answer a fixed full-duplex mode with half duplex, and games over the network get very slow. | `eth_linkmode` *(net)* |

### This console

| Row | What it does | Key |
| --- | --- | --- |
| IP Address Type | Static (the default): the address in the next row. DHCP: your router gives the PS2 its address. Both work with every protocol. | `ps2_ip_use_dhcp` *(net)* |
| IP Address, Mask, Gateway, DNS Server | The console's static address. UDPFS and UDPBD also use it when the router does not answer. | `ps2_ip_addr`, `ps2_netmask`, `ps2_gateway`, `ps2_dns` *(net)* |

With DHCP, RiptOPL asks the router once, when UDPFS or UDPBD starts for the first time. If it does not answer within a
few seconds, RiptOPL uses the static address and says so. Games and Neutrino get the same address as a fixed one.
Neutrino's folder must be writable so its `ip=` can be updated; on write-protected media it keeps the old one. It
stays the same until you restart RiptOPL and is not renewed: to play for longer than your router lends an address (often
a day), reserve one for the PS2 in the router or use Static. POPSTARTER reads its own address from the memory card; if
that one is from another network, RiptOPL asks whether to use its own there
([details](VCD.md#pops-udpfs-with-bdm-udpfs-assault)). A PS2 connected straight to the PC has no router to ask and needs
Static. Changing the type after UDPFS or UDPBD has started needs a restart, which RiptOPL offers when you save.

### Server

Protocol and Access are here too, so that the right rows can be brought up without changing tabs.

| Row | What it does | Key |
| --- | --- | --- |
| Address Type | SMB and NFS: IP address or NetBIOS name. | `smb_share_use_nbns` *(net)* |
| Address | The server's IP address or NetBIOS name. | `smb_ip`, `smb_share_nb_addr` *(net)* |
| Port | SMB port (Advanced Options). | `smb_port` *(net)* |
| Share, User, Password | The share and its login (SMB only; NFS has no login). Leave Share empty to pick from a list of the server's shares. | `smb_share`, `smb_user`, `smb_pass` *(net)* |
| Ember Share | SMB only, optional: a second share on the same server, opened with the same User and Password, with the `EMBER/` folder for Ember PS1 games and an `ART/` folder for them. Empty (the default): Ember games come from Share. POPSTARTER games always come from Share. | `smb_ember_share` *(net)* |
| NFS Export | NFS only: the exported folder, for example `/srv/ps2`, or `/` (the default) for the whole server. NFS version 4.0 on TCP 2049. | `nfs_export` *(net)* |
| Ember Export | NFS only, optional: a second export with the `EMBER/` folder for Ember PS1 games and an `ART/` folder for them, as `/export` on the same server or `server:/export` (IP address or NetBIOS name) on another. Empty (the default): Ember games come from the NFS Export. | `nfs_ember_export` *(net)* |
| NFS Writes | NFS only. Off (the default): read only, no Rename or Delete, no VMC on the export, game settings kept next to RiptOPL's own. On: writes where the server allows them. | `nfs_writes` *(net)* |
| HTTP server, HTTP port, HTTP base path | HTTP only: the catalogue server. | `http_ip`, `http_port`, `http_base_path` *(net)* |
| Test HTTP server *(button labelled Test Changes)* | Fetches the catalogue once and reports the result. | |
| UDPFS server | UDPFS only, optional: the IP address of your server, for a network with more than one. 0.0.0.0 (the default) takes the first to answer. It covers the menu and games on the `<OPL>` core, not games on Neutrino ([why](NEUTRINO.md#requirements)). | `udpfs_ip` *(net)* |
| Online Play (UDPFS) | UDPFS only, experimental. Off (the default): PS2 games on the `<OPL>` core find no network adapter, as on Neutrino. On: they can use it for their own online play, with an IP address of their own in the game's network profile; it takes some IOP memory, and the In-Game Read Buffer is off for these games. A game's own **Online Play (UDPFS)** (Off, On or Default) overrides it. It does not cover games that xeRAbora launches from the PC. | `udpfs_online_play` |
| Reconnect | SMB and NFS only: restarts the network connection with the new values. | |

On a fresh installation of **full RiptOPL**, Network Connectivity starts **Off**, but the
remembered Protocol is **UDPFS Files**. Modular RiptOPLite editions keep the same default
(Off) for every included device; see [RIPTOPLITE.md](RIPTOPLITE.md). Enabling Connectivity selects UDPFS Files; the user must set up a reachable
UDPFS server and a PS2 IP that fits the network (typed in, or from the router with DHCP). Boot does not start the network while Connectivity is Off, unless
**Set at Startup** is on in Date and Time. Three features can still bring the SMB stack up on their own: the [RetroAchievements](https://retroachievements.org/) lookup,
**Set from Internet** and **Check for Updates**. Existing installations keep their saved protocol; legacy configurations with no saved
protocol pick retain their previous SMB fallback.

## Display

### Screen

| Row | What it does | Key |
| --- | --- | --- |
| Video Mode | The menu's video mode (not the games'; that is GSM Defaults on PS2 Games → Starting). | `vmode` |
| Widescreen | 16:9 menu. 720p and 1080i are always 16:9: there the row shows On and is locked, and your setting stays as it is. | `wide_screen` |
| H-POS, V-POS | Moves the picture (kept per video mode). | `xoff`, `yoff` |
| Overscan | Shrinks the picture to fit the TV. | `overscan` |
| CRT Filter | Off by default. On draws scanlines over the menu for a CRT look on flat screens. Games are never filtered. | `crt_filter` |
| Show GameID Barcode (Pixel FX) | Sends the game ID to Pixel FX scalers: All, POPSTARTER only, PS2 only or Off. | `apply_gameid` (PS2), `popstarter_retrogem_gameid` (PS1) |

### Text

| Row | What it does | Key |
| --- | --- | --- |
| Font Size | Size of the menu text, 50% to 150% in steps of 5%. 100% is the default. | `font_size` |
| Show Legend | Shows the button legend on the menu and info pages; off hides it in every theme. | `show_legend` |
| Notifications | Shows short notices (device found, saved). | `enable_notifications` |

## Theme & Artwork

### Theme

| Row | What it does | Key |
| --- | --- | --- |
| Theme | The menu theme. See [INTERFACE.md](INTERFACE.md). | `theme` |
| Theme View | List, Coverflow (3), Coverflow (5), PSBBN Flow, Grid or Grid (7x2); holding L3 cycles it too. | `theme_view`, `coverflow_count`, `grid_compact` |
| Layout Settings *(Modify)* | Center scale, animation speed, side-cover dimming, grid layout. | `coverflow_scale`, `coverflow_anim`, `coverflow_dim`, `grid_layout` |
| Selection: Colored / Cursor / Highlight | How a List shows its selected row: the Selected Color, the small bar at its left edge, and the bar behind it (or the theme's line under it). All three on is the original look; one always stays on. | `sel_style` (bits: 1 Colored, 2 Cursor, 4 Highlight; absent = 7) |
| Colors *(Modify)* | Color Scheme (Custom, RiptOPL, Red, Green, Purple, Orange, Teal, Pink, Gray) sets all six colours at once; Custom keeps your own. Then the Text, Selected, Dialog, Game Title, Background and Plasma Blend colours; Menu Box (the boxes behind menus and lists: they follow the background colour until you pick one) and Menu Box Opacity (100%, 75%, 50%, 25%); and Reset Colors, which also puts the Menu Box back to following the background. Disk themes inherit the user's Menu Box color when they omit `panel_color`; an explicit theme value takes precedence. | `text_color`, `sel_text_color`, `ui_text_color`, `title_color`, `bg_color`, `plasma_blend_color`, `panel_color`, `panel_color_set`, `panel_opacity` |
| Button Glyphs | The theme's glyphs or a built-in set. Fresh installs start on White; a saved choice is kept. | `glyph_set` |
| List Title and Description | Theme, On or Off. On displays the game's CFG Title and Description in supported list layouts. | `list_cfg_text` |
| Clock | Off by default. On shows the time in the Start menu (top right) and the local date and time where the theme has a `DateTimeText` element (the built-in theme: top right). On, with Seconds adds seconds. Uses the Date and Time page's time zone. | `show_clock` (0, 1, 2 = with seconds) |
| Console Temperature | Off by default. On shows the console's temperature in the Start menu (top right) and where the theme has a `TemperatureText` element (the built-in theme: under the clock). It is the CD/DVD controller's sensor on the board, not the EE or GS chip; some consoles do not report it. | `show_temperature` |
| Boot Theme Wait | Seconds the start-up screen waits for a saved theme's drive. | `boot_theme_wait` |

### Artwork

| Row | What it does | Key |
| --- | --- | --- |
| Cover Art *(On/Off)* | Loads cover art for games. | `enable_coverart` |
| Cover Shape | Mixed (the default) draws each cover in its own box. PS2, PS1 or APP draws every cover in that box, with the art cropped to fit. | `cover_shape` |
| Cover Art *(Normal, PSBBN or Crop)* | Which pictures are used. Normal (the default) reads `ART/<game ID>_COV`. PSBBN reads the square pictures in `ART/PSBBN/<game ID>.png` and the Normal cover where there is none. Crop cuts the logo strip off every Normal cover. | `cover_art` |
| PS1 Art Naming | Both (the default) prefers GameID art and falls back to the file or folder name. GameID and File/Folder Name each use only the selected naming scheme. | `ps1_art_naming` |
| Apps Art Source | Where APPS pictures come from. App Device (default) reads them from the device each app is on. USB, HDD, SMB, UDPFS or MMCE reads every app's pictures from that device's `ART` folder, and starts that device the first time they are needed if its start mode is Manual. A device that is Off is never started. With a chosen device, app pictures are read as files from its `ART` folder, not from an `art.tar` archive (HDD reads its own `ART/art.tar` first, as for games). | `apps_art_source` (0 App Device, 1 USB, 2 HDD, 3 SMB, 4 UDPFS, 5 MMCE) |
| Disc Artwork | Shows disc art and ICO images. | `enable_discart` |
| Logo Artwork | Shows LGO images. | `enable_logoart` |
| Background Art | Uses per-game artwork for the background. | `enable_bgart` |
| 3D Save Icons | Shows a game's save icon where the theme places one. | `enable_save_icons` |
| Cover Art .tar Archive | Also reads artwork from `ART/art.tar`, on any drive, MMCE card or network share. | `enable_art_tar` |
| Art Delay | Frames the cursor must rest on a game before its art starts loading. | `art_delay` |

### Background

| Row | What it does | Key |
| --- | --- | --- |
| Alternate Background | The theme's `alt=` background. | `theme_alt_bg` |
| User Wallpaper | Draws `wallpaper.png` from the settings folder behind the menu pages, in any theme (512x512 at most, 8-bit palette). See [INTERFACE.md](INTERFACE.md). | `wallpaper` |
| Ambient Effects | Shows a seamless 24-second crystal light scene and a 0.7-second animation before the launch fade. Off keeps static backgrounds and the original launch fade. | `ambient_effects` |

## PS2 Games

### Starting

| Row | What it does | Key |
| --- | --- | --- |
| Default Loader Core | OPL core or Neutrino for games with no choice of their own. | `default_core` |
| PS2 Logo | Shows the PS2 logo before a game. | `ps2logo` |
| Create VMC on First Launch | Creates a virtual memory card the first time a game starts. See [AUTOMATIC-VMC.md](AUTOMATIC-VMC.md). | `auto_create_vmc` |
| App Handoff Path | Legacy (`massN:`) or typed (`usb0:`, `ata0:`) paths passed to apps. | `app_handoff_path` |
| GSM Defaults (All Games) *(Modify)* | The video mode games launch in unless a game has its own. See [GSM.md](GSM.md). | `$EnableGSM`, `$GSMVMode`, `$GSMXOffset`, `$GSMYOffset`, `$GSMFIELDFix` (global game config) |

### In-game reset

| Row | What it does | Key |
| --- | --- | --- |
| In-Game Menu (Beta) | Off by default. The IGR combo pauses an OPL core game under a menu instead of leaving it (editions that carry it). See [IGR.md](IGR.md). | `igr_menu` |
| IGR Combo | The buttons that leave an OPL core game, in RetroAchievements editions also one on the RA kit's Neutrino: the usual combos, or your own of at least three buttons, recorded by holding them for three seconds. With your own combo the usual ones are left to the game. | `igr_alt_combo` |
| IGR Power-Off Combo | Off by default. At least three buttons that switch the console off from an OPL core game, in RetroAchievements editions also from one on the RA kit's Neutrino. It must differ from the IGR Combo. | `igr_power_combo` |

### Neutrino

| Row | What it does | Key |
| --- | --- | --- |
| Neutrino Path | Where `neutrino.elf` is. See [NEUTRINO.md](NEUTRINO.md). | `neutrino_path` |
| Neutrino Video | Default video mode for Neutrino games. | `neutrino_video_default` |
| Neutrino GSM Fix | Default GSM type for Neutrino games (when Neutrino Video is on). | `neutrino_gsm_comp_default` |
| Auto Boot ELF (-elf) | Tells Neutrino the game's boot ELF. On by default. | `neutrino_elf_arg` |
| Show Launch Arguments | Shows every argument before a Neutrino start and asks whether to go on. | `neutrino_show_args` |
| Neutrino Advanced Arguments *(Modify)* | Extra Neutrino arguments for every game. | `neutrino_args` |

### RetroAchievements

[RetroAchievements](https://retroachievements.org/) editions only. See [RETROACHIEVEMENTS.md](RETROACHIEVEMENTS.md).

| Row | What it does | Key |
| --- | --- | --- |
| RA Mode | The PC client: Xerabora (the default) or Caduceus. | `ra_mode` |
| RA companion IP | Optional: the PC client's own address. 0.0.0.0 (the default) uses the SMB or HTTP server's address, or xeRAbora discovery. | `ra_host_ip` |
| [RetroAchievements](https://retroachievements.org/) telemetry | The master switch, Off by default. Off launches games as a standard edition does, with two exceptions: the games in the UDPFS lists still default to Neutrino, and the [in-game reset](IGR.md) in games on this kit's Neutrino stays. | `ra_telemetry` |
| [RetroAchievements](https://retroachievements.org/) badges | Marks games that have achievements in the list; nothing shows while telemetry is Off. | `ra_badges` |
| RA mark in game list | Prefix puts "RA " before the name, Suffix puts " [RA]" after it. | `ra_badge_suffix` |
| Experimental achievement cards | Off by default; needs telemetry. On: an unlock shows a small text card instead of the gold pulse. | `ra_experimental_cards` |
| RA network gamepad (experimental) | Off by default. Buttons from the PC client's PAD tab work in this menu, and on port 1 in a tracked game after 30 seconds. | `ra_netpad` |
| Games from the PC (experimental) | Off by default. The xeRAbora PC client can start a game over the network (UDPFS). | `ra_pc_games` |
| RA exact memory read | Off by default. Writes the data cache to RAM before every RA read, which can cost speed. | `ra_flush` |

## PS1 Games

### POPSTARTER

| Row | What it does | Key |
| --- | --- | --- |
| POPSTARTER.ELF Path | A full path to POPSTARTER.ELF, or empty for the default places. | `popstarter_path` |
| RetroGEM Game ID | Sends the PS1 game ID to RetroGEM. Same value as the PS1 half of Show GameID Barcode on Display → Screen. | `popstarter_retrogem_gameid` |
| VCD Games List Settings *(Modify)* | Hide PS1 Game ID, First disc only (multi-disc PS1), Display `PP.<ID>.POPS` partition games (HDD). All three are on by default. | `vcd_hide_gameid`, `vcd_first_disc_only`, `vcd_show_pp_pops` |
| POPSTARTER Network Settings *(Modify)* | POPSTARTER's own `IPCONFIG.DAT` and `SMBCONFIG.DAT` on the memory card. See [VCD.md](VCD.md) §6. | (POPSTARTER's files) |

### Ember

| Row | What it does | Key |
| --- | --- | --- |
| Ember Display Mode | 240p, 480i or 480p (component or HDMI only). Global only. | `ember_display_mode` |
| Ember Deinterlacing | How a game's 480i screens are shown at 480p: Blend, Weave or Progressive. | `ember_deinterlace` |
| Ember Deflicker | On: calmer, slightly softer 480i screens. Does nothing at 480p. | `ember_deflicker` |
| Ember Shading, Ember Dithering, Ember Timing, Ember Controller | Colour depth (15-bit, 24-bit, 24-bit dark), dithering, video timing (Auto, NTSC, PAL) and controller mode (Auto, Analog, D2A). | `ember_shading`, `ember_dither`, `ember_timing`, `ember_controller` |
| Ember Memory Cards | Where PS1 games save. VMC: files in the game's folder. PS2: the PS1 saves on your PS2 memory cards. PS1: PS1 memory cards in the slots. MMCE: the game's own PS1 card on an MMCE in PS2 mode (PS1 GameID on, sd2psXtd 1.4.0 or newer). Not for a game stored on the MMCE itself: it has no file access in PS1 mode, so RiptOPL does not start the game then. | `ember_memory_card` |
| Ember Menu | Buttons that open Ember's menu in a game. On: L1+L2+R1+R2+SELECT+START. Alt: L2+R2+START+Right. Off: no menu, so no Exit Game. | `ember_menu` |
| Ember IGR Path | The program Exit Game in Ember's menu starts: the full path of an ELF, on an APA hard drive as `hdd0:__common:pfs:/RIPTOPL.ELF`. Empty: the PS2 browser. The keyboard then starts with RiptOPL's own path, unless RiptOPL's launcher did not say which APA partition that is on. Not from the `__.EMBER` partition the game itself is on. Global only. | `ember_exit_path` |
| Ember Start-up Log | On: Ember shows its start-up log on the TV, for a problem report. Global only. | `ember_debug` |
| Ember GameID to MMCE | RiptOPL's own setting, global only. Off by default. On: an Ember start also sends the GameID to the MMCE cards chosen under **Send GameID on Launch**, which then switch to that game's memory card. A game folder with only an EXE has no ID to send. Useful with Ember Memory Cards on PS2; not needed with VMC or MMCE. | `ember_mmce_gameid` |

Every row but the global ones is also in a game's own **Ember Game Settings** (Triangle), where Default means the global
setting. RiptOPL writes only what you changed to Ember's `settings.txt`, at the next launch.

### Drivers

| Row | What it does | Key |
| --- | --- | --- |
| VCD BDMA Apply on Launch | On (the default): puts the driver POPSTARTER needs for the game's device on the memory card when the game starts. Off: you choose with the next two rows. See [VCD.md](VCD.md). | `bdma_apply_launch` |
| BDMA Source | The device whose `POPS` folder the driver files come from. Shown while the row above is off. | `bdma_source` |
| BDMA Mode | The driver on the memory card now. Another one replaces the files there. Shown while Apply on Launch is off. | (POPSTARTER's files) |
| USB BDMA Driver | Ask (the default), exFAT or fat32: the driver Apply on Launch uses for a USB drive. Ask prompts on every USB VCD launch. | `vcd_usb_bdma` |

## Controller

| Row | What it does | Key |
| --- | --- | --- |
| Scrolling Speed | How fast the menu scrolls while a direction is held. | `scrolling` |
| Letter Menu Speed | How many letters a second the [letter menu](CONTROLS.md#the-letter-menu) runs through while a button is held: 1 to 20, and 3 to start with. | `letter_menu_speed` |
| Letter Menu Stays Open | Keep the letter menu open when you release L1 or R1. Use L1, R1, Left or Right to choose a letter. Confirm jumps to it and Cancel closes the menu. Off by default. | `letter_menu_stays` |
| Select Button | Swaps Cross and Circle. | `swap_select_btn` |
| Analog X-Axis Sensitivity, Analog Y-Axis Sensitivity | How easily the left stick moves the cursor. Off ignores that direction of the stick. | `x_sensitivity`, `y_sensitivity` |
| Controller Vibration in Menus | A short vibration for moves and presses. It needs a DualShock in analog mode. | `enable_rumble` |
| Controller Emulation, Controller Macros *(Modify)* | Global PADEMU and macro settings (PADEMU editions). See [PADEMU.md](PADEMU.md). | `$PadEmuSettings`, `$PadMacroSettings` (global game config) |

## Sound

| Row | What it does | Key |
| --- | --- | --- |
| Sound Effects, Boot Sound, Background Music | Turns each on; Background Music enables both theme and per-game tracks. | `enable_sfx`, `enable_boot_snd`, `enable_bgm` |
| Sound Effects Volume, Boot Sound Volume, Background Music Volume | 0 to 100. | `sfx_volume`, `boot_snd_volume`, `bgm_volume` |
| Default Theme Music | The music file to play when the game has no track and the theme has no music of its own. The built-in `<OPL>` theme then tries [`bgm.ogg` in RiptOPL's own folder](INTERFACE.md#background-music). | `default_bgm_path` |

## System

### Language

| Row | What it does | Key |
| --- | --- | --- |
| Language | The menu language. See [LANGUAGES.md](LANGUAGES.md). | `language_text` |
| OSD Defaults *(Modify)* | The language, aspect ratio and video mode games see from the console settings. | `$CustomLanguage*`, `$OSD*` (global game config) |

### General

| Row | What it does | Key |
| --- | --- | --- |
| IGR Path | Where in-game reset exits to. | `exit_path` |
| Exit To | Where the main menu's Exit goes: PS2 Browser, OSDSYS (Skip Update) (the console menu without the card's FMCB or OSDMenu, whose entries return at the next power-on), or OSDSYS (With Update) (the console's own exit, the default). The BOOT choices run the named ELF from `mc0:/BOOT`, falling back to `mc1:/BOOT` when it is absent or cannot be loaded. Only the main menu's Exit uses it. PS2 Browser keeps FMCB's or OSDMenu's menu for when you leave the Browser whenever it can. FMCB allows this only when FMCB Configurator's Configure OSDSYS options > Go to Browser is AUTO or Force ON (OSDSYS_Inner_Browser 0 or 1); on Force OFF (the installer's default) and on exploit-installer (LoadBOOTer) cards, the Browser opens without the card's menu. Consoles older than ROM v5 (the first models) ignore Skip Update. An older setting of PS2 Browser (Skip Card Update) loads as PS2 Browser. | `exit_menu` |
| Parental Lock Password | Password that locks protected games and settings. | `parental_lock_password` |
| Custom Settings Path | A folder to read and save settings in instead of the default. | `custom_settings_path` |
| Debug Colors | Debug colours and logging during launch. | `disable_debug` |

## Date and Time

**Date and Time** is in the main menu below **Check for Updates**. It sets the console clock and
shows it in the zone of the **Time Zone** row. **Console**, the default, follows the time zone and
summer time set in the console's own System Configuration, and the row shows which zone that is, for
example `Console (UTC-05:00)`. Pick any other zone (`clock_zone`, minutes east of UTC) to use it
instead; **Summer Time** (`clock_summer`) then adds an hour. Changing the zone moves the time shown,
not the clock. Choose **Set from Internet** to sync using RiptOPL's network settings; the clock gets
the same worldwide time whatever the zone, and the zone decides how it is shown. If the time shown
after a sync is hours off, the zone is wrong, not the sync. In builds without the updater, internet sync is unavailable while UDPBD or UDPFS owns the
adapter. In updater builds, Set from Internet resets the IOP to take the adapter for the request
and resets it again afterwards.

**Set at Startup** (`clock_sync`, off by default) does the same once each time RiptOPL starts, for a
console whose clock battery is dead. It runs in the background: the network drivers load after the
boot device, which can make game lists appear a little later, and the update then waits up to a
minute for the cable and an address. A failed update shows nothing and leaves the clock as it was,
and a time before 2026 is never set. Nothing runs with the network Protocol on UDPBD or UDPFS, or when a
game is started without the menu. The network adapter stays on afterwards, so switching to UDPBD or
UDPFS in the same session asks for a restart. If no DNS server answers, a game started in those
first seconds can take several seconds longer to launch.

## Per-game settings

Opened from a game's Triangle menu, saved in the game's own CFG file. Most of them have a
**Settings Mode** row that picks between the game's own values and the global ones above.

* **Game settings**: Loader Core, retrOPLore settings ([RETROPLORE.md](RETROPLORE.md)), DMA Mode,
  DNAS ID (**Load From Disc** reads it from the original disc), Console i.LINK ID
  ([CONSOLE-ILINK-ID.md](CONSOLE-ILINK-ID.md)), Custom ELF, Parental Lock, Online Play (UDPFS), RetroAchievements Off (RA
  editions), the compatibility modes below, Neutrino Launch Args, Neutrino Video, Neutrino GSM Fix,
  Neutrino Filesystem and Virtual Hard Drive ([guide](NEUTRINO.md#virtual-hard-drive)).
* **Cheats**: PS2RD Cheat Engine and its mode, PS2RD Cheat Image (a prebuilt `.img` patch) and
  PCSX2 `.pnach` patches (OPL core only; applies plain `byte`/`short`/`word` and `extended`
  `0`/`1`/`2` writes for places `0`–`3` once at ELF load, applies all sections in a file together,
  skips any section that writes below `0x00100000` so it cannot overwrite the game core, and uses
  `<game ID>.pnach` on APA and HTTP).
* **GSM**, **Controller Emulation**, **Controller Macros**, **OSD settings**,
  **Ember settings** and **VMC** each have their own page.

The compatibility modes. Mode 3 works on both cores, 7 and 10 on Neutrino only, and the others on the
OPL core only ([why](NEUTRINO.md)). Mode 6 also works with the RA kit's Neutrino.

| Mode | Name | What it does |
| --- | --- | --- |
| 1 | Accurate Reads | Reads at the speed of a disc drive instead of as fast as the device allows. |
| 2 | Synchronous Mode | Finishes each read before the game goes on. |
| 3 | Unhook Syscalls | Removes the loader's hooks from the game's system calls after it has started. |
| 4 | Skip Videos | Skips videos in the PSS format. |
| 5 | Emulate DVD-DL | Tells the game it runs from a dual-layer disc. |
| 6 | Disable IGR | Switches the in-game reset off. |
| 7 | (Neutrino only) | For games that overrun an IOP buffer (`-gc=7`). |
| 8 | Slow Reads | Accurate Reads at the speed of a CD (about 900 KB/s), for DVD games whose sound breaks under Mode 1. |
| 9 | Seek Delay | Waits as long as a disc drive seeks (about 60 to 400 ms, by distance) before a read that jumps. Always on for Tales of the Abyss (USA). |
| 10 | (Neutrino only) | Fast disc reads (`-gc=0`). Can help games that stutter or load slowly. |

## Files RiptOPL keeps

All of these sit in RiptOPL's settings home: the folder RiptOPL was started from, unless
System → General → Custom Settings Path moved it (`config.path` beside the ELF, and a copy on the
memory card for network boots, records where). A first start with no settings reads, without
writing, an older home on the same device: a sibling `APP_RIPTOPL` folder (`APP_RIPTOPL-RA` for RetroAchievements editions) for variant builds,
then `<device>:/OPL`, then the device root. Started from a USB, MMCE or other drive, it then reads
what is still missing from `mc0:/OPL` and `mc1:/OPL` (an APA + exFAT hybrid keeps its APA
carry-over instead). The next save writes beside the ELF.

| File | Holds | Written when |
| --- | --- | --- |
| `settings_riptopl.cfg` | Every setting in this page except the ones below. `conf_riptopl.cfg` (older builds) is still read. | Save Changes |
| `conf_network.cfg` | Network keys marked *(net)*. | Save Changes after a network change, or the first save when it is missing |
| `conf_game.cfg` | Settings for all games (GSM, VMC, Neutrino defaults). | Save Changes / a game's settings with "all games" |
| `conf_last.cfg` | The last played game and the remembered L3 views. | A launch, Save Changes |
| `favourites.bin`, `recents.bin` | Favorites and recently played. | Changing a favorite, a launch |
| `IPCONFIG.DAT` | Read only, and only when `conf_network.cfg` cannot be read: IP, netmask and gateway (the gateway also becomes the DNS). It is imported whole or not at all. | Never by this path |

The older OPL app list `conf_apps.cfg` is read from `mc?:OPL/`, then from a game device's
folder; apps normally use their own `title.cfg` now. RiptOPL does not create it.

Per-game settings are `CFG/<game ID>.cfg` on the game's own device. When that device is read
only, they go in a `CFG/` folder in the settings home instead, the folder that holds the files
above: a memory card or a USB drive. Back that folder up with the rest. They are always files of
their own, never read from an archive. `ART/art.tar`, `CHT/cht.tar` and `PATCHES/patches.tar`
get a `*_cache.bin` index beside them.

`IPCONFIG.DAT` and `SYS-CONF`:

* `IPCONFIG.DAT` is read only while there is no `conf_network.cfg` to load: RiptOPL checks its own
  settings home first, and if no network config was found anywhere else it falls back read-only to
  `mc0:/SYS-CONF/IPCONFIG.DAT` and `mc1:/SYS-CONF/IPCONFIG.DAT`. Once RiptOPL saves
  `conf_network.cfg` and can read it, a later edit to `IPCONFIG.DAT` no longer reaches RiptOPL's
  network settings.
* Deleting `conf_network.cfg` makes RiptOPL read `IPCONFIG.DAT` again on the next start. Keep a
  copy first: every other key in it (server, share, user, protocol, port) goes back to its default.
* The PS1 Games rows write POPSTARTER's own `SYS-CONF` files (see the
  list at the top of this page). That is the only time RiptOPL writes to `SYS-CONF`.

## If you followed an older guide

Settings used to be a row of pages. What was on them is now here:

| Old page | Now |
| --- | --- |
| Game Sources | Devices → Start modes |
| General & System | Library → Start-up and Saved Lists, Devices → Folders and Drives, System → General |
| Interface | Library → Lists, Display |
| Theme Settings | Theme & Artwork |
| Game Launching | PS2 Games |
| PS Emulation Settings | PS1 Games |
| Controller Settings, Audio Settings | Controller, Sound |
| Language | System → Language |

No key changed: a configuration saved by an older build loads unchanged.

For developers: the tabs and their rows are in `src/ui/settingsnav.cpp`, `tools/make_settings_ui.py` draws the
category icons, and `.github/scripts/test_settings_tabs_cover.py` fails the build if a row is in no tab.
