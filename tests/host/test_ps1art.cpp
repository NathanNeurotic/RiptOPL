// HOST-TEST: sdk-headers
// ps1art: a PS1 row probes its disc-id art first and falls back to its name art through ONE (cacheId, UID)
// pair. Runs the REAL cache (texcache.cpp) and the REAL art worker's load/publish (artload.cpp) frame by frame,
// with a fake device that has name art and no id art -- the common POPS library -- and checks that a carousel
// which touches as many rows as the cache has slots settles and stays settled instead of flickering.
#include "ps1art_env.h"
#include "../../src/gfx/artqueue.cpp"
#include "../../src/gfx/artworker.cpp"
#include "../../src/gfx/texcache.cpp"
#include "../../src/gfx/artload.cpp"
#include "check.h"
#include <initializer_list>

// ---- link stand-ins for everything outside the cache the two real sources reach for ----------------------

int guiFrameId, guiInactiveFrames, gEnableArtTar, gCoverArt;
void *_gp;
GameSource::GameSource(short int mode_, char appsPriority_, unsigned char flags_, int delay_, int updateDelay_, unsigned caps)
{
    mode = mode_;
    appsPriority = appsPriority_;
    flags = flags_;
    delay = delay_;
    updateDelay = updateDelay_;
    source = this;
    caps_ = caps;
}
char *GameSource::prefix(item_list_t *) { return NULL; }
unsigned int GameSource::listStamp(item_list_t *) { return 0; }
void GameSource::deleteGame(item_list_t *, int) {}
void *GameSource::game(item_list_t *, int) { return NULL; }
int GameSource::checkVmc(item_list_t *, char *, int) { return -1; }
int GameSource::createVmc(item_list_t *, char *, int, int) { return -1; }
void GameSource::launchVcd(item_list_t *, const char *, config_set_t *) {}
int GameSource::artArchivePath(item_list_t *, char *, int) { return 0; }
void GameSource::launchCue(item_list_t *, const char *, config_set_t *) {}
int GameSource::rowView(item_list_t *, int) { return 0; }
int GameSource::sourceId(item_list_t *, int id) { return id; }
int GameSource::saveCueSettings(item_list_t *, int, const char *, config_set_t *) { return 0; }
char *GameSource::rowPrefix(item_list_t *, int) { return NULL; }
char *GameSource::altArtPrefix(item_list_t *) { return NULL; }
int GameSource::ps1SaveDir(item_list_t *, int, const char *, int *, char *, int, char *, int) { return 0; }
void GameSource::ps1Size(item_list_t *, base_game_info_t *, config_set_t *) {}
static int gAppArtMode = -1, gFavArtMode = -1;
int appGetArtMode(const char *, int *chosen)
{
    if (chosen != NULL)
        *chosen = gAppArtMode >= 0;
    return gAppArtMode;
}
int favGetArtMode(const char *) { return gFavArtMode; }
int hddGetArtArchivePath(item_list_t *, char *, int) { return 0; }
static int gMx4sio; // the BDM page is an MX4SIO card
int bdmModeIsSIO2(int) { return gMx4sio; }
int bgmDiscretionaryIoAllowed(void) { return 1; }
void bgmSetArtPending(int) {}
static char gFocusMusic[256]; // the track named for the highlighted row, "" for the theme music
void bgmFocusGame(const char *path, const char *) { snprintf(gFocusMusic, sizeof(gFocusMusic), "%s", path != NULL ? path : ""); }
int getKeyPressed(int) { return 0; }
void artIndexSetOwnerThread(int) {}
void artIndexSetAbortFlag(volatile int *) {}
void artIndexSetHardAbortFlag(volatile int *) {}
void artIndexInvalidate(void) {}
void artIndexAbortPending(void) {}
void artIndexRequestDiscardPending(void) {}
int artIndexCancelPendingRequested(void) { return 0; }
int artIndexHasPending(void) { return 0; }
int artIndexPumpPending(void) { return 0; }
void rmUnloadTexture(GSTEXTURE *) {}
void rmReleaseTexture(GSTEXTURE *texture)
{
    free(texture->Mem);
    free(texture->Clut);
    texture->Mem = NULL;
    texture->Clut = NULL;
}
int tarLoadFile(TarKind, const char *) { return -1; }
// art.tar with one picture, whose next gTarFaults reads fail
static const char *gTarMember, *gTarDevice;
static int gTarReads, gTarFaults;
const char *tarGetDevicePrefix(TarKind) { return gTarDevice; }
TarEntryBase *tarFind(TarKind, const char *name)
{
    static TarEntryBase entry;
    entry.rawSize = 5;
    return gTarMember != NULL && !strcmp(name, gTarMember) ? &entry : NULL;
}
TarEntryBase *tarFindExact(TarKind, const char *) { return NULL; }
u32 tarRead(TarKind, const TarEntryBase *entry, void *, u32)
{
    gTarReads++;
    return gTarFaults-- > 0 ? 0 : entry->rawSize;
}
static int gTarApplies;
void tarApplyInvalidate(TarKind) { gTarApplies++; }
static int gTarInvalidates;
static unsigned int gTarInvalidateEpoch;
void tarInvalidate(TarKind kind)
{
    gTarInvalidates += kind == TAR_KIND_ART;
    gTarInvalidateEpoch = gArtW.failEpoch;
}
int texLoadFromMemory(GSTEXTURE *texture, const void *, u32)
{
    texture->Mem = (u32 *)malloc(16);
    texture->Width = 4;
    texture->Height = 1;
    return 0;
}
void texPrepareArtForDisplay(GSTEXTURE *, int) {}
int texArtAlias(const char *, char *, int) { return 0; }
void texSetLoadAbortFlag(volatile int *) {}
void texFree(GSTEXTURE *texture)
{
    free(texture->Mem);
    texture->Mem = NULL;
}

