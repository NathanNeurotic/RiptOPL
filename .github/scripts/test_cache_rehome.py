"""Compile the real cover cache hand-over and check a destroyed cache's loaded pictures move to the next theme load's caches."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "src/gfx/texcache.cpp").read_text(encoding="utf-8")
header = (root / "include/texcache.h").read_text(encoding="utf-8")


def function(signature, source=source):
    start = source.index(signature)
    brace = source.index("{", start)
    depth, end = 0, brace
    while end < len(source):
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
        if depth == 0:
            break
    assert depth == 0
    return source[start:end]


entry = header[header.index("/// A single cache entry..."):header.index("} cache_entry_t;") + len("} cache_entry_t;")]
cache_class = header[header.index("class ImageCache;"):header.index("/** Initializes the cache subsystem.")]
cache_class = cache_class.replace("private:", "public:")
functions = "\n".join(function(s) for s in (
    "void cacheClearItem(cache_entry_t *item, int freeTxt)",
    "void ImageCache::requestQueued()",
    "void ImageCache::requestFinished()",
    "static int cacheSameArt(",
    "image_cache_t *cacheInitCache(",
    "void cacheNewGeneration(void)",
    "void cacheRehomeLoaded(image_cache_t *from)",
))

worker = (root / "src/gfx/artload.cpp").read_text(encoding="utf-8")
functions += "\n" + function("GSTEXTURE *ImageCache::residentByValue(", worker)
functions += "\n" + function("int ImageCache::adoptFallback(", worker)

# The destroy path calls the hand-over once no art request references the cache, and before it frees the slots.
destroy = function("void cacheDestroyCache(image_cache_t *cache)")
assert destroy.index("cache->activeRequests_ > 0") < destroy.index("cacheRehomeLoaded(cache);") < destroy.index("cacheClearItem(&cache->content_[i], 1);")
assert "*link = cache->nextLive_;" in destroy
themes = (root / "src/gfx/themes.cpp").read_text(encoding="utf-8")
load = themes[themes.index("newT->gameCacheCount = 0;"):themes.index("host::ui().lock();", themes.index("newT->gameCacheCount = 0;"))]
assert "cacheNewGeneration();" in load, "a theme load must start a cache generation before it makes its caches"

program = r'''
#include <assert.h>
#include <new>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#define GS_CLUT_STORAGE_CSM1 0
typedef struct { void *Mem, *Clut; int Vram, VramClut, ClutStorageMode; } GSTEXTURE;
typedef struct {} item_list_t;
static int unloaded, released, guiFrameId = 70, intr;
static void DIntr() { assert(intr++ == 0); }
static void EIntr() { assert(--intr == 0); }
static struct { unsigned int failEpoch; } gArtW = {5};
constexpr int CACHE_ID_PS1_BOTH_ABSENT = -3;
static void rmUnloadTexture(GSTEXTURE *t) { unloaded++; t->Vram = 0; }
static void rmReleaseTexture(GSTEXTURE *t) { assert(!intr); released++; free(t->Mem); t->Mem = NULL; }
@ENTRY@
@CLASS@
@FUNCTIONS@
static void put(image_cache_t *c, int slot, const char *key, int stamp)
{
    cache_entry_t *e = &c->content_[slot];
    e->texture.Mem = malloc(16);
    e->texture.Vram = 1234;
    strcpy(e->key, key);
    e->lastUsed = stamp;
    e->UID = c->nextUID_++;
}
static cache_entry_t *find(image_cache_t *c, const char *key)
{
    for (int i = 0; i < c->count_; i++)
        if (!strcmp(c->content_[i].key, key))
            return &c->content_[i];
    return NULL;
}
static int loaded(image_cache_t *c)
{
    int n = 0;
    for (int i = 0; i < c->count_; i++)
        n += c->content_[i].texture.Mem != NULL;
    return n;
}
int main(void)
{
    // The old layout: the Games cover cache with four covers, one still loading and one known absent, the Apps
    // cover cache (the same art, made after it) with one, and a disc cache.
    cacheNewGeneration();
    image_cache_t *oldCov = cacheInitCache(0, "ART", 1, "COV", 6);
    for (int i = 0; i < 10000; ++i) {
        oldCov->requestQueued(); oldCov->requestQueued();
        oldCov->requestFinished(); assert(oldCov->activeRequests_ == 1);
        oldCov->requestFinished(); assert(oldCov->activeRequests_ == 0 && !intr);
    }
    image_cache_t *oldApps = cacheInitCache(1, "ART", 1, "COV", 6);
    image_cache_t *oldIco = cacheInitCache(2, "ART", 1, "ICO", 4);
    image_cache_t *attr = cacheInitCache(-1, "mass0:/THM/x", 0, "COV", 4); // a theme's own images: never handed over
    put(oldCov, 0, "SLUS_000.01", 10);
    put(oldCov, 1, "SLUS_000.02", 40);
    put(oldCov, 2, "SLUS_000.03", 30);
    put(oldCov, 3, "SLUS_000.04", 20);
    strcpy(oldCov->content_[4].key, "SLUS_000.05"); // loading: the art worker owns it
    oldCov->content_[4].qr = &oldCov;
    oldCov->content_[4].lastUsed = 50;
    strcpy(oldCov->content_[5].key, "SLUS_000.06"); // known absent
    oldCov->content_[5].lastUsed = 0;
    put(oldApps, 0, "APP.ELF", 45);
    put(oldIco, 0, "SLUS_000.01", 10);
    put(attr, 0, "SLUS_000.01", 10);
    void *pixels2 = oldCov->content_[1].texture.Mem;

    // Destroying a cache of the load on screen (shutdown) hands nothing over.
    cacheRehomeLoaded(oldCov);
    assert(loaded(oldCov) == 4 && unloaded == 0);

    // The new layout: another device's cover cache, a smaller Games cover cache (three slots), a roomy Apps cover
    // cache made after it, and no disc cache.
    cacheNewGeneration();
    image_cache_t *newOther = cacheInitCache(0, "mass0:/ART", 0, "COV", 6);
    image_cache_t *newCov = cacheInitCache(1, "ART", 1, "COV", 3);
    image_cache_t *newApps = cacheInitCache(2, "ART", 1, "COV", 8);

    cacheRehomeLoaded(oldCov);
    // The Games covers go to the new Games cover cache, newest first: .02, .03, .04; .01 finds no room and stays.
    // None goes to the Apps cover cache, where the Games page would not find it (the first layout switch read
    // every cover from the device again).
    assert(loaded(newCov) == 3 && find(newCov, "SLUS_000.02") && find(newCov, "SLUS_000.03") && find(newCov, "SLUS_000.04"));
    assert(find(newCov, "SLUS_000.02")->texture.Mem == pixels2 && find(newCov, "SLUS_000.02")->texture.Vram == 0);
    assert(find(newCov, "SLUS_000.02")->lastUsed == 40 && find(newCov, "SLUS_000.02")->UID > 0);
    assert(loaded(newApps) == 0 && loaded(newOther) == 0 && unloaded == 3);
    assert(loaded(oldCov) == 1 && find(oldCov, "SLUS_000.01") && !find(oldCov, "SLUS_000.02"));
    assert(oldCov->content_[4].qr != NULL && !strcmp(oldCov->content_[4].key, "SLUS_000.05")); // loading slot untouched
    assert(oldCov->content_[1].lastUsed == -1 && oldCov->content_[1].texture.Mem == NULL);     // moved slots cleared
    // No two slots of the new cache share pixels, and every UID is its own.
    for (int i = 0; i < 3; i++)
        for (int j = i + 1; j < 3; j++)
            assert(newCov->content_[i].texture.Mem != newCov->content_[j].texture.Mem && newCov->content_[i].UID != newCov->content_[j].UID);

    // The Apps cover goes to the new Apps cover cache; one it holds already stays behind for the caller to free.
    put(oldApps, 1, "APP2.ELF", 44);
    put(newApps, 0, "APP2.ELF", 60);
    cacheRehomeLoaded(oldApps);
    assert(loaded(newApps) == 2 && find(newApps, "APP.ELF") && loaded(newCov) == 3 && unloaded == 4);
    assert(loaded(oldApps) == 1 && find(oldApps, "APP2.ELF"));

    // No cache of the same art in the new load, and a cache that is not game art: nothing moves.
    cacheRehomeLoaded(oldIco);
    cacheRehomeLoaded(attr);
    assert(loaded(oldIco) == 1 && loaded(attr) == 1 && unloaded == 4 && released == 0);
    // Same filename on two drives. Never adopt another device's fallback,
    // including its parked absence, after rebuilding a row.
    auto *slot = find(newCov, "SLUS_000.02");
    slot->sourceMode = 1;
    slot->nameFallback = 1;
    int id = -1, uid = -1;
    GSTEXTURE *picture = nullptr;
    assert(!newCov->residentByValue(2, slot->key));
    assert(newCov->residentByValue(1, slot->key) == &slot->texture);
    assert(!newCov->adoptFallback(2, slot->key, &id, &uid, &picture));
    assert(newCov->adoptFallback(1, slot->key, &id, &uid, &picture) && picture == &slot->texture);
    id = uid = -1;
    slot->lastUsed = 0;
    slot->failEpoch = 5;
    assert(!newCov->adoptFallback(2, slot->key, &id, &uid, &picture) && id == -1);
    assert(newCov->adoptFallback(1, slot->key, &id, &uid, &picture) && id == CACHE_ID_PS1_BOTH_ABSENT);
    puts("PASS: loaded art and parked misses stay with the source page");
    puts("PASS: a destroyed cover cache hands its loaded pictures to the next theme load");
    return 0;
}
'''.replace("@FUNCTIONS@", functions).replace("@CLASS@", cache_class).replace("@ENTRY@", entry)
with tempfile.TemporaryDirectory() as d:
    src = Path(d) / "test.cpp"
    out = Path(d) / "test"
    src.write_text(program, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wno-write-strings", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", str(src), "-o", str(out)], check=True)
    subprocess.run([str(out)], check=True, timeout=10, env={"ASAN_OPTIONS": "detect_leaks=0"})

# A PS1 ID reread clears only the slot number. Hold its resident cover for the same selection.
hold = function("static GSTEXTURE *holdLastBackground(", (root / "src/gfx/themeelems.cpp").read_text(encoding="utf-8"))
program = r'''
#include <cassert>
#include <cstring>
int pixels;
struct GSTEXTURE { int *Mem; } cover{&pixels};
struct image_cache_t {
    const char *type;
    int userId() { return 0; }
    const char *suffix() { return type; }
    bool isKnownAbsent(int state, int) { return state == -2; }
};
struct mutable_image_t { image_cache_t *cache; int lastCacheId, lastUid, lastMode, lastItemId; };
struct item_list_t { int mode, delay; };
struct menu_item { item_list_t *userdata; };
struct menu_list { menu_item *item; };
struct submenu_item { int id, cache_count, *cache_id, *cache_uid, isFolder; };
struct theme { int gameCacheCount; } themeData{1}, *gTheme = &themeData;
int gEnableArt = 1, gEnableBGArt = 1, guiInactiveFrames = 100, BG_HOLD_GRACE_FRAMES = 2;
GSTEXTURE *cacheLookupTexture(image_cache_t *, int *slot, int *uid) {
    return *slot == 2 && *uid == 7 ? &cover : nullptr;
}
@HOLD@
int main() {
    image_cache_t cache{"COV"};
    item_list_t list{3, 0};
    menu_item page{&list};
    menu_list menu{&page};
    int slot = 2, uid = 7;
    submenu_item row{4, 1, &slot, &uid, 0};
    mutable_image_t image{&cache, -1, -1, -1, -1};
    auto draw = [&](GSTEXTURE *pic) { return holdLastBackground(&image, &menu, &row, pic, 1); };
    assert(draw(&cover) == &cover);
    slot = -1;
    assert(draw(nullptr) == &cover);
    row.id++;
    assert(!draw(nullptr));
    slot = 2;
    draw(&cover);
    slot = -1;
    list.mode++;
    assert(!draw(nullptr));
    slot = 2;
    draw(&cover);
    slot = -1;
    uid = -1;
    assert(!draw(nullptr));

    image_cache_t scrCache{"SCR"};
    mutable_image_t scrImage{&scrCache, -1, -1, -1, -1};
    slot = 2;
    uid = 7;
    row.id = 4;
    list.mode = 3;
    auto drawScr = [&](GSTEXTURE *pic) { return holdLastBackground(&scrImage, &menu, &row, pic, 1); };
    assert(drawScr(&cover) == &cover);
    slot = -1;
    assert(drawScr(nullptr) == &cover);
    row.id++;
    assert(!drawScr(nullptr));
}
'''.replace("@HOLD@", hold)
with tempfile.TemporaryDirectory() as d:
    out = Path(d) / "hold"
    subprocess.run(["g++", "-std=c++17", "-x", "c++", "-", "-o", str(out)], input=program, text=True, check=True)
    subprocess.run([str(out)], check=True)
