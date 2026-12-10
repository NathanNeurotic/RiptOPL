// GameSource: the base class of the game sources; defaults for the optional methods. See gamesource.h.

#include "include/opl.h"
#include "include/gamesource.h"
#include "include/cuesupport.h"  // cueIsCueEntry
#include "include/supportbase.h" // sbResolvePs1Size
#include "include/vcdsupport.h"  // PS1_ROW_* + the PS1-row id memo
#include "include/riptlite.h"
#if !defined(RIPTOPLITE_MODULAR) || LITE_HAS_APA
#include "include/hddsupport.h"
#endif

GameSource::GameSource(short int mode_, char appsPriority_, unsigned char flags_, int delay_, int updateDelay_, unsigned caps)
{
    mode = mode_;
    appsPriority = appsPriority_;
    enabled = 0;
    flags = flags_;
    delay = delay_;
    updateDelay = updateDelay_;
    priv = NULL;
    owner = NULL;
    viewOverride = 0;
    source = this;
    caps_ = caps;
}

char *GameSource::prefix(item_list_t *) { return NULL; }
void GameSource::deleteGame(item_list_t *, int) {}
void *GameSource::game(item_list_t *, int) { return NULL; }
int GameSource::checkVmc(item_list_t *, char *, int) { return -1; }
int GameSource::createVmc(item_list_t *itemList, char *name, int createSize, int) { return checkVmc(itemList, name, createSize); }
void GameSource::launchVcd(item_list_t *, const char *, config_set_t *) {}
int GameSource::artArchivePath(item_list_t *, char *, int) { return 0; }
void GameSource::launchCue(item_list_t *, const char *, config_set_t *) {}
int GameSource::rowView(item_list_t *, int) { return 0; }
int GameSource::sourceId(item_list_t *, int id) { return id; }
int GameSource::saveCueSettings(item_list_t *, int, const char *, config_set_t *) { return 0; }
char *GameSource::rowPrefix(item_list_t *itemList, int) { return hasPrefix() ? prefix(itemList) : NULL; }
char *GameSource::altArtPrefix(item_list_t *) { return NULL; }
int GameSource::ps1SaveDir(item_list_t *, int, const char *, int *, char *, int, char *, int) { return 0; }
void GameSource::ps1Size(item_list_t *itemList, base_game_info_t *game, config_set_t *config)
{
    if (hasPrefix())
        sbResolvePs1Size(game, prefix(itemList), config);
}

int GameSource::ps1RowKind(item_list_t *itemList, int id, int *ember)
{
    const base_game_info_t *row = hasGame() ? (const base_game_info_t *)game(itemList, id) : NULL;
    if (row == NULL)
        return 0;
    *ember = cueIsCueEntry(row);
    return *ember || strcasecmp(row->extension, ".VCD") == 0;
}

const char *GameSource::ps1IdRoot(item_list_t *itemList, int id, char *buf, int bufSize)
{
    if (itemList == NULL)
        return NULL;
    if (itemList->mode == HDD_MODE) {
#if !defined(RIPTOPLITE_MODULAR) || LITE_HAS_APA
        return hddPs1IdPartition(itemList, id, buf, bufSize) ? buf : NULL;
#else
        return NULL;
#endif
    }
    return rowPrefix(itemList, id);
}

int GameSource::ps1ArtId(item_list_t *itemList, int id, const char *startup, char *out, int outSize, bool verifyNamedId, bool idOnly, bool selected)
{
    // Favourites match the art value against fav identities (favGetArtMode); keep them name-keyed.
    if (itemList->mode == FAV_MODE || itemList->mode == APP_MODE || !hasGame())
        return 0;
    const base_game_info_t *row = (const base_game_info_t *)game(itemList, id);
    if (row == NULL)
        return 0;
    int kind = PS1_ROW_VCD;
    if (cueIsCueEntry(row))
        kind = PS1_ROW_CUE;
    else if (strcasecmp(row->extension, ".VCD") != 0)
        return 0;
    const char *root = rowPrefix(itemList, id);
    char partition[64];
    if (itemList->mode == HDD_MODE) {
#if !defined(RIPTOPLITE_MODULAR) || LITE_HAS_APA
        // The PFS data home is not the game partition. Use its recorded APA owner.
        if (!hddPs1IdPartition(itemList, id, partition, sizeof(partition)))
            return idOnly ? -1 : 0;
        root = partition;
#else
        return idOnly ? -1 : 0;
#endif
    }
    // Deep artwork lookahead may use a known serial or the filename, but must not
    // open disc images ahead of the visible games. Only a selected row lacking the
    // required art key gets priority over speculative artwork.
    const int known = gVcdSupport.rowIdCached(startup, kind, out, outSize, root, true);
    // ID-only art uses a known filename serial immediately. Other metadata may still verify
    // it independently; the artwork cache checks the key if that answer changes.
    if (selected && verifyNamedId && known == -2 && root != NULL) {
        char dir[256], deviceRoot[256];
        const char *scanRoot = root;
        // BDM and MMCE PS1 libraries live at the physical root, not the PS2 prefix.
        if ((itemList->mode >= BDM_MODE && itemList->mode <= BDM_MODE_LAST) || isMmceMode(itemList->mode)) {
            const char *colon = strchr(root, ':');
            if (colon == NULL || colon - root >= (int)sizeof(deviceRoot) - 3)
                return known;
            snprintf(deviceRoot, sizeof(deviceRoot), "%.*s/", (int)(colon - root + 1), root);
            scanRoot = deviceRoot;
        }
        bool haveDir;
        if (itemList->mode == HDD_MODE || kind == PS1_ROW_CUE)
            haveDir = snprintf(dir, sizeof(dir), "%s", scanRoot) < (int)sizeof(dir);
        else
            haveDir = vcdBuildPopsDir(scanRoot, row->vcdFolder, dir, sizeof(dir));
        if (haveDir && gVcdSupport.requestRowId(startup, kind, 1, root, true, dir))
            return 0; // selected recovery accepted; keep artwork pending, never fall back in ID-only mode
    }
    if (verifyNamedId && (known == 0 || (!idOnly && known > 0))) {
        // A tracked pending row needs no path reconstruction. For selected rows, a
        // structurally unqueueable request must settle instead of holding the UI forever.
        if (!gVcdSupport.requestRowId(startup, kind, 1, root, selected && known == 0) && selected && known == 0)
            return -1;
    }
    return known < 0 ? -1 : known;
}
