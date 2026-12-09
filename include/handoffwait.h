#ifndef __HANDOFFWAIT_H
#define __HANDOFFWAIT_H

#include <kernel.h>
#include <delaythread.h>

// Launch drain/join polling, adapted from RIPPS2 build 70. Use the EE bus
// timer (also used by BDM discovery), not frame counts or libc clock ticks.
// Always sleep while pending, even when the renderer is HIRES/priority 2
// or a frame could not be drawn. A frame is never required to make progress.
template <typename Pending>
inline void handoffWaitWhile(Pending pending, unsigned int budgetMs, void (*pump)(void))
{
    const u64 start = GetTimerSystemTime();
    while (pending() && (GetTimerSystemTime() - start) / (kBUSCLK / 1000) < budgetMs) {
        if (pump)
            pump();
        if (pending())
            DelayThread(1000);
    }
}

#endif
