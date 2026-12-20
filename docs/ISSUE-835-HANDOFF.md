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

## Hardware video findings (first ELF pass, `c3fdfd317`)

Testing the first single-file `texcache.cpp` build on physical PS2 hardware showed improved but still insufficient artwork loading under aggressive Grid (7x2) stress navigation, plus a black-screen hang launching `NFS Most Wanted Black` from MX4SIO:

- **Art bottlenecks observed in the HUD**:
  - `thmCanWarmArt()` still returned `false` whenever `cacheHasPendingArt()` was true, preventing `texcache.cpp`'s four-request lookahead cap from pipelining.
  - Grid view leaving-page cells (`steps < 0`) still called `getGameImageTexture()` and `thmDrawDiscDecorator()`, and `selBack` was queued at priority 1, driving `Q` to 34-48 and `X` from 43 to 974 during rapid page turns.
  - `thmDrawDiscDecorator()` queued uncached 64x64 `ICO` reads on every visible cell while front covers were still loading.
  - On MX4SIO (`mass*:`), `ArtIndex` waited for a 571 ms directory-walking miss before starting and only pumped when `gArtQ.queued() == 0`, stalling `D` at 345 for ~5 s (`png2399`, `2733ms`).
  - Passing over PS1 `LEGO ISLAND 2` on MX4SIO triggered `IO_CUSTOM_SIMPLEACTION` (`IO1/0`) immediately with no settle delay via `needsVcdDisplayId`, contending on the single-channel SIO2/fileXio bus and stalling `png` to `3156 ms` (`W2364@1/0/0h`) before a 6 s launch wait.
- **MX4SIO launch observation (`NFS Most Wanted Black`)**:
  - Debug colors showed dark purple (`LAUNCH_MARK_LOADER`, `0x800080`), PlayStation 2 logo with audio, bright green (`ee_core/src/syshook.c:120`, `WipeUserMemory()`, `0x00FF00`), then black screen (no magenta watchdog, no white `sysLoadElf() error`).
  - `eecore.elf`, `elfldr.elf`, `bdm_cdvdman.irx`, `mx4sio_bd_mini_fork.irx`, `mx4sio_bd_full_fork.irx`, `bdm_drv.irx`, and `bdmfs_fatfs_fork.irx` in `build/issue835-safe-llvm` are byte-for-byte identical to the rollback baseline `build/control-llvm` (`a5b9c2e73`).

## Hardware video findings (second ELF pass, `768d806ab`)

Testing `768d806ab` on physical PS2 hardware confirmed that MX4SIO launch (`Mister Moskeeto`) booted cleanly through PlayStation 2 logo, `WipeUserMemory()`, in-game playback, IGR menu, and clean Power Off, and that HDD Coverflow loaded covers rapidly once indexed (`37 ms`). Remaining art bottlenecks observed in the HUD:

- **12-second MX4SIO `ArtIndex` starvation (`03:20` to `03:32`)**: `IX` stayed at `IX2/3/0` while scrolling Coverflow because `!hasCoverPending()` blocked `artIndexPumpPending` whenever visible side covers remained queued. Five consecutive missing covers each paid `497-526 ms` in `open()` plus aborted partial sweeps (`789-1155 ms` total) while hits cost `10-21 ms` `open()` (`49-72 ms` total).
- **133 ms SIO2 settle floor (`ART_MIN_SETTLE_FRAMES = 8`)**: even with `Art Delay = 0 (Instant)`, MX4SIO waited 8 frames after every stop before enqueueing covers, and had zero idle lookahead even after `ArtIndex` finished.
- **Coverflow padding covers and cache depth**: Coverflow enqueued off-screen sliding padding covers and disc icons during animations, reset lookahead direction on key release, and used 20 cover cache slots versus Grid (7x2)'s 28.

## Ported changes

