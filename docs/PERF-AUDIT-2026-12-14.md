# Performance audit #803: what holds and what was done (2026-12-14)

Issue #803 lists 132 performance findings (128 distinct: DRV-01, DRV-02, DRV-10 and P2NET-07 repeat
others). They come from reading the source, not from a console. Each claim was read against the code it
cites, at `rebuild/main` `123b39ee` with #802 on top. **None of the fixes below has run on a PS2 yet.**

The fixes are on branch `perf/audit-803-fixes`, which starts from #802's branch
(`integration/beta-art-stalls-nbd` at `37f4cbe`). Merge #802 first. Each fix on that branch has a host test that
failed before the change, and each test was checked by breaking the fix on purpose.

## Fixed

| Finding | Commit | Change |
|---|---|---|
| ART-01 | `37f4cbe` (in #802) | After the first missing row picture on USB or MX4SIO, `texFindArt` asks the art index, which lists the ART folder once; later misses are answered from that list. #802's 1.5 s limit on the listing is gone. |
| ART-02 | #802 | The art worker runs at priority 34 (was 72). |
| P2UI-05 | `9ab4abb` (in #802) | The game count no longer asks for the selected game's CFG. |
| LIST-02, DRV-10 | `cc6bed4` | The idle poll asks an empty MMCE slot once, with no sleep (it asked three times with two 200 ms sleeps, every ~2 s, for each slot that had ever held a card). Start-up and the two-card check before a PS1 launch are unchanged: they ask an empty slot up to three times if it has held a card before, and once if it never has. A card that answers is still taken as gone only after three failed asks. |
| SYS-05 | `42fabc5` | The drain before a launch or exit looks at the queue every 10 ms instead of spinning in quarter-second steps. The budgets (4 and 40 quarter seconds) are unchanged. |
| SYS-03 | `61efbe7` | `BgmPlayer::stop()` waits in ~1 ms slices instead of ~200 ms ones, so a stop goes on about 1 ms after the music threads leave. The total budget is still about 3.2 s per thread. |
| P2SRC-06 | `a01b49b` | The CFG folder for a game on a read-only UDPBD server or an NFS share with writes off is made once, also when it is there already. A failed mkdir now looks at the folder, because USB (FatFs) and memory cards do not answer EEXIST. |
| SYS-10 | `ebe8f95` | `guiWarning()` sleeps instead of spinning, so the I/O and art workers and the music decoder run while a warning is up. The NBD pad restarts sleep 50 ms between tries; `delay(50)` spun about 12.5 s per try. |

## Holds, not changed yet

| Finding | What is there | Suggested change |
|---|---|---|
| LIST-03, P2HIST-01 | `menuDeferredUpdate` (`src/app/opl.cpp`) skips the APPS rebuild only for BDM's PS1-retry passes (`ps1RetryOnly`). MMCE's PS1 retries (up to 15), and the PS1 retries of ETH and UDPFS, each rebuild APPS and Favourites. | A retry-only flag for those three sources, read where `ps1RetryOnly` is set. Only for retries of a failed scan, not for first scans, changed files or presence changes. `test_io_queue_trims.py` covers the opl.cpp side; `MmceSource::needsUpdate` needs a fuller host harness first. |
| ART-03, DRV-01 | HDD and SMB covers stream in 4 KB reads. | Larger refills (e.g. 64 KB) in `texInitFileReader` for `pfs` and `smb`, still cancellable between reads. Measure on a console. |
| GFX-02 | Every visible row measures its title every frame; a long title bisects with a full measure per step. | Cache the fitted text per font, text, width and font generation. |
| GFX-04 | `gsKit_finish()` spins at priority 31 while the GS draws. | Sleep to the vsync, then check FINISH. First check that no thread frees a texture the DMA still reads. Needs a console. |
| GFX-07 | `_menuSaveConfig` already writes its diagnostics outside `menuSemaId`, but `configWrite(itemConfig)` and `_menuLoadConfig`'s read still run under it. | Read and write a copy outside the lock. |
| SYS-02 | `bgmStart` waits up to 500 ms for the prebuffer, at the first menu frame and on every settings OK. | Start the playback thread at once and let it fill. |
| P2SRC-04 | UDPFS stats the share and walks its root every ~2 s while THM or LNG is missing and cannot be made. | Back off. The comments there warn against latching only because the root answered. |
| P2SRC-05 | Partly: a present card is not polled. | None needed for the rest. |
| P2PLAT-03 | MX4SIO on with no SD card: each second the detect thread takes the SIO2 lock and runs the slow card init (CMD0 up to 50 tries). Pads share that bus. | Slow the detect rate while no card answers. Measure pad latency on a console. |
| P2GFX-01 | A font's glyph cache never evicts. With all 4 atlases full, a new glyph is rasterized on every draw and not drawn (`No atlas free`). Mostly CJK. | A correctness fix as much as a speed one: flush an atlas at the start of a frame. Look at P2GFX-02 and 03 with it. |
| BOOT-01, DRV-02 | 0.6 to 2+ s of device settle sleeps run before `GUI_INIT_DONE`. | Reorder boot so the menu comes first. Needs a console. |
| BOOT-09 | The boot pad-port wait has no yield. It lasts only while no port opens. | `DelayThread(1000)` per try. No host harness yet. |
| GFX-10 | Grid and PSBBN Flow walk the whole list every frame. | Low. |
| SYS-06 | Autolaunch spins `delay(8)`, then `delay(6)` per mass slot. | Sleeping would take as long. Only polling for the device saves time, and that needs a console. |

## Deliberate, or the fix is wrong

- **ART-04:** no prefetch beyond the selected row is official OPL behaviour.
- **GFX-01:** a VSync that fires while a frame is drawn is dropped on purpose, so frames do not tear. "Adaptive vsync" gives that up.
- **GFX-12:** frame-counted transitions are deliberate.
- **BOOT-03:** the size claim holds (about 1 MB of decoded pixels), but the fix is wrong: `gfx/app.png` (1024x512) and `gfx/usb.png` (996x495) are overlays placed on a large canvas, so shrinking them moves them. A crop that keeps their positions would work.
- **GAME-01:** the PS2 logo default is the owner's choice.
- **P2UI-03:** a full settings apply means "look again", so it drops the art index on purpose.
- **P2NET-03:** OK on the Network page is an Apply action by design.
- **P2GFX-04:** skipping the CRC checks would hide corrupt art. Keep them.
- **P2BLD-03:** reallocating the BGM ring on a switch costs nothing measurable.
- **SYS-12:** keep the pad handoff waits.

## Hold as described; design-level, low, or needs a console

- **In-game and IOP side; needs a console, do not change blind:** GAME-02..13, DRV-03..09, DRV-11..16 (DRV-05's buffer size depends on free IOP RAM), P2PLAT-01 and P2PLAT-02.
- **List model:** LIST-01, 04, 05 and 07 describe how lists are built; changing them is a structural change, not a small fix. LIST-06 and 08..11 hold; low or opt-in.
- **Art:** ART-05 is mostly answered by #802 (listings can be stopped, MMCE is never listed; HDD lists first because PFS needs the real names). ART-06..12 hold as descriptions; ART-09's settle floor is deliberate and ART-07's missing downscale is a quality trade.
- **Boot:** BOOT-02, 04..08 and 10..12.
- **Frames:** GFX-03, 05, 06, 08, 09 and 13..15 (GFX-13 is a small fix).
- **Music and system:** SYS-01, 04, 07..09, 11 and 13.
- **Sources, settings, network:** P2SRC-01..03 and 07 (design-level), P2UI-01, 02 and 04, P2NET-01, 02 and 04..06, P2HIST-02..04, P2PLAT-04 and 05 (low).
- **Build:** P2BLD-02 needs the SDK's libvorbis rebuilt.
- **Read, not judged:** GFX-11, P2BLD-01, P2CORE-01..05 (in-game; need a console), P2GFX-02 and 03 (see P2GFX-01).

## Also seen while checking

- The File Manager can copy or delete art but re-arms nothing when it closes (also on `rebuild/main`).
- A cover that never decodes also holds back that game's background (`thmCoverPending`, `src/gfx/themeelems.cpp`).
- The new MX4SIO driver also loads for games; its speed there is not measured.
