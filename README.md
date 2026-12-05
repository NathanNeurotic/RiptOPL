# Historical audit evidence archive

This is an archive-only branch, not a buildable RiptOPL checkout and not a branch to merge into mainline. The four original audit directories are stored using their exact Git tree objects; paths, modes, blob identities and contents are preserved without rewriting. Their original audit commits are retained as parents of the archival commit. Original PRs retain discussion history.

The maintained triage and handoff are in [PR #692](https://github.com/NathanNeurotic/RiptOPL/pull/692). Historical claims (including withdrawn, incomplete and unverified claims) are retained for provenance, not accepted as current defects. See the original correction ledgers and coverage manifests.

| Original PR | Root | Files | Git tree |
|---|---|---:|---|
| [#427](https://github.com/NathanNeurotic/RiptOPL/pull/427) | `audit/` | 3 | `ed8da257fb9dd04578771e8723dbacf3cf87487c` |
| [#428](https://github.com/NathanNeurotic/RiptOPL/pull/428) | `audit-2026-11/` | 375 | `e213856d1953705b52906735fe44a985bab3a2c5` |
| [#435](https://github.com/NathanNeurotic/RiptOPL/pull/435) | `Codex-audit/` | 45 | `1e20b920f3bb502c1acf480800d164694f4ff675` |
| [#445](https://github.com/NathanNeurotic/RiptOPL/pull/445) | `Claude-audit/` | 353 | `f52352255dc5d912a633239f58c91590a4eb4fbe` |

Total: 776 original files, 19589442 bytes of Git blob payloads (logical file sizes, not repository storage size). `ARCHIVE-MANIFEST.json` lists every original path, mode, blob SHA, byte size and source commit. No original report content has been edited. Do not delete this archive branch when retiring the original PRs.

## Navigation for the next agent

Read [handoff/README.md](handoff/README.md) first. It links all six numbered-record indexes (3,014 total), the comparison relationship ledger, the 125 direct historical MATCH candidates, and the reproducible archive verification script. The maintained triage register is in [PR #692](https://github.com/NathanNeurotic/RiptOPL/pull/692).
