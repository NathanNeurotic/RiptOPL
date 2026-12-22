#ifndef __TEXCACHEINT_H
#define __TEXCACHEINT_H

// Internals shared between texcache.cpp (cache entries and the per-frame lookup) and artload.cpp (the art worker and
// loader). Not public API.

#include "texcache.h"
#include "artqueue.h"
#include "artworker.h"

void cacheWakeArtWorker(void);
extern ArtQueue gArtQ;
extern ArtWorker gArtW;

// Shared tuning (used by the per-frame lookup in texcache.cpp and the loader in artload.cpp).
/* Frames without a button before a cover is asked for on an MMCE card, whatever the Art Delay setting says. Its VCD
   rescan has to land an opendir on the card's POPS folder against the same bus the covers are on, and mmceman collapses
   EVERY dopen failure into a bare -1 -- so a merely contended open is indistinguishable from a real error and counts
   against MMCE_VCD_SCAN_RETRY_MAX. Burn all 15 and the VCD page quiesces empty for the rest of the session, with only an
   L3 toggle re-arming it. 8 is what shipped and the only value MMCE was ever seen to work with. */
constexpr int ART_MIN_SETTLE_FRAMES = 8;

constexpr int ART_FOREGROUND_DRAIN_MS = 500;

// texcache.cpp: release a cache slot (freeTxt != 0 also frees the texture).
void cacheClearItem(cache_entry_t *item, int freeTxt);

#endif
