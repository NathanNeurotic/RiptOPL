# PS1 Games via POPSTARTER and Ember

RiptOPL lists **PlayStation 1** games beside the PS2 library on the same device. One PS1
view can contain two row types: `*.VCD` images launch through **POPSTARTER**, while game
folders under `EMBER/games/` launch through **Ember**. The row decides the core; there is
no per-page emulator switch.

> This document concentrates on POPSTARTER and its VCD/BDMA handoff. Ember uses the same PS1
> page but does not use POPSTARTER, BDMA, or the memory-card driver preparation described below.

## Selecting an Ember starting disc

For an Ember game with several CUE files in the same game folder, add `Discs.txt`
beside them. For example, put these contents in
`EMBER/games/Final Fantasy VII/Discs.txt`, in disc order:

```text
Final Fantasy VII (Disc 1).cue
Final Fantasy VII (Disc 2).cue
Final Fantasy VII (Disc 3).cue
```

When you launch the title, RiptOPL reads this file and offers a starting-disc picker.
Choosing the second entry passes `Final Fantasy VII/Final Fantasy VII (Disc 2).cue`
as Ember's game argument. Back cancels the launch. One listed disc launches directly.
Without a list, the existing folder launch is unchanged.

Use up to 16 plain filenames: no quotes, comments, device paths or subdirectories.
Spaces in filenames are preserved. LF/CRLF, a UTF-8 BOM and empty lines are accepted;
entries keep their file order. An unreadable, empty or malformed list, missing selected
CUE, or overlong argument is reported before handoff. The file is read only at launch,
with no additional scan-time metadata or cache. Settings, saves, artwork and Favorites
continue to use the original game folder.

RiptOPL only selects the starting disc. Ember reads the same list for **Disc Control** in its menu, where you
change discs. Keep the capital D: RiptOPL also finds `discs.txt`, but on an APA hard drive or a server that tells
capitals from small letters, Ember doesn't.

## RetroGEM / PSBBN disc IDs for artwork and titles

Each PS1 row also has a disc ID: the serial in the image's `SYSTEM.CNF` (for Ember, disc 1:
the first entry of its disc list, else the CUE Ember would pick). It is the same ID the RetroGEM
barcode reports at launch. A well-named row (`SLUS_012.34.Crash.VCD`) gives a provisional ID
for free, and the image is read once per session in the background to confirm it.

- **Artwork** looks for `ART/<ID>_COV.png` (and the other art suffixes) first, then falls
  back to the row name, so PSBBN/RetroGEM art packs work without renaming a library and
  existing name-keyed art keeps working. Favourites and Apps keep name-keyed art.
- **Titles**: when a row's own `CFG/<name>.cfg` has no `Title`, a `Title` in `CFG/<ID>.cfg`
  is shown instead. Only `Title` is taken from that file; settings are still read from and
  saved to `CFG/<name>.cfg`, and the ID file is never written.

The title lookup does no disc IO: it uses the filename ID or an ID the artwork path has
already confirmed, so an ID-only title may appear after the row's cover has been looked up.

## 1. PS2 and PS1 libraries on each device

Every game device has a PS2 library and a PS1 library:

- **PS2**: ISO / ZSO / UL / HDL rows, as supported by that device.
- **PS1**: POPSTARTER `*.VCD` and Ember game-folder rows, merged and sorted together on ordinary
  local devices, SMB, MMCE, and APA/PFS HDD.

How those libraries appear is controlled by **PS2/PS1 Game Display** (§2). They can be two
L3-switched views, one combined list with filters, or a single locked library. They remain views of
the same device page — with the same covers, favorites, and per-game settings — rather than extra
device tabs.

