# MX4SIO driver provenance

Source: ps2dev/ps2sdk, commit `2c670453980fcc3fe46ead6399b730b12c8556eb`,
`iop/sio/mx4sio_bd/src`. Copyright notices are retained; license: AFL-2.0 (LICENSE).

The runtime changes are the three retry corrections from PS2HomeDeveloper's
[ps2dev/ps2sdk#936](https://github.com/ps2dev/ps2sdk/pull/936), head
`a67be52bb285dd72998c86aba476d5fa3c516c57`:

- Advance the read sector by the completed sectors alongside the buffer.
- Pass the remaining count to the write begin/ACMD23 pre-erase hint.
- Advance the write sector by the completed sectors alongside the buffer.

The successful full-transfer path and public API are unchanged. Makefile is a
local adaptation for installed SDKs and separate full/mini object directories.
RiptOPL also defines local ps2build targets; release and debug builds both embed
these sources, replacing the SDK binary. This does not replace POPStarter's
separate BDM Assault binaries or an externally installed Neutrino runtime.

Remove this temporary vendor once all supported build images/packages carry
these corrections and the retry regression passes against their source.
Host fault injection and target compilation do not establish SD-card/console
acceptance. Use a disposable VMC with backups for real-card save/readback testing.


Build portability adjustments: use SDK u32 for WaitEventFlag result storage,
and guard GCC optimization pragmas from Clang. No casts hide pointer-type errors.

A local data-integrity correction also moves the transmit ISR's completed-sector
count after the card's accepted token and programming completion. Rejected or
unprogrammed sectors stay in the retry range. This is an additional fix beyond
upstream #936. The regression compiles the production ISR, write transfer and
retry chain, covering first/middle/last rejection and programming timeouts.
Additional local bounds/ownership fixes: read the 18-byte CSD+CRC response into
a temporary buffer and copy only its 16 CSD bytes; restore the caller's bit
order on every nonzero write return, using the original buffer/count. Tests use
the real reversal routine and verify original caller bytes after all outcomes.

Unaligned buffers: port of Rick Gaiser's ps2dev/ps2sdk#959 (commit
`3e59cc2077236a196ee7716604a40a39bb537293`, merged as `87e6ae9b931dfcdbb2e383ad074487bf9d25d002`).
Reads and writes with a buffer that is not word aligned go one sector at a
time through an aligned bounce buffer; the alignment test casts through
`uintptr_t` so the host harnesses build on 64-bit hosts.

Card detect unmount order (local): `sd_detect()` used to call `bdm_disconnect_bd()` while it still
held the SIO2 lock. The unmount takes the filesystem lock, and a file operation holds that lock
while it waits for the SIO2 lock, so a failed card check at that moment left both waiting forever
(and the pads, which share SIO2, with them). The disconnect now runs after the unlock.
Test: `.github/scripts/test_mx4sio_detect_unlock.py`.

Sector completion in the transfer's thread (local): the DMA interrupt handlers finished each sector
themselves. They spun on the SIO2 status, then polled the card for the next read token, or for the end
of programming after every written block (up to 0x80000 polls, about 0.75 s). No IOP thread runs during
an interrupt, so every write stopped fileXio, the pads and audio for the card's programming time, and a
transfer that never finished hung the IOP for good. The handler now clears the SIO2 status and sets the
event flag; the thread finishes the sector (`mx_sio2_rx_sector_done`, `mx_sio2_tx_sector_done`).
Waits for the card (`mx_sio2_wait_ready`) poll back to back for about 0.4 ms, then once after each
100 us sleep, within the old poll counts as times (1.44 us a poll, the `*_TIMEOUT_US` limits in
`spi_sdcard_driver.h`). An SIO2 queue or a DMA that has not finished after 100 ms (the DMA wait uses an
alarm, or polls between sleeps when no alarm is free) stops both DMA channels, resets the SIO2 and fails
the rest of the transfer, which returns an error to bdm; the next transfer brings the card back first
(`spisd_recover`), as after a missing read token. The byte after a read's CRC is now compared
bit-reversed, like every other byte from the FIFO: a card that sent the next token right after the CRC
had it missed, and the wait then took the first 0xFE data byte for the token or timed out.
Test: `.github/scripts/test_mx4sio_thread_waits.py` compiles the driver against a simulated IOP, SIO2
and SD card, and removes each guard in turn.

Sector numbers past what the read command holds (local): it has 32 bits, for sectors or on older cards for
bytes. A damaged file system can ask for more, and cut to 32 bits it was another sector. Such a read is
refused. Test: `.github/scripts/test_mx4sio_retry.py`.