// ---- the fake device -------------------------------------------------------------------------------------

static int gDeviceReads;

class FakeSource: public GameSource
{
public:
    FakeSource()
        : GameSource(BDM_MODE, 0, 0, 0, 0, 0)
    {
    }
    int textId(item_list_t *) override { return 0; }
    void init(item_list_t *) override {}
    int needsUpdate(item_list_t *) override { return 0; }
    int update(item_list_t *) override { return 0; }
    int count(item_list_t *) override { return 0; }
    char *name(item_list_t *, int) override { return NULL; }
    int nameLength(item_list_t *, int) override { return 0; }
    char *startup(item_list_t *, int) override { return NULL; }
    void launch(item_list_t *, int, config_set_t *) override {}
    config_set_t *config(item_list_t *, int) override { return NULL; }
    void cleanUp(item_list_t *, int) override {}
    void shutdown(item_list_t *) override {}
    int iconId(item_list_t *) override { return 0; }
    // Name art exists ("NAME*"), disc-id art ("SLUS*") does not, unless gIdArt says so. Cover Art PSBBN's picture
    // (suffix ART_PSBBN_SUFFIX) exists for disc ids when gPsbbnArt says so, and for nothing else.
    int image(item_list_t *, char *, int, char *value, char *suffix, GSTEXTURE *resultTex, short) override
    {
        gDeviceReads++;
        if (!strncmp(value, "BROKEN", 6)) {
            gBrokenReads++;
            if (gBrokenError < 0)
                return gBrokenError;
            resultTex->Mem = (u32 *)malloc(16);
            resultTex->Width = 4;
            resultTex->Height = 1;
            return 0;
        }
        if (!strcmp(suffix, ART_PSBBN_SUFFIX)) {
            gPsbbnReads++;
            if (gPsbbnTransient > 0) {
                gPsbbnTransient--;
                return ERR_FILE_IO;
            }
            if (!gPsbbnArt || strncmp(value, "SLUS", 4) != 0)
                return ERR_BAD_FILE;
            resultTex->Mem = (u32 *)malloc(16);
            resultTex->Width = 2;
            resultTex->Height = 2;
            return 0;
        }
        if (strncmp(value, "NAME", 4) == 0 || (gIdArt && strncmp(value, "SLUS", 4) == 0)) {
            resultTex->Mem = (u32 *)malloc(16);
            resultTex->Width = 4;
            resultTex->Height = 1;
            return 0;
        }
        return ERR_BAD_FILE;
    }
    static int gIdArt, gPsbbnArt, gPsbbnReads, gPsbbnTransient;
    static int gBrokenError, gBrokenReads; // what reading a "BROKEN" picture returns, 0 = it loads
};
int FakeSource::gBrokenError = ERR_BAD_DATA, FakeSource::gBrokenReads = 0;
int FakeSource::gIdArt = 0, FakeSource::gPsbbnArt = 0, FakeSource::gPsbbnReads = 0, FakeSource::gPsbbnTransient = 0;

// ---- the frame loop --------------------------------------------------------------------------------------

#define ROWS 8
struct Row
{
    char id[24], name[256];
    int cacheId, uid;
};
static Row rows[ROWS];
static FakeSource source;

// The art worker, run to empty between frames (it is a lower-priority thread that drains in the vsync gap).
static void drainWorker()
{
    load_image_request_t *req;
    while ((req = gArtQ.pop()) != NULL)
        cacheLoadImage(req);
}

// One frame of a carousel that draws `visible` rows starting at `first`. Returns how many drew the placeholder.
static int frame(image_cache_t *cache, int first, int visible)
{
    int placeholders = 0, r;
    guiFrameId++;
    guiInactiveFrames++;
    for (r = 0; r < visible; r++) {
        Row *row = &rows[(first + r) % ROWS];
        GSTEXTURE *tex = cacheGetTextureIdOrName(cache, &source, &row->cacheId, &row->uid, row->id, row->name, r == visible / 2);
        if (tex == NULL || tex->Mem == NULL)
            placeholders++;
    }
    drainWorker();
    return placeholders;
}

static void resetRows()
{
    for (int r = 0; r < ROWS; r++) {
        snprintf(rows[r].id, sizeof(rows[r].id), "SLUS_%03d.00", r);
        snprintf(rows[r].name, sizeof(rows[r].name), "NAME%d", r);
        rows[r].cacheId = -1;
        rows[r].uid = 0;
    }
}

