# RiptOPL documentation

Current comparison: [RiptOPL fork-gap register](FORK-GAPS.md) (380 rows pinned to `rebuild/main@17957e31fa126fc1b6bb7c9c8468ca30d24499cf` with the 2026-12-12 re-audit, the 2026-12-13 FGOPL coverage pass and the 2026-12-18 Neutrino release refresh; 0 `UNKNOWN/UNVERIFIED`). The [2026-12-12 findings record](FORK-GAPS-FINDINGS-2026-12-12.md) tracks every change from the November snapshots, and the [2026-12-18 findings record](FORK-GAPS-FINDINGS-2026-12-18.md) the Neutrino v1.9.0-beta4 and v1.9.0-beta5 refresh. Source/branch/release evidence and console acceptance are recorded separately.

Start with [installation and first boot](https://nathanneurotic.github.io/RiptOPL/install.html)
and [your first game](https://nathanneurotic.github.io/RiptOPL/getting-started.html).
The [website](https://nathanneurotic.github.io/RiptOPL/) provides searchable task guides.
Use the references below for implementation details, exact limits and contributor workflows.

- Dated history: [November 1 status](FORK-GAP-STATUS-2026-11-01.md), [October 29 ecosystem audit](FORK-GAP-ECOSYSTEM-AUDIT-2026-10-29.md) and [October 29 full refresh](FORK-GAP-FULL-REFRESH-2026-10-29.md).

## Installation and troubleshooting

| Task | Reference |
| --- | --- |
| Choose an edition, configuration or package | [Release reference](../ROLLING_RELEASE.md) · [Build configurations](BUILD-CONFIGURATIONS.md) · [RiptOPLite modular loaders](RIPTOPLITE.md) |
| Test a PR artifact or collect freeze diagnostics | [Test builds](TEST-BUILDS.md) |
| Understand defaults and saved settings | [Fresh-start defaults](DEFAULTS.md) |
| Find which Settings page holds a setting, and its saved key | [Where every setting lives](SETTINGS.md) |
| Diagnose setup or a failed launch | [Setup questions](SETUP-QUESTIONS.md) · [Troubleshooting](https://nathanneurotic.github.io/RiptOPL/troubleshooting.html) |
| Separate package, core, transport and launch-stage failures | [Launch diagnostics](LAUNCH-DIAGNOSTICS.md) |
| Recover a failed VMC creation | [VMC creation and recovery](VMC.md) · [Automatic VMC](AUTOMATIC-VMC.md) |
| Copy, move or delete files, back up saves as PSU | [File Manager](FILE_MANAGER.md) |
| Update RiptOPL from the menu | [Check for Updates](CHECK-FOR-UPDATES.md) |
| Diagnose an APA disk without formatting it | [APA safety](APA-SAFETY.md) · [Recovery tool](../tools/pc/apa-recovery/README.md) |

## Sources and game cores

| Topic | Reference |
| --- | --- |
| Game image formats | [ISO, ZSO, CHD, CSO and server decoding](GAME-FORMATS.md) · [Compressed images](COMPRESSED-IMAGES.md) |
| USB, MX4SIO and iLink | [Device setup](https://nathanneurotic.github.io/RiptOPL/usb.html) · [MX4SIO launch notes](MX4SIO.md) |
| MMCE | [MMCE setup](https://nathanneurotic.github.io/RiptOPL/mmce.html) |
| Internal HDD | [APA/exFAT guide](https://nathanneurotic.github.io/RiptOPL/hdd.html) · [exFAT and APA-Jail](EXFAT.md) |
| SMB / NFS / UDPFS / UDPBD | [Network: SMB, NFS, UDPFS and UDPBD](https://nathanneurotic.github.io/RiptOPL/network-boot.html) · [SMB](https://nathanneurotic.github.io/RiptOPL/network-boot.html#smb) · [NFS](https://nathanneurotic.github.io/RiptOPL/network-boot.html#nfs) |
| HTTP | [HTTP profile and limits](HTTP.md) · [Host conformance tools](../tools/pc/http/README.md) |
| Console i.LINK ID | [Optional per-game native-core identity](CONSOLE-ILINK-ID.md) |
| Neutrino | [Installation, core selection, arguments, cheats and VMC](NEUTRINO.md) |
| PS1 | [POPSTARTER and Ember](VCD.md), including POPS UDPFS and device/core restrictions |
| [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) | [RA setup and runtime limits](RETROACHIEVEMENTS.md) · [RA watch-list and snapshot budgets](RA-RUNTIME-BUDGETS.md); requires its separate kit |
| Experimental hardware | [PC CARD CF](PC-CARD-CF.md) · [PSX DESR DVR](DESR-DVR.md) |

## Settings and customization

- [Controls](CONTROLS.md), [in-game reset](IGR.md), [GSM video](GSM.md), [PADEMU](PADEMU.md) and [ShanWan USB controllers](SHANWAN-CONTROLLER.md).
- [Interface, folders and audio](INTERFACE.md), [theme authoring](THEME_ENGINE.md), [UI captures](UI-CAPTURES.md), [languages](LANGUAGES.md), [Unicode game titles](UNICODE-GAME-TITLES.md) and [CFG titles](CFG-TITLES.md).
- [Per-game background music](INTERFACE.md#per-game-background-music): ART filename, PS2/PS1 identity keys, lookup and fallback behavior.
- [Game library](GAME-LIBRARY.md): [listing limits by source](GAME-LIBRARY.md#game-listing-limits-by-source), All Games, Recent, Sort Games, Random Game, Hide Game, Delete and PNG artwork.
- [Favorites storage](FAVORITES-STORAGE.md), [per-game parental locks](PARENTAL-LOCK.md) and [autolaunch/global settings](AUTOLAUNCH-GLOBAL-SETTINGS.md).
- [SIO2MAN compatibility](SIO2MAN-COMPATIBILITY.md), [native SDK sockets](NATIVE-SDK-SOCKETS.md) and [PS1 list performance](PS1-LIST-PERFORMANCE.md) for contributors investigating drivers, networking and scan caching.
- [Notes for ps2sdk](PS2SDK-NOTES.md): the ps2sdk defects behind every IOP module RiptOPL builds or patches, with patches for ps2sdk.

## Credits

See the [project CREDITS](../CREDITS) and [Credits & Sources](https://nathanneurotic.github.io/RiptOPL/credits.html) for upstream contributors and community testers, including [Rmarinho01](https://github.com/Rmarinho01) for startup and USB exFAT/BGM regression reports ([#592](https://github.com/NathanNeurotic/RiptOPL/issues/592), [#591](https://github.com/NathanNeurotic/RiptOPL/issues/591)).

## Migration and history

[ps2build migration](PS2BUILD-MIGRATION.md), the [C++ conversion plan](CPP-CONVERSION-PLAN.md) and the
[parity ledger](UPSTREAM-PARITY-2026-10-12.md) record how RiptOPL tracks Open-PS2-Loader.
[RiptOPL fork-gap register](FORK-GAPS.md) is the current comparison against `rebuild/main@17957e31fa126fc1b6bb7c9c8468ca30d24499cf` (see the [2026-12-12 findings](FORK-GAPS-FINDINGS-2026-12-12.md) and [2026-12-18 findings](FORK-GAPS-FINDINGS-2026-12-18.md) for the delta records); earlier snapshots ([November 1 status](FORK-GAP-STATUS-2026-11-01.md) and the
[October 28 status](FORK-GAP-STATUS-2026-10-28.md)) remain as dated history.
[Learning across PS2 loader projects](FORK-COLLABORATION.md) says what evidence a candidate from
another fork needs before it is ported, and [Maintaining documentation](MAINTAINING-DOCS.md) says
where each page of the website, wiki and these references is edited and how the wiki is rebuilt.

Integration plans, dated audits and community-report handoffs are engineering history. Their old
DONE/pending states, branches and package names describe that baseline; they are not current
installation instructions. Historical records: [gap ledger](DOCUMENTATION-GAPS.md),
[community reports](COMMUNITY_REPORTS_HANDOFF_2026-10-02.md),
[Ember plan](EMBER-INTEGRATION-PLAN.md), [HTTP plan](HTTP-INTEGRATION-PLAN.md),
[RA plan](RETROACHIEVEMENTS-INTEGRATION-PLAN.md), [VMC audit](VMC-AUDIT-2026-10-08.md) and [legacy changelog](OLD_DETAILED_CHANGELOG).
