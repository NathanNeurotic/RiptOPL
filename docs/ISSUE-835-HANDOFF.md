# Issue 835 selective-port handoff

## Starting points

- Rollback baseline: `a5b9c2e73d51e730e5778fc118c37bda3054957c`
- Preserved reference patch SHA-256: `D0BEFE0FFBD7D0C21DCDBEE39D650FE6BEE29979EA2FB073B6472CE890D11D48`
- This branch: `issue835-safe-art-performance`

The original experimental worktree remains preserved separately. Do not replace it or apply the complete patch wholesale to a launchable branch.

## Magenta-screen finding

The diagnostic watchdog is the only source of the magenta frame. Its `screen(0xFF, 0x00, 0xFF)` path is compiled only for `__OPLDIAG`, and the ordinary `menuWatchLaunchBegin`/`menuWatchLaunchEnd` declarations are no-ops in release builds.

The deterministic unsafe change in the preserved patch is the new failure handling after `sysLoadELFKeepIOP` in `src/platform/sysneutrino.cpp` and `src/platform/system.cpp`. The patch calls `exit(0)` after a negative handoff result. Those callers have already torn down OPL with `deinitEx`, and the diagnostic frame has already been painted. A failed child-loader handoff therefore terminates the parent while leaving the colored diagnostic frame visible. The baseline logged the failure and returned. This explains the permanent red/pink/magenta symptom when the handoff fails.

This finding identifies the regression in failure handling. It does not prove why the child loader returned a negative result on the affected hardware. That underlying refusal still needs the launch diagnostic log or a console reproduction. The selective branch contains no `exit(0)` change, no launch teardown change, and no configuration cache.

## Ported change

`src/gfx/texcache.cpp` bounds speculative lookahead admission to four in-flight requests (`ART_LOOKAHEAD_MAX_INFLIGHT = 4`) or two spare cache slots (`inFlight >= cache->count_ - 2`), whichever is reached first. A refused lookahead resets `*cacheId = -1`, leaves the slot unclaimed, and retries on a later frame. Visible and other foreground requests retain the existing admission path. This is the smallest self-contained performance change from the preserved patch that limits speculative work without changing ownership, launch sequencing, device teardown, or configuration lifetime.

## Deliberately excluded

- The 24-entry CFG cache and list invalidation changes in `menusys.cpp` and `opl.cpp`
- Broad Lane-4 coverflow/grid/theme lookahead changes
- ArtIndex pending-directory scheduling and worker cancellation changes
- Diagnostic watchdog lifecycle changes and launch markers
- `exit(0)` additions in all keep-IOP launch routes
- RetroAchievements network-pad teardown

These changes either alter launch or teardown state, add pointer-lifetime obligations, or combine several unmeasured scheduling changes. Evaluate them one at a time after a control reproduction and a measured performance target exist.

## Evidence collected

- Exact preserved patch audited in a disposable worktree from `a5b9c2e73`; all nine focused host scripts added by that patch passed there, confirming the regression is behavioral or lifecycle-related rather than a compile failure.
- On `issue835-safe-art-performance`:
  - LLVM build (`python tools/build.py --toolchain llvm --out-dir build/issue835-safe-llvm`) succeeded:
    - `riptopl.elf`: 4,920,020 bytes (SHA-256 `4220DA11A98F2E4565C3A5F941A2F316BBBB01E2AAFFB05914F81757E42AFB7F`)
    - `riptopl-packed.elf`: 2,005,600 bytes (SHA-256 `6BD9EA04B5540371CC0EF353F5197BFE8F3FE0F917B5F04F30CD3882EE2696C0`)
  - `python tools/check_irx_addresses.py build/issue835-safe-llvm` passed (342 IOP modules, 56,448 address pairs checked, 0 outside their module).
  - `python tools/analyze_coupling.py --check` passed.
  - WSL `sh tests/host/run.sh` passed all 18 suites.
  - WSL focused cache and art scripts passed with ASan/UBSan enabled: `test_cache_allocation.py`, `test_cache_rehome.py`, `test_hires_texture_ownership.py`, `test_ps1_retrogem_metadata.py`, `test_udpfs_art.py`, and `test_art_queue_order.py`.
- No emulator, recording, or physical-PS2 launch validation has been performed yet.

## Next steps

1. Start from this branch or its PR head, never from the preserved experimental worktree.
2. Reproduce the child-loader refusal with launch diagnostics before changing handoff code.
3. Keep the current one-file lookahead cap isolated while comparing navigation latency and launch latency.
4. If another candidate change is evaluated, port one file or one invariant at a time and add a control check before combining changes.
5. Do not restore the `exit(0)` failure handling unless a tested replacement guarantees a valid post-`deinitEx` state.
