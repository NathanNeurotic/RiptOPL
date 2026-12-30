# NULD (formerly ORBIT) Neutrino runtime for the RA edition

Pinned binary distribution: [NULD neutrino-1.9.0-beta6](https://github.com/NathanNeurotic/nuld/releases/tag/neutrino-1.9.0-beta6) (ORBIT was renamed NULD at v1.2;
the runtime keeps the ORBIT name here and in the kit's file names).
Source: [NathanNeurotic/nuld at 07b2fd0e](https://github.com/NathanNeurotic/nuld/tree/07b2fd0e8fc16fa5e3228c0e815106594328fae2/third_party/neutrino-igr).

v1.9.0-beta6 (reviewed against our v1.9.0-beta5): the build below, with
[one commit](https://github.com/NathanNeurotic/nuld/commit/07b2fd0e8fc16fa5e3228c0e815106594328fae2) that moves it to the
next Neutrino. That Neutrino starts the core and the game in thread 1, and games expect the words at 0x80000 and 0xC0000
to be 0, so the watch list, the snapshot and the titles now stay clear of both. The settings that hide the PS2's network
adapter and hard drive or share them with a game have new names (`dev9-hide.toml`, `dev9-share.toml`), and Neutrino
chooses between them itself for a game on the internal drive. `sysNeutrinoHandRA` writes the names of the Neutrino it
finds, so an older `neutrino/` folder keeps working. The `-ra=` handoff, the 1,216-byte snapshot limit, direct-entry-only
reading and the agent's source are unchanged.

v1.9.0-beta5 (reviewed against v1.5.2, never in a kit): a build of our own, until a NULD release has this Neutrino. It is
NULD v1.5.2's source with [NULD pull request 93](https://github.com/danielnuld/nuld/pull/93). That moves the fork from Neutrino 7be8de2
(after v1.8.0) to v1.9.0-beta5, so nearly every file in `neutrino/` changed. The archive holds only that folder, as the
workflows of that branch built it. The `-ra=` handoff, the 1,216-byte snapshot limit and direct-entry-only reading are unchanged. NULD's reconnect in `udpfs_fhi.irx` is gone, because Neutrino has its own since
v1.9.0-beta4. The folder now has Neutrino's SMB and NFS modules too; RiptOPL starts those games without achievements.

Four commits on top repair the in-game reset:

- [What the I/O processor sends](https://github.com/NathanNeurotic/nuld/commit/aa998ceaec13d58bf49fa68656980cac91e4bc2e) is no longer
  stopped before that processor is asked to restart. A packet cut in half was taken for the first one after the restart,
  and the reset hung on a yellow screen.
- [The disc module](https://github.com/NathanNeurotic/nuld/commit/fdce419ec5776799774a30768c18117551fa58c7) lets a transfer that is
  still running end before the restart. Cutting it off blocks the link between the two processors: the same hang.
- [The PS2's kernel](https://github.com/NathanNeurotic/nuld/commit/7c7251ae6ef7df0018cf908542c18efc7256b596) gets its own address back
  also after a game with achievements or cheats. RiptOPL's own core stopped on a kernel that still had Neutrino's.
- [No thread of the game](https://github.com/NathanNeurotic/nuld/commit/b7f6f366cc164730348059974bac33dbe446d52a) is left when the
  next program starts. One could survive the reset, go on running in that program and crash it.

In PCSX2, with Black loading from USB, v1.4 hangs when the reset comes at 2 of 101 different frames, this build at none of
them, and at none of another 101 over UDPFS.
On a PS2, all 11 resets came back with the build before the last of these commits.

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
Neutrino v1.9.0-beta6's `ministack.irx` and `smap.irx` export what the agent uses under the same numbers.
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
for it and does not claim console unlock cards. The Neutrino it is built on (`neutrino` in `release.json`) has the cheat engine.
In-game reset (`-igr=`, `-igroff=`, `-igrmenu=`) is off unless asked for; RiptOPL asks with the user's combos (docs/IGR.md).

The pin moves automatically. `.github/workflows/orbit-neutrino-watch.yml` (NULD Neutrino RA
Watch, daily) compares NULD's newest stable release with this pin. When only NULD's launcher
changed, the `neutrino/` folder the RA kits ship is byte-identical and nothing happens (v1.3 was
such a release). A release built on an older Neutrino than the pinned one is passed over, which keeps our
own build until NULD has caught up. When `neutrino/` changed, the watch checks the new archive against GitHub's
digest, runs `stage_orbit`'s checks on it, reads the snapshot limit from NULD's agent source at
the new tag (`PAYLOAD - 256` in `raagent/src/main.c`, which must still equal
`snapshot_bytes_max` and `RA_ORBIT_SNAPSHOT_MAX`), then updates `release.json`, the release
links and this file, runs the RA tests, commits to rebuild/main and starts the rolling release.
If any check fails, the run fails and nothing changes: a new snapshot limit or a new handoff
needs a code change here first. It never opens issues. Pointer-chain support cannot be read from
the binaries, so `pointer_chains` stays as reviewed until someone changes it by hand.

**On a PS2** (SCPH-39001), v1.9.0-beta5 ran Jackie Chan Adventures (SCES_524.12) from UDPFS Files for over an hour with a
watch list of the full 1,216 bytes: 50 snapshots a second, 0.1 % of the frames missing, the controller working. A test
listener stood in for xeRAbora, so an unlock has not been seen, and NULD's unlock box did not show in this game.

v1.9.0-beta6 on the same console and with the same listener: Jackie Chan Adventures from UDPFS Files for 8 minutes, 6 of
23,200 snapshots missing, then with the finished kit for 5 minutes, none of 14,100 missing; Kingdom Hearts (SLUS_203.70)
from a USB drive for 9 minutes, none of 33,020 missing. Each time the listener's test unlock reached the agent, the
controller worked and the in-game reset left the game at once.

Three games did not run from USB there. Kingdom Hearts freezes in its opening film, with and without tracking, and on
RiptOPL's own core from a second drive of the same model too: the drive stops answering after three to six minutes of
reading without a pause, and no restart by software brought it back. Dirge of Cerberus (SLUS_214.19) stayed black at the
start once, from the first drive; not repeated. Hit & Run stays black: this PS2 has an MX4SIO adapter in slot 2, see
[docs/MX4SIO.md](../../docs/MX4SIO.md).
