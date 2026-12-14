#ifndef __GAMEMANAGE_H
#define __GAMEMANAGE_H

// Hide Game and Delete everything, ported from RIPPS2 (akilluminati47/RIPPS2, build 114).

#include "include/iosupport.h"

constexpr const char *HIDDEN_FILE = "hidden.txt"; // in the source's prefix, beside CFG/ and ART/
constexpr int HIDDEN_MAX = 512;                   // games one device's list keeps
constexpr int HIDDEN_NAME_MAX = 256;

extern int gShowHidden; // Settings: list hidden games anyway, so they can be shown again

void hiddenInit(void);
// 1 when the source's mode and mount can keep a hidden.txt list.
int hiddenHasPrefix(item_list_t *source);
// The prefix the source keeps hidden.txt in, copied to out; 0 when it keeps none. No I/O.
int hiddenPrefixOf(item_list_t *source, char *out, int size);
// The number of hidden games in the list already read for this source, or -1 when none is held. No I/O,
// so the GUI thread may ask while building a menu.
int hiddenCachedCount(item_list_t *source);
// The source's list was read again (I/O thread): read its hidden list again too. source is the
// real list (a module's support), never a proxy copy.
void hiddenReload(item_list_t *source);
// 1 when the source's hidden list names this game. Loads the list once.
int hiddenHas(item_list_t *source, int ps1, const char *name);
// Adds (hide = 1) or removes a game. 1 saved, 0 the list could not be written, -1 the source keeps
// no list. The caller rebuilds the pages (menusys.cpp hiddenRefresh).
int hiddenSet(item_list_t *source, int ps1, const char *name, int hide);

typedef struct
{
    char name[HIDDEN_NAME_MAX];
    unsigned char ps1;
    unsigned char hidden;
} hidden_entry_t;

// Read the source's hidden.txt again from the device (hidden.txt may have been edited on a PC since the list
// was cached). Blocks on the device: call it from the I/O worker, never the menu. 0 read, -1 no list kept,
// -2 the file could not be read.
int hiddenReadFresh(item_list_t *source);
// Copy the source's hidden entries as hiddenReadFresh last read them; never reads the device. *changed (may
// be NULL) is 1, once, when that read found other names than the cached list (edited elsewhere): the source's
// pages need a refresh. Returns copied count (>= 0), -1 if the source keeps no list, -2 if the list could not
// be read or was not read for this mount (never shown as an empty list), or -3 if it holds names this cannot
// keep (more than HIDDEN_MAX, or too long): offering edits would only fail at Save.
int hiddenCopyEntries(item_list_t *source, hidden_entry_t *out, int maxCount, int *changed);
// Reload hidden.txt, apply all hide/unhide changes in memory, and write once with rollback on failure.
// Returns 1 saved, 0 read/write error, -1 if the source keeps no list.
int hiddenApplyChanges(item_list_t *source, const hidden_entry_t *changes, int count);

// Row helpers, defined in src/ui/menusys.cpp beside the menus that use them.
// 1 when this row of a page (device page or Favourites/All Games) is a hidden game.
int hiddenRow(item_list_t *support, int id);

// Delete everything: the game's parts, and its CFG, art and cheats unless another copy of the game
// on the same page uses them. VMC saves are kept.
enum { GM_FILE_CFG = 0,
       GM_FILE_ART,
       GM_FILE_CHT };
constexpr int GM_MAX_FILES = 64;
typedef struct
{
    int parts, cfg, art, cht, shared, count;
    struct
    {
        char path[256];
        int what;
    } files[GM_MAX_FILES];
} gm_delete_plan_t;

// Fills plan for a PS2 game row of a device page. 0 when the row is not a game this can delete.
int gmPlanDelete(item_list_t *support, int id, gm_delete_plan_t *plan);
// Removes the planned extras; returns how many could not be removed.
int gmDeleteExtras(const gm_delete_plan_t *plan);

#endif
