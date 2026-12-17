// Cover-art worker state: wake and selection-focus tracking. Split out of texcache.cpp.
#include "include/opl.h"
#include "include/artworker.h"
#include "include/texcache.h"
#include "include/gamesource.h"
#include "include/gui.h"
#include "include/sound.h"

#include <kernel.h>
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

constexpr int ART_PAUSE_FRAMES = 60;

// Pictures whose last read failed. With more than fit failing at once the oldest is read again without a pause.
static struct
{
    unsigned int key; // 0 = free
    int fails, frame; // failures in a row, and guiFrameId at the last one
} artFailures[64];

static unsigned int failureKey(const image_cache_t *cache, int mode, const char *value)
{
    unsigned int key = focusHashValue(value);
    key = (key ^ (unsigned int)(size_t)cache) * 16777619u;
    key = (key ^ (unsigned int)mode) * 16777619u;
    return key != 0 ? key : 1;
}

void ArtWorker::noteRead(const image_cache_t *cache, int mode, const char *value, bool failed)
{
    const unsigned int key = failureKey(cache, mode, value);
    auto *slot = &artFailures[0];
    for (auto &f : artFailures) {
        if (f.key == key) {
            slot = &f;
            break;
        }
        if (f.frame < slot->frame)
            slot = &f;
    }
    if (!failed && slot->key != key)
        return;
    DIntr(); // the GUI thread preempts this one and must not read half of it
    slot->fails = slot->key == key ? slot->fails + 1 : 1;
    slot->key = failed ? key : 0;
    slot->frame = failed ? guiFrameId : 0;
    EIntr();
}

bool ArtWorker::mustPause(const image_cache_t *cache, int mode, const char *value) const
{
    const unsigned int key = failureKey(cache, mode, value);
    for (const auto &f : artFailures)
        if (f.key == key)
            return f.fails > 1 && guiFrameId - f.frame < ART_PAUSE_FRAMES << (f.fails < 5 ? f.fails - 2 : 3);
    return false;
}

void ArtWorker::forgetFailures()
{
    DIntr();
    memset(artFailures, 0, sizeof(artFailures));
    EIntr();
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
    if (list != NULL && list->source != NULL && list->mode != FAV_MODE && list->mode != HTTP_MODE &&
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

