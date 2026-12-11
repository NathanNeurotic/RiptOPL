# Independent audit prompt: Neutrino compatibility and archive tracking

You are performing an independent review of the RiptOPL pull request that changes the Neutrino compatibility-mode mapping and the Neutrino Watch workflow.

Do not treat the PR description, comments, previous assistant analysis, or this prompt's claims as proof. Re-fetch the PR diff, base branch, current upstream Neutrino sources/releases, and relevant RiptOPL code. Verify each claim independently. The repository target is NathanNeurotic/RiptOPL, base branch rebuild/main.

## Execution environment

- Perform this review in ChatGPT chat mode using the connected GitHub app. Do not require Work mode or assume a local checkout is available.
- Read the PR, base branch and head branch directly from GitHub. Fetch exact file contents at both refs and inspect commit diffs. If the connector does not expose a PR-wide diff, reconstruct the relevant diff from the base/head file contents and commit history; do not claim to have reviewed material you could not access.
- Use GitHub Actions run/job status and logs as the evidence for CI. Do not infer test results from workflow definitions.
- If a GitHub operation is unavailable, state exactly what could not be inspected and use a read-only alternative where possible.

## Objectives

1. Ensure the Compatibility UI only enables modes that the selected core actually implements.
2. Ensure the Neutrino launch path never forwards NOP or OPL-only compatibility flags.
3. Preserve OPL behavior, including its Mode 9 seek delay and title defaults.
4. Ensure Neutrino's global drive-timing work is not incorrectly represented as a Neutrino Mode 9.
5. Ensure Neutrino Watch detects a replaced archive even when its version and asset filename do not change.
6. Confirm the PR does not claim to bundle an upstream binary that has not actually been published and selected.

## Upstream facts to re-verify

- Inspect ps2max32/neutrino's compat.toml at the currently selected published release and current master. Do not assume the published beta and master are identical.
- Inspect ee/loader/src/main.c's command-line compatibility parser: each `-gc` digit loads the matching `MODE<n>` entry from `compat.toml`. A NOP table entry therefore makes that digit a no-op even if older README text still lists its historical name for MODE2 or MODE5.
- Neutrino 1.9.0-beta3 marks MODE1, MODE2 and MODE5 NOP. Its release notes state that MODE2 and MODE5 were removed as active compatibility flags.
- Neutrino MODE3 is the syscall-unhook behavior; MODE7 is the IOP buffer-overrun fix; MODE0 is FAST_READ.
- Neutrino MODE9 is currently a NOP placeholder. It is not RiptOPL's Mode 9.
- Upstream PR #262 (ps2max32/neutrino#262) adds a global CDVDMAN model for real-drive read speed, seek time and read-ahead. Verify its merge commit and whether any currently published archive contains it. It is not a per-game -gc=9 flag.
- The currently published RiptOPL rolling release and its BUILD-MANIFEST.json are the source of truth for what the standard kit actually bundles. The manifest records neutrino_archive.filename and neutrino_archive.sha256.

## Compatibility mapping to verify

| RiptOPL mode | OPL core | Neutrino core |
|---|---|---|
| 1 Accurate Reads | Supported | NOP; disabled and not forwarded |
| 2 Synchronous Reads | Supported | NOP; disabled and not forwarded |
| 3 Unhook Syscalls | Supported | Supported; forwarded as -gc=3 |
| 4 Skip Videos | Supported | No equivalent; disabled |
| 5 Emulate DVD-DL | Supported | NOP; disabled and not forwarded |
| 6 Disable IGR | Supported | No equivalent; disabled |
| 7 Fix IOP Buffer Overrun | Not an OPL mode | Neutrino-only; -gc=7 |
| 8 Slow Reads | Supported | OPL-only; disabled |
| 9 Seek Delay | Supported | OPL-only; Neutrino MODE9 is NOP |
| 10 Fast Reads | Not an OPL mode | Neutrino-only; -gc=0 / MODE0 |

Confirm the mapping against actual source/configuration, not only names or comments. Check whether any new upstream release changes it; if so, report the mismatch rather than silently assuming this table remains valid.

## Code review checklist

### UI and persisted settings

