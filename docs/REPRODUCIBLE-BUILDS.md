# Reproducible builds

A RiptOPL build depends only on its source commit and the SDK pinned in
[`.github/ps2build-sdk.txt`](../.github/ps2build-sdk.txt) (every package is checked against its
SHA-256 by `tools/ps2build_sdk.sh`). The same commit gives the same bytes, every time.

## What is checked, and where

| Output | Reproducible from | Checked by |
| --- | --- | --- |
| Every ELF and IRX of a build (`build/bin/`), GCC and LLVM | The commit, the SDK and the checkout folder (below) | `ps2build.yml`, step *Reproducible build*: a second build in another folder must match byte for byte |
| Edition and configuration ELFs (`tools/build_edition.py`) | The same | Their manifests' `elf_sha256` (`BUILD-MANIFEST.json`) |
| Release zips (kits, `RIPTOPL-LANGS.zip`, VARIANTS, DEBUG, BUGREPORT, Lite bundles) | The ELFs above and the commit | `.github/scripts/test_reproducible_zip.py` |
| `RIPTOPL-src.zip` | The commit (`git archive`) | `git archive` itself |

Release zips are written by `tools/reproducible_zip.py`: every entry is stamped with the commit time
(or `SOURCE_DATE_EPOCH` when it is set) instead of the clock or the file's modification time, and a
file gets mode 0644, or 0755 when it is executable, whatever the umask. Before this, every run gave
the kit and language zips new SHA-256 sums, even from the same ELF.

## The checkout folder

One string in the loader holds the full path of a source file: `assert()` in `src/ui/menusys.cpp`
keeps `__FILE__`, and ps2build compiles files by their absolute path. So a byte-identical
`riptopl.elf` needs the same checkout folder as the build it is compared with. GitHub Actions builds
in `/home/runner/work/RiptOPL/RiptOPL`; the build folder (`--out-dir`) does not matter.

## Rebuilding a published ELF

1. Check out the release's `source_commit` (from its `BUILD-MANIFEST.json`) in
   `/home/runner/work/RiptOPL/RiptOPL`.
2. Install the SDK: `tools/ps2build_sdk.sh --llvm "$PWD/.ps2dev"` (the LLVM editions need `--llvm`).
3. `tools/assets.py fetch && tools/assets.py lang`, then `tools/build_edition.py <edition>
   --configuration <configuration> --toolchain <compiler>` with the manifest's values.
4. Compare `sha256sum` of the new `dist/` ELF with the manifest's `elf_sha256`.

Three inputs are not in the repository. The published builds have our corrected drivers over the SDK
(the package `fixes`, from a private copy of the packages): without it only the memory card driver of
the menu differs, until ps2build has the correction too. A stable release sets `RIPTOPL_STABLE_VERSION` (its version,
e.g. `1.3.0`); set it the same way. The published RetroAchievements editions embed the private
xeRAbora build key (`RA_BUILD_KEY`), so only a build with that key reproduces them; pull-request
builds have no key, and reproduce without one.

## Warnings

`tools/warning_gate.py` fails CI on any new warning in RiptOPL's own code: GCC against
`tools/warnings_baseline.json` (empty: the GCC build has no warnings) and LLVM against
`tools/warnings_baseline_llvm.json`. When a change fixes warnings, `--check` prints the command
that lowers the baseline; run it in the same change, so the fixed warnings cannot come back.
