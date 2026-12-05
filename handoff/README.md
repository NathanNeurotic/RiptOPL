# Audit evidence handoff

Start with [PR #692 and its current-source triage](https://github.com/NathanNeurotic/RiptOPL/pull/692). This branch is archival evidence and navigation, not a buildable checkout or a branch to merge into mainline.

## Inventory

| Corpus | Numbered records | Source index |
| --- | ---: | --- |
| #427 Gemini | 63 (46 local, 17 cross-repo) | [findings-427.jsonl](findings-427.jsonl) |
| #428 original | 1,200 | [findings-428-old.jsonl](findings-428-old.jsonl) |
| #428 blind redo | 885 | [findings-428-redo.jsonl](findings-428-redo.jsonl) |
| #435 baseline | 164 | [findings-435-baseline.jsonl](findings-435-baseline.jsonl) |
| #435 continuation | 160 | [findings-435-continuation.jsonl](findings-435-continuation.jsonl) |
| #445 provisional | 542 (21 historically verified, 521 unverified) | [findings-445.jsonl](findings-445.jsonl) |
| Total | 3,014 | Source-qualified records, not unique current defects |

All 776 original files (19,589,442 logical bytes) are preserved under their original paths and tree hashes. [ARCHIVE-MANIFEST.json](../ARCHIVE-MANIFEST.json) lists each original file, mode, size, hash and provenance. The original four commits are parents of the initial archival commit. Preserve this archive and the source PR discussion history.

Each JSONL record has the source-qualified key, original commit, path, line, historical status, current disposition, link(s) to the initial AT register where known, and original numbered index row or heading. Raw reports, corrections, supplements, rejected candidates, execution evidence, incomplete checkpoints and coverage manifests remain in their complete original subtrees. The index does not rewrite their scope.

[historical-relationships.jsonl](historical-relationships.jsonl) holds 1,045 ID-bearing relationship/adjudication/context rows from the available RiptOPL, cross-repo and final comparison files. [historical-full-match-candidates.jsonl](historical-full-match-candidates.jsonl) identifies 125 explicit two-ID historical MATCH pairs. These are leads, not authorization to implement or declarations of current validity. Partial matches and compound headings retain separate scopes; do not deduplicate by title alone.

## Consolidated navigation queue

[work-queue.jsonl](work-queue.jsonl) assigns all 3,014 source-qualified records exactly once to 2,889 historical work units. It groups the 125 explicit direct-match edges into 103 multi-record units; the other 2,786 units remain individual source records. Groups can have more than two records because multiple direct-match edges may share a record. These are navigation units, **not** a verified count of distinct present-day bugs. Partial, compound, unmatched and unverified records remain traceable and are not silently merged. Each unit carries source keys, historical statuses and any initial AT links. Use the six source indexes and relationship ledger to recover exact evidence and adjudicate remaining overlaps.

## Gate for the next implementing agent

1. Start from a fresh `rebuild/main` pin, not this archival branch. Read PR #692's current-source register first and preserve its AT IDs. Keep the fork-gap register (#586), CDVDMAN break handling (#268) and IGR test/supersession work (#431/#375) separate.
2. Use the consolidated work queue as the initial traversal order. Work through RiptOPL and applicable cross-repository records first. Use the source-qualified keys and the original correction ledgers as the authoritative historical record. Resolve explicit MATCH leads by mechanism; retain all aliases and split compound headings into individually traceable subfindings. Historical withdrawal or refutation is not evidence that a different mechanism is fixed.
3. Verify current source, issue/PR overlap, applicable build flavors, host tests and hardware needs for each mechanism. Keep dispositions distinct: OPEN, DESIGN, RESOLVED, EXCLUDED, DEFERRED, UNKNOWN and UNVERIFIED. For Claude only the first 21 historically verified claims are eligible for ordinary revalidation; independently verify any of the remaining 521 before accepting. Do not count them as confirmed bugs.
4. Prioritize data integrity, memory safety, game/device compatibility and launch correctness over cleanup. Avoid changing supported legacy behavior, interfaces, storage formats, or existing hardware workarounds for speculative simplification. Use focused implementation PRs and regression tests; separate source evidence, host verification, CI and real PS2 results.
5. Continue updating the canonical register, preserving every source-qualified alias and each linked subfinding. Record evidence and specific residual scope for partial matches and already-fixed findings. Do not merge the archive branch into mainline. Keep the original audit branches and PRs unless the owner explicitly approves retirement after reviewing the manifest.

## Known limitations

- This is lossless preservation and indexing of the four RiptOPL audit PRs, **not** completion of every historical audit or current-source revalidation of all 3,014 records.
- #428's final comparison references detailed comparison reports for Launchstation, POPSLoader, SMS and PS2-Servers which were not delivered in #428 itself. The two all-repository master indexes, RiptOPL and cross-repo reports, available evidence and final aggregate comparison are preserved. Recover missing reports from the respective projects if needed; do not invent their contents.
- Historical relationship rows may mention abbreviated or contextual IDs; unresolved tokens are preserved with the source text. Scope corrections in the original ledgers override original claims.
- #435 remains a partial audit. Its 160 continuation findings are additional to its 164 baseline findings. #445 remains incomplete; provisional identifiers can change in later audits.
- No runtime edits, builds, host harness reruns or PS2 hardware validation were made by this archival work.

Run `python3 handoff/verify.py` in a checkout of this archive branch to verify the preserved subtree hashes, manifest file identities, record counts, source row text and the two-ID match references. Do not run the repository's build scripts here.