int main()
{
    gArtW.running = 1;

    // A carousel showing exactly as many rows as the cache has slots: the coverflow warming budget.
    {
        resetRows();
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        int f, flicker = 0;
        for (f = 0; f < 10; f++)
            frame(cache, 0, 5); // settle: id probe, id absent, name load
        CHECK(gTarApplies > 0); // a load starts with tarApplyInvalidate, with Art TAR off too
        int readsSettled = gDeviceReads;
        for (f = 0; f < 200; f++)
            flicker += frame(cache, 0, 5);
        CHECK(flicker == 0);                 // every visible cover keeps its art, every frame
        CHECK(gDeviceReads == readsSettled); // and nothing is read again once settled
        cacheDestroyCache(cache);
    }

    // A list rebuild (new fail generation) re-opens absences, not resident covers: the settled name art stays on
    // screen and nothing is read again.
    {
        resetRows();
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        int f;
        for (f = 0; f < 10; f++)
            frame(cache, 0, 5);
        const unsigned int epoch = gArtW.failEpoch;
        cacheInvalidateFailMemo();
        // art.tar is looked for again too, and first: a cover asked for again must not meet the old index.
        CHECK(gTarInvalidates == 1 && gTarInvalidateEpoch == epoch);
        int before = gDeviceReads, flicker = 0;
        for (f = 0; f < 50; f++)
            flicker += frame(cache, 0, 5);
        CHECK(flicker == 0);
        CHECK(gDeviceReads == before);
        cacheDestroyCache(cache);
    }

    // A list rebuild WITHOUT a new fail generation (a background rescan, an L3 ISO/VCD toggle): every row is reborn
    // with cache_id -1 and no slot. It takes back the name fallback its old self settled on instead of re-reading its
    // id -- whose absence memo the name claim already evicted -- and claiming a slot for it, which on a full cache
    // evicted a visible cover. Before the adoption this cost 10 reads and 14 placeholders per rebuild.
    {
        resetRows();
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        int f;
        for (f = 0; f < 10; f++)
            frame(cache, 0, 5);
        for (int r = 0; r < ROWS; r++) {
            rows[r].cacheId = -1;
            rows[r].uid = -1; // menusys seeds both arrays with -1
        }
        int before = gDeviceReads, flicker = 0;
        for (f = 0; f < 50; f++)
            flicker += frame(cache, 0, 5);
        CHECK(flicker == 0);
        CHECK(gDeviceReads == before);
        cacheDestroyCache(cache);
    }

    // The same rebuild for rows with neither art: they re-find their parked name absence and stay parked.
    {
        resetRows();
        for (int r = 0; r < ROWS; r++)
            snprintf(rows[r].name, sizeof(rows[r].name), "NONE%d", r);
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 8);
        int f;
        for (f = 0; f < 10; f++)
            frame(cache, 0, 5);
        for (int r = 0; r < ROWS; r++) {
            rows[r].cacheId = -1;
            rows[r].uid = -1;
        }
        int before = gDeviceReads;
        for (f = 0; f < 50; f++)
            frame(cache, 0, 5);
        CHECK(gDeviceReads == before);
        CHECK(rows[0].cacheId == CACHE_ID_PS1_BOTH_ABSENT);
        cacheDestroyCache(cache);
    }

    // Scrolling a 5-wide window one row at a time through 8 rows: each row that enters is read at most twice (its
    // id probe and its name), and a window that stops moving settles at once.
    {
        resetRows();
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        int f, step, before = gDeviceReads;
        for (step = 0; step < 16; step++)
            for (f = 0; f < 4; f++)
                frame(cache, step, 5);
        CHECK(gDeviceReads - before <= 2 * (5 + 16));
        for (f = 0; f < 10; f++)
            frame(cache, 16, 5);
        int settled = gDeviceReads, flicker = 0;
        for (f = 0; f < 100; f++)
            flicker += frame(cache, 16, 5);
        CHECK(flicker == 0);
        CHECK(gDeviceReads == settled);
        cacheDestroyCache(cache);
    }

    // Id art added later is picked up once the row's name slot has been evicted and the row asks again.
    {
        resetRows();
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        int f;
        for (f = 0; f < 10; f++)
            frame(cache, 0, 5);
        FakeSource::gIdArt = 1;
        cacheInvalidateFailMemo();
        for (f = 0; f < 10; f++)
            frame(cache, 3, 5); // rows 3..7: rows 5-7 claim slots, evicting rows 0-2
        for (f = 0; f < 10; f++)
            frame(cache, 0, 5);
        CHECK(!cache->slotKeyedOther(rows[0].cacheId, rows[0].id));
        FakeSource::gIdArt = 0;
        cacheDestroyCache(cache);
    }

    // Disc-id art that DOES exist wins, and also settles.
    {
        resetRows();
        FakeSource::gIdArt = 1;
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        int f, flicker = 0;
        for (f = 0; f < 10; f++)
            frame(cache, 0, 5);
        int readsSettled = gDeviceReads;
        for (f = 0; f < 100; f++)
            flicker += frame(cache, 0, 5);
        CHECK(flicker == 0);
        CHECK(gDeviceReads == readsSettled);
        CHECK(!cache->slotKeyedOther(rows[0].cacheId, rows[0].id)); // the id art holds the slot, not the name art
        FakeSource::gIdArt = 0;
        cacheDestroyCache(cache);
    }

    // A picture in art.tar that could not be read once is not an absent one: it is asked for again and shown. The
    // loose-file lookup behind the archive, which finds nothing, used to turn the failed read into an absence.
    {
        resetRows();
        gEnableArtTar = 1;
        gTarMember = "SLUS_000.00_COV.png";
        gTarFaults = 1;
        gTarReads = 0;
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        for (int f = 0; f < 10; f++)
            frame(cache, 0, 5);
        CHECK(gTarReads == 2);
        CHECK(rows[0].cacheId >= 0 && !cache->slotKeyedOther(rows[0].cacheId, rows[0].id));
        CHECK(cache->slotKeyedOther(rows[1].cacheId, rows[1].id)); // no member: an absence, and the name art serves
        const int settled = gDeviceReads;
        for (int f = 0; f < 200; f++)
            frame(cache, 0, 5);
        CHECK(gTarReads == 2 && gDeviceReads == settled);
        gEnableArtTar = 0;
        gTarMember = NULL;
        cacheDestroyCache(cache);
    }

    // An archive on an MMCE card serves the rows of other devices too. Its pictures wait for a quiet pad like the
    // card's own (#340), and a launch hears that the card is in use.
    {
        resetRows();
        gEnableArtTar = 1;
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        const int inactive = guiInactiveFrames;
        guiInactiveFrames = 0;
        gTarDevice = "mass0:";
        CHECK(cacheRequestIsSIO2(&source, rows[0].name) == ART_BUS_OTHER);
        cacheGetTextureEx(cache, &source, &rows[0].cacheId, &rows[0].uid, rows[0].name, ART_RANK_VISIBLE);
        CHECK(gArtQ.queued() == 1);
        gTarDevice = "mmce1:";
        CHECK(cacheRequestIsSIO2(&source, rows[1].name) == ART_BUS_MMCE);
        // An Apps Art Source and an APA game have an archive of their own, so that card is not in use for them.
        FakeSource apps;
        apps.mode = APP_MODE;
        CHECK(cacheRequestIsSIO2(&apps, "App") == ART_BUS_MMCE);
        gAppArtMode = BDM_MODE;
        CHECK(cacheRequestIsSIO2(&apps, "App") == ART_BUS_OTHER);
        gAppArtMode = MMCE_MODE;
        CHECK(cacheRequestIsSIO2(&apps, "App") == ART_BUS_MMCE);
        apps.mode = FAV_MODE;
        gFavArtMode = HDD_MODE;
        CHECK(cacheRequestIsSIO2(&apps, "Game") == ART_BUS_OTHER);
        gAppArtMode = gFavArtMode = -1;
        cacheGetTextureEx(cache, &source, &rows[1].cacheId, &rows[1].uid, rows[1].name, ART_RANK_VISIBLE);
        CHECK(gArtQ.queued() == 1);
        guiInactiveFrames = inactive;
        drainWorker();
        gTarDevice = NULL;
        gEnableArtTar = 0;
        cacheDestroyCache(cache);
    }

    // Neither exists: the row parks both absences in itself and stops asking.
    {
        resetRows();
        for (int r = 0; r < ROWS; r++)
            snprintf(rows[r].name, sizeof(rows[r].name), "NONE%d", r);
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        int f;
        for (f = 0; f < 10; f++)
            frame(cache, 0, 5);
        int readsSettled = gDeviceReads;
        for (f = 0; f < 100; f++)
            frame(cache, 0, 5);
        CHECK(gDeviceReads == readsSettled);
        CHECK(rows[0].cacheId == CACHE_ID_PS1_BOTH_ABSENT);
        cacheDestroyCache(cache);
    }

    // Both absent under a filename serial, then disc verification finds another serial that has art:
    // the row asks for the new id without waiting for a fail-memo invalidation.
    {
        resetRows();
        for (int r = 0; r < ROWS; r++) {
            snprintf(rows[r].id, sizeof(rows[r].id), "SCES_%03d.00", r);
            snprintf(rows[r].name, sizeof(rows[r].name), "NONE%d", r);
        }
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        int f;
        for (f = 0; f < 10; f++)
            frame(cache, 0, 5);
        CHECK(rows[0].cacheId == CACHE_ID_PS1_BOTH_ABSENT);
        int settled = gDeviceReads;
        for (f = 0; f < 10; f++)
            frame(cache, 0, 5);
        CHECK(gDeviceReads == settled); // an unchanged id stays parked
        FakeSource::gIdArt = 1;
        snprintf(rows[0].id, sizeof(rows[0].id), "SLUS_999.00");
        for (f = 0; f < 10; f++)
            frame(cache, 0, 5);
        CHECK(rows[0].cacheId >= 0 && !cache->slotKeyedOther(rows[0].cacheId, rows[0].id));
        CHECK(rows[1].cacheId == CACHE_ID_PS1_BOTH_ABSENT);
        FakeSource::gIdArt = 0;
        cacheDestroyCache(cache);
    }

    // The same, with a new serial that shared the old memo's 16-bit hash (SCES_000.00 and
    // SLUS_164.98 both hashed to 0xcb45): the memo compares the exact id, so the row still asks.
    {
        resetRows();
        for (int r = 0; r < ROWS; r++) {
            snprintf(rows[r].id, sizeof(rows[r].id), "SCES_%03d.00", r);
            snprintf(rows[r].name, sizeof(rows[r].name), "NONE%d", r);
        }
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        int f;
        for (f = 0; f < 10; f++)
            frame(cache, 0, 5);
        CHECK(rows[0].cacheId == CACHE_ID_PS1_BOTH_ABSENT);
        FakeSource::gIdArt = 1;
        snprintf(rows[0].id, sizeof(rows[0].id), "SLUS_164.98");
        for (f = 0; f < 10; f++)
            frame(cache, 0, 5);
        CHECK(rows[0].cacheId >= 0 && !cache->slotKeyedOther(rows[0].cacheId, rows[0].id));
        FakeSource::gIdArt = 0;
        cacheDestroyCache(cache);
    }

    // Two rows with one disc ID and different filenames: only the row whose filename has art may show it.
    for (int miss = 0; miss < 2; miss++) {
        resetRows();
        strcpy(rows[miss].name, "NONE");
        strcpy(rows[1].id, rows[0].id);
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 3);
        Row &hit = rows[1 - miss];
        for (int f = 0; f < 6; f++) {
            frame(cache, 0, 2);
            CHECK(cacheLookupTexture(cache, &rows[miss].cacheId, &rows[miss].uid) == NULL);
        }
        CHECK(cacheLookupTexture(cache, &hit.cacheId, &hit.uid) != NULL);
        CHECK(rows[miss].cacheId == CACHE_ID_PS1_BOTH_ABSENT);
        CHECK(cache->holdsFallback(hit.cacheId, hit.uid, hit.name));
        cacheDestroyCache(cache);
    }

    // The filename can outgrow a slot key. A successful fallback must
    // stay on its own row instead of re-reading both files every frame.
    {
        resetRows();
        memset(rows[0].name + 4, 'x', 145);
        rows[0].name[149] = '\0';
        strcpy(rows[1].id, rows[0].id);
        strcpy(rows[1].name, rows[0].name);
        memcpy(rows[1].name, "NONE", 4);
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 2);
        for (int f = 0; f < 6; f++)
            frame(cache, 0, 2);
        int before = gDeviceReads;
        for (int f = 0; f < 8; f++)
            CHECK(frame(cache, 0, 2) == 1);
        CHECK(rows[0].cacheId >= 0 && rows[1].cacheId == CACHE_ID_PS1_BOTH_ABSENT);
        CHECK(gDeviceReads == before);
        cacheDestroyCache(cache);
    }

    // The rows showed their filename art before their disc IDs were known. An ID without art costs one look then;
    // the picture that is loaded already stays, it is not read and decoded a second time.
    {
        resetRows();
        guiInactiveFrames = ART_MIN_SETTLE_FRAMES;
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 12);
        for (int f = 0; f < 4; f++, drainWorker()) {
            guiFrameId++;
            for (int r = 0; r < 4; r++)
                cacheGetTextureEx(cache, &source, &rows[r].cacheId, &rows[r].uid, rows[r].name, ART_RANK_VISIBLE);
        }
        int before = gDeviceReads;
        for (int f = 0; f < 10; f++)
            CHECK(frame(cache, 0, 4) == 0);
        CHECK(gDeviceReads == before + 4);
        for (int r = 0; r < 4; r++)
            CHECK(cache->holdsFallback(rows[r].cacheId, rows[r].uid, rows[r].name));
        cacheDestroyCache(cache);
    }

    // #211: a view switch reloads the theme without rebuilding the rows. A row made for List's caches must be
    // grown, not indexed past, when Grid brings more; and its pairs from the old load are dropped, since the
    // new caches hand out the same slots and UIDs again.
    {
        int *ids = NULL, *uids = NULL, capacity = 0;
        unsigned int gen = 0;
        CHECK(cacheRowPairsReady(&ids, &uids, &capacity, &gen, 3, 1)); // List: 3 caches
        CHECK(capacity == 3 && gen == 1 && ids[2] == -1 && uids[2] == -1);
        ids[1] = 4;
        uids[1] = 7;
        CHECK(cacheRowPairsReady(&ids, &uids, &capacity, &gen, 3, 1)); // same load: kept
        CHECK(ids[1] == 4 && uids[1] == 7);
        CHECK(cacheRowPairsReady(&ids, &uids, &capacity, &gen, 6, 2)); // Grid: 6 caches, a new load
        CHECK(capacity == 6 && gen == 2);
        for (int i = 0; i < 6; i++)
            CHECK(ids[i] == -1 && uids[i] == -1);
        ids[5] = 1; // the last of the new caches is in bounds (ASan)
        uids[5] = 1;
        CHECK(cacheRowPairsReady(&ids, &uids, &capacity, &gen, 3, 3)); // back to List: reset, kept large
        CHECK(capacity == 6 && gen == 3 && ids[1] == -1 && ids[5] == -1);
        CHECK(!cacheRowPairsReady(&ids, &uids, &capacity, &gen, 0, 4)); // a theme with no game caches
        free(ids);
        free(uids);
    }

    // The highlighted game's own music is looked for beside its covers, on every page that has an ART folder: an
    // MX4SIO and an MMCE page too. Favourites, Apps and HTTP rows have none and get the theme music.
    {
        struct PageSource: public FakeSource
        {
            char *prefix(item_list_t *) override
            {
                static char root[] = "dev3:/";
                return root;
            }
        } page;
        gArtW.updateFocus(&page, "SLUS_000.01");
        CHECK(!strcmp(gFocusMusic, "dev3:/ART/SLUS_000.01_BGM.ogg"));
        gMx4sio = 1;
        gArtW.updateFocus(&page, "SLUS_000.02");
        CHECK(!strcmp(gFocusMusic, "dev3:/ART/SLUS_000.02_BGM.ogg"));
        gMx4sio = 0;
        page.mode = MMCE_MODE;
        gArtW.updateFocus(&page, "SLUS_000.03");
        CHECK(!strcmp(gFocusMusic, "dev3:/ART/SLUS_000.03_BGM.ogg"));
        const short without[] = {FAV_MODE, APP_MODE, HTTP_MODE};
        for (short mode : without) {
            char id[] = "SLUS_100.00";
            id[6] = (char)('0' + mode % 10);
            snprintf(gFocusMusic, sizeof(gFocusMusic), "unset");
            page.mode = mode;
            gArtW.updateFocus(&page, id);
            CHECK(gFocusMusic[0] == '\0');
        }
    }

    // A missed ID on one drive must not park the same ID on another, nor can
    // that second drive's successful read supply art for the original miss.
    {
        resetRows();
        FakeSource other;
        other.mode = source.mode + 1;
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        int slot = -1, uid = 0;
        char id[] = "SLUS_000.01";
        FakeSource::gIdArt = 0;
        CHECK(!cacheGetTexture(cache, &source, &slot, &uid, id));
        drainWorker();
        CHECK(!cacheGetTexture(cache, &source, &slot, &uid, id));
        int second = -1, secondUid = 0;
        FakeSource::gIdArt = 1;
        CHECK(!cacheGetTexture(cache, &other, &second, &secondUid, id));
        drainWorker();
        CHECK(cacheGetTexture(cache, &other, &second, &secondUid, id));
        slot = -1;
        CHECK(!cacheGetTexture(cache, &source, &slot, &uid, id));
        cacheDestroyCache(cache);
    }

    // Cover Art PSBBN: a game's ART/PSBBN picture is read first and marked as one (Cover Shape crops it without a
    // logo trim); a game with none there gets its Normal cover, not marked. Normal never asks for a PSBBN picture.
    {
        resetRows();
        FakeSource::gIdArt = 1;
        FakeSource::gPsbbnArt = 1;
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        GSTEXTURE *tex = NULL;
        int f, cacheId = -1, uid = 0;
        char id[] = "SLUS_000.01", name[] = "NAME0";
        for (f = 0; f < 5; f++, drainWorker())
            tex = cacheGetTexture(cache, &source, &cacheId, &uid, id);
        CHECK(tex != NULL && tex->Mem != NULL && FakeSource::gPsbbnReads == 0 && !cacheIsPsbbnArt(tex)); // Normal
        cacheDestroyCache(cache);

        gCoverArt = COVER_ART_PSBBN;
        cache = cacheInitCache(0, "ART", 1, "COV", 5);
        cacheId = -1, uid = 0;
        for (f = 0; f < 5; f++, drainWorker())
            tex = cacheGetTexture(cache, &source, &cacheId, &uid, id);
        CHECK(tex != NULL && tex->Width == 2 && cacheIsPsbbnArt(tex));
        int nameId = -1, nameUid = 0;
        for (f = 0; f < 5; f++, drainWorker())
            tex = cacheGetTexture(cache, &source, &nameId, &nameUid, name); // no PSBBN picture: its Normal cover
        CHECK(tex != NULL && tex->Width == 4 && !cacheIsPsbbnArt(tex));
        CHECK(!cacheIsPsbbnArt(NULL));
        GSTEXTURE other = {};
        CHECK(!cacheIsPsbbnArt(&other)); // not a cache's picture

        // Changing Cover Art: the next theme load does not carry the covers over; without it they are carried over.
        cacheNewGeneration();
        image_cache_t *next = cacheInitCache(0, "ART", 1, "COV", 5);
        cacheDestroyCache(cache);
        CHECK(next->residentByValue(source.mode, id) != NULL && cacheIsPsbbnArt(next->residentByValue(source.mode, id))); // the mark moves too
        CHECK(next->residentByValue(source.mode, name) != NULL);
        cacheDropCoversOnNextLoad();
        cacheNewGeneration();
        image_cache_t *after = cacheInitCache(0, "ART", 1, "COV", 5);
        cacheDestroyCache(next);
        CHECK(after->residentByValue(source.mode, id) == NULL && after->residentByValue(source.mode, name) == NULL);
        cacheDestroyCache(after);

        // A read fault on the PSBBN picture is not its absence: the cover is not parked missing (nor drawn from the
        // Normal lookup) but asked for again, and the PSBBN picture arrives once the device answers. Here the game
        // has no Normal cover at all, so a fall-through would have parked it.
        FakeSource::gIdArt = 0;
        FakeSource::gPsbbnTransient = 1;
        image_cache_t *retry = cacheInitCache(0, "ART", 1, "COV", 5);
        cacheId = -1, uid = 0;
        int readsBefore = gDeviceReads;
        tex = cacheGetTexture(retry, &source, &cacheId, &uid, id);
        drainWorker();
        CHECK(gDeviceReads == readsBefore + 1); // the PSBBN read only, no Normal lookup after the fault
        for (f = 0; f < 5; f++, drainWorker())
            tex = cacheGetTexture(retry, &source, &cacheId, &uid, id);
        CHECK(cacheId != -2 && tex != NULL && tex->Width == 2 && cacheIsPsbbnArt(tex));
        cacheDestroyCache(retry);
        gCoverArt = COVER_ART_NORMAL;
        FakeSource::gIdArt = 0;
        FakeSource::gPsbbnArt = 0;
    }

    // A picture that cannot be read is asked for again, but ever more rarely. Read every frame, it kept the device
    // busy for as long as its row was on screen, and scans, music, titles and save icons wait for art to go idle.
    {
        struct Shot
        {
            image_cache_t *cache;
            item_list_t *list;
            char value[16];
            int id = -1, uid = 0;
            GSTEXTURE *ask() { return cacheGetTexture(cache, list, &id, &uid, value); }
        };
        FakeSource otherDrive;
        otherDrive.mode = source.mode + 1;
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "SCR", 1), *covers = cacheInitCache(1, "ART", 1, "COV", 1);
        Shot shot = {cache, &source, "BROKEN"};
        GSTEXTURE *tex = NULL;
        int idle = 0;
        auto frames = [&](int count) {
            for (int f = 0; f < count; f++, drainWorker()) {
                guiFrameId++;
                tex = shot.ask();
                idle += !cacheHasPendingArt();
            }
        };
        frames(2);
        CHECK(FakeSource::gBrokenReads == 2); // one fault is made good at the next draw
        frames(598);
        CHECK(FakeSource::gBrokenReads == 5); // ten seconds: the next ones came after 1, 2 and 4 seconds
        CHECK(idle == 595);
        frames(782);
        CHECK(FakeSource::gBrokenReads == 7); // and from then on every 8

        // The pause belongs to that one picture: in another cache, or on another drive, the name is another file.
        Shot cover = {covers, &source, "BROKEN"}, elsewhere = {cache, &otherDrive, "BROKEN"};
        guiFrameId++;
        cover.ask();
        elsewhere.ask();
        drainWorker();
        CHECK(FakeSource::gBrokenReads == 9);

        // It shows once it can be read, which ends the count: the next fault is made good at once again.
        FakeSource::gBrokenError = 0;
        frames(478);
        CHECK(tex == NULL && FakeSource::gBrokenReads == 9);
        frames(2);
        CHECK(tex != NULL && tex->Mem != NULL && FakeSource::gBrokenReads == 10);
        Shot good = {cache, &source, "NAME0"};
        guiFrameId++;
        good.ask(); // takes the only slot
        drainWorker();
        FakeSource::gBrokenError = ERR_FILE_IO;
        frames(2);
        CHECK(FakeSource::gBrokenReads == 12);

        // "New art may have appeared" (Refresh, a list rebuild) asks at once, whatever the pause.
        frames(5);
        CHECK(FakeSource::gBrokenReads == 12);
        cacheInvalidateFailMemo();
        frames(1);
        CHECK(FakeSource::gBrokenReads == 13);
        cacheDestroyCache(cache);
        cacheDestroyCache(covers);

        // A drive that stops answering fails a whole page of covers. Each waits, and the ones that load in between
        // do not cut that short.
        cacheInvalidateFailMemo();
        image_cache_t *grid = cacheInitCache(0, "ART", 1, "COV", 64);
        Shot page[64];
        for (int i = 0; i < 64; i++) {
            page[i] = {grid, &source};
            snprintf(page[i].value, sizeof(page[i].value), "BROKEN%d", i);
        }
        const int before = FakeSource::gBrokenReads;
        for (int f = 0; f < 60; f++, drainWorker()) {
            guiFrameId++;
            for (Shot &row : page)
                row.ask();
            if (f > 1) {
                Shot loads = {grid, &source};
                snprintf(loads.value, sizeof(loads.value), "NAME%d", f);
                loads.ask();
            }
        }
        CHECK(FakeSource::gBrokenReads == before + 2 * 64);
        cacheDestroyCache(grid);
    }

    // Scrolled away: what the frame just drawn did not ask for is dropped, and a cover being read is told to stop.
    {
        resetRows();
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        auto ask = [&](int r) { return cacheGetTextureEx(cache, &source, &rows[r].cacheId, &rows[r].uid, rows[r].name, ART_RANK_VISIBLE); };
        auto frameOf = [&](std::initializer_list<int> wanted) {
            guiFrameId++;
            for (int r : wanted)
                ask(r);
            cacheTickArt();
        };
        frameOf({0, 1});
        load_image_request_t *reading = gArtQ.pop();
        CHECK(reading != NULL && !strcmp(reading->value, "NAME0"));
        frameOf({1, 0, 2});
        CHECK(!reading->abortRequested && gArtQ.queued() == 2); // still wanted
        frameOf({2, 3});
        CHECK(reading->abortRequested && gArtQ.queued() == 2); // NAME0 and NAME1 are gone
        cacheLoadImage(reading);
        drainWorker();
        const int before = gDeviceReads;
        frameOf({0, 1, 2, 3}); // back again: only what was given up is read
        CHECK(ask(2) != NULL && ask(3) != NULL && gArtQ.queued() == 2);
        drainWorker();
        CHECK(ask(0) != NULL && ask(1) != NULL && gDeviceReads == before + 2);
        // A page that asks for nothing, such as the game settings, cancels everything.
        frameOf({4, 5});
        reading = gArtQ.pop();
        guiFrameId++;
        cacheTickArt();
        CHECK(reading->abortRequested && gArtQ.queued() == 0 && gArtQ.pop() == NULL);
        cacheLoadImage(reading);
        CHECK(!cacheHasPendingArt());
        cacheDestroyCache(cache);
    }

    // The picture the screen needs soonest is read next, whatever the order they were asked for in, and a row that
    // moves while its picture waits moves that too (issue 835).
    {
        auto ask = [](image_cache_t *cache, int r, int rank) {
            return cacheGetTextureEx(cache, &source, &rows[r].cacheId, &rows[r].uid, rows[r].name, rank);
        };
        resetRows();
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 8), *bg = cacheInitCache(0, "ART", 1, "BG", 3);
        image_cache_t *icon = cacheInitCache(0, "ART", 1, "ICO", 3);
        guiFrameId++;
        ask(cache, 0, ART_RANK_AHEAD);
        ask(cache, 1, ART_RANK_AHEAD + 1);
        ask(cache, 2, ART_RANK_AHEAD + 2);
        ask(icon, 4, ART_RANK_ICON);
        ask(bg, 3, ART_RANK_BACKGROUND);
        ask(cache, 5, ART_RANK_VISIBLE + 1);
        ask(cache, 6, ART_RANK_VISIBLE + 1); // as far from the cursor: the one asked for first goes first
        guiFrameId++;
        ask(cache, 0, ART_RANK_AHEAD + 1);
        ask(cache, 1, ART_RANK_AHEAD);
        ask(cache, 2, ART_RANK_SELECTED);
        ask(icon, 4, ART_RANK_ICON);
        ask(bg, 3, ART_RANK_BACKGROUND);
        ask(cache, 5, ART_RANK_VISIBLE + 1);
        ask(cache, 6, ART_RANK_VISIBLE + 1);
        cacheTickArt();
        const int order[] = {2, 5, 6, 3, 4, 1, 0};
        for (int r : order) {
            load_image_request_t *req = gArtQ.pop();
            CHECK(req != NULL && !strcmp(req->value, rows[r].name));
            cacheLoadImage(req);
        }
        CHECK(gArtQ.pop() == NULL);
        cacheDestroyCache(cache);
        cacheDestroyCache(bg);
        cacheDestroyCache(icon);

        // Reading ahead leaves two slots free, so the next cover on screen never has to wait for one.
        resetRows();
        cache = cacheInitCache(0, "ART", 1, "COV", 6);
        guiFrameId++;
        for (int r = 0; r < 3; r++)
            ask(cache, r, ART_RANK_VISIBLE + r);
        for (int r = 3; r < 7; r++)
            ask(cache, r, ART_RANK_AHEAD + r);
        CHECK(gArtQ.queued() == 4 && rows[3].cacheId >= 0 && rows[4].cacheId == -1 && rows[6].cacheId == -1);
        ask(cache, 5, ART_RANK_VISIBLE);
        ask(cache, 6, ART_RANK_VISIBLE);
        CHECK(gArtQ.queued() == 6 && rows[5].cacheId >= 0 && rows[6].cacheId >= 0);
        drainWorker();

        // Room is made by the picture nobody needed for longest, of those the last frame used by the one it needed least.
        guiFrameId++;
        const int kept[] = {0, 1, 2, 3, 5};
        for (int r : kept)
            CHECK(ask(cache, r, ART_RANK_VISIBLE + r) != NULL);
        ask(cache, 7, ART_RANK_SELECTED); // takes the place of 6
        drainWorker();
        guiFrameId++;
        CHECK(ask(cache, 7, ART_RANK_SELECTED) != NULL);
        ask(cache, 4, ART_RANK_VISIBLE); // takes the place of 5
        drainWorker();
        for (int r = 0; r < 4; r++)
            CHECK(ask(cache, r, ART_RANK_VISIBLE) != NULL);
        CHECK(ask(cache, 5, ART_RANK_AHEAD) == NULL && ask(cache, 6, ART_RANK_AHEAD) == NULL && gArtQ.queued() == 0);
        cacheDestroyCache(cache);
    }

    // Covers from an MMCE card wait until the buttons rest, and are not started while a direction is held (#340). MX4SIO is
    // on the pad's bus too but gives it back after every 16 KB: its covers load at once, like those of any other drive.
    {
        resetRows();
        FakeSource mmce;
        mmce.mode = MMCE_MODE;
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 5);
        auto ask = [&](item_list_t *list, int r) { return cacheGetTextureEx(cache, list, &rows[r].cacheId, &rows[r].uid, rows[r].name, ART_RANK_VISIBLE); };
        guiInactiveFrames = 0;
        guiFrameId++;
        gArtQ.setNavActive(true);
        ask(&mmce, 0);
        CHECK(gArtQ.queued() == 0 && rows[0].cacheId == -1);
        gMx4sio = 1;
        ask(&source, 1);
        drainWorker();
        CHECK(ask(&source, 1) != NULL);
        gMx4sio = 0;
        guiInactiveFrames = ART_MIN_SETTLE_FRAMES;
        ask(&mmce, 0);
        CHECK(gArtQ.queued() == 1 && gArtQ.pop() == NULL);
        gArtQ.setNavActive(false);
        drainWorker();
        CHECK(ask(&mmce, 0) != NULL);
        cacheDestroyCache(cache);
    }

    // A prior filename-art hit on MMCE/ETH/UDPFS must not invert GameID priority for later rows
    // that have both GameID and filename artwork.
    {
        resetRows();
        FakeSource mmce;
        mmce.mode = MMCE_MODE;
        guiInactiveFrames = ART_MIN_SETTLE_FRAMES;
        gArtQ.setNavActive(false);
        image_cache_t *cache = cacheInitCache(0, "ART", 1, "COV", 4);
        FakeSource::gIdArt = 0;
        for (int f = 0; f < 4; f++, drainWorker()) {
            guiFrameId++;
            cacheGetTextureIdOrName(cache, &mmce, &rows[0].cacheId, &rows[0].uid, rows[0].id, rows[0].name, ART_RANK_VISIBLE);
        }
        CHECK(cache->holdsFallback(rows[0].cacheId, rows[0].uid, rows[0].name));

        FakeSource::gIdArt = 1;
        GSTEXTURE *row1 = NULL;
        for (int f = 0; f < 4; f++, drainWorker()) {
            guiFrameId++;
            row1 = cacheGetTextureIdOrName(cache, &mmce, &rows[1].cacheId, &rows[1].uid, rows[1].id, rows[1].name, ART_RANK_VISIBLE);
        }
        CHECK(row1 != NULL && rows[1].cacheId >= 0);
        CHECK(!cache->holdsFallback(rows[1].cacheId, rows[1].uid, rows[1].name));
        CHECK(!cache->slotKeyedOther(rows[1].cacheId, rows[1].id));
        FakeSource::gIdArt = 0;
        cacheDestroyCache(cache);
    }

    TEST_DONE("ps1art");
}
