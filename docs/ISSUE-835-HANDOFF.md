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

## Hardware video findings (third ELF pass, `629237102`)

Testing `629237102` on physical PS2 hardware in 1080i HIRES froze permanently on the Coverflow menu (`Call of Duty World at War` on Internal HDD exFAT, `D398`, `Q7 A1 png162 50ms O:2/8 W1917@1/0/0h OE1 IX1/71/0 TF1`) after switching MMCE -> UDPFS -> USB -> exFAT HDD following Drive Status and File Manager. Video 2 (`768d806ab`) did not freeze, pointing directly at the four additions in `629237102` (`COVER_CACHE_SLOTS = 28`, `ART_MIN_SETTLE_FRAMES = 3`, idle SIO2 lookahead, and lazy `ArtIndex::scheduleDir` / inner-loop `pumpPending`) plus the baseline 100 ms `ART_STALE_COV_ABORT_US` abort storm that was killing normal USB covers and `ArtIndex::build()` sweeps mid-read.

Only one USB drive appeared in File Manager (`mass2:/ USB`) during that run; PR #854 does not modify BDM/USB enumeration (`bdmsupport.cpp`, `bdmdevices.cpp`, or any `.irx` module), and a BDM hotplug invalidation fired during scanning (`OE1 TF1`, `IX3 -> IX1`).

## Ported changes (simplified)

1. `src/gfx/texcache.cpp`: bounds speculative lookahead admission to six in-flight requests (`ART_LOOKAHEAD_MAX_INFLIGHT = 6`) or two spare cache slots (`inFlight >= cache->count_ - 2`), resetting `*cacheId = -1` on refusal while keeping foreground admission unchanged.
2. `include/artqueue.h`, `src/gfx/artqueue.cpp`, `include/texcache.h`, `src/gfx/artload.cpp`: adds `hasForegroundPending()` (Lanes 0-2) for Grid lookahead gating and raises `ART_STALE_COV_ABORT_US` from 100 ms to 1500 ms so normal USB/HDD/MX4SIO covers and `ArtIndex::build()` sweeps complete into RAM instead of aborting mid-read on scroll while genuinely wedged multi-second reads still abort. Reverts `ArtIndex` scheduling, inner-loop pumping, in-flight lookahead aborts, `ART_MIN_SETTLE_FRAMES = 8`, and `COVER_CACHE_SLOTS = 20` back to `a5b9c2e73`.
3. `include/themeint.h`, `src/gfx/themeelems.cpp`, `src/gfx/coverflow.cpp`: removes the `cacheHasPendingArt()` blocker from `thmCanWarmArt` (keeping SIO2 lookahead disabled), caps BDM warm radius at 4 before `ArtIndex` completes and full `(count - 1) / 2` once indexed, keeps sticky scroll direction for List/Coverflow lookahead, skips off-screen sliding padding covers and disc icons in Coverflow, removes speculative 640x480 BG lookahead, and defers uncached 24px disc `ICO` requests in `thmDrawDiscDecorator` until `guiInactiveFrames >= 20 && !cacheHasPendingArt()`.
4. `src/gfx/grid.cpp`: switches leaving-page cells (`steps < 0`) to cached-only textures (`getGameImageCached` / `gridBackTextureCached`) without disc decorators, moves `selBack` off priority 1 to cached-first + settled priority 0, and adds bounded next-page Lane-4 lookahead into Grid's spare cache slots.
5. `src/ui/menusys.cpp`: gates the `needsVcdDisplayId` PS1 caption probe behind `guiInactiveFrames >= max(list->delay, 2)` so scrolling past PS1 titles does not start a priority-32 disc-header read mid-scroll.

## Deliberately excluded

- The 24-entry CFG cache and list invalidation changes in `menusys.cpp` and `opl.cpp`
- Diagnostic watchdog lifecycle changes and launch markers
- `exit(0)` additions in all keep-IOP launch routes
- RetroAchievements network-pad teardown

## Evidence collected

- On `issue835-safe-art-performance` (latest rebuild):
  - LLVM build (`python tools/build.py --toolchain llvm --out-dir build/issue835-safe-llvm`) succeeded:
    - `riptopl.elf`: 4,923,220 bytes (SHA-256 `99A24ABF4EE30B66FC48DBCF5310D7DE95CB6E2D7AEE2FCF1B94622B2AA4E495`)
    - `riptopl-packed.elf`: 2,006,544 bytes (SHA-256 `F761702D6996C9D07CB4F2639DECD7FFCD9A2DBAFCA3312D40BEF2AB79C5FE0D`)
  - Launch/MX4SIO binaries (`eecore.elf`, `elfldr.elf`, `bdm_cdvdman.irx`, `mx4sio_bd_mini_fork.irx`, `mx4sio_bd_full_fork.irx`, `bdm_drv.irx`, `bdmfs_fatfs_fork.irx`) verified byte-for-byte identical to `control-llvm` (`a5b9c2e73`).
  - `python tools/check_irx_addresses.py build/issue835-safe-llvm` passed (342 IOP modules, 56,448 address pairs checked, 0 outside their module).
  - `python tools/analyze_coupling.py --check` passed with zero new upward dependencies.
  - WSL `sh tests/host/run.sh` passed all 18 suites.
  - WSL focused scripts passed: `test_art_queue_order.py`, `test_ripps2_art_port.py`, `test_usb_launch_and_clog_fixes.py`, `test_cache_allocation.py`, `test_cache_rehome.py`, `test_hires_texture_ownership.py`, `test_ps1_retrogem_metadata.py`, and `test_udpfs_art.py`.
- Live physical PS2 hardware verification of `44a6d7e2e` (`mc0:/APPS/00_RIPTOPL_835_44A6.ELF`, 1080i HIRES with `mc0:/APPS/settings_riptopl.cfg`):
  - All devices enumerated cleanly, including both USB drives (`USB 1`, `USB 2`, `Internal HDD exFAT`, `MMCE`, `UDPFS`).
  - Zero freezes across 449 completed art loads (`D449`), all five layouts (Coverflow, PSBBN Flow, Grid 6x2, Grid 7x2, List), and rapid 1080i HIRES device switching (`10:04:05` to `10:18:51` live HUD clock).
  - `ArtIndex` indexed all three BDM `ART/` folders cleanly on first miss (`IX3/36/0`, `0` failed sweeps), with `OE0`, `TF0`, worst open `W271ms`, and only `X40` total dropped requests across the entire multi-device stress session.
  - Per-device measured cover speeds: `34 ms` on USB 1 (`W44ms`), `66 ms` on USB 2 (`W73ms`), `51 ms` on Internal HDD exFAT (`48-79 ms` in Grid, `139-151 ms` deferred `ICO` icons landing after covers), `35 ms` on MMCE (`O:6/6 W33ms`), `53-70 ms` on UDPFS (`X3 -> X3` across 13 rapid steps).
  - Grid 6x2 and Grid 7x2 filled 12 to 13 covers within ~1.5 s per page turn (`48-79 ms` per cover) and rehomed cleanly across L3 layout switches.

## Next steps

1. Optional: copy `riptopl-packed.elf` (`44a6d7e2e`) over `mc0:/APPS/RIPTOPL.ELF` if desired for default boot, and run an in-game launch check on USB/HDD/MX4SIO.
2. Do not restore the `exit(0)` failure handling unless a tested replacement guarantees a valid post-`deinitEx` state.
