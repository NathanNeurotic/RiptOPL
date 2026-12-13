# Fork-gap re-audit findings — 2026-12-12

This file is a handoff record for the fork-gap re-audit in PR #586. [FORK-GAPS.md](FORK-GAPS.md) stays the source of truth: every row, citation and pin lives there. This file says what changed between the 2026-11-29 register and the 2026-12-12 register, how it was checked, what could not be checked, and what to do next, so a later audit can start from it without the review history.

## Baselines

- **RiptOPL:** `rebuild/main@17957e31fa126fc1b6bb7c9c8468ca30d24499cf`. Every RiptOPL citation in the register uses this pin, and every row reads `NOT PS2 tested at 17957e31fa126fc1b6bb7c9c8468ca30d24499cf`.
- **Previous register:** `docs/FORK-GAPS.md` at commit `2245ca9` (2026-11-29), pinned to `rebuild/main@7c50374853b2dde4899e505d4f764a4e8ffbdf97`.
- **Forks:** each source has a full-SHA pin in the register's "Source list and current pins" table. Six moved during 2026-12-12 and were re-read at these heads: PSXCore `8f0f65255ba2ad575c5acf31471dbc1cf72b4cc6`, nhddl-luna (luna branch) `c5ab17cc763c6978cf35443bab943f44bbe1ccc1`, ps2max32/neutrino `6cf3f3acfa74dd7b4d2ac43484bd1ffbe28c6ba5`, LUNA `9a06e55b6e26c21606b8989d5d36a9cb39df95f8`, PSBBN Definitive `41d88e520ad648a89617e83a288ad7b48ac6f6b6`, OdysseyLauncher `49de4cf09fb2cffa07be8c3c7edbfa0242943a79`.
- **Hardware:** no row has a PS2 result at the current pin.

## Method

1. Compare each fork against RiptOPL only, at code level. Documentation, changelogs and release notes are not evidence of RiptOPL behaviour, because they miss recent work.
2. For every row, open the RiptOPL citation at the pin and check that the line shows what the row claims; then open the upstream citation at the fork pin and check the same. A row is wrong if either side does not match.
3. For every fork, list the commits after the previous pin (`git log <old>..<head>`) and check each feature commit against RiptOPL code. A feature RiptOPL lacks becomes a row; a feature already recorded extends that row; a feature RiptOPL has is noted in the source table.
4. When a fork publishes no code, or the feature exists only in a README, release note, changelog, forum post or pull request, the upstream cell starts with `INFERENCE — rests on …` and names the page.
5. Move rows, never only add: a row whose feature RiptOPL now has becomes `PRESENT` and moves under "Closed gaps"; a duplicate is folded into the older row; a row outside scope is removed and the header says why.
6. Recount statuses from the table rows, not by hand, and add a dated `FACT` sentence to the header for each pass.

Citation formats used by the register:

