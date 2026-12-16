#ifndef __CLOCKSYNC_H
#define __CLOCKSYNC_H

// Date and Time -> Set at Startup (clock_sync, off by default): Set from Internet once per start, in the background.

// Writes a UTC time {year, month, day, hour, minute, second} to the console's clock. 1 when it took it.
typedef int (*clock_sync_write_t)(const int utc[6]);

// Queues the update when the setting is on; later calls do nothing. Returns at once: the I/O worker loads the network
// drivers and a thread of its own does the rest. A failure shows nothing and leaves the clock as it was.
void clockSyncStart(clock_sync_write_t write);

// Drops an update that has not written yet: the user just set the clock by hand.
void clockSyncCancel(void);

// Ends the update before a launch, an exit or an IOP reset, and takes the network down again when nothing else uses it.
// Returns at once unless a time server is being asked just then: that takes about 7 s with a DNS server that does not
// answer, and 16 s at most.
void clockSyncStop(void);

#endif
