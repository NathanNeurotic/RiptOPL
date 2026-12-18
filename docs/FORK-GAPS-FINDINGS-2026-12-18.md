# Fork-gap findings — 2026-12-18 Neutrino release refresh

This file is a handoff record for the 2026-12-18 refresh of the fork-gap register after Neutrino published v1.9.0-beta4 and v1.9.0-beta5. [FORK-GAPS.md](FORK-GAPS.md) stays the source of truth: every row, citation and pin lives there. This file says what changed since the 2026-12-13 register, how it was checked, what could not be checked, and what to do next. The method is the one in the [2026-12-12 findings](FORK-GAPS-FINDINGS-2026-12-12.md#method), applied to the one source that moved.

## Baselines

- **RiptOPL:** `rebuild/main@17957e31fa126fc1b6bb7c9c8468ca30d24499cf`, unchanged. Every RiptOPL citation in the register still uses this pin, and every row reads `NOT PS2 tested at 17957e31fa126fc1b6bb7c9c8468ca30d24499cf`. Current `rebuild/main` is `c70b5db9aac4a995792529206ec327b505909906`, 210 commits later; see "RiptOPL code at current main" below.
- **Previous register:** `docs/FORK-GAPS.md` at commit `49eecca` (2026-12-13, the FGOPL coverage pass).
- **Neutrino:** ps2max32/neutrino moved from `6cf3f3acfa74dd7b4d2ac43484bd1ffbe28c6ba5` to `318aaef3d2cd2054ab72d990389beefc7f631b94` (`master`, which is also the v1.9.0-beta5 tag commit). Releases in between: v1.9.0-beta4 (tag commit `86505e1eef9b014b815aaaaa1610deee0144eae5`, 2026-12-15) and v1.9.0-beta5 (tag commit `318aaef`, 2026-12-17).
- **Other sources:** not compared with their heads in this pass; their pins are as the 2026-12-13 register left them.
- **Hardware:** no row has a PS2 result at the current pin.

## How it was checked

1. Each NV5 commit was tested with `git merge-base --is-ancestor <commit> <tag>` against v1.9.0-beta3, v1.9.0-beta4, v1.9.0-beta5 and 7be8de2 (the upstream commit NULD v1.4 builds on): 17dec33, 8091f31, 2d339a6, e9d5b46, 3202ce9, bef20eb, c749a8f, d44a338, ebef071, eb26d7a, 052c4b2, f4d6051, cc54f0c, 78fbc85, a18d9da and e1298b9 are ancestors of beta4 and beta5 and of neither beta3 nor 7be8de2. a883614 (NV4) is in beta5. v1.9.0-beta3 is an ancestor of beta4, and beta4 of beta5.
2. Every upstream line cited by NV5, OR6, LU7, NV2, NV3 and NV4 was found again at 318aaef by its text. Two NV5 lines moved: `iop/cdvdman_emu/src/cdvdman_read.c` 235 → 256 and 462 → 498. The closed rows that cited the beta3 tag commit 268f9bd now cite 318aaef.
3. `git log 6cf3f3a..318aaef` lists 18 commits, 4 of them merges. Each of the other 14 was read and checked against RiptOPL code at the pin. Neutrino's core shares its lineage with RiptOPL's OPL core (cdvdman, cdvdfsv, ee_core), so each game fix was compared with the same OPL-core function. A fix the OPL core lacks became a row; a fix the OPL core already has, or does not need, is noted in the source table.
4. The published rolling release built from c70b5db lists `neutrino_v1.9.0-beta4.7z` (sha256 `2fe1c36c06ea4f36e86578e34a4af3debcb98fdd6c6b4ccf9dbfb764f792e9ce`) in its `BUILD-MANIFEST.json`, so published standard kits already carry every NV5 commit. INFERENCE — the next standard-kit build takes v1.9.0-beta5 (`neutrino_v1.9.0-beta5.7z`, sha256 `941beafcc76aba79aab326cf1a3765d43188df4bb0ce26f49843239c26deb633`), the newest release.
5. Statuses were recounted from the table rows.

## Totals

| Status | 2026-12-13 | 2026-12-18 |
| --- | ---: | ---: |
| MISSING | 133 | 136 |
| PARTIAL | 77 | 79 |
| BLOCKED | 3 | 3 |
| INTENTIONAL DIFFERENCE | 71 | 71 |
| PRESENT | 89 | 91 |
| UNKNOWN/UNVERIFIED | 0 | 0 |
| **Total** | 373 | 380 |

Closed gaps: 89 → 91. Active/non-closed rows: 284 → 289.

## Rows added (7)

Each is a fix in Neutrino's core that RiptOPL's OPL core lacks. Upstream names the game each fix was made for; none of those games was tried on the OPL core, so every game effect in these rows is tagged INFERENCE.

| ID | Status | Title | Upstream commit |
| --- | --- | --- | --- |
| [NV6](FORK-GAPS.md#gap-NV6) | MISSING | OPL core: an EE read to an unaligned buffer reads a sector the game did not ask for | ad7c8cd |
| [NV7](FORK-GAPS.md#gap-NV7) | PARTIAL | OPL core: 2328 and 2340-byte sector reads zero the bytes after the data and mark mode 2 | 8d5056a |
| [NV8](FORK-GAPS.md#gap-NV8) | MISSING | OPL core: the game's own SIFRPC handshake after its IOP reboot | 0c46d8a |
| [NV9](FORK-GAPS.md#gap-NV9) | PARTIAL | OPL core: CDVDFSV RPC servers, sceCdInit versions and sceCdDiskReady of the game's IOPRP version | a206db5 |
| [NV10](FORK-GAPS.md#gap-NV10) | MISSING | OPL core: a running stream keeps the drive busy for sceCdSync and sceCdDiskReady | 3c63ef8 |
| [NV11](FORK-GAPS.md#gap-NV11) | PARTIAL | OPL core: a stream fill past the end of the disc reads zeros and reports no error | bc2c9aa |
| [NV12](FORK-GAPS.md#gap-NV12) | MISSING | OPL core: a game of the other region starts in its own region's video mode | 2c2adae |

Why the three PARTIAL rows are not MISSING:

- **NV7:** the OPL core already copies only the 2048 data bytes, so it never had the overrun beta5 fixed. It lacks the zeroed bytes and the mode-2 header byte.
- **NV9:** the OPL core's 0x8000059a server already returns at once for a mode other than 0. It lacks the per-version server set, the per-version sceCdInit versions and a non-waiting 0x8000059c.
- **NV11:** the OPL core counts only a read error as a failed fill, so a fill past the end of the disc does not stall its stream the way it stalled Neutrino's. It lacks the zeroed remainder and the error-free completion.

## Rows removed

None.

## Status changes (2)

| ID | Was | Now | Reason |
| --- | --- | --- | --- |
| [NV5](FORK-GAPS.md#gap-NV5) | MISSING | PRESENT | v1.9.0-beta4 and v1.9.0-beta5 contain every commit the row listed, and standard kits take the newest published release. |
| [OR6](FORK-GAPS.md#gap-OR6) | PARTIAL | PRESENT | Standard kits now have upstream's reconnect (17dec33, in beta4 and beta5); the RA kits keep NULD's own reconnect. |

Closed (moved to `PRESENT`): NV5, OR6. NV5 also left the priorities list, where it was rank 3; ranks 4–10 became 3–9.

## Retitled rows

| ID | Old title | New title |
| --- | --- | --- |
| [NV5](FORK-GAPS.md#gap-NV5) | Unreleased Neutrino fixes after v1.9.0-beta3: network recovery, seek timing, path table, large sectors, streams and the SIO2 lock | Neutrino fixes after v1.9.0-beta3, released in v1.9.0-beta4: network recovery, seek timing, path table, large sectors, streams and the SIO2 lock |

## Evidence corrected without a status change

- **LU7:** the RiptOPL cell cited the Neutrino Watch test fixture (`test_neutrino_watch_digest.py:10`, an asset name for a test) as the shipped release; it now cites the selector. The upstream power-button line moved from `cdvdfsv.c:159@268f9bd` to `cdvdfsv.c:167@318aaef`.
- **NV2:** the upstream citation moved from `smb_fhi.c:1@268f9bd` (an opening comment marker) to `smb_fhi.c:2@318aaef` (the line that names the module).
- **NV3:** the row said v1.9.0-beta3 ships the NFS configuration. NFS came with merge 1310a9a (Neutrino PR #240), which every release from v1.9.0-beta on contains; the citation moved to `bsd-nfs.toml:2@318aaef`.
- **NV4:** beta5 rewrote `cdvd_readee` (ad7c8cd), so the segment line moved from `ncmd.c:211@268f9bd` to `ncmd.c:149@318aaef`. The sentence that publish times were not read was dropped: the row no longer rests on them.
- **LU8:** now says v1.9.0-beta5 still has no in-game return. Its ee_core at 318aaef installs no pad hook.
- **Closed gaps note:** it said its rows are NOT PS2 tested at `9446c65`; every closed row says `17957e31`, and the note now does too.
- **Source table, ps2max32/neutrino:** re-pinned to 318aaef with a note on each of the 14 non-merge commits.

## Upstream commits that need no OPL-core row

| Commit | Change | Why no row |
| --- | --- | --- |
| a706ed9 | sceCdReadChain sends the read position to the right address | The OPL core already reads that address from the chain's first entry (`modules/iopcore/cdvdfsv/ncmd.c:359@17957e31`). |
| 88bc1d4 | A lost timer interrupt no longer hangs reads | The OPL core calls these callbacks from an alarm, not a hardware timer (`modules/iopcore/cdvdman/cdvdman.c:1019@17957e31`). |
| 91ad864 | No red screen when a game reads another SIF register first | It removes an error path from Neutrino's own SifGetReg hook; RiptOPL's ee_core has no SifGetReg hook. |
| 409b88d | The game starts with the SPU2 as a boot from disc leaves it | Before each OPL-core launch RiptOPL turns the SPU2's effects off on both cores (cleareffects, `src/platform/system.cpp:1493@17957e31`). That covers the cause upstream names for Half-Life: effects left on from the previous program. It does not restore PS2LOGO's reverb state. RiptOPL's resetspu runs only on an in-game reset (`ee_core/src/padhook.c:602@17957e31`), not at launch. |
| ccce433 | `-gc=` works again (Neutrino #281) | Neutrino's loader only. RiptOPL already passes `-gc=` (`src/platform/sysneutrino.cpp:1393@17957e31`); standard kits built with beta5 apply it. |
| 724fbd2 | sio2hub 1.3 (maxsdk b7e4a91) | A module Neutrino ships (`modules/sio2hub.irx`); it reaches standard kits with the release. RiptOPL's own MMCEMAN lock is a separate row, MM1. |
| dc5ddb0 | Lab tests | Tests only. |

## RiptOPL code at current main

The register keeps the 17957e31 pin. Each OPL-core line that NV6–NV12 cite was looked up by its text at `c70b5db`: all are still there, unchanged. Only the line numbers in `cdvdman.c` (+57) and `iopmgr.c` (+13) moved: `cdvdman.c` 625 → 682, 679 → 736, 691 → 748, 732 → 789, 1076 → 1133; `iopmgr.c` 512 → 525. The source-table notes map the same way: `cdvdman.c:1019` → 1076, `sysneutrino.cpp:1393` → 1407 and `system.cpp:1493` → 1527; `cdvdfsv/ncmd.c:359` did not move.

The Neutrino selector that NV4, NV5, OR6 and LU7 cite at the pin (`.github/scripts/neutrino_release.sh:7`) changed after it. 3a32f66 (2026-12-16) moved the pick into `tools/neutrino_archive.py` and made Neutrino Watch fail on a newer release it cannot use; 4c36452 judges such a newer release by its publication time. The pick itself still takes the published release whose publication or archive upload is latest, as the script at the pin did.

## Not verifiable here

- **PS2 behaviour:** nothing in this pass ran on a PS2 or in PCSX2. The game effects in NV6–NV12 are upstream's findings on its own core.
- **Release API:** this environment could not read ps2max32/neutrino through the GitHub API. Release facts come from the tags in a clone and the archives downloaded from the release download URLs.
- **RA kits:** they keep NULD v1.4 on purpose. NULD v1.4 is built on 7be8de2, so none of the beta4/beta5 commits reach them. No row was added for that.

## Next steps

1. Test the standard kit with v1.9.0-beta5 on PS2 for each backend NV5 touches: UDPFS/UDPBD reconnect, ESR discs, block devices with large sectors, mxumass_mini USB, and MMCE/MX4SIO with memory-card emulation.
2. Port NV6–NV12 to the OPL core with credit to ps2max32/neutrino, smallest first: NV7 and NV11, then NV12, NV8 and NV6. NV9, and the part of NV10 that applies up to IOPRP 2.30, need the OPL core to know the version of the CDVDFSV it replaces first. Each port needs a PS2 or PCSX2 result before its row can say more than NOT PS2 tested.
3. Re-pin the register's RiptOPL citations from 17957e31 to current rebuild/main (210 commits). The OPL core gained Neutrino's PR #262 seek model for Mode 9 in that span (`modules/iopcore/cdvdman/cdvdman.c`).
4. Compare the other source pins with their heads (`git ls-remote`) and re-read only the moved sources.
5. The gh-pages fork-gaps page and the generated wiki page carry the register; publish them through their usual process after this merges.

## Machine-readable summary

```json
{
  "date": "2026-12-18",
  "riptopl_pin": "17957e31fa126fc1b6bb7c9c8468ca30d24499cf",
  "riptopl_current_main": "c70b5db9aac4a995792529206ec327b505909906",
  "previous_register_commit": "49eecca",
  "totals_before": {
    "MISSING": 133,
    "PARTIAL": 77,
    "BLOCKED": 3,
    "INTENTIONAL DIFFERENCE": 71,
    "PRESENT": 89,
    "UNKNOWN/UNVERIFIED": 0
  },
  "totals_after": {
    "MISSING": 136,
    "PARTIAL": 79,
    "BLOCKED": 3,
    "INTENTIONAL DIFFERENCE": 71,
    "PRESENT": 91,
    "UNKNOWN/UNVERIFIED": 0
  },
  "added": ["NV6", "NV7", "NV8", "NV9", "NV10", "NV11", "NV12"],
  "removed": [],
  "status_changes": [
    {"id": "NV5", "was": "MISSING", "now": "PRESENT"},
    {"id": "OR6", "was": "PARTIAL", "now": "PRESENT"}
  ],
  "retitled": ["NV5"],
  "evidence_corrected": ["LU7", "LU8", "NV2", "NV3", "NV4"],
  "priorities_removed": ["NV5"],
  "moved_fork_pins": {
    "ps2max32/neutrino": "318aaef3d2cd2054ab72d990389beefc7f631b94"
  },
  "neutrino_releases": {
    "v1.9.0-beta4": "86505e1eef9b014b815aaaaa1610deee0144eae5",
    "v1.9.0-beta5": "318aaef3d2cd2054ab72d990389beefc7f631b94"
  }
}
```