1. `src/gfx/texcache.cpp`: bounds speculative lookahead admission to four in-flight requests (`ART_LOOKAHEAD_MAX_INFLIGHT = 4`) or two spare cache slots (`inFlight >= cache->count_ - 2`), resetting `*cacheId = -1` on refusal while keeping foreground admission unchanged.
2. `include/artqueue.h`, `src/gfx/artqueue.cpp`, `include/texcache.h`, `src/gfx/artload.cpp`: adds `hasForegroundPending()` (Lanes 0-2), `hasCoverPending()` (Lanes 0-1), and `hasPriorityPending()` (Lane 0), aborts stale in-flight `ART_TIER_LOOKAHEAD` on focus change, preserves `ART_TIER_SECONDARY` across non-visible focus prunes, and pumps `ArtIndex` in 64-entry slices when `!hasPriorityPending() && !navActive()`.
3. `include/artindex.h`, `include/artindexint.h`, `src/gfx/artindex.cpp`, `src/gfx/textures.cpp`: schedules lazy background `mass*:` hash indexing (`artIndexScheduleDir`) on the first successful open hit so missing covers do not pay a directory walk first.
4. `include/texcacheint.h`, `include/themeint.h`, `src/gfx/themeelems.cpp`, `src/gfx/coverflow.cpp`: lowers `ART_MIN_SETTLE_FRAMES` from 8 to 3 (50 ms), bumps `COVER_CACHE_SLOTS` from 20 to 28, removes the `cacheHasPendingArt()` blocker from `thmCanWarmArt`, allows idle-only index-backed BDM SIO2 lookahead (radius 3, `guiInactiveFrames >= 12`), adds sticky scroll direction for List/Coverflow lookahead, skips off-screen sliding padding covers and disc icons in Coverflow, warms 1 adjacent BG into a spare 3rd slot when foreground art is idle, and defers uncached disc `ICO` requests in `thmDrawDiscDecorator` until visible covers settle.
5. `src/gfx/grid.cpp`: switches leaving-page cells (`steps < 0`) to cached-only textures (`getGameImageCached` / `gridBackTextureCached`) without disc decorators, moves `selBack` off priority 1 to cached-first + settled priority 0, and adds bounded next-page Lane-4 lookahead into Grid's spare cache slots.
6. `src/ui/menusys.cpp`: gates the `needsVcdDisplayId` PS1 caption probe behind `guiInactiveFrames >= max(list->delay, 2)` so scrolling past PS1 titles does not start a priority-32 disc-header read mid-scroll.

## Deliberately excluded

- The 24-entry CFG cache and list invalidation changes in `menusys.cpp` and `opl.cpp`
- Diagnostic watchdog lifecycle changes and launch markers
- `exit(0)` additions in all keep-IOP launch routes
- RetroAchievements network-pad teardown

## Evidence collected

- On `issue835-safe-art-performance` (latest rebuild):
  - LLVM build (`python tools/build.py --toolchain llvm --out-dir build/issue835-safe-llvm`) succeeded:
    - `riptopl.elf`: 4,925,524 bytes (SHA-256 `114817CED6093F52B4E96C6EC1C5A2E0118238CDBD2B20A0FBEF8D5566CBA414`)
    - `riptopl-packed.elf`: 2,007,536 bytes (SHA-256 `D7171C082EDF444334FFF376B69632CB1213B29880E2001FADB614878CECC227`)
  - Launch/MX4SIO binaries (`eecore.elf`, `elfldr.elf`, `bdm_cdvdman.irx`, `mx4sio_bd_mini_fork.irx`, `mx4sio_bd_full_fork.irx`, `bdm_drv.irx`, `bdmfs_fatfs_fork.irx`) verified byte-for-byte identical to `control-llvm` (`a5b9c2e73`).
  - `python tools/check_irx_addresses.py build/issue835-safe-llvm` passed (342 IOP modules, 56,448 address pairs checked, 0 outside their module).
  - `python tools/analyze_coupling.py --check` passed with zero new upward dependencies.
  - WSL `sh tests/host/run.sh` passed all 18 suites.
  - WSL focused scripts passed with ASan/UBSan enabled: `test_art_queue_order.py`, `test_ripps2_art_port.py`, `test_cache_allocation.py`, `test_cache_rehome.py`, `test_hires_texture_ownership.py`, `test_ps1_retrogem_metadata.py`, and `test_udpfs_art.py`.
- Re-test of the updated ELF on physical PS2 hardware is pending.

## Next steps

1. Re-test `build/issue835-safe-llvm/bin/riptopl.elf` on hardware under aggressive Grid/List/Coverflow navigation and check HUD `Q`, `X`, `IX`, `IO`, and `png` timings.
2. Compare `NFS Most Wanted Black` (and a second MX4SIO title) against `build/control-llvm` / `build/control-gcc` (`a5b9c2e73`) to separate baseline/game MX4SIO compatibility from any teardown interaction.
3. Do not restore the `exit(0)` failure handling unless a tested replacement guarantees a valid post-`deinitEx` state.