**UDPFS Files** merges uppercase `.VCD` and `.cue`/`.CUE` games from `POPS` and optional `POPS0` … `POPS9` folders with Ember titles. POPSTARTER
restores network reads and writes after its IOP reset through the bundled UDPFS Assault pair;
no USB device is involved (see [POPS UDPFS setup](#pops-udpfs-with-bdm-udpfs-assault)).
**UDPBD and UDPFS IMG** remain Ember-only. The C++ UDPFS VCD handoff needs physical-console
acceptance; host checks and packaged drivers do not establish hardware compatibility.

**NFS** lists Ember titles only. Ember does not reset the IOP, so it reads its ELF, `bios.bin` and the
game folder through the menu's NFS connection, as over SMB. POPSTARTER resets the IOP and has no NFS
driver (on the network it reaches SMB, and UDPFS Files through UDPFS Assault), so `*.VCD` games are not listed
over NFS; a POPSTARTER title reached there says to use Ember or SMB.
While **NFS Writes** is Off, Ember cannot create or update `MC1.vmc`/`MC2.vmc` in the game folder: the
PS1 row menu hides Ember Game Settings and Rename, and a warning says so before launch. Ember has run over NFS
on a real PS2; there is no report yet of a start with NFS Writes Off.

### PS1 library listing limits

- Filesystem POPSTARTER: one memory-limited list from `POPS` and optional
  `POPS0`–`POPS9`, including supported UDPFS POPSTARTER CUE rows.
- Filesystem Ember: a separate memory-limited list of game folders per Ember
  installation. The combined PS1 list is limited by available memory, not 4,096 rows.
- APA/PFS: each `__.POPS` / `__.POPS0`–`__.POPS9` and `__.EMBER` /
  `__.EMBER0`–`__.EMBER9` container is scanned independently. Supported one-game
  PP-POPS partitions are additional.
- Earlier builds had 2,048-entry per-scan limits for both PS1 cores. Dynamic enumeration
  removes these title-count ceilings, not the physical RAM constraint, duplicate
  suppression, visibility filters, or supported folder/partition naming rules.

See [Game listing limits by source](GAME-LIBRARY.md#game-listing-limits-by-source) for
the full PS2/PS1/device comparison.

## 2. Choose Both, Mixed, PS2, or PS1

The **PS2/PS1 Game Display** picker is on **Settings → Library → Lists**:

| Value | Behavior |
| --- | --- |
| **Both (L3)** (default) | each device page has separate PS2 and PS1 views; **L3** switches between them and each page retains its own position |
| **Mixed** | each device page initially combines its PS2 and PS1 rows; **L3** cycles **Mixed → PS2 → PS1** on that device |
| **PS2** | each applicable device page shows PS2 rows only; L3 is completely inert, with no hint, sound, notification, or pause |
| **PS1** | each applicable device page shows PS1 rows only; L3 is completely inert, with no hint, sound, notification, or pause |

The setting applies to device game pages, including UDPFS and UDPBD. It does **not** control APPS or
Favorites; those pages have the independent behavior described below. Switching back to an
L3-enabled mode restores each device page's retained position. Returning from the Start/settings
menu also returns to the device page you paused on when that page is still visible; it no longer
arbitrarily selects USB.

### APPS and PS1 ELF titles

The independent **APPS Display** picker has two values:

- **Mixed** (default) shows every configured ELF in one list and leaves L3 completely inert.
- **Apps / PS1ELF (L3)** gives APPS two L3 views. Entries whose displayed title contains **`[PS1]`**
  (case-insensitive) appear on **PS1ELF**; all other entries appear on **Apps**. This is only a list
  accommodation for users who package PS1 launchers as ELFs. Either side still launches the entry
  as an ordinary configured ELF.

### Favorite your PS1 games

Press **R3** on a PS1 title to favorite it, exactly as you would a PS2 game. The **Favorites** page
always keeps its own independent four-stop L3 ring:

1. **All in One** — PS2, PS1, and ELF favorites together.
2. **PS2** — PS2 disc favorites only.
3. **PS1** — POPSTARTER and Ember favorites together.
4. **ELF** — homebrew/app favorites only.

A VCD favorite launches through POPSTARTER straight from the Favorites tab — even when the
source device page is currently showing its disc list — and carries its PS1 cover art and
disc badge with it.

The favorite handoff is wired on **every device with a VCD view** — USB, MX4SIO, iLink, the internal
exFAT HDD, SMB, MMCE, and the **APA-formatted internal HDD**. (On the APA HDD the PS1 games are spread across multiple
APA partitions, so opening one of its VCD favorites re-scans those partitions to find the game —
the first launch may take a moment.)

## 3. How PS1 games launch (POPSTARTER only)

VCD titles always boot through **`POPSTARTER.ELF`**. They never use OPL's built-in core
or Neutrino, so on a VCD game the per-game **Loader Core** selector is locked to an
inert label — choosing a core there has no effect on a PS1 game.

For ordinary VCD files, POPSTARTER needs the VCD's *name*; RiptOPL hands it the selected
title and POPSTARTER finds the matching `*.VCD`. An APA one-game install instead launches
with its literal, case-sensitive `PP.<name>` / `__.<name>` partition label so POPSTARTER can
mount that partition and boot its fixed `IMAGE0.VCD`.

Every local block-device VCD handoff, including iLink, uses POPSTARTER's normal local selector:
`mass:/POPS/XX.<name>.ELF`. OPL's live mount may be `massN:`, but POPSTARTER resets the IOP and
re-registers the selected device driver as bare `mass:` before it resolves that `XX.` argument.

> **iLink on a real PS2:** POPSTARTER has started a game from an iLink drive, and Ember works from one. Not every
> drive is found again after POPSTARTER's IOP reset
> ([#86](https://github.com/NathanNeurotic/RiptOPL/issues/86)); Ember doesn't reset, so try it when a launch
> ends in a black screen.
>
> **i.LINK after POPSTARTER's IOP reset.** POPSTARTER's i.LINK driver (`usbhdfsd.irx.ilink`)
> never logs out of the drive, so after POPSTARTER resets the IOP the drive still holds the previous
> driver's exclusive login for its reconnect hold (at least 1 s) and refuses the new one. The old
> driver stopped asking after about 0.8 s and never asked again. The driver now shipped in `POPS/`
> keeps asking for up to 5 s, waits for the drive to become ready, and offers it only once it is.
> It also corrects the reversed SBP-2 data direction, three manager recovery defects, transfer byte
> limits and sector counts, matches completions to their requests, unwinds a failed combined
> startup, accepts extended SCSI GOOD status and reports a bus reset consistently across transmit
> and response waits ([audit](ILINK_CODE_AUDIT_2026-10-22.md)). The October 27 status fix reads
> the SCSI status the way the driver stores it, so a failed read or write is no longer taken for a
> good one. The November 2 bring-up fix stops a missed answer from leaving the drive detached until
> a bus reset that never comes: an unanswered LOGIN is asked again with the same request, a drive
> that did not attach is tried again after 1, 2 and 4 s and then every 5 s, a retry keeps the login
> the drive already granted, and a drive that logs in again releases what its earlier login left
> reserved. With two drives, one drive no longer takes the slot that holds the other's login, and
> a drive that never attaches gets 8 more tries (32 s) while another drive is attached, then waits
> for a bus reset, so it stops stalling the attached drive's reads.
> The driver also retries configuration ROM reads that fail before it can recognize the storage unit.
> The current build is **28,073 bytes**. Earlier builds, including the 27,593-, 27,977-, 27,769- and 27,833-byte builds, are treated as stale.
> Copy this release's whole `POPS/` folder to the iLink drive: with **VCD BDMA Apply on Launch** on,
> a card still holding an old driver then gets the new one at the next iLink launch, because the
> size no longer matches. If the drive's `POPS/` still has an old file, RiptOPL does not copy it: it
> warns *The device's POPS folder has old BDMA drivers -- copy this release's POPS folder there.*,
> leaves the card as it is, and the launch goes ahead with the card's current driver.
> RiptOPL itself embeds the stock ps2sdk i.LINK pair (`iLinkman_sdk` and `IEEE1394_bd_sdk`), and the bundled
> Neutrino keeps its own stock `iLinkman.irx` and `IEEE1394_bd_mini.irx`; only POPStarter's `usbhdfsd.irx.ilink`
> carries the local fixes above.

Where `POPSTARTER.ELF` is loaded from is controlled by **Settings → PS1 Games → POPSTARTER →
POPSTARTER.ELF Path**. The old device picker is gone. The path field displays **`<not set>`** until
you enter a custom full path. When you upgrade, a device the old picker was set to becomes the matching
path, for example `usb:/POPS/POPSTARTER.ELF` or `mmce:/POPS/POPSTARTER.ELF`, and an old Custom path is
kept as it was. HDD (APA) and Game's Device become `<not set>`, because the Game Device tier below
already covers them.

POPStarter's BDMA driver uses the first present MMCE. With two MMCE devices
connected, POPStarter launches from Slot 1. To use POPStarter with a Slot 2 game,
remove the Slot 1 MMCE. Ember can launch from either slot with both connected.

The launch resolver uses one fixed order:

1. **Custom Path** — the user-entered full `POPSTARTER.ELF` path, when present and resolvable.
2. **Game Device** — the VCD's own `POPS/POPSTARTER.ELF`.
3. **Memory Card** — `mc0:/POPS/POPSTARTER.ELF`, then `mc1:/POPS/POPSTARTER.ELF`.

A stale or temporarily unavailable custom path does **not** strand the launch; it falls through to the
same Game Device → MC behavior as an empty field.

The custom ELF may live on a different backend from the VCD. RiptOPL keeps both backends available
until the argv-preserving loader has opened `POPSTARTER.ELF`, so combinations such as an
MMCE-hosted ELF with an APA-HDD game are no longer torn down merely because the game is elsewhere.
Typed BDM aliases are normalized by the mounted driver's real identity (`massN:` may be USB,
MX4SIO, ATA, iLink, or a network block transport). They search the devices mounted now and load
only the one named driver, briefly, when no device of that family is present; `massN:` is that exact
slot. [NEUTRINO.md](NEUTRINO.md#custom-paths-and-cross-device-launches) has the full rules, which
are shared. APA `hdd:/...` / `hdd0:/...` paths resolve only through the already-selected live OPL
data-home partition; RiptOPL does not mount an arbitrary APA partition just because a custom ELF
path names one.

When RiptOPL equips the BDMA drivers, it looks for the variant files first beside the file the
custom path resolved to, so keep them in the same folder as a relocated `POPSTARTER.ELF`.

For an **APA-HDD VCD**, the Game Device tier retains the established canonical
`hdd0:__common/POPS/POPSTARTER.ELF` route. If that is absent, the resolver proceeds to the memory
cards. A custom path still outranks the APA default.

The path editor uses the full 256-byte setting buffer, and its text field scrolls to keep the cursor
in view; it is no longer limited to the 31-character inline preview.

This setting moves **only the executable `POPSTARTER.ELF`**. It does not relocate POPSTARTER's
memory-card dependency/config folder used by SMB/BDMA preparation; those files retain their existing
`mc?:/POPSTARTER/` rules.


### Which *build* of POPSTARTER

The resolver above chooses which **copy** of `POPSTARTER.ELF` is loaded. Which **build** that copy is
comes down to the file itself, and the release package ships five of them in
`POPS/POPSTARTER VERSIONS/`:

| Build | Use it when |
| --- | --- |
| **MAIN** | POPSTARTER without the SMB support the shipped default carries. Only if you know you do not need SMB. |
| **DEBUG** | **The shipped default.** SMB-capable, and prints POPSTARTER's own diagnostics on screen. |
| **USBDELAY** | USB devices that need longer to settle before POPSTARTER reads them. |
| **USBDELAY_DEBUG** | USBDELAY plus the diagnostics. |
| **USBDELAY_LONGER_DEBUG** | A longer delay again, with diagnostics. |

Swapping is manual: copy the `POPSTARTER.ELF` you want over the `POPS/POPSTARTER.ELF` that the
resolver selects. RiptOPL never chooses a build for you and never rewrites that file.

> **The shipped `POPS/POPSTARTER.ELF` is the DEBUG build, deliberately** — it is the build carrying
> SMB support, so it is the correct default for the package. POPSTARTER diagnostic text during an
> otherwise healthy VCD launch is therefore expected on every device, and is not evidence of a
> problem on its own. Do not replace it with **MAIN** unless you are certain you do not need SMB.

## 4. Where to put your VCD files

| Device | Location |
| --- | --- |
| USB / MMCE / MX4SIO / iLink / SMB | **`POPS`** and optional **`POPS0` … `POPS9`** folders at the device root, with `POPSTARTER.ELF` in `POPS` (on SMB, beside `CD`/`DVD` in the share's game folder). Numbered folders are discovered independently; the first matching basename in `POPS`, then `POPS0` … `POPS9`, wins. Existing selector and runtime preparation are unchanged. |
| Internal HDD (APA/PFS) | two layouts, both listed: an exact **`__.POPS`, `__.POPS0` … `__.POPS9`** store partition (many `*.VCD` on its root, named per file), and/or **`PP.<name>`** (visible) / **`__.<name>`** (hidden-label) one-game partitions. A one-game candidate is listed only when its root contains the exact file **`IMAGE0.VCD`**, which prevents similarly named HDD apps from appearing as games; it is shown as `<name>`. `POPSTARTER.ELF` is loaded from the canonical **`__common/POPS`** location unless a custom full path is configured. |

> The HDD's `XX.*` (BDMA/exFAT) and `SB.*` (SMBv1) launcher partitions point at VCDs that live on
> an exFAT device or an SMB share — those games appear under the **USB/MX4SIO/MMCE** or **SMB** VCD
> views, not the internal-HDD one.

### Where to put your Ember games

Ember's library is an **`EMBER`** folder, the peer of `POPS` and found the same way. Ember does not reset the
IOP, so it needs no BDMA equip and no memory-card driver pair on any device.

| Device | Location |
| --- | --- |
| USB / MMCE / MX4SIO / iLink / exFAT HDD | an **`EMBER`** folder at the device root, beside `POPS` |
| SMB / NFS / UDPFS Files | an **`EMBER`** folder in the share's (or export's) game folder, beside `CD`/`DVD`. NFS lists Ember games only |
| UDPBD / UDPFS IMG | an **`EMBER`** folder at the served disk image's root, even when a BDM prefix puts `CD`/`DVD` in a subfolder. These two list Ember games only |
| Internal HDD (APA/PFS) | an exact **`__.EMBER`**, `__.EMBER0` … `__.EMBER9` partition: the files below go straight into it, or into an `EMBER` folder there. With a `games` folder in both places, the one in `EMBER` counts. Capitals count, and each partition needs its own `ember.elf` and `bios.bin`. `__common` is not searched |

Inside `EMBER/`, or the APA partition:

| Item | What it is |
| --- | --- |
| `ember.elf` | Ember itself, shipped in the release's `EMBER/` folder |
| `bios.bin` | **your own** 512 KB PS1 BIOS; never shipped |
| `settings.txt` | Ember's global settings; RiptOPL writes what you change under Settings → PS1 Games → Ember here |
| `games/<Game Name>/` | one folder per game holding its `*.cue`, `*.exe` or `*.bin` (one level only, no subfolders). The folder name is the title and the settings key; artwork tries the [disc ID](#retrogem--psbbn-disc-ids-for-artwork-and-titles) first, then the folder name |
| `games/<Game Name>/Discs.txt` | optional: the CUE files of a multi-disc game, in disc order |
| `games/<Game Name>/settings.txt` | per-game Ember settings, written by **Ember Game Settings** |
| `games/<Game Name>/MC1.vmc`, `MC2.vmc` | the game's memory cards, created by Ember, so the device must be writable. Not used while **Ember Memory Cards** is PS2, PS1 or MMCE |
| `games/<Game Name>/SharedMC.txt`, `Cheats.txt` | optional, written by hand: share another game's cards, and GameShark codes for Ember's own menu; see [Ember's README](https://github.com/Gageformer/Ember#readme) |

A folder with no `.cue`, `.exe` or `.bin` at its top level is not listed, and neither is a folder name longer
than 160 bytes. CF (PC CARD) does not list PS1 games.

### Sony's POPS files

POPSTARTER also needs Sony's PS1 emulator in the same `POPS` folder: `POPS_IOX.PAK`, plus either
`POPS.PAK` or `POPS.ELF` with `IOPRP252.IMG`. They come from your own console's software and are in
no PS2 ROM, so RiptOPL cannot make them. Without them the game is a black screen, then the browser.

Before a PS1 launch from USB, MX4SIO, iLink, an exFAT HDD or MMCE, RiptOPL checks for them. *(Credit: [akilluminati47](https://gitlab.com/akilluminati247).)*

- **Another started drive has a full set.** RiptOPL offers to copy them over. It looks at the drives it
  has already started: other BDM drives, both MMCE cards, and the internal HDD's `__common/POPS`
  (read only). Only the files this drive lacks are copied, and nothing already there is overwritten.
  A copy that fails part way is removed, and you are told which file failed.
- **No full set anywhere, or you decline the copy.** RiptOPL names what is missing and asks whether to
  launch anyway, since POPSTARTER may find them somewhere RiptOPL does not look.

VCD per-game config and art use the VCD **filename without `.VCD`** as their identity. They
otherwise follow the same layout and suffix rules as PS2 games on that device:

- `POPS/SCUS_123.45.Example.VCD`
- `CFG/SCUS_123.45.Example.cfg`
- `ART/SCUS_123.45.Example_COV.png`

When the filename begins with a valid PS1 disc ID, RiptOPL also accepts that ID as a fallback after
the filename lookup misses. For the example above, the fallback names are
`CFG/SCUS_123.45.cfg` and `ART/SCUS_123.45_COV.png`. This is a same-folder compatibility fallback;
`POPS/ART/` and a suffixless `POPS/<name>.png` remain POPSLoader-only layouts.

APA `PP.<name>` and `__.<name>` one-game installs are the naming exception: every partition contains
the same physical `IMAGE0.VCD` filename, so config and art use the displayed `<name>` from the label.

> **Internal HDD covers and config:** VCD entries use the same OPL data prefix as PS2 HDD
> games. On a `+OPL` data partition that means its root `ART/` and `CFG/` folders; when OPL
> data lives under the legacy `__common/OPL/` layout, use `OPL/ART/` and `OPL/CFG/`.

## 5. Block-device PS1 support — the BDMA equip

POPSTARTER reloads its mass-storage driver after resetting the IOP. USB FAT32 can use its built-in
driver; USB exFAT and the MX4SIO, MMCE, ATA and iLink transports need matching external
block-device modules (the BDMAssault / "BDMA" drivers). RiptOPL
*equips* them for you from the BDMA rows on **Settings → PS1 Games → Drivers** — RiptOPL copies the selected
loose pair from a device's `POPS/` folder onto your memory card:

RiptOPL uses `mc0:/POPSTARTER` for the BDMA files whenever Slot 1 has a card, even if
the folder must be created. It uses `mc1:/POPSTARTER` only when Slot 1 is empty.
Both replacement modules are staged before the live pair is changed, so a failed
copy leaves the previous pair available.

- **VCD BDMA Apply on Launch** *(default On)* — POPSTARTER does its own IOP reset and reloads
  its block-device driver from the memory card, so the right exFAT variant must already be on
  the card or the game drops to OSDSYS. When **On**, RiptOPL equips the variant matching the
  PS1 game you're launching (read from that game's own device) automatically, right before
  boot. Turn it **Off** to manage the driver yourself; that reveals the **BDMA Source** / **BDMA
  Mode** pickers below.
- **USB launches always ask** — the PS2 cannot detect whether a USB stick is fat32 or exFAT
  formatted, so every USB .VCD launch first shows a **"fat32 or exFAT USB Mode?"** dialog
  (fat32 is recommended for non-exFAT USB users). Picking **fat32** de-equips to POPSTARTER's
  built-in USB stack (preserving any complete, unmarked manually-managed module pair); picking
  **exFAT** equips the BDMAssault `usbexfat` pair. The pick applies even when Apply-on-Launch is Off,
  and backing out of the dialog cancels the launch.
- **BDMA MODE** *(manual; shown when Apply-on-Launch is Off)* — which driver variant POPSTARTER should use: `USB (FAT32)` (none —
  removes the exFAT modules so POPSTARTER falls back to its built-in FAT32 driver),
  `USB (exFAT)`, `MX4SIO (exFAT)`, `MMCE (exFAT)`, `HDD (exFAT)` (the internal ATA
  HDD via BDMAssault), or `iLink`.
- **BDMA SOURCE** — which device holds the module files in its `POPS` folder: `USB`,
  `MX4SIO`, `MMCE`, `Internal HDD`, or `iLink`. OPL identifies each device by its block-device **driver**
  (`usb` / `mx4sio` / `ata` / `ilink` / `mmce`) and reads from that specific device, so pick the one your
  module files actually sit on. For the internal exFAT HDD choose **`Internal HDD`** — OPL reads the
  files from the same **`massN:/POPS/`** folder it lists that drive's PS1 games from (it never mounts
  an `ata0:` *filesystem*; `ata0:` is only an internal block-device identity, not a readable path).
  It is the same physical volume wLaunchELF shows, so place `POPS/usbd.irx.ata` +
  `POPS/usbhdfsd.irx.ata` there.

> **Module file names matter.** The two driver files in that `POPS/` folder must be named for the
> BDMA **MODE** you pick: **`usbd.irx.<mode>`** and **`usbhdfsd.irx.<mode>`**. For `HDD (exFAT)` that
> is **`usbd.irx.ata`** + **`usbhdfsd.irx.ata`**; iLink uses **`usbd.irx.ilink`** +
> **`usbhdfsd.irx.ilink`** (other modes use `.usbexfat`, `.mx4sio`, `.mmce`). Plain `usbd.irx` /
> `usbhdfsd.irx` with **no suffix** are ignored. If the selected pair is absent from every searched
> device `POPS/` folder, RiptOPL warns and leaves the current memory-card pair unchanged.

When you change either setting, RiptOPL copies the chosen variant's modules from the
SOURCE device's `POPS` folder onto `mc?:/POPSTARTER/` and records the equipped state in a
marker file there (compatible with POPSLoader). Every pair ships as separate files in the release
`POPS/` folder; **no BDMA module is embedded in `RIPTOPL.ELF`**. On apply, RiptOPL strips only the
mode suffix and writes `mc?:/POPSTARTER/usbd.irx` + `mc?:/POPSTARTER/usbhdfsd.irx`. Keep the whole
release `POPS/` folder on the relevant device so automatic launch preparation can find its pair.
SMB is network-only, so the BDMA equip does not apply to it.

The internal **exFAT HDD** (enable *Internal HDD (exFAT)* under **Settings → Devices → Start modes**) mounts as a normal BDM
block device, so its PS1 games in `massN:/POPS/` list and launch through the same device page
according to **PS2/PS1 Game Display** — there's no separate page. Equip the `HDD (exFAT)` BDMA mode
so POPSTARTER itself can read them off the exFAT volume.

### POPS UDPFS with BDM-UDPFS Assault

RiptOPL uses [Okeanos's UDPFS Assault 1.0.1](https://github.com/Okeanos86/BDMAssault/releases/tag/1.0.1) (2026-11-08; it
replaces the 2026-10-28 TEST pre-release and [1.0.0](https://github.com/Okeanos86/BDMAssault/releases/tag/1.0.0))
as its sole POPSTARTER UDPFS BDMA driver. It serves every `mass:` request from the
UDPFS server, including POPS dependencies and VMC writes. **USB is not required.**
The older Alpha and USB-first fallback driver are no longer bundled or selected.
This runtime starts again after POPSTARTER resets the IOP, independently of
RiptOPL's mounted UDPFS connection.

The existing **BDMA Mode -> UDPFS** uses `POPS/usbd.irx.udpfs` (the unmodified
61,949-byte `udp_fs_assault.irx`) and `POPS/usbhdfsd.irx.udpfs` (the 34,508-byte
`usbd_bd_assault.irx`). They install as `mc?:/POPSTARTER/usbd.irx` and
`usbhdfsd.irx`. The mode ID and `udpfs` marker remain unchanged. With **VCD BDMA
Apply on Launch** enabled, a UDPFS game equips this pair automatically; matching
installed/manual pairs skip copying, while TEST, 1.0.0, Alpha and USB-first pairs are stale and
are replaced.
With automatic equip disabled, equip **UDPFS** manually before launching.

Keep all support files together in the **game device's POPS folder**: for UDPFS,
that is `POPS/` under the server's shared root (`udpfs:/POPS/` while RiptOPL is
running). Automatic launch equip reads this folder exclusively and never
substitutes another device's pair. Put your own `POPS_IOX.PAK`, VCDs and other
POPS dependencies on the server at their normal paths. RiptOPL does not migrate
existing saves. Use uppercase `.VCD` and exact path casing on Linux.

**BIN/CUE without conversion.** A game can also be `POPS/<game>.cue` (or `.CUE`) plus the
`.bin` file(s) it names, in the same folder. RiptOPL lists it like a VCD, and the driver presents
it to POPSTARTER as `POPS/<game>.VCD`, built on the fly. A real `.VCD` with the same name always
wins, and the list shows that game once. One `.bin` per disc or one per track (Redump) both work.
Upstream limits: track 1 must be MODE2/2352, no PREGAP/POSTGAP, every track needs INDEX 01,
`.bin` sizes must be multiples of 2352, cue sheets up to 16 KiB and 99 tracks, images under
4 GiB. The driver opens each `.bin` once at start (about 10 ms per file) and uses about 46 KB more
IOP RAM than 1.0.0; the 1.0.1 module file is also 10,920 bytes larger than the TEST one. A cue game's disc ID is not read from the image in the list or for the
RetroGEM barcode; name the file `SLUS_123.45.Title.cue` if you want the ID shown.

| Optional file in the game's POPS folder | MC destination | Contents |
| --- | --- | --- |
| `IPCONFIG.DAT` | `mc?:/SYS-CONF/IPCONFIG.DAT` | PS2 IP, netmask, optional gateway |
| `UDPFSCONFIG.DAT` | `mc?:/SYS-CONF/UDPFSCONFIG.DAT` | Server IP. `0.0.0.0`, or no file on either card, selects discovery. The driver skips an empty file, so the other card's would count: RiptOPL writes `0.0.0.0` into one before a start |

Edit the supplied DAT examples for your LAN. Before launch, each file is checked
independently: an existing copy on either MC is preserved; a missing file is
copied from the game's POPS folder if supplied. This runs even when the drivers
are already equipped. Missing optional source files create no config files. New
files go to the card holding POPSTARTER, or the first available card. Inputs over
the upstream 120-byte limit are refused rather than truncated.

RiptOPL then compares the card's files with the network it is on itself. If the card's PS2 address is on
another network, or a file cannot be used, the driver would not find the server and POPSTARTER would stop at
"No POPS directory". uLaunchELF also writes `SYS-CONF/IPCONFIG.DAT`, so a card can hold such an
address without anyone having set it for POPSTARTER. RiptOPL asks whether to use its own PS2 address, netmask
and gateway instead. **Yes** rewrites both files (a wrong server address becomes the server RiptOPL is
connected to, or discovery if that is not known; other programs that read `SYS-CONF/IPCONFIG.DAT` get the new
address too). **No** starts the game with the files as they are.

RiptOPL also compares the server in `UDPFSCONFIG.DAT` with the server it is connected to, as the driver accepts an
answer only from the address in that file. If they differ it asks whether to use its own server; **Yes** changes the
server and keeps the card's PS2 address. A card without a server address uses discovery and is not asked about.

The addresses found go to RiptOPL's log in memory, which is lost once POPSTARTER starts: Save Diagnostics can put
them in `DIAG.TXT` only if the launch stops before that and returns to the menu.

The driver looks up each config at `mc0:/SYS-CONF/`, then `mc1:/SYS-CONF/`.
Without configuration it uses PS2 `192.168.1.10/24` and server discovery. The
server must be on the PS2's subnet: the driver does not route through the gateway.
The old Alpha USB `mass:/POPS/` runtime configuration is no longer used.

**One save folder for the discs of a game (optional).** POPSTARTER keeps a game's VMCs, cheats
and patches in `POPS/<VCD name>/`, so each disc of a multi-disc game gets its own memory cards.
The driver can send those paths to another folder on the server; POPSTARTER does not notice, and
the VCDs themselves stay where they are, so RiptOPL's game list is unchanged. The options live in
`mc0:/POPSTARTER/PATHMAP.INI`, at most 512 bytes, `KEY=1` lines. `mc1:/POPSTARTER/PATHMAP.INI` is
read only when mc0 has no such file: an mc0 file with every option off still hides mc1's. Set them on the
**POPS UDPFS Network Settings** page, under `mc?:/POPSTARTER/PATHMAP.INI`, or write the file yourself:

| Key | Effect |
| --- | --- |
| `GAMEID_DIR=1` | the folder is the disc ID read from the image, e.g. `POPS/SLUS_123.45/` |
| `DISCS_DIR=1` | the folder is the value of the ID's line in `POPS/DISCS_DIR.TXT` on the server (`ID=Folder` or `ID1,ID2=Folder`), so every disc of a game shares it; wins over `GAMEID_DIR` |
| `CHEATS_WS=1` | `CHEATS_WS.TXT` in the game folder is read instead of `CHEATS.TXT` when it exists |

All three are off without the file, which is POPSTARTER's own behaviour. The page edits the file the
driver reads (mc0's, else mc1's, else a new one in the existing POPSTARTER folder) on **OK**, and
only when a switch changed: it rewrites the three keys' lines and keeps every other line as it was.
A file over 512 bytes, which the driver ignores, shows as all off and is never rewritten. Upstream's example is in `POPS/UDPFS-NOTICES/PATHMAP.INI` and its full rules are in
`POPS/UDPFS-NOTICES/README_CONFIG.txt`. The folder is chosen once, by the first VCD opened: changing discs during a game keeps that
folder, so with `GAMEID_DIR` alone each disc has its own folder only when the game is started from
that disc. Turning an option on moves a game to a new folder: copy
its old `SLOT0.VMC`/`SLOT1.VMC` across or it starts with empty cards. Ready-made `DISCS_DIR.TXT`
lists are in [Okeanos's popstarter-dir-lists](https://github.com/Okeanos86/popstarter-dir-lists).
These options work only with this UDPFS driver: the USB, MX4SIO, MMCE, iLink and HDD BDMA
drivers do not read `PATHMAP.INI`.

**CHD games.** The driver does not read `.chd`. A server that shows a CHD as a virtual `.cue` +
`.bin` pair makes the game appear in the list and launch as a BIN/CUE game above, with the same
track limits. [PS2-Servers](https://github.com/NathanNeurotic/PS2-Servers) does this from build
`main-305-462db2c` (PS2-Servers #288) with CHD support (libchdr) available; no numbered release has
it yet, and v0.9.1 and older show a CHD only as `.iso`, which the POPS list does not show.

**POPS UDPFS Network Settings** edits these effective MC files with explicit
replacement confirmation. The screen shows their MC locations. Each MC0 file
wins over its MC1 counterpart. Saving overwrites each file in place and reads it
back; no `.bak` or `.new` file is made on the card. If a write fails, the
previous contents are written back from memory on a best-effort basis: that write can fail
too, so keep a copy of both DAT files before you change them. SMB's separate POPSTARTER-folder
configuration is preserved.

**The server must allow writes** (`udpfsd` without `-ro`, or `udpfs_server.py`
without `--read-only`). VMC saves now live on the server. Keep backups: upstream
documents that a prolonged interruption during saving can leave an incomplete
file. Network saves are not atomic.

The UDPFS Files PS1/Mixed view and Favorites share this launch path. Missing or
stale required pairs stop launch before teardown. Ember retains its existing
inherited `udpfs:` backend; UDPBD and UDPFS IMG are outside this POPSTARTER feature.
POPS UDPFS RA is unsupported. Physical-console gameplay and save acceptance must
be established separately from passing host checks and target builds.

Credit goes to [Okeanos](https://github.com/Okeanos86), [israpps](https://github.com/israpps), [krHACKen](https://www.psx-place.com/members/krhacken.98/), ps2max32 / [rickgaiser](https://github.com/rickgaiser), [pcm720](https://github.com/pcm720),
[Gageformer](https://github.com/Gageformer) and PS2SDK contributors. Unmodified upstream instructions, license
notices and verified hashes are in `POPS/UDPFS-NOTICES/`.

## 6. PS1 over SMB — POPSTARTER network settings

POPSTARTER games on an SMB share need POPSTARTER's own network config (`IPCONFIG.DAT` +
`SMBCONFIG.DAT`) on the memory card, plus its SMB modules. Edit those files from
**POPSTARTER Network Settings**, on **Settings → PS1 Games → POPSTARTER**.
The screen shows what the card's files already contain, can import both from the connected share's
`POPS` folder, and on OK writes back only the values you changed. The exception is a first setup:
with neither file on the card, saving the SMB values writes `IPCONFIG.DAT` too, as DHCP unless a
complete static IP is entered. The SMB modules themselves ship in the release's `POPS/` folder: an SMB
launch copies the ones missing from `mc?:/POPSTARTER/` out of the share's `POPS` folder, and warns
rather than hanging if they are in neither place. Launches from other devices leave them alone.

POPSTARTER's SMB module speaks **SMBv1 only**, whatever RiptOPL's **SMB Version** row says (a new
install browses with **SMB2/3**). This applies to POPSTARTER launches only: an Ember (`.cue`) launch
reads through the browse driver that is already connected and needs no SMBv1. PS1 games still list
over SMB2, and with SMB2 in use a box says so before each POPSTARTER launch; **Back** on that box
cancels the launch. POPSTARTER games over SMB therefore need a server that also accepts SMBv1 at
the address and port in `SMBCONFIG.DAT` (PS2 Servers' SMBv1 card, or Samba/Windows with SMB1
enabled), and that SMBv1 share must hold each game as `POPS/<name>.VCD` under the same file name
as on the share RiptOPL browses. A first setup copies RiptOPL's server, port and share into
`SMBCONFIG.DAT`, so if RiptOPL points at an SMB2-only server (for example PS2 Servers' SMBv2 card),
set POPSTARTER Network Settings to the SMBv1 server instead.

## 7. Troubleshooting — "my VCDs don't show up"

Work down this ladder; each step isolates a different stage (from the #154 forensics):

1. **Does the device page appear at all?** If not, it's the device enables, not VCD: USB/MX4SIO/
   iLink need their toggles on; the **internal exFAT** page needs *BDM devices* + *BDM HDD* ON.
   APA/PFS and exFAT/BDM-ATA can both be enabled because they share the ATA stack; leaving the APA
   page enabled does not suppress the exFAT page.
2. **Do PS2 ISOs list from the device?** If yes, the filesystem/mount layer is proven working and
   the problem is downstream of listing — skip to the VCD-specific steps below.
3. **Check PS2/PS1 Game Display.** **Both (L3)** switches between separate libraries and **Mixed**
   cycles Mixed/PS2/PS1. L3 is intentionally absent and inert in the locked **PS2** and **PS1**
   modes; choose **PS1** when you want the PS1 library without an L3 action.
4. **On local devices, VCDs are scanned from `<device-root>:/POPS/*.VCD`** — the game-folder prefix
   (`usb_prefix` etc.) is deliberately **not** applied, because POPSTARTER itself only reads
   `/POPS` at the root. On local devices a `POPS` folder inside your games subfolder will never be found. Ember games
   follow the same rule on local devices: `<device-root>:/EMBER/games/<Game Name>/`. On SMB both
   `POPS` and `EMBER` sit in the share's game folder, under the ETH prefix if one is set.
5. **Name rules:** basenames longer than **160 characters** and the reserved name
   **`POPSTARTER.VCD`** are skipped at scan (the debug log says so) — previously they listed but
   could never launch (a dead ✕ button). Rename the file.
6. **Fails only after selecting a game?** Then listing/scan is fine and the handoff is the
   suspect: `POPSTARTER.ELF` present in `/POPS` (or `__common/POPS` on APA)? On a BDMA-backed device, the BDMA
   equip (§5) is best-effort — a failed equip toasts but the launch still proceeds and may land
   on OSDSYS.
7. **iLink returns to wLaunchELF?** Inspect the card after the attempt. A successful RiptOPL equip
   leaves `mc?:/POPSTARTER/bdma_config.txt` containing exactly `ilink`, plus `usbd.irx` (48,500 bytes;
   SHA-256 `5EA4818BA1CF5207F6D7CADB4C13B5AFA88C37C260750C21155B079A8C18F369`) and `usbhdfsd.irx`
   (28,073 bytes; SHA-256 `406DA0A4743DD0AB330F473DFB8923E071611786BF1BB7ADD4195338F6DC550E`). Missing or different files
   put the defect on RiptOPL's external-equip side; exact files narrow it to POPSTARTER/BDMA runtime
   reinitialization after the handoff.
8. **UDPFS Files shows Ember but no VCDs?** Check server `POPS/*.VCD` with uppercase `.VCD`, and
   refresh the PS1/Mixed view. For launch failures, check the
   [UDPFS Assault setup](#pops-udpfs-with-bdm-udpfs-assault): the memory-card driver pair,
   `IPCONFIG.DAT` and `UDPFSCONFIG.DAT` in `mc?:/SYS-CONF/` (missing ones are copied there at
   launch from the server's `POPS/` folder), runtime support files on the server and a
   same-subnet server that allows writes. UDPBD and UDPFS IMG remain Ember-only.

## 8. Notes & limitations

- VCD support reuses the normal device pipeline, so covers, favorites and the theme all
  work exactly as they do for disc games.
- POPSTARTER, the patch file and every BDMA module variant are supplied as separate files in the
  release `POPS/` folder. RiptOPL embeds none of them.
- The Loader Core, GSM, Cheats, PADEMU and similar per-game options do not apply to PS1
  games (POPSTARTER ignores them).

See also **[NEUTRINO.md](NEUTRINO.md)** for the separate PS2 external-core loader, and
**[../ROLLING_RELEASE.md](../ROLLING_RELEASE.md)** for what the builds contain.
