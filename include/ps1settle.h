#ifndef __PS1SETTLE_H
#define __PS1SETTLE_H

// PS1 disc-id reads that a list scan leaves for later.
//
// A scan publishes names and cached IDs without opening disc images.
// Keep the worker available for other devices, artwork, saves and launches.
constexpr int PS1_SETTLE_SLICE_MS = 400;

// A rescan replaces pending rows for this cache file.
void ps1SettleScanBegin(const char *cachePath);
// I/O worker. A row the scan listed without reading its disc. cachePath is its folder's ps1games.bin, key its
// record there; the rest is what VcdSupport::settleRowId takes.
void ps1SettleDefer(const char *cachePath, const char *key, const char *name, int kind, const char *sourceRoot, int image);
// Any thread. Rows still waiting for their disc read (approximate).
int ps1SettlePending(void);
// GUI frame hook, once the worker and the art queue are idle: queue one slice when rows are waiting. A slice is
// background work (ioPutRequestBackground): no busy overlay, and Auto Start does not wait for it.
void ps1SettleSchedule(void);

#endif