- Confirm Modes 1, 2 and 5 are greyed when Neutrino is selected.
- Confirm Modes 4, 6, 8 and 9 remain OPL-only.
- Confirm Modes 7 and 10 remain Neutrino-only and Mode 3 remains available to both cores.
- Confirm changing Loader Core re-evaluates enabled state on every dialog update.
- Confirm disabling a row does not clear or rewrite its saved CFG bit. Switching back to OPL must preserve the user's previous OPL selections.
- Check global defaults, per-game defaults, and saved explicit $Compatibility values. In particular, verify the PES2 and Shadow Hearts Mode 1 defaults and Fatal Fury Mode 6 default are OPL-scoped, not cross-core.

### Launch argument conversion

- Compile or otherwise exercise the real convertCompatmaskToModes implementation.
- Verify Mode 10 is emitted first as digit 0, followed by Mode 3 and Mode 7 when selected.
- Verify only supported Neutrino flags are emitted: 0, 3 and 7.
- Verify legacy saved Mode 1/2/5 bits, OPL-only modes 4/6/8/9, and unsupported-only masks produce no corresponding digits.
- Verify an unsupported-only mask does not emit an empty -gc argument.
- Verify short output buffers remain NUL-terminated and do not overflow.
- Verify Mode 9 is never translated into Neutrino MODE9.
- Verify Mode 10 / MODE0 FAST_READ bypasses the new global timing model in upstream builds that contain PR #262, and that the docs do not imply older bundled builds already contain that model.

### OPL behavior

- Confirm OPL Mode 1 and Mode 8 still configure Accurate Reads and Slow Reads exactly as before.
- Confirm OPL Mode 9 still applies the 100 ms delay only when a read begins more than 32 sectors from the previous read's end.
- Confirm the Tales of the Abyss startup ID remains in the OPL seek-delay title list and the default is not accidentally applied to Neutrino.
- Check that the changes do not alter OPL launch behavior or persisted compatibility bits.

### Neutrino archive watcher and packaging

- Inspect .github/scripts/neutrino_release.sh. Confirm it returns the upstream tag, asset filename and GitHub SHA-256, and that the packaging path verifies downloaded bytes against that digest.
- Inspect tools/package_edition.py. Confirm the rolling BUILD-MANIFEST.json records the exact input archive filename and SHA-256.
- Confirm Neutrino Watch downloads BUILD-MANIFEST.json from the rolling release and compares both filename and digest with upstream metadata.
- Confirm same filename + changed digest triggers a rebuild.
- Confirm changed filename + same digest triggers a rebuild.
- Confirm identical filename + identical digest does not trigger a rebuild.
- Confirm malformed/missing digests or a missing rolling manifest fail closed and never dispatch a package from unverified data.
- Confirm a transient failure to read upstream metadata does not cause a rebuild loop.
- Confirm the workflow retains the required actions:write permission and dispatches rolling-release.yml on rebuild/main.
- Confirm the watcher does not claim that a merged upstream master commit is bundled before a published archive containing it is selected.
- Confirm the NULD/RetroAchievements runtime and orbit-neutrino-watch.yml are untouched.

## Tests and CI

Run and report the actual result of:

- python3 .github/scripts/test_neutrino_compat_modes.py
- python3 .github/scripts/test_accurate_read_rate.py
- python3 .github/scripts/test_neutrino_watch_digest.py
- The full build-flavours host-test job.
- The PR's GCC and LLVM/build checks and all other required CI checks.

Do not infer that a test passed because it is listed in the workflow. If a test cannot be run, say so and identify the missing evidence.

## Review constraints

- Look for stale comments, docs that still say Modes 1/2/3/5 map to -gc, contradictory mode tables, and any accidental reference to a Neutrino Mode 9.
- Look for shell quoting, path handling, stale manifest files, race conditions, duplicate dispatches, missing permissions and failure paths.
- Check that the change is limited to this compatibility and watcher task. Identify unrelated or unnecessary changes.
- Prefer the smallest correction that closes a verified issue. Do not broaden the feature or add speculative compatibility modes.
- This is an audit-only task. Do not edit files, create commits, push, merge, change branch protection, or dispatch workflows. Report exact proposed minimal fixes and wait for explicit authorization before implementing anything.
- Do not add AI/tool attribution or co-author trailers.

## Required audit report

Return:

1. A concise statement of what was independently verified.
2. Findings ranked by severity, each with file and line references and a concrete explanation.
3. Tests actually run and their results; separately list tests not run.
4. Any remaining uncertainty, especially whether the currently published Neutrino archive contains upstream PR #262.
5. A clear recommendation: merge-ready, or changes required.

If no actionable findings remain, say so explicitly. Do not invent concerns to make the review appear thorough.
