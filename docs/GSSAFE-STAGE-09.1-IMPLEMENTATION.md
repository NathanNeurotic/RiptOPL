# Stage 09.1 — Bounded RetroAchievements Event Transport

Status: implementation and host-side verification complete in the isolated candidate worktree. Physical PS2 acceptance remains open.

## Implementation

- Added an eight-entry IOP-side FIFO for RAU1 achievement/reset events. The receiver no longer overwrites a single EE mailbox while an earlier event is still in flight.
- Added bounded duplicate suppression and explicit queue-full rejection. The queue drops the newest event rather than corrupting an event already being transferred.
- Added a 64-byte ACK record in the IOP heap, placed immediately after the aligned snapshot allocation.
- Each event carries a session cookie, sequence number, and commit marker. The EE side accepts only stable, committed records for the active session.
- The EE VBlank path acknowledges a consumed event through non-blocking SIF DMA. The IOP side advances the queue only after a matching ACK; otherwise it retries the same event after the 500 ms timeout.
- ACK retransmission is bounded by the EE frame interval, and an IOP reset creates a new session so stale ACKs cannot complete events from the new session.
- The normal, non-card path remains non-rendering and uses the existing IGR reset route for reset events. Experimental card rendering remains opt-in.

## Verification performed

- RA host regressions: 14/14 scripts passed, including FIFO ordering, overflow, duplicate handling, ACK/session validation, retry, receive-frame parsing, VBlank reentrancy, launch resources, and runtime budgets.
- The broader `tools/run_tests.sh -k` sweep initially reported 19 failures because the system Python lacked PyYAML and WSL Git could not parse the Windows-format `.git` pointer in this worktree. The affected cases were rerun with the PS2Build virtualenv and the correct Git context; the reset-lifecycle harness was also updated to declare the new RA-only IOP ACK pointer. The previously failing cases then passed, including the stable-release version-string test under Windows Python.
- The RA build manifest records 1,410/1,410 build tasks successful. The generated ELF was booted in the isolated PCSX2 test installation; the PCSX2 log records the ELF executing with CRC `870C2887`, and the emulator window remained responsive.
- Disassembled the EE VBlank-related code range `0x8BDEC–0x8D8DC` using the PS2 EE objdump. No COP1/FPU instructions were found in that range.
- `git diff --check` reported no whitespace errors.

## Not yet proven

- PCSX2 boot is not proof of a physical PS2 run, a real RetroAchievements server handshake, or an achievement unlock.
- Still required on the SCPH-50004: real Network Adapter/HDD boot, RA login, one genuine achievement event, duplicate-event suppression, ACK retry after a dropped transfer, IGR/reset handling, and a sustained in-game stability run.
- `clang-format-12` was not installed on the test PC, so the formatter check was not run. The available source diff was checked with Git whitespace validation instead.
