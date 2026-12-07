# GSSAFE Stage 09.0 — Source Audit

Base: `3868d7eb3ecd3b79097dc74d5efd571ee9df6cc1`  
Audit tree: `int00/prod-candidate` at `cb34e8673a8ec0c1b383e9b634d4b8bf612fe873` (base + two INT-00 integration commits).

## Executive verdict

**Stage 09.0 source inspection: complete. Stage 09.1 implementation: not yet started.**

The previously reported "73 GIF_FIFO writes" is **not applicable to the checked-in implementation**: recursive source inspection of `ee_core` found zero direct references to `GIF_FIFO`, `0x10006000`, or `10006000`. The current card renderer submits an IMAGE packet through GIF DMA Channel 2.

This does not certify the renderer as universally game-safe. It writes image pixels into the currently scanned-out framebuffer, and the fallback pulse modifies global display state. The runtime opt-in is default-Off, but the fallback pulse is separate and remains part of the default notification path.

## Exact source trace

| Concern | Source | Finding |
|---|---|---|
| Event buffer ABI | `ee_core/src/ra_overlay.c:349-364`, `ee_core/include/ra_overlay.h:11-20` | `RA_OverlaySetPacketBuffer(void *)`, `RA_OverlayEventBuffer(void *)`, `RA_OverlayOnVblank(unsigned int)` are present. |
| Event consumer | `ee_core/src/ra_overlay.c:366-422` | Reads a single `ra_ovl_event`, copies after seq/commit check, starts one card; no bounded event queue. |
| VBlank call | `ee_core/src/ra.c:471-497` | `RA_OnVblank()` calls `RA_OverlayOnVblank(ra_frames)`. |
| VBlank interrupt | `ee_core/src/padhook.c:856-889` | Both normal IGR VBLANK_END and Mode 6 RA-only VBLANK_END call `RA_OnVblank()`. |
| Interrupt execution | `ee_core/src/padhook.c:664-673`, `856-862` | Overlay code runs from the VBLANK_END interrupt path. No separate EE worker exists once the game is running. |
| Event producer | `modules/network/raudp/raudp.c:1262-1331` | One `ra_event` source record; duplicate suppression by id/time; one SIF DMA into the EE event buffer; `pending_dma` prevents overlapping DMA. |
| Display tracker setup | `ee_core/src/main.c:129-133`, `ee_core/src/gsm_api.c:230-240` | Passive GS tracker is enabled when the optional packet buffer is reserved and GSM is off. |
| Display tracker writes | `ee_core/src/gsm_engine.S:493-531` | TRACK_ONLY records PMODE, DISPFB1/2, DISPLAY1/2 and SMODE2 writes. |
| Card framebuffer DMA | `ee_core/src/ra_overlay.c:215-224`, `342-346` | Refuses if D2_CHCR.STR or GIF busy mask is set; submits IMAGE transfer on DMA CH2. |
| Card writes | `ee_core/src/ra_overlay.c:332-346` | Uses BITBLTBUF, TRXPOS, TRXREG, TRXDIR and image payload, targeting the tracked active display framebuffer. |
| Pulse fallback | `ee_core/src/ra_pulse.c:80-130` | Writes PMODE and BGCOLOR. It assumes the game rewrites PMODE later; there is no complete hardware state restoration. |

## GIF FIFO claim

- Direct EE GIF_FIFO source writes found: **0**.
- The previous "73 writes" claim is rejected for this checkout.
- The actual path is DMA CH2 IMAGE transfer from `ra_pkt` (`ra_overlay.c:342-346`).
- The current busy mask is `RA_GIF_BUSY` at `ra_overlay.c:24`; it includes GIF_STAT bits 0 and 1 (M3R/M3P), unlike the earlier prototype mask.

## GS ownership / compatibility findings

1. The tracker avoids direct reads of write-only display MMIO registers. This part is correctly designed.
2. The card writes the active scanout framebuffer through IMAGE transfer. It is not a separate overlay plane and has no proof of unused VRAM. It can overwrite game pixels in the selected framebuffer.
3. The card path changes GS transfer state (BITBLTBUF/TRXPOS/TRXREG/TRXDIR). It does not snapshot or restore the game's previous transfer state.
4. The fallback pulse writes global PMODE and BGCOLOR without a reliable previous-state readback/restore path.
5. The card and pulse paths are called from VBLANK interrupt context.
6. The event transport is a single-slot mailbox. The producer waits for its previous SIF DMA to finish, but a completed DMA may still be overwritten by a later event before the next EE VBlank consumes it. Burst/overwrite semantics need an explicit producer-consumer handshake or a revised transport; merely adding an EE-local queue after the single slot cannot recover overwritten events.

## Linker-map footprint (existing RA builds)

| Edition | .text | .rodata | .data | .bss | Stack reported |
|---|---:|---:|---:|---:|---:|
| RA GCC | 0xB6F0 | 0x161E | 0xD84 | 0x2F80 | 0x2480 |
| RA PadEmu GCC | 0xB668 | 0x161E | 0xD54 | 0x2F80 | 0x2600 |

Both existing maps pass the linker assertion requiring at least 3 KiB with the IGR fallback stack. These are baseline measurements, not headroom guarantees for additional Stage 09 code.

## Host regression evidence

Executed on the current checkout:

- `python3 .github/scripts/test_caduceus_overlay.py` — PASS
- `python3 .github/scripts/test_ra_cards_setting.py` — PASS
- `python3 .github/scripts/test_ra_runtime_budget.py` — PASS

The tests cover the existing implementation and launch reservation logic. They do **not** prove retail GS safety, framebuffer non-destructiveness, DMA arbitration on real hardware, or VBlank timing.

## Open gates before a safe Stage 09.1 implementation

1. Decide and implement a non-destructive default notification policy. The existing pulse fallback changes global GS display state.
2. Define an event transport that cannot overwrite unconsumed events. A single shared event record plus one in-flight DMA is insufficient to guarantee burst preservation.
3. Define an honest compatibility contract for the card path: active-framebuffer writes are destructive to the game's current image unless the engine can reserve a verified independent target. No such target is currently established.
4. Add reentrancy, validation, duplicate, queue-overflow and race tests to the actual production path.
5. Obtain EE disassembly tooling and verify the complete VBlank call path contains no COP1 instructions; this audit could not run that check because `mips64r5900el-ps2-elf-objdump` is absent from the current WSL PATH.
6. Real SCPH-50004 PAL/NTSC and game-compatibility testing remains mandatory before enabling any on-TV renderer by default.

## Scope protection

This audit did not modify ZSOSAFE, DISCSAFE, the hashing implementation, CDVDMAN, or any PS2 hardware installation. No ELF was installed on the console.
