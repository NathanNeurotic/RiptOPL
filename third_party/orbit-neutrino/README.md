# NULD (formerly ORBIT) Neutrino runtime for the RA edition

Pinned binary distribution: [NULD v1.5.2](https://github.com/danielnuld/nuld/releases/tag/v1.5.2) (ORBIT was renamed NULD at v1.2;
the runtime keeps the ORBIT name here and in the kit's file names).
Source: [danielnuld/nuld at 3205e049](https://github.com/danielnuld/nuld/tree/3205e049255bdac71587cc4f37b7d3062418bae7/third_party/neutrino-igr).

v1.4 (updated automatically by NULD Neutrino Watch on 2026-12-11, from v1.2.14): inside `neutrino/` these changed: `modules/cdvdman_emu.irx`, `neutrino.elf`. The packer's checks and the 1216-byte snapshot limit were re-checked by the watch. Hardware launch behavior is unverified.

v1.5.2 (updated automatically by NULD Neutrino Watch on 2026-12-25, from v1.4): inside `neutrino/` these changed: `modules/ee_core.elf`. The packer's checks and the 1216-byte snapshot limit were re-checked by the watch. Hardware launch behavior is unverified.

v1.2.14 (reviewed against v1.2.13): NULD adds Portuguese language support,
optional PS2-logo handling, and launcher cover features. RiptOPL extracts
only neutrino/, not the separate launcher. Published SHA-256 digests show
raagent.irx and udpfs_fhi.irx are unchanged from v1.2.13, but neutrino.elf
and ee_core.elf changed. RAN2 chains and the xeRAbora v2.1 RAH1 hash trailer
remain unsupported by NULD itself: RiptOPL validates RAH1 and gives NULD
a direct-entries-only watch list. Hardware launch behavior is unverified.

v1.2.13 (reviewed against v1.2.12): inside `neutrino/` only `modules/udpfs_fhi.irx` changed. `neutrino.elf`,
`modules/ee_core.elf` and `modules/raagent.irx` are byte-identical, so the `-ra=` handoff, the 1,216-byte
snapshot limit and direct-entry-only reading are unchanged. The new `udpfs_fhi.irx` (NULD commit 8b31753,
`patch_neutrino.py` step 6) finds the UDPFS server again after a lost link, for up to about a minute, and asks a
failed block read again over the new link; before, every later read of the running game failed. It restarts the
link at sequence 0, which PS2-Servers' UDPFS server treats as the same console coming back (its open handles are
kept). NULD's notes say this is not tested on a console yet.

Daniel / ORBIT supplies the modified Neutrino loader, EE core and achievement agent
(`raagent.irx`). Neutrino is by Maximus32; the achievement protocol and original agent
work are by hacan359 / xeRAbora. The Neutrino fork is AFL-3.0: its LICENSE and the source
reference travel with the distributed runtime. The GPL-3.0 ORBIT launcher is neither
bundled nor linked.

`tools/package_edition.py` (`stage_orbit`) checks the whole ZIP against `release.json`'s
SHA-256 and every required entry before writing, then extracts only `neutrino/`. The RA build replaces
`modules/raagent.irx` with RiptOPL's AFL-3.0 adaptation. It keeps NULD's i.LINK pair.
`ORBIT-RA.json` identifies the base archive. `ORBIT-RA.txt` links the modified source and
`BUILD-MANIFEST.json` records the built module's SHA-256.

The `raagent/` directory contains NULD v1.4's [agent source and imports](https://github.com/danielnuld/nuld/tree/2b48c6f44311a74a21c6404d75f1a39b29297d59/third_party/neutrino-igr/raagent/src)
and the [Neutrino network headers](https://github.com/rickgaiser/neutrino/tree/7be8de2/iop)
from the revision in NULD's build script. It uses RiptOPL's matching `ra_snap.h` layout.
RiptOPL adds an optional `hash=` argument, periodic xeRAbora RAI1 announcements, a short
UDP packet check and format fixes for ps2build. The v1 loader still reads only direct entries.
If the upstream agent changes, review the local changes against it before moving the pin.

Standard kits keep the official upstream Neutrino; only the RA kit may contain
`raagent.irx`, `ORBIT-RA.*` and `RA-EDITION-NEUTRINO.txt`
(`.github/scripts/package_release_app.py` enforces both directions).

`sbNeutrinoPrepareRA` (`src/sources/supportbase.cpp`) hands a game over only when
`sysNeutrinoRARuntime` (`src/platform/sysneutrino.cpp`) finds `neutrino/ORBIT-RA.txt`
starting with `RiptOPL ORBIT RA handoff v1` and `raagent.irx` present, so a stock Neutrino is never sent the unknown `-ra=` option. v1.2.13 sends each
snapshot in one packet: sets whose direct values exceed 1,216 bytes stay untracked. It
reads the direct entries only, so a pointer-chain tail is ignored (xeRAbora PROTOCOL.md)
and chain-based achievements do not unlock. It speaks the xeRAbora wire protocol, which
is also what Caduceus's engine receives, so both RA modes use it. v1.2.14 can pause the game for
about 2.5 s under an unlock box when the client sends `RAU1 <id> <points>`; RiptOPL hands over no titles
for it and does not claim console unlock cards. ORBIT is built on Neutrino 7be8de2 (after v1.8.0), which has Neutrino's cheat engine.
In-game reset (`-igr=`, `-igroff=`, `-igrmenu=`) is off unless asked for; RiptOPL asks with the user's combos (docs/IGR.md).

The pin moves automatically. `.github/workflows/orbit-neutrino-watch.yml` (NULD Neutrino RA
Watch, daily) compares NULD's newest stable release with this pin. When only NULD's launcher
changed, the `neutrino/` folder the RA kits ship is byte-identical and nothing happens (v1.3 was
such a release). When `neutrino/` changed, the watch checks the new archive against GitHub's
digest, runs `stage_orbit`'s checks on it, reads the snapshot limit from NULD's agent source at
the new tag (`PAYLOAD - 256` in `raagent/src/main.c`, which must still equal
`snapshot_bytes_max` and `RA_ORBIT_SNAPSHOT_MAX`), then updates `release.json`, the release
links and this file, runs the RA tests, commits to rebuild/main and starts the rolling release.
If any check fails, the run fails and nothing changes: a new snapshot limit or a new handoff
needs a code change here first. It never opens issues. Pointer-chain support cannot be read from
the binaries, so `pointer_chains` stays as reviewed until someone changes it by hand.

**NOT TESTED on hardware** in RiptOPL.
