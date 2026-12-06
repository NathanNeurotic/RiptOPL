# RiptOPLite: smaller loaders

`rolling-lite` carries modular GCC loaders sharing the built-in PSBBN theme with full RiptOPL.
USB games and standard memory cards are always included; select only the additional features you need.
The [download picker](https://nathanneurotic.github.io/RiptOPL/releases.html#riptoplite) uses only the current `rolling-lite` release.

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

## Migrating legacy single-device installations

New releases no longer offer single-device builds. An installed single-device build from 1.0.1 onward still updates in place with Check for Updates: the release keeps its old file name as an
update-only copy of the modular build with the same features. It keeps its app folder, file name and
settings. RiptOPLite 1.0.0 builds requesting `1-*.ELF` require a one-time manual upgrade to the corresponding current build; those broken updater names are no longer published.

| Installed build | Receives | Features |
| --- | --- | --- |
| USB, SMB, UDPFS, UDPBD, MMCE | NM | Networking, MMCE |
| MX4SIO | NXM | Networking, MX4SIO, MMCE |
| i.LINK | NIM | Networking, i.LINK, MMCE |
| Internal HDD | NHSM | Networking, HDD, PC Card/DESR DVR, MMCE |

RA builds receive the RA build with the same code. Every single-device build carried the network stack
and the MMCE tools, so nothing it had is lost, and N keeps Check for Updates working afterwards.

The single-device Start Mode (`lite_start_mode`) is not used by modular builds: after the update, turn
your game source on once in Game Sources or Network. To move to a smaller build instead, pick one in the
[picker](https://nathanneurotic.github.io/RiptOPL/releases.html#riptoplite) and replace the ELF by hand;
an offline modular build (no N) has no in-app updater.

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
| `RIPTOPLITE-CORE.ELF` | `APP_RIPTOPLITE-CORE` |
| `RIPTOPLITE-RA-N.ELF` | `APP_RIPTOPLITE-RA-N` |
| `RIPTOPL-PADEMU0.ELF` (variants ZIP) | `APP_RIPTOPL-PADEMU0` |

`APP_RIPTOPLITE-<DEVICE>.psu` and `APP_RIPTOPLITE-RA-<DEVICE>.psu` are published beside the ELFs. Import
one to a memory card, or put the ELF in a folder of that name under `APPS/` on any other device. Check
for Updates replaces the running ELF where it is, so it works in any folder.

The first time a loader starts from its own folder, that folder has no settings yet. It then reads the
full loader's settings once from the folder beside it (`APP_RIPTOPL`, or `APP_RIPTOPL-RA` for a
RetroAchievements build) and saves in its own folder from then on. The full loader's folder is never
changed or deleted. A RiptOPLite ELF that already lives in `APP_RIPTOPL` keeps working as before.

## Settings

Only game-source and network settings supported by the selected build are available. Enable the desired
included sources in Game Sources or Network; their start modes default to Off.

In its own folder, a lite loader keeps its own settings file, started from a copy of the full
loader's (see Folders and PSUs). A lite ELF kept in the full loader's folder shares that file: it
reads the full loader's device settings when it starts and writes them back unchanged when it saves,
so switching between a lite and the full loader never changes which devices the full one uses.

A lite loader cannot read settings from a device it has no driver for. Keep the settings on its own
device, a memory card or a USB stick.

## How it is built

`python tools/build_edition.py lite --device <feature-code>` (and `lite_ra`). `tools/lite_devices.py`
lists what each feature keeps. The other devices' IRX are left out of the ELF; their symbols become
zero-sized stubs that `sysLoadModuleBuffer` refuses. `include/riptlite.h` turns the other devices'
loaders off at compile time, and `src/core/riptlite.cpp` holds their settings off whatever the
settings file says. `.github/scripts/test_riptoplite.py` checks each definition and the channel's contents.

`tools/publish_lite.py` checks every lite build against the commit and SDK of the full kits before
`rolling-lite` is published. That channel is never marked GitHub's Latest release.
