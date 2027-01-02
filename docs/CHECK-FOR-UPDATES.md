# Check for Updates

The main menu's **Check for Updates** entry, just above **Date and Time**, asks GitHub whether the release this
build came from has a newer build, and on request replaces the running ELF with it. Nothing happens
until you choose the entry: RiptOPL never checks or downloads on its own.

## Which builds have it

| Build | GitHub release | Matched by |
| --- | --- | --- |
| RiptOPL (LLVM) | `rolling` | Standard, PadEmu Off, DS5, Extras or Extras+DS5, packed or unpacked |
| [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) (GCC) | `rolling-ra` | Standard or PadEmu Off, packed or unpacked |
| RiptOPLite (GCC) | `rolling-lite` | Selected modular features including N, RA or standard, packed or unpacked |
| RiptOPL DEBUGUPDATER (LLVM) | Same as RiptOPL (LLVM) | Itself only (`RIPTOPL-DEBUGUPDATER.ELF`) |
| Stable editions | [Latest stable](https://github.com/NathanNeurotic/RiptOPL/releases/latest) | Same edition, configuration and packing format; never a rolling build |

Debug, diagnostic, bug-report and modular Lite builds without Networking have no Check for Updates: install them by hand.
The one exception is `RIPTOPL-DEBUGUPDATER.ELF` (in the DEBUG bundle): it updates to itself, to catch an updater freeze.
All retired single-device Lite installations require a one-time manual upgrade to a current modular build ([migration](RIPTOPLITE.md#migrating-legacy-single-device-installations)). Obsolete updater aliases are no longer published.

On **stable 1.0.3** and **standard rolling builds 4412 through 4418**, a compiler bug
can freeze the updater during HTTPS setup. Copy a corrected ELF over by hand once.
The standard rolling build **4424** and stable **1.0.4** include the fix. To stay on stable,
install the matching build from the [latest stable release](https://github.com/NathanNeurotic/RiptOPL/releases/latest)
manually once. See [#620](https://github.com/NathanNeurotic/RiptOPL/issues/620).

Korium, IncebtIon and the old independent LLVM channel are retired. To move
from one of those channels, install a current standard RiptOPL ELF manually
once. Older builds continue checking the release tag they were built for.

Install an updater-capable build manually once if your existing build lacks this update path.
The release channel and configuration are fixed at build time. Where a release ships two formats,
the updater reads the running ELF's headers from disk to select the asset. The file can be renamed.
Local builds using an alternate compiler have no matching asset on the rolling channels.

## What it needs

- RiptOPL started from a memory card (`mc0:`/`mc1:`), a directly accessible MMCE card (`mmceN:`),
  a BDM drive (`massN:`), or an internal APA partition named in the launch path. PSBBN Definitive
  Project's launcher can use `hdd0:__system:pfs:/launcher/RIPTOPL-RA.ELF`. An unqualified PFS mount
  alias has no partition identity after the IOP resets.
- A network adapter with working DNS and internet access. The updater uses **Settings → Network** to
  reach GitHub over HTTPS. The SMB version only controls access to SMB shares. RiptOPL temporarily
  switches network stacks when UDPBD or UDPFS owns the adapter, then restores the chosen protocol.
  When the PS2 is set to a fixed address that cannot reach GitHub, and no SMB or NFS share is connected
  through it, the update asks the router for an address (DHCP) for that one check and download. The
  saved network settings are not changed.
- The current date and time, which secure connections need. Check for Updates reads the console
  clock. When the clock is not set, or the console does not answer the clock read, it reads the time
  from a web server for that check instead (the same source as **Set from Internet**; the console
  clock is not changed). Only when that also fails does it offer to open **Date and Time**, where you
  can enter local time manually or choose **Set from Internet**, and then retries the check.

If an update check fails, the message distinguishes a connection failure, a secure connection or
certificate failure, a timeout, and an unusable release response. Include the exact message and the
build version from **About** when reporting a failure. The number in a certificate message is the sum
of the reasons: 1 expired, 512 not yet valid (both point to the date), 4 wrong host name, 8 not
signed by a built-in root.

## What it does

1. Downloads the channel's `SHA256SUMS.txt`. The release's build number comes from its versioned zip
   names (for example, `RIPTOPL-v1.2.0-Beta-4257.zip`), and the ELF's expected SHA-256 from its line.
2. Compares that build number with the running one (the number in the About screen's version). Equal
   or older: "already the newest". A build without a number (a local build) is not compared.
3. On your OK, downloads the ELF into memory. The first bytes must be a PS2 ELF header; the size is
   limited to 8 MB.
4. Checks the SHA-256 and packing format before writing.
5. On APA, writes a sibling `.update` file and flushes it before moving the original to `.bak` and
   renaming the new file into place. The partition needs space for the new ELF alongside the old one.
   If an interrupted swap leaves a `.bak` and the launcher file is missing, rename the backup to the
   original filename before retrying. An unknown staging file stops a new install. A backup left by a
   completed swap is removed on the next verified update; cleanup failure does not undo that swap.
   Memory-card, BDM and MMCE installs overwrite in place to minimize space use. If a write fails in
   place, reinstall the ELF manually. Error messages include the write step and error code.

6. After the ELF is installed, writes the validated new build number as one decimal line in `version.txt`
   beside the ELF. Launchers and other applications can read that file instead of parsing the executable.

After the ELF is installed, if the release carries a language pack and you have installed `.lng` files, RiptOPL offers to update those language files in place (verified against the release SHA-256). Then choose whether to launch the updated ELF now or start it the next time you open RiptOPL.
Settings and themes stay in place.

## Security

HTTPS verifies the certificate, host name and date against four built-in roots. GitHub uses Sectigo
E46 and R46, and its release download host uses ISRG X1 and X2. Redirects are followed
only to `github.com`, `release-assets.githubusercontent.com` and `objects.githubusercontent.com`, at
most three times. The [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) build uses TLS 1.3 and 1.2, with RSA-PSS for TLS 1.3 handshakes
when the server uses an RSA certificate. The standard LLVM build uses TLS 1.2.

A time read from a web server (see [What it needs](#what-it-needs)) comes over plain HTTP, so it is only as trustworthy
as the network. The downloaded ELF is still checked against the SHA-256 read over HTTPS.

## Status

Host checks cover TLS, checksum parsing, packed and unpacked ELF detection, APA launch path parsing,
and `version.txt` metadata. The updater's portable HTTPS code also downloaded the live `rolling` and
`rolling-ra` releases and verified their ELF hashes with both TLS configurations. The full download and
install on a physical PS2, including PSBBN's APA launcher directory, still need a console test.
