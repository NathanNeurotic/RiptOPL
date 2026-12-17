// GameSource: the base class of the game sources; defaults for the optional methods. See gamesource.h.

#include "include/opl.h"
#include "include/config.h"
#include "include/favsupport.h"
#include "include/gamesource.h"
#include "include/libview.h"
#include "include/cuesupport.h" // cueIsCueEntry, cueImageFormat
#include "include/supportbase.h" // sbResolvePs1Size
#include "include/hddsupport.h"
#include "include/vcdsupport.h"  // PS1_ROW_* + the PS1-row id memo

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
unsigned int GameSource::listStamp(item_list_t *) { return 0; }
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

int GameSource::ps1ArtId(item_list_t *itemList, int id, const char *startup, char *out, int outSize, bool requestId, bool idOnly, bool selected)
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
    char partition[64];
    const char *root = ps1IdRoot(itemList, id, partition, sizeof(partition));
    if (root == NULL)
        return idOnly ? -1 : 0;

    // Deep artwork lookahead may use a known serial or the filename, but must not
    // open disc images ahead of the visible games. Only a selected row lacking the
    // required art key gets priority over speculative artwork.
    const int known = gVcdSupport.rowIdCached(startup, kind, out, outSize, root, true);
    // ID-only art uses a known filename serial immediately. Other metadata may still verify
    // it independently; the artwork cache checks the key if that answer changes.
    if (selected && requestId && known == -2 && root != NULL) {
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
    if (requestId && (known == 0 || (!idOnly && known > 0))) {
        // A tracked pending row needs no path reconstruction. For selected rows, a
        // structurally unqueueable request must settle instead of holding the UI forever.
        if (!gVcdSupport.requestRowId(startup, kind, 1, root, selected && known == 0) && selected && known == 0)
            return -1;
    }
    return known < 0 ? -1 : known;
}

const char *GameSource::fallbackAttribute(item_list_t *itemList, int id, int rowView, const char *attr)
{
    if (itemList == NULL || attr == NULL)
        return NULL;
    const bool wantMedia = !strcmp(attr, CONFIG_ITEM_MEDIA);
    const bool wantFormat = !strcmp(attr, CONFIG_ITEM_FORMAT);
    if (!wantMedia && !wantFormat)
        return NULL;

    bool isPs1 = (rowView == LIB_VIEW_PS1);
    item_list_t ownerView;
    if (itemList->mode == FAV_MODE) {
        const int srcMode = favGetItemSourceMode(id);
        const int kind = favGetItemKind(id);
        if (srcMode == APP_MODE || kind == FAV_KIND_ELF)
            return wantMedia ? "APP" : "ELF";
        if ((srcMode == MMCE_MODE || srcMode == MMCE_MODE1) && (kind == FAV_KIND_VCD || kind == FAV_KIND_CUE))
            return wantMedia ? "CD" : (kind == FAV_KIND_VCD ? "VCD" : NULL);
        item_list_t *owner = gFavSupport.sourceItem(id, &ownerView, &id);
        if (owner == NULL)
            return NULL;
        itemList = owner;
        isPs1 = (kind == FAV_KIND_VCD || kind == FAV_KIND_CUE);
    }

    if (itemList->mode == APP_MODE)
        return wantMedia ? "APP" : "ELF";

    if (isPs1) {
        if (wantMedia)
            return "CD";
        int ember = 0;
        const base_game_info_t *row = hasGame() ? static_cast<const base_game_info_t *>(game(itemList, id)) : NULL;
        if (!ps1RowKind(itemList, id, &ember))
            return NULL;
        if (!ember)
            return (row != NULL && row->media == CUE_IMAGE_CUE) ? "CUE" : "VCD";
        return row != NULL ? cueImageFormat(row) : NULL;
    }

    if (!hasGame())
        return NULL;
    if (itemList->mode == HDD_MODE) {
        const hdl_game_info_t *hdl = static_cast<const hdl_game_info_t *>(game(itemList, id));
        if (hdl == NULL)
            return NULL;
        return wantMedia ? (hdl->disctype == SCECdPS2CD ? "CD" : "DVD") : NULL;
    }

    const base_game_info_t *row = static_cast<const base_game_info_t *>(game(itemList, id));
    if (row == NULL || row->format == GAME_FORMAT_FOLDER)
        return NULL;
    if (wantMedia) {
        if (row->media == SCECdPS2CD)
            return "CD";
        if (row->media != 0)
            return "DVD";
        return NULL;
    }
    if (row->format == GAME_FORMAT_USBLD)
        return "UL";
    if (!strcasecmp(row->extension, ".zso"))
        return "ZSO";
    if (!strcasecmp(row->extension, ".iso"))
        return "ISO";
    return NULL;
}
