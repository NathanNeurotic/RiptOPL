# PR 857 handoff

The implementation is in `cf7666e173089487d488d35f200bf87867fd38dd` on the PR head branch `claude/blissful-swanson-3ae2a9`. Keep PR 857 open and unmerged until the remaining review and console checks are complete.

## Changes

- BDM lookahead captures the device root when queued. The TAR reader checks the source and holds the TAR semaphore through lookup and read. Deferred entries retain the source root for retry.
- Overlapping settings saves merge their type masks for a follow-up callback. Per-game saves clone the target under the menu lock before writing it.
- The queue source checks and host TAR test cover the new paths.

## Verification

`python .github/scripts/test_art_queue_order.py` and `python .github/scripts/test_config_save_integrity.py` passed. `tests/host/run.sh` passed all 18 host suites under WSL, including the same-device TAR read and foreign-device rejection. The LLVM build completed through `PS2PACK` with version `v1.2.0-Beta-5186-cf7666e`.

The packed ELF is at `build/pr857-fixed/bin/riptopl-packed.elf` in the worktree used for this handoff. SHA-256 `CB882B9E8F2BAFF789F2624F8E7FAF4558B1D222524D0BAAEEA99DA22D24D6C8`. Build outputs and generated `asm/` are local and excluded from the source commit. Rebuild from the PR head using `python3 tools/assets.py version` followed by `python3 tools/build.py --toolchain llvm --out-dir build/pr857-fixed` in the configured PS2 build environment.

## Remaining work

Check the current PR review threads and CI for the new head. Independently assess any new findings before making further changes. The host tests and LLVM build do not establish physical-console performance or save behavior. Test art lookahead on the same BDM device with TAR enabled, including a foreign archive and an invalidation during loading. Verify a per-game save and an overlapping global settings save on the intended device, then reload the settings. Record the device, version, and observed result. Keep the PR unmerged pending that evidence and owner approval.
