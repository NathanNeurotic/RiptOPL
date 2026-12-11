#ifndef __PS1SETTLE_H
#define __PS1SETTLE_H

// PS1 disc-id reads that a list scan leaves for later.
//
// A scan settles every PS1 row against its folder's ps1games.bin (VcdSupport::settleRowId): the file answers
// the rows it knows, and a row it has never seen needs one disc read. A library seen for the first time needs
// one read per game, which is hundreds of reads over UDPFS, MX4SIO or an MMCE card: minutes on the one serial
// I/O worker, with every other device's list waiting behind it and nothing on screen. So a scan reads discs
// for PS1_SETTLE_SCAN_MS at most. The rows after that are listed at once, and their ids are read here, a slice
// at a time, only while the menu is idle (no list, save or cover waiting). Each slice writes what it read to
// the folder's ps1games.bin, so a library is still read once, as before; it just no longer has to be read
// before its list shows.

constexpr int PS1_SETTLE_SCAN_MS = 1000; // disc reads one scan may spend before it defers the rest
constexpr int PS1_SETTLE_SLICE_MS = 400; // disc reads one idle slice may spend

// I/O worker. A scan of one folder starts settling its rows: its read budget starts now, and the rows it
// deferred last time are forgotten (it defers what is still unread again).
void ps1SettleScanBegin(const char *cachePath);
// I/O worker. Nonzero while the scan may still read a disc (budget left, no launch stopping the worker).
int ps1SettleScanMayRead(void);
// I/O worker. A row the scan listed without reading its disc. cachePath is its folder's ps1games.bin, key its
// record there; the rest is what VcdSupport::settleRowId takes.
void ps1SettleDefer(const char *cachePath, const char *key, const char *name, int kind, const char *sourceRoot, int image);
// Any thread. Rows still waiting for their disc read (approximate).
int ps1SettlePending(void);
// GUI frame hook, once the worker and the art queue are idle: queue one slice when rows are waiting. A slice is
// background work (ioPutRequestBackground): no busy overlay, and Auto Start does not wait for it.
void ps1SettleSchedule(void);

#endif
