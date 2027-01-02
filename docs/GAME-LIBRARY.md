# Game library: All Games, recents, hiding, deleting and art

These library features (credit: **[akilluminati47](https://gitlab.com/akilluminati247)**) landed in RiptOPL #99 and Open-PS2-Loader #1084 on
2026-10-28. Both editions behave the same way.

| Feature | Where | Saved as |
| --- | --- | --- |
| All Games list | Settings → Library → Lists → **Library: All Games List** | `all_games` (Off) |
| Show hidden games | Settings → Library → Lists → **Show Hidden Games** | `show_hidden` (Off) |
| Sort order | Settings → Library → Lists → **Sort Games**: Off, A to Z, Last played | `autosort` |
| Random game | Start menu → **Random Game**, under Launch PS2 Disc | nothing |
| Recent games | Favourites page, the fifth L3 stop | `recents.bin` |
| Hide a game | Game menu → **Hide Game** / **Show Game Again** | `hidden.txt` on the game's device |
| Delete a game and its files | Game menu → **Delete** | nothing |

## Game listing limits by source

The limits below are **listing limits**, not disk-size limits, filesystem file-count limits,
or promises that every listed game will launch. There is no single 2,048-game limit for RiptOPL.
Each source builds its own library; the limits of the PS1 cores are independent.

| Source / library | Listing ceiling | How it applies |
| --- | ---: | --- |
| USB, MX4SIO, iLink, exFAT internal HDD and other supported BDM volumes: PS2 | No fixed title-count cap in the normal scanner | CD/DVD ISO/ZSO and supported USBExtreme entries share available memory; each mounted volume has its own source list. |
| MMCE: PS2 | No fixed title-count cap in the normal scanner | Each card slot has its own list. |
| SMB, supported NFS and UDPFS Files: PS2 | No fixed title-count cap in the normal scanner | Applies to the selected game directory/export and supported image formats. |
| UDPBD and UDPFS IMG: PS2 | No fixed title-count cap in the normal scanner | Uses the mounted BDM volume's list, not the HTTP catalog. |
| Filesystem POPSTARTER (supported BDM, MMCE, SMB, UDPFS Files) | No fixed title-count cap | One dynamically allocated list per source from `POPS` and `POPS0`–`POPS9`; UDPFS POPSTARTER CUE rows share the list. |
| Filesystem Ember | No fixed title-count cap | The configured Ember installation's `games/` directory; independent of POPSTARTER. Applies to supported BDM, MMCE, SMB/NFS, UDPFS Files, UDPBD and UDPFS IMG sources. |
| Filesystem PS1, both cores supported | No separate fixed title-count cap | Both independently scanned libraries are merged, subject to available memory. |
| APA/PFS internal HDD: PS2 (HDLoader) | No fixed title-count cap in the normal scanner | Enumerates installed HDL game partitions; available RAM, disk space and APA partition constraints still apply. |
| APA/PFS internal HDD: POPSTARTER | No fixed title-count cap | Eleven exact containers: `__.POPS` and `__.POPS0`–`__.POPS9`. Supported one-game PP-POPS partitions, when enabled, contribute their own rows separately. |
| APA/PFS internal HDD: Ember | No fixed title-count cap | Eleven exact containers: `__.EMBER` and `__.EMBER0`–`__.EMBER9`; each holds its own Ember library, at its root or in an `EMBER` folder. |
| HTTP: PS2 | 2,048 catalog rows **and 256 KiB (262,144 bytes)** | Both bounds apply to a single `games.csv`; an over-limit catalog is rejected, not clipped. |
| DESR DVR ISO view (experimental) | 128 ISO files total | Across the scanned DVR partitions and directories; exceeding the cap rejects the incomplete scan. |
| Applications / PS1 ELF applications | No fixed title-count cap identified in the normal app list builder | Allocated dynamically, subject to memory and application discovery rules. |
| Favourites | 512 saved records | Shared across sources, not 512 per device. |
| Recent games | 10 saved records | Shared across sources; newest first. |
| All Games / mixed views | No separate fixed title-count cap identified in the aggregation | Shows eligible rows from the started sources; their original limits still apply. It does not expand a capped source or inherit the 512-record favourites cap. |

### How to interpret these limits

- Earlier builds limited each filesystem POPSTARTER/Ember scan to 2,048 entries, and
  each APA pooled partition scan to 2,048. Builds with numbered POPS discovery and
  dynamic PS1 enumeration remove those fixed ceilings for both cores. Filesystem
  POPSTARTER now also reads `POPS0`–`POPS9` (earlier builds read `POPS` only); the APA
  partition names are unchanged.
- PS1 lists grow as entries are discovered, just as ordinary PS2 lists do. POPSTARTER
  and Ember are independent; neither library consumes a fixed allowance of the other.
  The merged list and all active sources still share available EE RAM.
- APA PS1's optional saved `vcdgames.bin` reader has a separate 65,536-record sanity
  check; it falls back to a live scan if the cache exceeds that bound. This is not
  a live listing ceiling.
- The ordinary PS2 scanners allocate as entries are found, and the final list allocation
  also checks integer overflow. "No fixed title-count cap" does **not** mean unlimited:
  available EE RAM, other active source lists, artwork/cache usage, filesystem/driver
  restrictions and valid filenames can reduce what actually loads.
- Duplicate names, First Disc Only, PS1 Duplicates and hidden-game settings can reduce
  the visible PS1 row count. With numbered filesystem POPS discovery, duplicate basenames use the first
  matching folder in the order `POPS`, then `POPS0` to `POPS9`. Later copies are not
  separately selectable. A failed directory read or allocation can prevent a complete refresh.
- The SMB share picker requests up to 128 **shares**, not 128 games. After selecting a
  share, its game scanners have the corresponding limits above.
- If a library looks incomplete, check its layout, supported format and core, filters,
  source-specific cap, and whether the refresh actually completed. Splitting a PS2
  library into supported browse folders or using separate mounted sources can reduce
  active list size. Do not format a disk or delete game files to diagnose a listing cap.

Source references: [VCD scanner and cap](../src/sources/vcdsupport.cpp),
[VCD constants](../include/vcdsupport.h), [Ember scanner](../src/sources/cuesupport.cpp),
[Ember constants](../include/cuesupport.h), [PS2 filesystem scanner](../src/sources/supportbase.cpp),
[APA/HDL enumeration](../src/platform/hdd.cpp), [APA PS1 and DVR scanners](../src/sources/hddsupport.cpp),
[HTTP limits](../include/httpsupport.h), [application list](../src/sources/appsupport.cpp),
[SMB share picker](../src/sources/ethsupport.cpp), [favourites/recents constants](../include/favsupport.h).
These are source-code bounds, not hardware stress-test results.

## All Games list

Turn it on with **Settings → Library → Lists → Library: All Games List** (it works with every view).
With **All Games List** on, the Favourites page becomes **All Games**: one list of the PS2 games,
PS1 games and apps of every device that is started. Device tabs whose games are on it step aside,
and so does the Apps tab once the apps are on it. All Games starts the apps itself when
Applications Page Start Mode is Manual, so that tab goes too; with it Off there are no apps and no
tab. Tabs for devices set to Manual, and the network share picker, stay so those can still be
started. A device that is pulled out, or whose start mode is switched Off, leaves the list with its
tab. When the same title is on two devices, each row shows its device's name. The page draws no
page icon, since it is not any one device. The menu opens on this page when the setting is on.

Turning the setting off brings back every tab that is otherwise shown. A device that is pulled out,
or whose start mode is Off, keeps its tab hidden until it comes back or is switched on. If Favourites Page Start Mode is Off, the Favourites
page goes away with it and the menu moves to the startup page (Settings → Devices → Start Modes → Default
Menu), or to the first tab when that page is not available.

**Left** and **Right** on All Games go through its lists: **All**, **PS2**, **PS1**, **Apps**, **Favourites**
and **Recent** (**Up** and **Down** in Coverflow and PSBBN Flow). L3 goes round the same lists, also in Grid,
where the D-pad moves between the covers. The page is named after the list it shows; Recent is *Last played*
there. R3 stars or unstars a row in place, and starred rows draw the favourite star. If the star cannot be saved,
the old state stays and a message says so. Favourites Page Start Mode can stay Off: All Games
does not need it.

## Recent games and Sort Games

`recents.bin` sits beside `favourites.bin` in the shared OPL folder and uses the same record
format. It keeps the last 10 games launched, newest first, one row per game; the BDM slots count
as one device. A launch writes it only when the Favourites page is on (or All Games is on) or
Sort Games is **Last played**, so anyone else sees no new write at launch.

The Favourites L3 ring gains a fifth stop after All: **Recent**. It keeps play order and draws no
stars. R3 on a Recent row adds the game to Favourites.

**Sort Games** replaces the old Sort Games Alphabetically switch:

| Value | Order |
| --- | --- |
| Off | The order the device listed them |
| A to Z | By title |
| Last played | The last 10 games played first, newest first, then the rest A to Z |

The rank is worked out when each row is built, so sorting never reads the memory card. Changing
the setting rebuilds the lists. An out-of-range saved value reads as A to Z.

## Random Game

**Random Game** in the Start menu moves the cursor to a random game on the page you are on. It
never picks a folder or a hidden game. Press Cross to launch it. A page with no games says so.

## Hide Game

**Hide Game** in the game menu of a PS2 or PS1 row (on any page except Apps) takes the game off
its device's page, All Games, Favourites, Recent and Random Game, after one question. A hidden
game is not gathered either, so it never adds a device name to its other copies.

Each device keeps its own `hidden.txt` in its OPL folder, beside `CFG/` and `ART/`. Each line is
`0` (PS2) or `1` (PS1), a tab, and the game's name. A line with no number is a PS2 game, and a
line that starts with `#` is a comment, so the file can be edited on a PC. The HTTP catalogue
keeps no list. A list that cannot be written changes nothing, and a message says so.

To bring a game back, use **Start → Manage Hidden Games** (requires **Write Operations** on and lists hidden games from started writable devices; for NFS, **NFS Writes** must also be on), or turn on **Settings → Library → Lists → Show Hidden Games**, open the game's
menu and choose **Show Game Again**.

## Delete a game and everything that goes with it

On writable BDM drives, MMCE, SMB, NFS (with **NFS Writes** On) and UDPFS Files, **Delete** on a PS2 game now removes the game and the
files that belong to it. It asks twice:

1. What goes, by count: game files, settings files, art images and cheat files. What stays: its
   VMC saves. If another copy of the game on the same device uses the same settings, art and
   cheats, the question says so and those stay.
2. A last check, because a delete cannot be undone.

The game's parts go through the device's own delete, which also rebuilds `ul.cfg` for a USBLD
game. Every part must be gone before anything else is removed; if one is left, nothing else
goes and a message says so. Then the game's CFG, its art (any letter case; PNG, JPG and JPEG;
OPL Manager names too) and its cheats go, and so does its line in `hidden.txt`.

Delete is still refused on a starred game and on the Favourites page: unstar it first. The APA
HDD page offers no delete, because that would change the partition table.

## Game art: PNG, any letter case and OPL Manager names

- RiptOPL loads PNG artwork only, including artwork in ART archives. Convert existing
  JPG/JPEG files to real PNG files; renaming their extension does not convert them.
  Loading artwork does not automatically remove JPEG files. However, deleting a game can remove
  matching JPG/JPEG artwork along with PNG artwork, unless another copy of the game shares it
  (see the Delete section above).

**PS1 Art Naming** (Settings → Theme & Artwork → Artwork) defaults to **Both**.
When the GameID is known, RiptOPL looks for GameID artwork first, then tries
the POPSTARTER VCD basename or Ember folder if the ID artwork is missing.
Existing filename art stays visible while the selected game's ID loads.
In **Both** mode, UDPFS reads a disc for its ID only on selection. Other devices
can also look up IDs for visible games once artwork requests are idle.
**GameID** uses disc IDs only and reads
them for visible games. **File/Folder Name** never reads a disc for artwork.
Existing saved choices keep their configured value. This option controls artwork
lookup on the PS1 device lists. CFG, launch, and Favourites keep their existing
lookup rules.
- In indexed ART folders, file names match in any letter case:
  `Slus_123.45_cov.PNG` is found for `SLUS_123.45_COV`. SMB, UDPFS and unlisted
  folders use the existing direct `<name>.png` lookup.
- OPL Manager aliases `_BG_00`, `_SCR_00` and `_SCR_01` still work in loose art
  and ART archives. Theme images remain PNG-only.
- Removing the JPEG decoder eliminates the two extra format probes on missing art
  and avoids linking libjpeg. PNG sizes should still be appropriate for the PS2;
  converting a large JPEG to PNG does not guarantee a smaller file.

## See also

- [Favourites storage](FAVORITES-STORAGE.md) for how `favourites.bin` and `recents.bin` are saved.
- [Fresh-start defaults](DEFAULTS.md) for every setting's starting value.
- [Fork-gap register](FORK-GAPS.md) for cross-fork feature comparisons.
