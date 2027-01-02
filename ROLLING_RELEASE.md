# RiptOPL releases on ps2build

This repository uses one pinned **ps2build SDK** and three release channels:

| Edition | Channel | Release compiler | Built-in theme |
| --- | --- | --- | --- |
| RiptOPL (Rolling) | `rolling` | **LLVM/Clang** | Unified `<OPL>` multi-view theme |
| [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) | `rolling-ra` | **GCC** | The same unified theme |
| RiptOPLite and RiptOPLite RA | `rolling-lite` | **GCC** | The same unified theme |

Korium and IncebtIon are retired as **separate editions**. The historical
`rolling-llvm` release is superseded by LLVM becoming the standard RiptOPL
compiler. Existing release history, third-party licenses and human credits
remain intact. [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) and every Lite variant stay on GCC until
LLVM performance and hardware behavior have been accepted.

The full RiptOPL and [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) editions retain their install kits,
language packs, release bundles, verified Neutrino companions and separate
compiler provenance. RiptOPLite carries feature-specific standalone ELFs;
RiptOPLite RA adds its required pinned RA companion runtime in each ZIP.
RiptOPLite is modular-only: USB and standard memory cards are baseline, with optional features selected by build code. Retired single-device builds require a one-time manual migration to a matching modular build ([RIPTOPLITE.md](docs/RIPTOPLITE.md#migrating-legacy-single-device-installations)).

Modular Lite adds 64 standard and 32 RA configurations in the same channels.
They always include USB and standard memory-card support. Feature codes in
order are `N` Networking, `H` HDD, `X` MX4SIO, `I` i.LINK, `S` special hardware
and `M` MMCE. `CORE` adds none of these features. RA requires `N`, and DVR
support requires `H` and `S` plus a compatible Neutrino companion.

All editions use the same theme configuration, code and embedded theme assets,
regardless of compiler. GCC and LLVM validation is not a substitute for
testing the actual devices, launch cores, VMC and IGR paths on a PS2.

## Build and package

Install the SDK (into a folder that does not exist yet) and the assets, then build from the repository root:

```sh
SDK="${PS2BUILD_HOME:-$HOME/.local/share/ps2build}"
sh tools/ps2build_sdk.sh --llvm "$SDK"
export PATH="$SDK:$PATH"
python tools/assets.py fetch
python tools/assets.py lang
python tools/build_edition.py riptopl
python tools/build_edition.py ra
python tools/build_edition.py lite --device CORE
python tools/build_edition.py lite_ra --device NHXISM
```

By default, `riptopl` selects LLVM and `ra`, `lite` and `lite_ra`
select GCC. Specify `--configuration` for optional full-edition builds,
or `--toolchain` for an explicitly experimental compiler candidate;
the latter cannot take over the production updater channel.

Build editions sequentially when sharing one checkout: assets and the version
header are regenerated for every build, while compiler-specific object trees
remain isolated. The pinned SDK and selected compiler are recorded in the
build manifest. The RA-only socket compatibility code preserves libc's
descriptor table, without installing a second SDK.

Standard full editions stage their ELF, resolved definition and build manifest
under `dist/editions/<edition>`. Lite builds instead stage under
`dist/lite/<device>-gcc` and Lite RA under `dist/lite/ra-<device>-gcc`.
The manifest records source SHA, clean/dirty state,
edition, ps2build version, installed component versions, compiler choice,
definition/ELF hashes and CI run URL. Dirty builds are useful development probes
but are rejected by release packaging.

Pull requests build six representative modular configurations. Integration
pushes and manual release workflow runs build the full matrix in batches of
four configurations per runner. Each configuration produces packed and
unpacked ELFs and PSUs. RA also produces ZIPs with the pinned runtime. Each release regenerates `SHA256SUMS.txt` with only the current modular
ELFs that have Check for Updates (plus the revision-anchor ZIP) so it stays
within the 32 KiB limit of installed loaders. The
`SHA256SUMS-ALL.txt` download lists every asset, including offline Lite builds.

For a standard full RiptOPL kit, download the official Neutrino
`latest` release's `neutrino_*.7z` archive and package:

```sh
python tools/package_edition.py riptopl --neutrino-archive path/to/neutrino_BUILD.7z --compiler llvm
python tools/package_edition.py ra --compiler gcc
```

The RA packager uses its pinned and verified RA runtime instead of the
upstream archive. Python, PyYAML, Git and 7z are required where applicable.
Package from a fresh staging directory, not a mixture of source revisions
or previous artifacts.

## Download contract

The two full channels each carry:

- A versioned install kit: `RIPTOPL.zip` for RiptOPL,
  `RIPTOPL-RetroAchievements.zip` for RA before publication renaming.
- The matching packed loader: `RIPTOPL.ELF` or `RIPTOPL-RA.ELF`,
  and `APP_RIPTOPL.psu` or `APP_RIPTOPL-RA.psu`.
- Exact-source snapshot, translation archive, build manifest, SHA-256
  checksum list, upstream credits and applicable licenses, including usmb2.
- Full installation resources, including the correct PS1/POPS/BDMA and
  Neutrino companions. RA ships the pinned RA runtime and its required files.

`rolling` also publishes `RIPTOPL-VARIANTS.zip` (PADEMU0, DS5,
extras and extras+DS5, plus each of them and the standard loader unpacked), `RIPTOPL-DEBUG.zip` (debug and diagnostic
configurations), and `RIPTOPL-BUGREPORT.zip` (unpacked diag build). Debug (except `RIPTOPL-DEBUGUPDATER`), `dtl`, `ingamediag`, bug-report, and
offline RiptOPLite builds (without `N`) have no updater; every other loader
updates to its own build, packed or unpacked (`RIPTOPL-DEBUGUPDATER` ships packed only).
`rolling-ra` publishes `RIPTOPL-RA-VARIANTS.zip`, including the
supported PADEMU0 and unpacked RA loaders.

`rolling-lite` publishes:

- Modular builds: 64 standard and 32 [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) feature configurations, each packed and unpacked, with matching PSUs and RA runtime ZIPs.
- One download per configuration and format. Retired single-device updater aliases are no longer generated, listed or published.
- Verified licenses, source and provenance files, checksums and manifests.

Published ZIP filenames carry version suffixes. Installed ELF and PSU
filenames remain stable. See [RiptOPLite](docs/RIPTOPLITE.md) and
[Build configurations](docs/BUILD-CONFIGURATIONS.md).

## Preview and publication

`Rolling Release` builds and verifies both full install kits and the Lite release on pull requests,
integration pushes and manual dispatch. It uploads candidates as Actions
artifacts without publishing; see [Test builds](docs/TEST-BUILDS.md) for
downloading one.

Publication requires a verified integration push or manual dispatch with `publish=true` from `rebuild/main` in
`NathanNeurotic/RiptOPL`. All required channel builds must pass. The publisher verifies
source SHA, clean state, SDK consistency, exact file inventory, source ZIP
commit, installed ELF/PSU bytes and all checksums before touching GitHub.
An integration branch that advanced during the build must be rebuilt instead.
GitHub-reported asset sizes/digests and final tag SHA are verified on publication.
RiptOPL (`rolling`) owns GitHub's Latest marker until the first stable release; from then on Latest is always the newest stable release and every rolling channel is a pre-release. [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) and RiptOPLite have their own stable URLs.

The three GitHub release updates are sequential, not an atomic transaction.
A network/API failure can leave a partial publication and must be inspected
before retrying. No historical production releases are deleted or rewritten.

## Stable releases

A stable release is one versioned GitHub release, tagged `v<version>` (for example `v1.3.0`),
holding every build the three rolling channels carry, from one commit: both full install kits,
every RiptOPL and [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) variant, debug and bug-report bundles, all current RiptOPLite
builds (the RA ones as ZIPs with their runtime), languages, sources, manifests, licences and one
`SHA256SUMS.txt` and a complete `SHA256SUMS-ALL.txt` inventory. Retired single-device and broken 1.0.0 updater aliases are excluded. Its notes open with the recommended full kit and visible version-pinned download tables, including every modular RiptOPLite build.

To cut one, dispatch **Rolling Release** on `rebuild/main` with `stable_version` (for example
`1.3.0`) and `publish` on. Every build is then made as a stable build
(`RIPTOPL_STABLE_VERSION`, `tools/stable_channel.py`): its version reads `v1.3.0-<build>`, and
its Check for Updates reads only GitHub's **Latest** release, and only one that lists
`RIPTOPL-STABLE.txt`. It asks for the same file name as before, so every build updates to the same
build: RiptOPL to RiptOPL, RA to RA, each Lite device to that device, each variant to that variant.
`publish` off builds and verifies the same release without publishing it.

Before dispatching, require green integration CI and successful **Sync Project Links & Badges**
and **Publish Wiki** runs for the current source and Pages revisions. Review current installation
links in README, its automatic translations, docs and Pages, leaving historical references and
upstream dependency pins intact. The stable workflow audits project release URLs in those
sources and the published wiki against the staged stable inventory and live rolling assets.
After publication it repeats the audit against the actual Latest release and rolling inventories.
Check the live Pages deployment and Wiki synchronization, and record the release URL, source
SHA, asset count, table coverage and outstanding console validation. If a post-publication
check fails, investigate before declaring the release complete; never rewrite a stable tag.

`tools/publish_stable.py` refuses rolling builds, builds of another version, a version that is
already released, a tag on another commit and a version that is not newer than the current stable
release. It also refuses any PSU or ZIP that breaks the naming rule: every loader's folder and PSU
are `APP_` plus its ELF name (`APP_RIPTOPLITE-USB/RIPTOPLITE-USB.ELF`), with a `title.cfg` and
`APPINFO.PBT` that boot that ELF and the shipped `icon.sys`. It publishes the release as Latest, then
makes `rolling`, `rolling-ra` and `rolling-lite` pre-releases; once a stable release exists,
`publish_editions.py` keeps them pre-releases on every rolling publication, so Latest is only ever
a stable release. Rolling builds keep updating from their own channels, unchanged. Stable releases
are never moved, rewritten or deleted.

Build/test/package success is separate from console acceptance. Test the exact
edition and source SHA on the relevant console, storage backend, core, settings,
game launch, save/VMC and IGR paths before calling a change console-tested.