- RiptOPL: ``FACT — `path:line@<full sha>`; note``
- GitHub forks: ``FACT — [`owner/repo path:line@<full sha>`](https://github.com/owner/repo/blob/<full sha>/path#Lline); note``
- RIPPS2 (GitLab): `https://gitlab.com/akilluminati247/RIPPS2/-/blob/<full sha>/elf/patches/<file>#L<line>`

## Totals

| Status | 2026-11-29 | 2026-12-12 |
| --- | ---: | ---: |
| MISSING | 9 | 119 |
| PARTIAL | 19 | 69 |
| BLOCKED | 3 | 3 |
| INTENTIONAL DIFFERENCE | 60 | 70 |
| PRESENT | 47 | 86 |
| UNKNOWN/UNVERIFIED | 186 | 0 |
| **Total** | 324 | 347 |

## Rows added (27)

| ID | Status | Title |
| --- | --- | --- |
| [RI59](FORK-GAPS.md#gap-RI59) | MISSING | In-game HDD park at power-off and BDM ATA write-cache flush (RIPPS2 b173) |
| [NV5](FORK-GAPS.md#gap-NV5) | MISSING | Unreleased Neutrino fixes after v1.9.0-beta3: network recovery, seek timing, path table, large sectors, streams and the SIO2 lock |
| [OR10](FORK-GAPS.md#gap-OR10) | MISSING | On-console web settings server with phone/PC QR handoff (NULD v1.4) |
| [OR11](FORK-GAPS.md#gap-OR11) | MISSING | ZSO games through Neutrino with IOP-side decompression (NULD v1.4) |
| [OR12](FORK-GAPS.md#gap-OR12) | MISSING | Letter jump in the game list: previous/next letter with L2/R2 (NULD #26) or an A–Z grid (ReNavi) |
| [H19](FORK-GAPS.md#gap-H19) | MISSING | RetroAchievements hardcore compliance proof per game (xeRAbora) |
| [PX38](FORK-GAPS.md#gap-PX38) | MISSING | POPS save states with five screenshot slots (PSXCore) |
| [PX39](FORK-GAPS.md#gap-PX39) | MISSING | In-game PS1 display menu: picture position, width, smoothing, scanlines and saved per title (PSXCore) |
| [RI61](FORK-GAPS.md#gap-RI61) | MISSING | Theme downloader with per-theme install and digest check |
| [RI62](FORK-GAPS.md#gap-RI62) | MISSING | Controller remap from the in-game menu (Pad Emulator) |
| [RI63](FORK-GAPS.md#gap-RI63) | MISSING | Rip the console's own BIOS sounds and menu music to the AUDIO folder |
| [RI64](FORK-GAPS.md#gap-RI64) | MISSING | Picture viewer and text editor in the file browser |
| [B8](FORK-GAPS.md#gap-B8) | MISSING | BIOS, ROM1 and NVM dump to USB |
| [DN3](FORK-GAPS.md#gap-DN3) | MISSING | Theme hover_color for the selected dialog row |
| [DT9](FORK-GAPS.md#gap-DT9) | MISSING | PS tap and hold actions for Bluetooth pads, with pad power-off |
| [CHD1](FORK-GAPS.md#gap-CHD1) | MISSING | PS2 games from CHD v5 images (experimental) |
| [UO1](FORK-GAPS.md#gap-UO1) | MISSING | StaticImage skip key: hide when no game is selected |
| [RG2](FORK-GAPS.md#gap-RG2) | MISSING | Retro GEM Game ID barcode for physical disc launches |
| [RG3](FORK-GAPS.md#gap-RG3) | MISSING | Boot PS2 discs without PS2LOGO for MechaPwn imports and master discs |
| [CD1](FORK-GAPS.md#gap-CD1) | MISSING | Cheat code type 8: 8-bit and 16-bit serial write |
| [WL1](FORK-GAPS.md#gap-WL1) | MISSING | FTP server for moving files to and from the console |
| [H20](FORK-GAPS.md#gap-H20) | PARTIAL | RA exact memory read: optional data-cache write-back before each snapshot (xeRAbora) |
| [CD2](FORK-GAPS.md#gap-CD2) | PARTIAL | Save import and export in .max, .cbs and .zip formats |
| [U4](FORK-GAPS.md#gap-U4) | INTENTIONAL DIFFERENCE | Network compatibility-settings download (official OPL compatupd) |
| [U5](FORK-GAPS.md#gap-U5) | INTENTIONAL DIFFERENCE | Create and format the +OPL partition automatically when it is missing (official OPL) |
| [RI60](FORK-GAPS.md#gap-RI60) | INTENTIONAL DIFFERENCE | Boot loader install and Boot Lock (BIBLE / PS2BBL) from the menu |
| [GD1](FORK-GAPS.md#gap-GD1) | INTENTIONAL DIFFERENCE | UDMA 5 and faster for BDM ATA hard drives |

## Rows removed (4)

| ID | Reason |
| --- | --- |
| LS1 | Launchstation row; Launchstation rows stay out of this register (38b2d3d). |
| LS2 | Launchstation row; Launchstation rows stay out of this register (38b2d3d). |
| LU33 | Duplicate of LU13 (same nhddl-luna PS1 card store); folded into LU13 (210933b). |
| DT5 | Duplicate of DT3 (same OPL-DS4RTBT controller screen); folded into DT3 (210933b). |

## Status changes on rows that already had a status (10)

| ID | Was | Now | Reason |
| --- | --- | --- | --- |
| [NV4](FORK-GAPS.md#gap-NV4) | MISSING | PRESENT | Standard kits now take the newest published Neutrino archive; v1.9.0-beta3 contains the segment fix (a883614). |
| [H18](FORK-GAPS.md#gap-H18) | MISSING | PRESENT | Ported in #588 (b999dacb): in-game PADEMU network pad and the menu pad, behind the experimental network gamepad setting. |
| [NV3](FORK-GAPS.md#gap-NV3) | PARTIAL | PRESENT | v1.9.0-beta3 ships the NFS module configuration and standard kits take that release. |
| [RI36](FORK-GAPS.md#gap-RI36) | PARTIAL | PRESENT | OPL Manager art names are tried as aliases and the directory index keeps the device letter case (src/gfx/textures.cpp:1240). |
| [RI58](FORK-GAPS.md#gap-RI58) | PARTIAL | MISSING | Row had misread the RIPPS2 patch name; the feature is paced, unbuffered MMCE music reads, which RiptOPL lacks (src/core/bgm.cpp:566). |
| [MP1](FORK-GAPS.md#gap-MP1) | INTENTIONAL DIFFERENCE | PARTIAL | RiptOPL takes Xbox One/Series pads over USB but not Xbox 360 pads (modules/pademu/ds34usb.h:13). |
| [MP2](FORK-GAPS.md#gap-MP2) | INTENTIONAL DIFFERENCE | PARTIAL | RiptOPL takes one generic HID pad by its IDs and has no general HID report parser (modules/pademu/ds34usb.h:12). |
| [BL1](FORK-GAPS.md#gap-BL1) | INTENTIONAL DIFFERENCE | MISSING | RiptOPL keeps one favourites.bin with no choice of store (src/sources/favsupport.cpp:65). |
| [S1](FORK-GAPS.md#gap-S1) | INTENTIONAL DIFFERENCE | PRESENT | The in-game ATA driver already waits for BUSY then DRDY (modules/iopcore/cdvdman/atad.c:249). |
| [K1](FORK-GAPS.md#gap-K1) | INTENTIONAL DIFFERENCE | PARTIAL | Debug builds save the diagnostics ring as DIAG.TXT, which can land on BDM; no full log stream (src/core/diagsave.cpp:202). |

Closed (moved to `PRESENT`): NV3, NV4, H18, RI36, S1.

## UNKNOWN/UNVERIFIED rows resolved (184)

Every UNKNOWN row was settled from code or, where the fork publishes none, tagged INFERENCE with its page. The other two UNKNOWN rows, DT5 and LU33, were folded into DT3 and LU13 (see "Rows removed").

- **MISSING (89):** B2, B3, B4, B5, B6, B7, CO1, CO7, DB1, DB2, DL1, DN1, DT1, DT2, DT3, DT4, DT7, LU10, LU11, LU13, LU2, LU27, LU34, LU5, LU8, LU9, M1, NV1, O10, O11, O13, O6, O9, P2, P4, P7, PX1, PX10, PX11, PX12, PX13, PX14, PX19, PX2, PX20, PX21, PX23, PX24, PX25, PX26, PX27, PX29, PX3, PX30, PX31, PX32, PX33, PX34, PX35, PX36, PX37, PX4, PX5, PX6, PX7, PX8, PX9, R1, RI14, RI26, RI27, RI28, RI29, RI40, RI42, RI43, RI50, RI51, RI7, RI8, RR1, T10, T2, T4, T6, T8, T9, TV3, TV8
- **PARTIAL (48):** CO2, DL2, DN2, DT8, E1, JUMP1, JUMP2, LU20, LU21, LU24, LU25, LU26, LU28, LU29, LU35, LU37, LU4, LU40, LU41, LU42, LU43, LU44, LU6, N1, O2, O4, O7, OF1, OR7, OR9, P6, RI11, RI13, RI2, RI25, RI34, RI41, RI46, RI5, T11, T12, T5, T7, TV1, TV2, TV4, TV9, W3
- **INTENTIONAL DIFFERENCE (13):** BL2, LU36, OH1, OH10, OH11, OH12, OH2, OH3, OH4, OH5, PX22, W6, YA-13
- **PRESENT (34):** B1, DT6, H14, LU7, NV2, O3, O8, P1, P5, PX15, RI30, RI39, T1, T3, TV10, TV7, W1, W2, YA-01, YA-02, YA-03, YA-04, YA-05, YA-07, YA-08, YA-09, YA-10, YA-12, YA-14, YA-21, YA-22, YA-23, YA-24, YA-25

## Retitled rows

| ID | Old title | New title |
| --- | --- | --- |
| [RI58](FORK-GAPS.md#gap-RI58) | MMCE music-files category and integrated playback workflow | Paced, unbuffered MMCE reads for menu music |
| [LU13](FORK-GAPS.md#gap-LU13) | Named PS1 VMC pairs, import/export, backup and recovery | Named PS1 VMC pairs, shared-card auto-creation, import/export, backup and recovery |
| [DT3](FORK-GAPS.md#gap-DT3) | Four-pad menu status and controller setup/test screens | Four-pad menu status, battery/type and per-pad disconnect, and controller setup/test screens |
| [RI41](FORK-GAPS.md#gap-RI41) | On-console ART archive creation and selectable art packs | On-console ART Pack creation and removal |

## Evidence corrected without a status change

- **RiptOPL notes:** 25 rows whose note only said "current manual source inspection" now name a line and what it shows: OR3, OR4, OR6, TV6, RI31, RI32, RI33, RI47, CO3, CO4, CO5, CO6, LU16, LU17, LU18, LU19, LU22, LU31, LU32, LU38, CF1, CF2, U1, H11, YA-19.
- **Upstream locators:** 34 RIPPS2 rows now cite the patch line that carries the feature, not a file header. 14 other rows had weak locators replaced: DL1, T2, T6, T10, PX31, PX35, OR4, OR6, K1, LU14, LU43, YA-20, O1, DT6.
- **Claim did not match evidence:** P3, RI50 and N2.
- **README or page evidence replaced with code:** CA2, LC1, UF1, MA1, MA2 and PX15; 8 more earlier in the day (CO1, CO2, CO7, CA7, MP1, MP2, O14, O15). X1 is now tagged INFERENCE because E2OPL ships binaries only.
- **Re-pinned:** 105 upstream citations moved to the six new fork heads above; each moved line was matched by its text.
- **NV5:** now lists the 18 unreleased Neutrino commits after v1.9.0-beta3 (network recovery, seek timing, path table, large sectors, streams, SIO2 lock).
- **Priorities:** H18 was taken off the list after it closed; ranks were renumbered.

## Not verifiable from code

- **Closed-source forks:** P7, TV3, TV8, M1 and R1 rest on the forks' READMEs or release pages.
- **xeRAbora release-note rows:** H4–H10, H12 and H15. The repository is public, but these rows were not traced to its code.
- **YAOPL changelog rows:** YA-06, YA-11 and YA-13. No matching code line was found at `6955d0b`; YA-11 was withdrawn upstream.
- **Official OPL pull requests:** U6 (#1736) and U9 (#1675).
- **Unreachable sources:** PSUManager's host, and the ps2-home.com and psx-place.com forum pages, refused the audit environment.

## Next steps

1. Before the next pass, compare each source pin with its current head (`git ls-remote <repo> <branch>`) and re-read only the moved sources commit by commit.
2. Trace the xeRAbora rows H4–H10, H12 and H15 to code, which would remove most of the remaining INFERENCE upstream cells.
3. Watch for a Neutrino release that contains the NV5 commits; when standard kits take it, NV5 can move toward PRESENT.
4. Work the priorities in the register (RI59 first); each needs a PS2 hardware result before any row can claim tested behaviour.
5. `docs/README.md` still names `FORK-GAP-STATUS-2026-11-01.md` as the current comparison; point it at `FORK-GAPS.md` when this PR merges.

## Machine-readable summary

```json
{
  "date": "2026-12-12",
  "riptopl_pin": "17957e31fa126fc1b6bb7c9c8468ca30d24499cf",
  "previous_register_commit": "2245ca9",
  "totals_before": {
    "MISSING": 9,
    "PARTIAL": 19,
    "BLOCKED": 3,
    "INTENTIONAL DIFFERENCE": 60,
    "PRESENT": 47,
    "UNKNOWN/UNVERIFIED": 186
  },
  "totals_after": {
    "MISSING": 119,
    "PARTIAL": 69,
    "BLOCKED": 3,
    "INTENTIONAL DIFFERENCE": 70,
    "PRESENT": 86,
    "UNKNOWN/UNVERIFIED": 0
  },
  "added": [
    "RI59",
    "NV5",
    "OR10",
    "OR11",
    "OR12",
    "H19",
    "PX38",
    "PX39",
    "RI61",
    "RI62",
    "RI63",
    "RI64",
    "B8",
    "DN3",
    "DT9",
    "CHD1",
    "UO1",
    "RG2",
    "RG3",
    "CD1",
    "WL1",
    "H20",
    "CD2",
    "U4",
    "U5",
    "RI60",
    "GD1"
  ],
  "removed": [
    "LS1",
    "LS2",
    "LU33",
    "DT5"
  ],
  "status_changes": [
    {
      "id": "NV4",
      "was": "MISSING",
      "now": "PRESENT"
    },
    {
      "id": "H18",
      "was": "MISSING",
      "now": "PRESENT"
    },
    {
      "id": "NV3",
      "was": "PARTIAL",
      "now": "PRESENT"
    },
    {
      "id": "RI36",
      "was": "PARTIAL",
      "now": "PRESENT"
    },
    {
      "id": "RI58",
      "was": "PARTIAL",
      "now": "MISSING"
    },
    {
      "id": "MP1",
      "was": "INTENTIONAL DIFFERENCE",
      "now": "PARTIAL"
    },
    {
      "id": "MP2",
      "was": "INTENTIONAL DIFFERENCE",
      "now": "PARTIAL"
    },
    {
      "id": "BL1",
      "was": "INTENTIONAL DIFFERENCE",
      "now": "MISSING"
    },
    {
      "id": "S1",
      "was": "INTENTIONAL DIFFERENCE",
      "now": "PRESENT"
    },
    {
      "id": "K1",
      "was": "INTENTIONAL DIFFERENCE",
      "now": "PARTIAL"
    }
  ],
  "unknown_resolved": {
    "PRESENT": [
      "B1",
      "DT6",
      "H14",
      "LU7",
      "NV2",
      "O3",
      "O8",
      "P1",
      "P5",
      "PX15",
      "RI30",
      "RI39",
      "T1",
      "T3",
      "TV10",
      "TV7",
      "W1",
      "W2",
      "YA-01",
      "YA-02",
      "YA-03",
      "YA-04",
      "YA-05",
      "YA-07",
      "YA-08",
      "YA-09",
      "YA-10",
      "YA-12",
      "YA-14",
      "YA-21",
      "YA-22",
      "YA-23",
      "YA-24",
      "YA-25"
    ],
    "MISSING": [
      "B2",
      "B3",
      "B4",
      "B5",
      "B6",
      "B7",
      "CO1",
      "CO7",
      "DB1",
      "DB2",
      "DL1",
      "DN1",
      "DT1",
      "DT2",
      "DT3",
      "DT4",
      "DT7",
      "LU10",
      "LU11",
      "LU13",
      "LU2",
      "LU27",
      "LU34",
      "LU5",
      "LU8",
      "LU9",
      "M1",
      "NV1",
      "O10",
      "O11",
      "O13",
      "O6",
      "O9",
      "P2",
      "P4",
      "P7",
      "PX1",
      "PX10",
      "PX11",
      "PX12",
      "PX13",
      "PX14",
      "PX19",
      "PX2",
      "PX20",
      "PX21",
      "PX23",
      "PX24",
      "PX25",
      "PX26",
      "PX27",
      "PX29",
      "PX3",
      "PX30",
      "PX31",
      "PX32",
      "PX33",
      "PX34",
      "PX35",
      "PX36",
      "PX37",
      "PX4",
      "PX5",
      "PX6",
      "PX7",
      "PX8",
      "PX9",
      "R1",
      "RI14",
      "RI26",
      "RI27",
      "RI28",
      "RI29",
      "RI40",
      "RI42",
      "RI43",
      "RI50",
      "RI51",
      "RI7",
      "RI8",
      "RR1",
      "T10",
      "T2",
      "T4",
      "T6",
      "T8",
      "T9",
      "TV3",
      "TV8"
    ],
    "PARTIAL": [
      "CO2",
      "DL2",
      "DN2",
      "DT8",
      "E1",
      "JUMP1",
      "JUMP2",
      "LU20",
      "LU21",
      "LU24",
      "LU25",
      "LU26",
      "LU28",
      "LU29",
      "LU35",
      "LU37",
      "LU4",
      "LU40",
      "LU41",
      "LU42",
      "LU43",
      "LU44",
      "LU6",
      "N1",
      "O2",
      "O4",
      "O7",
      "OF1",
      "OR7",
      "OR9",
      "P6",
      "RI11",
      "RI13",
      "RI2",
      "RI25",
      "RI34",
      "RI41",
      "RI46",
      "RI5",
      "T11",
      "T12",
      "T5",
      "T7",
      "TV1",
      "TV2",
      "TV4",
      "TV9",
      "W3"
    ],
    "INTENTIONAL DIFFERENCE": [
      "BL2",
      "LU36",
      "OH1",
      "OH10",
      "OH11",
      "OH12",
      "OH2",
      "OH3",
      "OH4",
      "OH5",
      "PX22",
      "W6",
      "YA-13"
    ]
  },
  "retitled": [
    "RI58",
    "LU13",
    "DT3",
    "RI41"
  ],
  "page_evidence_rows": [
    "P7",
    "TV3",
    "TV8",
    "M1",
    "R1",
    "H4",
    "H5",
    "H6",
    "H7",
    "H8",
    "H9",
    "H10",
    "H12",
    "H15",
    "YA-06",
    "YA-11",
    "YA-13",
    "U6",
    "U9"
  ],
  "unreachable": [
    "PSUManager host",
    "ps2-home.com forum pages",
    "psx-place.com forum pages"
  ],
  "moved_fork_pins": {
    "dnunezx/PSXCore": "8f0f65255ba2ad575c5acf31471dbc1cf72b4cc6",
    "dnunezx/nhddl-luna@luna": "c5ab17cc763c6978cf35443bab943f44bbe1ccc1",
    "ps2max32/neutrino": "6cf3f3acfa74dd7b4d2ac43484bd1ffbe28c6ba5",
    "dnunezx/LUNA": "9a06e55b6e26c21606b8989d5d36a9cb39df95f8",
    "CosmicScale/PSBBN-Definitive-Project": "41d88e520ad648a89617e83a288ad7b48ac6f6b6",
    "GeekRhapsody/OdysseyLauncher": "49de4cf09fb2cffa07be8c3c7edbfa0242943a79"
  }
}
```
