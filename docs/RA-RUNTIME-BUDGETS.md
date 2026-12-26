# RA watch-list and snapshot budgets

The [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) edition accepts up to 4,096 direct entries and 1,440 PS2
pointer-chain nodes, as many as a snapshot without direct entries holds.
POPStarter supports up to 256 nodes. The menu transfer ceiling is 28 KiB: the
longest list, 4,096 one-byte entries with the 929 nodes that still fit and its
RAH1 hash record, takes 27,592 bytes. RAWL remains version 1 and the loader
accepts RANL, RAN2 and RAN3 node records. In RAN3 an operation takes two nodes.
Every direct entry must read 1, 2 or 4 bytes, and their sum must exactly match
the header's direct-byte count. The loader and EE core both validate the list.

The total sampled bytes, including eight bytes per node, must fit nine snapshot
parts. A packet reserves 191 bytes for the text header, leaving 1,281 value
bytes; the IOP derives its actual chunk size from its header and caps it at that
value. Tests verify the current header fits and that the maximum ninth part
reaches the sender without dropping the tail.

## Protected storage and launch contract

Watch data stays in the C++ `RaWatch` service until launch. `LaunchServices`
calculates the validated work-area size and the launcher reserves it after
the IRX data in protected module storage, aligned to 64 bytes. The EE-core
config carries both the pointer and actual reserved capacity. EE-core copies
the entries and nodes during setup, before loader memory can be overwritten.

The layout reserves the maximum snapshot DMA buffer, one word per direct entry,
and five words per node: up to 45.5 KiB for the longest list, a few KiB for
most sets. An untracked launch reserves no RA work area. The launcher skips telemetry if the cache-aligned reservation would cross
the applicable RAM boundary. EE core also checks alignment and capacity.

## Sampling and pacing

The EE samples every frame, or every second one when a list of more than three
parts takes more than an eighth of a frame to read. Snapshots go into up to four
IOP buffers in turn. Together they take no more IOP memory than the longest
snapshot alone (11.4 KiB), so that one has a single buffer.

The IOP sends one to three parts whole every frame. Of a longer snapshot it sends
the 32-byte blocks that changed, in up to three packets, and all of it every 60
snapshots, after a lost packet, and when more than 111 blocks changed. A whole one
goes out with every second snapshot at most (four to six parts) or every third
(seven to nine), and a client that does not take changes gets only those. With a
list read every second frame these intervals are twice as long. That keeps the
average near three parts per frame; a single poll, or a game that changes a lot
at once, can need more. While the last SIF DMA is still in flight, a frame is left
out instead of waited for. The overlay keeps its own per-frame schedule.

Aligned word/halfword reads use their native widths. Unaligned wider values
use byte reads to avoid address-error exceptions inside VBLANK. Out-of-window
addresses produce zeros while preserving the snapshot's shape. Entry width
and direct-region bounds are checked before reads; node resolution retains its
existing parent/size/address guards.

Host tests execute the real C++ network/file parser, launch capacity method,
EE-core setup/sampling/pacing and IOP sender. They cover full entry/node budgets,
operations, maximum packet coverage, bounded memory writes, malformed lists, DMA
busy/torn states, sequence advancement and frame cadence, and that the values the
PC puts together from changes are the game's, with packets refused or lost and
snapshots overwritten while they are read. These checks do not establish
physical-console latency, network throughput, frame cost or achievement accuracy.

## Measured on a console

SCPH-39001, December 26, 2026, the OPL core, 90 seconds from a game's start each time,
with made-up lists and a stand-in for the PC client on the same wired network. The
game is The Simpsons: Hit & Run. The console put a checksum of the values
into every snapshot, and the PC worked the pointers and operations out again from
them: no difference in any run.

| Game from | List | Snapshots a second | Packets each | Reading the values |
| --- | --- | --- | --- | --- |
| UDPFS Files | 280 watches, 100 nodes | 60, whole | 2 | 0.16 ms, 1.0% of a frame (at most 1.7%) |
| UDPFS Files | 1,200 watches, 900 nodes | 60, changes | 1.1 | 0.98 ms, 5.9% (at most 9.8%) |
| UDPFS Files, client without changes | the same | 20, whole | 8 | 0.98 ms |
| UDPFS Files, every 50th packet lost | 4,096 watches, 929 nodes | 29, changes | 1.3 | 1.74 ms, 10.4% (at most 12.8%) |
| USB | 1,200 watches, 900 nodes | 60, changes | 1.1 | 0.98 ms, 5.9% (at most 9.7%) |

After a lost packet the next snapshot came whole. The longest list goes over an eighth
of a frame now and then, so it is read every second frame. Over UDPFS the game reached
the same point after the same number of frames in every run, tracked or not.

### I/O processor memory

A tracked game over UDPFS has about 40 KB less for its own modules than an untracked
one. From USB, a hard drive or an MMCE card it is over 100 KB, because the TCP/IP stack
(58 KB) and the network driver (9 KB) come along as well. Hit & Run from an MMCE card
stays black for that reason: its memory card driver needs 250 KB while it loads, and
240 KB are left. Untracked it runs, and from USB and over UDPFS it runs tracked too.
