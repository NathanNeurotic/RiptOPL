# RiptOPLite: smaller loaders

`rolling-lite` carries two kinds of smaller RiptOPL loaders. **Modular** builds carry USB games and
standard memory cards plus the optional features you pick. **Single-device** builds carry one game
device each. All of them are GCC builds and use the same built-in PSBBN theme as full RiptOPL.
Choose one with the [download picker](https://nathanneurotic.github.io/RiptOPL/releases.html#riptoplite).

## Modular builds

Every modular build plays from USB and uses standard PS2 memory cards. Each optional feature has a
code letter, and the build's name lists the letters in this order:

| Code | Feature | What it adds |
| --- | --- | --- |
| `N` | Networking | SMB, NFS, UDPFS, UDPBD, HTTP, the network tools, Internet clock and Check for Updates |
| `H` | Internal HDD | APA/PFS and exFAT on the internal drive, HD Pro |
| `X` | MX4SIO | SD card in an MX4SIO adapter |
| `I` | i.LINK | IEEE 1394 drives |
| `S` | PSX / PC Card CF | PC Card CompactFlash, and DESR DVR games when `H` is also chosen |
| `M` | MMCE | MMCE games page, Game ID and the IGR boot-card switch |

No letters is `CORE`. Examples: `RIPTOPLITE-CORE.ELF`, `RIPTOPLITE-NHM.ELF`,
`RIPTOPLITE-RA-NM-UNPAKT.ELF`. RetroAchievements needs `N`, so there are 64 standard and 32 RA
configurations, each packed and unpacked (`-UNPAKT`), each with its PSU, and RA ones also as a ZIP.

A build with `N` has Check for Updates and always updates to the same build: the same letters, RA or
not, packed or unpacked. A build without `N` has no network code at all, so it has no Check for
Updates; get a newer one from the download picker. The release's `SHA256SUMS.txt` lists what the
updater needs; `SHA256SUMS-ALL.txt` lists every file in the release.

Settings for a feature a build leaves out are hidden and kept unchanged in the shared settings file,
so the full loader still finds them. Device start modes keep the full loader's defaults (Off).

## Single-device builds

| Device | Standard | RetroAchievements | Game drivers it carries |
| --- | --- | --- | --- |
| USB | `RIPTOPLITE-USB.ELF` | `RIPTOPLITE-RA-USB.zip` | BDM, USB mass storage |
| MX4SIO | `RIPTOPLITE-MX4SIO.ELF` | `RIPTOPLITE-RA-MX4SIO.zip` | BDM, MX4SIO |
| iLink | `RIPTOPLITE-ILINK.ELF` | `RIPTOPLITE-RA-ILINK.zip` | BDM, iLinkman, IEEE1394 |
| HDD | `RIPTOPLITE-HDD.ELF` | `RIPTOPLITE-RA-HDD.zip` | APA/PFS, exFAT on the internal drive, HD Pro, DESR DVR |
| Networking | `RIPTOPLITE-N.ELF` | `RIPTOPLITE-RA-N.zip` | All networking protocols plus USB; the same build as modular `N` |
| MMCE | `RIPTOPLITE-MMCE.ELF` | `RIPTOPLITE-RA-MMCE.zip` | MMCE games page |

Networking includes SMB, NFS, UDPFS, UDPBD and HTTP. The former per-protocol ELF names remain update-only aliases of `N` for installed copies; their separate PSUs and RA ZIPs are no longer published. After updating an older per-protocol build, select your desired protocol and start mode in Settings. PC Card CF is available through modular `S`.

## What every single-device build keeps

- **MMCE modules.** Game ID and the IGR boot-card switch use them whatever the game device.
- **The network stack.** netman, SMAP, ps2ip, the HTTP client and the NBD server.
- **BDM core and the USB block driver.** A lite loader started from a USB stick can still read its
  settings there, and the NBD server's ATA driver needs BDM.
- **RetroAchievements builds also keep** everything RA uses on any device: the in-game SMAP and
  SMSTCPIP pair that carries telemetry, the RA modules (raudp, rapull, rapops, the IGR overlay), the
  Disc page, and the SMB share drivers (smbman, smb2man, NBNS), which the achievements page reads
  `ART/CADUCEUS.KEY` and badges from.

## Why the RA builds are ZIPs

RetroAchievements needs files outside the loader: NULD's (formerly ORBIT) Neutrino RA runtime replaces upstream
Neutrino for every RA launch (see [RetroAchievements](RETROACHIEVEMENTS.md#neutrino-in-the-ra-edition)).
Each `RIPTOPLITE-RA-<DEVICE>.zip` therefore carries the loader's folder
(`APPS/APP_RIPTOPLITE-RA-<DEVICE>/`) and its PSU, `neutrino/` (copied from the verified RA install kit
of the same build), the xeRAbora shortcut, the licences, the build manifest and a README. The standard
Lite builds use the companion folders from the full RiptOPL kit, so they ship as a bare ELF and a PSU.

## Folders and PSUs

Every RiptOPL loader has its own folder, named `APP_` plus its ELF name, and a PSU of the same name:

| Loader | Folder and PSU |
| --- | --- |
| `RIPTOPL.ELF` | `APP_RIPTOPL` |
| `RIPTOPL-RA.ELF` | `APP_RIPTOPL-RA` |
| `RIPTOPLITE-USB.ELF` | `APP_RIPTOPLITE-USB` |
| `RIPTOPLITE-RA-USB.ELF` | `APP_RIPTOPLITE-RA-USB` |
| `RIPTOPL-PADEMU0.ELF` (variants ZIP) | `APP_RIPTOPL-PADEMU0` |

`APP_RIPTOPLITE-<DEVICE>.psu` and `APP_RIPTOPLITE-RA-<DEVICE>.psu` are published beside the ELFs. Import
one to a memory card, or put the ELF in a folder of that name under `APPS/` on any other device. Check
for Updates replaces the running ELF where it is, so it works in any folder.

The first time a loader starts from its own folder, that folder has no settings yet. It then reads the
full loader's settings once from the folder beside it (`APP_RIPTOPL`, or `APP_RIPTOPL-RA` for a
RetroAchievements build) and saves in its own folder from then on. The full loader's folder is never
changed or deleted. A RiptOPLite ELF that already lives in `APP_RIPTOPL` keeps working as before.

## Settings

On a legacy single-device storage build, the game page is fixed by the build, and its rows are not shown on
Game Sources or Network. The device's **Start Mode** (Off, Manual or Auto) is a single row on Game
Sources and starts **Off**: turn it on to see your games. It is saved as `lite_start_mode`, apart from
the full loader's own start modes. Every other setting works as in the full loader.

In its own folder, a lite loader keeps its own settings file, started from a copy of the full
loader's (see Folders and PSUs). A lite ELF kept in the full loader's folder shares that file: it
reads the full loader's device settings when it starts and writes them back unchanged when it saves,
so switching between a lite and the full loader never changes which devices the full one uses.

A lite loader cannot read settings from a device it has no driver for. Keep the settings on its own
device, a memory card or a USB stick.

## How it is built

`python tools/build_edition.py lite --device <device>` (and `lite_ra`). `tools/lite_devices.py`
lists what each device keeps. The other devices' IRX are left out of the ELF; their symbols become
zero-sized stubs that `sysLoadModuleBuffer` refuses. `include/riptlite.h` turns the other devices'
loaders off at compile time, and `src/core/riptlite.cpp` holds their settings off whatever the
settings file says. `.github/scripts/test_riptoplite.py` checks each definition and the channel's contents.

`tools/publish_lite.py` checks every lite build against the commit and SDK of the full kits before
`rolling-lite` is published. That channel is never marked GitHub's Latest release.
