#ifndef __GAMEMANAGE_H
#define __GAMEMANAGE_H

// Hide Game and Delete everything, ported from RIPPS2 (akilluminati47/RIPPS2, build 114).

#include "include/iosupport.h"

constexpr const char *HIDDEN_FILE = "hidden.txt"; // in the source's prefix, beside CFG/ and ART/
constexpr int HIDDEN_MAX = 512;                   // games one device's list keeps
constexpr int HIDDEN_NAME_MAX = 256;
constexpr int HIDDEN_FILE_MAX = HIDDEN_MAX * (HIDDEN_NAME_MAX + 3); // largest hidden.txt read: HIDDEN_MAX "0<tab>name\n"

extern int gShowHidden; // Settings: list hidden games anyway, so they can be shown again

void hiddenInit(void);
// 1 when the source's mode and mount can keep a hidden.txt list.
int hiddenHasPrefix(item_list_t *source);

// The device a row was read from, as it stood when the row was copied. A hidden list is written back only while
// its source still holds that device: a stick swapped in the meantime answers at the same path.
typedef struct
{
    char prefix[160];
    unsigned int stamp;      // the list the row came from (GameSource::listStamp)
    unsigned int generation; // the BDM generation then; other devices have none
    unsigned int volume;     // the BDM volume the slot was identified as then (bdmModeVolumeId); 0 elsewhere or unknown
} hidden_mount_t;
// Copied with the row, while the I/O worker is paused. 0 when the source keeps no list. No I/O.
int hiddenMountOf(item_list_t *source, hidden_mount_t *mount);
// 1 while the source still holds that device and the row was read from it. No I/O.
int hiddenMountIs(item_list_t *source, const hidden_mount_t *mount);
// The number of hidden games in the list already read for this source, or -1 when none is held. No I/O,
// so the GUI thread may ask while building a menu.
int hiddenCachedCount(item_list_t *source);
// The source's list was read again (I/O thread): read its hidden list again too. source is the
// real list (a module's support), never a proxy copy.
void hiddenReload(item_list_t *source);
// The functions below that wait for the list's lock or read or write hidden.txt run on the I/O worker
// only: a read from MX4SIO, MMCE or an SMB share can take seconds, and the menu thread must keep drawing.
// The menu hands them to the worker (menusys.cpp hiddenJobStart) and never calls them itself.
//
// 1 when the source's hidden list names this game. Loads the list once.
int hiddenHas(item_list_t *source, int ps1, const char *name);
// As hiddenHas, but tells a list that could not be read from a game that is not on it: 1 hidden, 0 not
// hidden (or the source keeps no list), -1 the list could not be read for this mount. A list whose last
// read failed is read again.
int hiddenLookup(item_list_t *source, int ps1, const char *name);
// Adds (hide = 1) or removes a game of that mount. 1 saved, 0 the list could not be written, -1 the source keeps
// no list, HIDDEN_DEVICE_CHANGED the source holds another device now: nothing was written. The caller rebuilds the
// pages (menusys.cpp hiddenRefresh).
constexpr int HIDDEN_DEVICE_CHANGED = -2;
int hiddenSet(item_list_t *source, int ps1, const char *name, int hide, const hidden_mount_t *mount);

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
// Copy the source's hidden entries as hiddenReadFresh last read them; for the menu thread: it never reads the
// device and never waits for the lock. *changed (may be NULL) is 1, once, when that read found other names than
// the cached list (edited elsewhere): the source's pages need a refresh. Returns copied count (>= 0), -1 if the
// source keeps no list, -2 if the list could not be read, was not read for this mount, or the I/O worker holds
// it (never shown as an empty list), or -3 if it holds names this cannot keep (more than HIDDEN_MAX, one too
// long, or a file too big to read whole): offering edits would only fail at Save.
int hiddenCopyEntries(item_list_t *source, hidden_entry_t *out, int maxCount, int *changed);
// Reload hidden.txt, apply all hide/unhide changes in memory, and write once with rollback on failure.
// Returns as hiddenSet.
int hiddenApplyChanges(item_list_t *source, const hidden_entry_t *changes, int count, const hidden_mount_t *mount);

// Row helpers, defined in src/ui/menusys.cpp beside the menus that use them. I/O worker only, as hiddenHas.
// 1 when this row of a page (device page or Favourites/All Games) is a hidden game.
int hiddenRow(item_list_t *support, int id);
// As hiddenRow; *offer (may be NULL) is set to 1 when the game menu may offer Hide Game / Show Game Again for
// the row: a game whose source keeps a hidden list it can write.
int hiddenRowInfo(item_list_t *support, int id, int *offer);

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
