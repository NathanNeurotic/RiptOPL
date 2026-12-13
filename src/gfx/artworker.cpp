// Cover-art worker state: wake and selection-focus tracking. Split out of texcache.cpp.
#include "include/opl.h"
#include "include/artworker.h"
#include "include/texcache.h"
#include "include/gamesource.h"
#include "include/sound.h"

#include <stdio.h>
#include <string.h>

void ArtWorker::wake()
{
    if (running && threadId >= 0)
        WakeupThread(threadId);
}

static unsigned int focusHashValue(const char *value)
{
    unsigned int h = 2166136261u; // FNV-1a
    const unsigned char *p = (const unsigned char *)value;
    while (*p != '\0') {
        h ^= *p++;
        h *= 16777619u;
    }
    return h;
}

void ArtWorker::updateFocus(item_list_t *list, const char *value)
{
    size_t len = strlen(value);
    unsigned int hash = focusHashValue(value);

    if (focusList == list && focusLen == len && focusHash == hash)
        return;

    // A new device cannot adopt this page's warmed neighbours. Release their
    // slots immediately, without waiting for an outstanding device RPC.
    if (focusList && focusList != list)
        cacheDropQueuedArt();

    focusList = list;
    focusLen = len;
    focusHash = hash;
    focusEpoch++;
    if (focusEpoch == 0)
        focusEpoch = 1;
    cachePruneStaleFocusArt(focusEpoch);

    // Per-game background music lives beside the cover: <device>ART/<value>_BGM.ogg, the same
    // <prefix>ART/<value>_<suffix> path the device's image() builds for _COV. Lists without a
    // filesystem prefix (favourites proxies, HTTP) get the theme music. Same guards as the rest of
    // RiptOPL (gamemanage.cpp, favsupport.cpp): not every list has a source, and not every source a
    // prefix.
    // A source with a second ART root (ETH's NFS Ember Export) names it too: the music is played from
    // there when the first is not there, as its covers are.
    char *prefix = NULL, *alt = NULL;
    const bool sio2 = cacheRequestIsSIO2(list, value);
    if (!sio2 && list != NULL && list->source != NULL && list->mode != FAV_MODE && list->mode != HTTP_MODE &&
        list->mode != APP_MODE && gsOf(list)->hasPrefix()) {
        prefix = gsOf(list)->prefix(list);
        alt = gsOf(list)->altArtPrefix(list);
    }
    if (prefix != NULL && prefix[0] != '\0') {
        char bgmPath[256], altPath[256];
        snprintf(bgmPath, sizeof(bgmPath), "%sART/%s_BGM.ogg", prefix, value);
        if (alt != NULL && alt[0] != '\0')
            snprintf(altPath, sizeof(altPath), "%sART/%s_BGM.ogg", alt, value);
        bgmFocusGame(bgmPath, alt != NULL && alt[0] != '\0' ? altPath : NULL);
    } else
        bgmFocusGame(NULL);

    // Within one list keep the running request. It may be a warmed neighbor that just became the
    // selected cover; its priority lookup below will adopt it into this new epoch. If it is truly
    // obsolete, cacheLoadImage drops it before IO when possible; a whole-file RPC already in flight
    // remains intentionally unkillable for device/RPC safety.
}

