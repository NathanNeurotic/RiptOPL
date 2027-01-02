/*
  Copyright 2009, Ifcaro & volca
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.
*/

#include "include/sema_lock.h"
#include "include/diaglog.h"     // the hardware log, DIAG.TXT (RIPPS2 build 115)
#include "include/drivestatus.h" // Drive Status (RIPPS2 build 114)
#include "include/guifilemgr.h"  // File Manager (after RIPPS2's Memory Files)
#include "include/opl.h"
#include "include/riptlite.h"
#include "include/cfgtitle.h"
#include "include/diag.h"
#include "include/menusys.h"
#include "include/setui.h"
#include "include/guimodal.h"
#include "include/uidraw.h"
#include "include/dia.h"
#include "include/supportbase.h" // sbSetConfigStatSize -- defer the #Size stat off the scroll path
#include "include/cuesupport.h"
#include "include/iosupport.h"
#include "include/renderman.h"
#include "include/fntsys.h"
#include "include/lang.h"
#include "include/themes.h"
#include "include/pad.h"
#include "include/gui.h"
#include "include/guiscreens.h"
#include "include/coverglide.h"
#include "include/guigame.h"
#include "include/guiint.h" // gGuiScreenWidth, gGuiScreenHeight -- the launch cover
#include "include/system.h"
#ifdef RETROACHIEVEMENTS
#include "include/discsupport.h"
#include "include/achievements.h"
#include "include/ranet.h"
#include "include/rapatch.h"
#include "include/ethsupport.h"
#include "include/udpfssupport.h"
#endif
#include "include/texcache.h"
#include "include/ioman.h"
#include "include/mmcesupport.h"
#include "include/sound.h"
#include "include/gamesource.h"
#include "include/favsupport.h"   // gFAVStartMode -- the Favourites tab counts as "something to show"
#include "include/gamemanage.h"   // Hide Game and Delete everything (RIPPS2)
#include "include/grid.h"         // gridRowStep, gridPageStep, gridAtRowStart -- the Grid view's keys
#include "include/folderbrowse.h" // menuFolderResetLeaving -- leave a device page at its folder root
#include "include/vcdsupport.h"   // VCD launches never use Neutrino
#include "include/letters.h"      // titleLetter -- the letter menu
#include "include/libview.h"      // libViewActive / libListViewActive -- which list this page shows
#include "include/bdmsupport.h"   // bdmModeIsPCCF() and the other BDM device checks
#include "include/hddsupport.h"   // hdl_game_info_t -- the RA check hashes an HDLoader install
#ifdef RIPTOPL_UPDATER
#include "include/selfupdate.h" // selfUpdateMenu -- Check for Updates
#endif
#include <algorithm>
#include <assert.h>
#include <delaythread.h>
#include <time.h> // clock() -- Random Game seed

// The Start menu's own motion, in frames it was drawn (menuRenderMenu).
constexpr int MENU_START_FRAMES = 8;
static int menuStartFrame = MENU_START_FRAMES; // 0 when it opens: the panel slides in from the left
static int menuStartBack = MENU_START_FRAMES;  // 0 when a full screen it opened closes: it fades back in

enum MENU_IDs {
    MENU_SETTINGS = 0,
    // Retired Network Update slot. Keep subsequent menu IDs stable even though the item itself is gone.
    MENU_RETIRED_NETWORK_UPDATE,
    MENU_NBD,
    MENU_DRIVE_STATUS, // RIPPS2 build 114 (akilluminati47): drives, their space, DIAG.TXT
    MENU_ABOUT,
    MENU_SAVE_CHANGES,
    MENU_EXIT,
    MENU_POWER_OFF,
    MENU_LAUNCH_PS2_DISC,
    MENU_MMCE,
    MENU_RANDOM_GAME,
#ifdef RETROACHIEVEMENTS
    MENU_RA_DISC_CHECK,
    MENU_RA_ACHIEVEMENTS,
    MENU_RA_DISC_LAUNCH,
#endif
    MENU_FILE_MANAGER, // after RIPPS2's Memory Files browser (akilluminati47)
    MENU_HIDE_GAMES,   // Manage Hidden Games checklist
    MENU_UPDATE,       // Check for Updates (src/ui/selfupdate.cpp)
    MENU_DATE_TIME,
    MENU_LAUNCH_NEUTRINO_DISC,
};

enum GAME_MENU_IDs {
    GAME_COMPAT_SETTINGS = 0,
    GAME_CHEAT_SETTINGS,
    GAME_GSM_SETTINGS,
    GAME_VMC_SETTINGS,
#ifdef PADEMU
    GAME_PADEMU_SETTINGS,
    GAME_PADMACRO_SETTINGS,
#endif
    GAME_OSD_LANGUAGE_SETTINGS,
    GAME_SAVE_CHANGES,
    GAME_TEST_CHANGES,
    GAME_REMOVE_CHANGES,
    GAME_RENAME_GAME,
    GAME_DELETE_GAME,
    GAME_HIDE_GAME,
#ifdef RETROACHIEVEMENTS
    // Appended last, and only in the RA flavour: menuRenderGameMenu's extra-spacing arithmetic keys
    // on these enum positions, so RA entries must not shift the existing ones.
    GAME_RA_CHECK,
    GAME_RA_TEST,
    GAME_RA_ACHIEVEMENTS,
    GAME_RA_PATCHES,
#endif
};

enum APP_MENU_IDs {
    APP_RENAME = 0,
    APP_DELETE,
    APP_GLOBAL_PS_SETTINGS,
    APP_EMBER_GAME_SETTINGS,
    APP_HIDE_GAME,
};

// global menu variables
static menu_list_t *menu;
static menu_list_t *selected_item;

static int actionStatus;
static int menuSaveResult; // last per-game configWrite() result, published by _menuSaveConfig
static int itemConfigId;
static config_set_t *itemConfig;
static bool itemConfigBorrowed; // foreground uses this cache object outside menuSemaId
// Owner of itemConfigId, including while an async read is in flight. IDs are only indices within a
// list, so (id == id) across two tabs is not the same game/config. This also lets X/Triangle safely
// reuse the browse-prefetched config instead of forcing a second device read.
static item_list_t *itemConfigList;
// Protected by menuSemaId; generations distinguish invalidation followed by the same list/id.
static unsigned char itemConfigWorkerPending;
static unsigned int itemConfigGeneration;
static unsigned int itemConfigSerialRefreshGeneration;
static unsigned int itemConfigRetryFrame;
// One Info/#Size worker at a time, with a latest-wins target. Repeated enter/back/enter on the
// SAME row does not queue duplicate CFG+stat reads; moving to another row while one is active replaces
// the requested target and the worker loops to that newest row before releasing its latch.
static unsigned char infoSizeWorkerPending;
static item_list_t *infoSizeRequestList;
static int infoSizeRequestId = -1;
static unsigned int infoSizeRequestGeneration;

static u8 parentalLockCheckEnabled = 1;

// "main menu submenu"
static submenu_list_t *mainMenu;
// active item in the main menu
static submenu_list_t *mainMenuCurrent;

// "game settings submenu"
static submenu_list_t *gameMenu;
// active item in game settings
static submenu_list_t *gameMenuCurrent;

static submenu_list_t *appMenu;
static submenu_list_t *appMenuCurrent;

static s32 menuSemaId = -1;

/* HINT-LIST LOCK. Deliberately its OWN semaphore, and deliberately not guiLock.
 *
 * menu_item_t::hints is a linked list that the IO WORKER rebuilds -- moduleUpdateMenuInternal()
 * calls menuRemoveHints() to free every node and then menuAddHint() several times to malloc and
 * relink -- while the GUI thread walks that same list every frame in themes.c drawHintText(), twice
 * (guiAlignMenuHints() to align, then again to draw). Unserialized, a draw landing mid-rebuild
 * follows a freed ->next into memory already handed back out.
 *
 * guiLock() is the WRONG lock for this even though it does exclude the renderer: guiStartFrame()
 * takes it and guiEndFrame() releases it after rmEndFrame()'s vsync wait, so it is held for
 * essentially a whole frame. Taking that on a per-device-update path stalls the io worker ~16 ms
 * every time a device appears or vanishes, which measurably disturbed unrelated timing.
 *
 * This one is held only for the list work itself -- a few frees and mallocs, or one traversal --
 * so the worst a waiter ever sees is microseconds.
 *
 * CALLER-LOCKED. menuAddHint()/menuRemoveHints() do NOT lock internally: a rebuild is many calls and
 * must be atomic as a whole, and this semaphore is not recursive. Every caller brackets its own
 * sequence with menuHintsLock()/menuHintsUnlock().
 */
static s32 menuHintSemaId = -1;
static ee_sema_t menuHintSema;

void menuHintsLock(void)
{
    // Not-ready guard, same shape as guiLock(): hints are built during init before menuInit() has
    // created this, and everything is single-threaded until the GUI and IO threads exist.
    if (menuHintSemaId < 0)
        return;
    WaitSema(menuHintSemaId);
}

void menuHintsUnlock(void)
{
    if (menuHintSemaId < 0)
        return;
    SignalSema(menuHintSemaId);
}
static s32 menuListSemaId = -1;
static ee_sema_t menuSema;

// The selected row, for the Apps and Game menu actions (Rename, Delete, Hide).
//
// The IO thread can rebuild a device's game list at any time: clearMenuGameList frees the rows under
// guiLock, the source's update then rewrites its own game array outside it, and the new rows arrive
// later as deferred GUI ops. These actions open dialogs that stay up for seconds, so a rebuild can
// land in the middle of one. Reading selected_item->item->current after a dialog then reads a freed
// row, and an id read before the dialog can name a different game after it (a rescan renumbers rows).
//
// So an action copies the row first (menuRowCopy) and works from the copy. Before it reads the
// device's list or writes anything it calls menuRowBeginEdit, which pauses the IO thread and checks
// the row is still the same game. No lock is held across a dialog: guiLock is not recursive and a
// dialog renders frames, which take it.
typedef struct
{
    item_list_t *support;
    int id;
    int favourited;
    int isFolder;
    char text[256];
    char title[CFG_TITLE_MAX]; // the CFG title the row shows instead of text, or ""
} menu_row_t;

// Caller holds guiLock.
static int menuRowMatches(const menu_row_t *row)
{
    if (selected_item == NULL || selected_item->item == NULL || selected_item->item->current == NULL)
        return 0;
    submenu_item_t *item = &selected_item->item->current->item;
    return static_cast<item_list_t *>(selected_item->item->userdata) == row->support && item->id == row->id &&
           strncmp(item->text != NULL ? item->text : "", row->text, sizeof(row->text) - 1) == 0;
}

// Copy the selected row. 0 when there is none, e.g. while its list is being rebuilt.
static int menuRowCopy(menu_row_t *row)
{
    int ok = 0;

    guiLock();
    if (selected_item != NULL && selected_item->item != NULL && selected_item->item->current != NULL) {
        submenu_item_t *item = &selected_item->item->current->item;
        row->support = static_cast<item_list_t *>(selected_item->item->userdata);
        row->id = item->id;
        row->favourited = item->favourited;
        row->isFolder = item->isFolder;
        snprintf(row->text, sizeof(row->text), "%s", item->text != NULL ? item->text : "");
        snprintf(row->title, sizeof(row->title), "%s", cfgTitleForRow(row->support, row->id) != NULL ? cfgTitleSortName(row->support, row->id, "") : "");
        ok = 1;
    }
    guiUnlock();
    return ok;
}

// Pause the IO thread and check the row is still the one the action started on. On 1 the caller may
// read the device's list and write to the device, then must call menuRowEndEdit -- before queueing
// any IO work, which is refused while the thread is paused. On 0 nothing is paused, and the user has
// been told why unless they cancelled the wait themselves.
static int menuRowBeginEdit(const menu_row_t *row)
{
    int ok;

    // Refuse new IO work from here, then let what is already queued finish. ioBlockOps(1) would wait
    // with the screen frozen; this waits a frame at a time with the busy spinner, and Cancel gives up
    // instead of hanging on a device that stopped answering.
    ioBlockOpsTimed(1, 0);
    while (ioHasPendingRequests()) {
        if (guiRenderProbeFrame()) {
            ioBlockOps(0);
            return 0;
        }
    }

    // A rebuild that just finished has queued its new rows: put them in first, as the frame loop
    // would, so a rescan that kept the game where it was does not cancel the action.
    guiLock();
    guiExecDeferredOps();
    ok = menuRowMatches(row);
    guiUnlock();
    if (ok)
        return 1;

    ioBlockOps(0);
    guiMsgBox(_l(_STR_MENU_ROW_CHANGED), 0, NULL);
    return 0;
}

static void menuRowEndEdit(void)
{
    ioBlockOps(0);
}

// Only confirmed actions leave the menu. Canceled dialogs keep using its CFG.
static void menuCloseItemMenu(submenu_list_t **submenu)
{
    if (submenu == &gameMenu)
        menuReleaseConfig(itemConfig);
    guiSwitchScreen(GUI_SCREEN_MAIN);
    submenuDestroy(submenu);
}

static void menuRenameGame(submenu_list_t **submenu)
{
    menu_row_t row;

    if (!gEnableWrite || !menuRowCopy(&row))
        return;

    item_list_t *support = row.support;

    if (support && support->mode == FAV_MODE) {
        char text[128];
        snprintf(text, sizeof(text), _l(_STR_FAV_MSG), _l(_STR_RENAME));
        guiMsgBox(text, 0, NULL);
        return;
    }
    if (row.favourited) {
        char text[256];
        snprintf(text, sizeof(text), _l(_STR_FAV_PERSISTENCE_MSG), _l(_STR_RENAME));
        guiMsgBox(text, 0, NULL);
        return;
    }

    if (support) {
        if (menuCheckParentalLock() == 0) {
            sfxPlay(SFX_MESSAGE);
            if (!menuRowBeginEdit(&row)) // the name length comes from the device's list
                return;
            int nameLength = gsOf(support)->nameLength(support, row.id);
            const bool renames = gsOf(support)->renames(support, row.id);
            menuRowEndEdit();
            // Rename changes what the row shows: its CFG title, or else the name of its file. With titles in the lists,
            // a game whose file cannot get another name gets a title instead.
            const bool titled = row.title[0] != '\0' || (gCfgTitlesInLists && !renames);
            const char *shown = row.title[0] != '\0' ? row.title : row.text;
            if (titled)
                nameLength = CFG_TITLE_MAX;
            else if (!renames) {
                guiMsgBox(_l(_STR_RENAME_UNSUPPORTED), 0, NULL);
                return;
            }
            if (nameLength <= 0)
                return;
            char newName[nameLength];
            memset(newName, 0, nameLength);
            strncpy(newName, shown, nameLength - 1);
            if (guiShowKeyboard(newName, nameLength)) {
                menuCloseItemMenu(submenu);

                // Only rename the file if the name changed; trying to rename a file with a file name that hasn't changed can cause the file
                // to be deleted on certain file systems.
                if (strcmp(newName, shown) != 0 && menuRowBeginEdit(&row)) {
                    const int why = newName[0] == '\0' ? _STR_FM_ERR_NAME : titled ? cfgTitleRename(support, row.id, newName) :
                                                                                     gsOf(support)->rename(support, row.id, newName);
                    menuRowEndEdit();
                    if (titled) {
                        menuInvalidateConfig(); // read before the change: saving the game's settings would bring the old title back
                        libViewMarkDirty(support->mode);
                    }
                    ioPutRequest(IO_MENU_UPDATE_DEFFERED, &support->mode);
                    if (why != 0) {
                        char text[ISO_GAME_NAME_MAX + 256];
                        snprintf(text, sizeof(text), _l(_STR_FM_FAILED), newName, _l(why));
                        guiMsgBox(text, 0, NULL);
                    }
                }
            }
        }
    } else
        guiMsgBox("NULL Support object. Please report", 0, NULL);
}

// ---- Hide Game and Delete everything (RIPPS2) ----
// gamemanage.cpp keeps the lists; the row walk and page rebuilds live here, beside the menus.

// The real source a row's game is on, whether it is a PS1 game, and its name. 0 when the row has no
// source that keeps a hidden list (apps, the network catalogue, a folder row). A Favourites/All Games
// row resolves to its device.
static int hiddenRowSource(item_list_t *support, int id, item_list_t **source, int *ps1, const char **name)
{
    item_list_t *src;
    int p1;
    const char *n;

    if (support == NULL || support->source == NULL || id < 0)
        return 0;
    if (support->mode == FAV_MODE) {
        const fav_rec_t *rec = gFavSupport.entry(id);
        if (rec == NULL || rec->owner == NULL || rec->kind == FAV_KIND_ELF)
            return 0;
        src = rec->owner;
        p1 = rec->kind == FAV_KIND_VCD || rec->kind == FAV_KIND_CUE;
        n = rec->text;
    } else {
        if (support->mode == APP_MODE || support->mode == HTTP_MODE)
            return 0;
        GameSource *gs = gsOf(support);
        if (folderModeSupported(support->mode) && gs->hasGame()) {
            base_game_info_t *game = static_cast<base_game_info_t *>(gs->game(support, id));
            if (game == NULL || game->format == GAME_FORMAT_FOLDER)
                return 0;
        }
        int view = gs->hasRowView() ? gs->rowView(support, id) : libViewActive(support->mode);
        if (view == LIB_VIEW_ELF || view == LIB_VIEW_PS1_ELF)
            return 0;
        src = support;
        p1 = view == LIB_VIEW_PS1;
        n = gs->name(support, id);
    }
    if (src->mode < 0 || src->mode >= MODE_COUNT || src->mode == HTTP_MODE || src->mode == APP_MODE || src->mode == FAV_MODE ||
        n == NULL || n[0] == '\0')
        return 0;
    *source = src;
    *ps1 = p1;
    *name = n;
    return 1;
}

static int hiddenSourceWritable(item_list_t *source)
{
    return source != NULL && !(source->flags & MODE_FLAG_READ_ONLY) && hiddenHasPrefix(source);
}

int hiddenRowInfo(item_list_t *support, int id, int *offer)
{
    item_list_t *source;
    int ps1;
    const char *name;

    if (offer != NULL)
        *offer = 0;
    if (!hiddenRowSource(support, id, &source, &ps1, &name))
        return 0;
    if (offer != NULL)
        *offer = hiddenSourceWritable(source);
    return hiddenHas(source, ps1, name);
}

int hiddenRow(item_list_t *support, int id)
{
    return hiddenRowInfo(support, id, NULL);
}

// Rebuilds the pages a hidden game could be on: its device's page, then Favourites/All Games. Safe on the I/O
// worker: a request it cannot queue (the queue is held) still leaves the page marked for the next rescan.
static void hiddenRefresh(item_list_t *source)
{
    opl_io_module_t *mod = oplGetModule(source->mode);
    if (mod != NULL && mod->support != NULL && mod->support->enabled) {
        libViewMarkDirty(source->mode);
        ioPutRequest(IO_MENU_UPDATE_DEFFERED, &mod->support->mode);
    }
    if (gFAVStartMode || gAllGames)
        loadFavourites();
}

// ---- Hidden-list work on the I/O worker ----
// The menu thread never waits for the hidden list's lock and never reads or writes hidden.txt itself: the
// worker holds the lock across its own reads, and a read from MX4SIO, MMCE or an SMB share can take seconds,
// every one of them a frame not drawn. Each such step is a job. One job at a time: the menu fills hiddenJob,
// queues it and waits drawing frames, with Cancel live (hiddenJobWait). Cancel drops a job the worker has not
// started; one already running finishes, and rebuilds the pages it changed itself. A read of several lists stops
// after the one it is at.
//
// Every job carries the device its games were read from (hidden_mount_t) and does nothing to another one: time
// passes between the row and the worker's turn, and a stick swapped meanwhile answers at the same path. Its answer
// is HIDDEN_DEVICE_CHANGED then.
enum {
    HIDDEN_JOB_LOOKUP, // hiddenLookup: the game is hidden (1), not (0), or its list could not be read (-1)
    HIDDEN_JOB_SET,    // hiddenSet: 1 saved, 0 not written, -1 the source keeps no list
    HIDDEN_JOB_FORGET, // after Delete everything: the game leaves its list if it is on it
    HIDDEN_JOB_READ,   // Manage Hidden Games opening: every list is read again from its device
    HIDDEN_JOB_APPLY,  // Manage Hidden Games' Save: one entry per device with changes
};

typedef struct
{
    item_list_t *source;
    hidden_entry_t *changes; // the job's own copy, freed by the job: the menu can leave first (Cancel)
    int count;
    hidden_mount_t mount; // the device the rows were collected from
    int result;           // as hiddenSet
    int hidden;           // the games on the list as it was saved
} hidden_apply_t;

static struct
{
    volatile int busy;      // set by the menu as it queues the job, cleared by the worker when it is done
    volatile int cancelled; // set by the menu's Cancel: a job the worker has not started is dropped
    int kind;
    item_list_t *source;
    int ps1, hide;
    char name[HIDDEN_NAME_MAX];
    hidden_mount_t mount;
    int result;
    item_list_t *readSources[MODE_COUNT];
    int readCount;
    hidden_apply_t apply[MODE_COUNT];
    int applyCount;
} hiddenJob;

// The job's fields reach memory before its busy flag says it is queued or done (one core: the compiler is the
// only one that could reorder them).
static inline void hiddenJobBarrier(void)
{
    __asm__ __volatile__("" ::
                             : "memory");
}

static void hiddenJobRun(void)
{
    const int skip = hiddenJob.cancelled;
    hiddenJobBarrier();
    if (hiddenJob.kind == HIDDEN_JOB_READ) {
        for (int i = 0; i < hiddenJob.readCount && !hiddenJob.cancelled; i++)
            hiddenReadFresh(hiddenJob.readSources[i]);
    } else if (hiddenJob.kind == HIDDEN_JOB_APPLY) {
        for (int i = 0; i < hiddenJob.applyCount; i++) {
            hidden_apply_t *a = &hiddenJob.apply[i];
            if (skip)
                a->result = 0;
            else if (!hiddenMountIs(a->source, &a->mount))
                a->result = HIDDEN_DEVICE_CHANGED;
            else
                a->result = hiddenApplyChanges(a->source, a->changes, a->count, &a->mount);
            free(a->changes);
            a->changes = NULL;
            if (a->result > 0) {
                a->hidden = hiddenCachedCount(a->source);
                hiddenRefresh(a->source);
            }
        }
    } else if (!skip && !hiddenMountIs(hiddenJob.source, &hiddenJob.mount)) {
        hiddenJob.result = HIDDEN_DEVICE_CHANGED;
    } else if (hiddenJob.kind == HIDDEN_JOB_LOOKUP) {
        hiddenJob.result = skip ? -1 : hiddenLookup(hiddenJob.source, hiddenJob.ps1, hiddenJob.name);
    } else if (hiddenJob.kind == HIDDEN_JOB_SET) {
        hiddenJob.result = skip ? 0 : hiddenSet(hiddenJob.source, hiddenJob.ps1, hiddenJob.name, hiddenJob.hide, &hiddenJob.mount);
        if (hiddenJob.result > 0)
            hiddenRefresh(hiddenJob.source);
    } else if (hiddenJob.kind == HIDDEN_JOB_FORGET) {
        hiddenJob.result = !skip && hiddenLookup(hiddenJob.source, hiddenJob.ps1, hiddenJob.name) > 0 &&
                           hiddenSet(hiddenJob.source, hiddenJob.ps1, hiddenJob.name, 0, &hiddenJob.mount) > 0;
        if (hiddenJob.result)
            hiddenRefresh(hiddenJob.source);
    }
    hiddenJobBarrier();
    hiddenJob.busy = 0;
}

// Waits for the job drawing frames: 1 done (or none queued), 0 Cancel. The slot is free to fill only after a 1.
static int hiddenJobWait(void)
{
    while (hiddenJob.busy) {
        if (guiRenderProbeFrame()) {
            hiddenJob.cancelled = 1;
            return 0;
        }
    }
    hiddenJobBarrier();
    return 1;
}

// Queues the job filled in since the last hiddenJobWait() == 1 and waits for it. 1 done (hiddenJob.result and
// the apply results are its answer), 0 Cancel, -1 the worker would not take it (nothing was done).
static int hiddenJobStart(void)
{
    hiddenJob.cancelled = 0;
    hiddenJobBarrier();
    hiddenJob.busy = 1;
    if (ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&hiddenJobRun)) != IO_OK) {
        hiddenJob.busy = 0;
        for (int i = 0; i < hiddenJob.applyCount; i++) {
            free(hiddenJob.apply[i].changes);
            hiddenJob.apply[i].changes = NULL;
        }
        return -1;
    }
    return hiddenJobWait();
}

// Fills the job for one game on the device its row was read from. Call after hiddenJobWait() == 1.
static void hiddenJobGame(int kind, item_list_t *source, const hidden_mount_t *mount, int ps1, const char *name, int hide)
{
    hiddenJob.kind = kind;
    hiddenJob.source = source;
    hiddenJob.mount = *mount;
    hiddenJob.ps1 = ps1;
    hiddenJob.hide = hide;
    hiddenJob.applyCount = 0;
    snprintf(hiddenJob.name, sizeof(hiddenJob.name), "%s", name);
}

// Whether the selected row offers Hide Game (1, *hidden 0) or Show Game Again (1, *hidden 1), as the I/O worker
// worked it out when it published the row (submenu_item_t::hideState). 0 when it offers neither. Nothing else
// is read: the source's rows and hidden.txt belong to the worker, and the action asks it again before writing.
static int menuHiddenState(int *hidden)
{
    int state = 0;

    guiLock();
    if (gEnableWrite && selected_item != NULL && selected_item->item != NULL && selected_item->item->current != NULL &&
        !selected_item->item->current->item.isFolder)
        state = selected_item->item->current->item.hideState;
    guiUnlock();
    *hidden = state == 2;
    return state != 0;
}

// wantHide: the menu offered Hide Game (1) or Show Game Again (0).
static void menuHideGame(submenu_list_t **submenu, int wantHide)
{
    char name[HIDDEN_NAME_MAX], msg[512];
    item_list_t *source;
    const char *rowName;
    int ps1, found;
    menu_row_t row;
    hidden_mount_t mount;

    if (!gEnableWrite || !menuRowCopy(&row) || row.support == NULL || row.isFolder)
        return;
    if (!menuRowBeginEdit(&row)) // hiddenRowSource reads the device's list
        return;
    found = hiddenRowSource(row.support, row.id, &source, &ps1, &rowName) && hiddenMountOf(source, &mount);
    if (found)
        snprintf(name, sizeof(name), "%s", rowName); // the row goes when its page is rebuilt
    menuRowEndEdit();
    if (!found || !hiddenSourceWritable(source))
        return;
    // From here the game is its name on that device, so neither the dialogs below nor a swapped stick can point
    // this at another one. Whether it is hidden now is the worker's to read: the list may not have been read for
    // this mount yet.
    if (!hiddenJobWait())
        return;
    hiddenJobGame(HIDDEN_JOB_LOOKUP, source, &mount, ps1, name, 0);
    const int looked = hiddenJobStart();
    if (looked == 0)
        return; // Cancel
    if (looked > 0 && hiddenJob.result == HIDDEN_DEVICE_CHANGED) {
        guiMsgBox(_l(_STR_HIDDEN_DEVICE_CHANGED), 0, NULL);
        return;
    }
    if (looked < 0 || hiddenJob.result < 0) {
        guiMsgBox(_l(_STR_HIDDEN_LIST_UNREADABLE), 0, NULL);
        return;
    }
    // The menu offered what the row showed when it was published: a list changed since then asks again.
    if ((hiddenJob.result != 0) == (wantHide != 0)) {
        guiMsgBox(_l(_STR_MENU_ROW_CHANGED), 0, NULL);
        return;
    }
    if (wantHide) {
        snprintf(msg, sizeof(msg), _l(_STR_HIDE_GAME_CONFIRM), name);
        if (guiMsgBox(msg, 1, NULL) != 1)
            return;
    }
    menuCloseItemMenu(submenu);
    // An MMCE or MX4SIO cover read on the art worker uses the card the write is for: ask it to stop, so the write
    // comes sooner. File calls take turns (fileXio locks each one), so a read that goes on past the wait only
    // makes the write later, and the save goes ahead as the config saves do (DeferredIoWait).
    if (isMmceMode(source->mode) || bdmModeIsSIO2(source->mode))
        (void)cacheAbortMmceImageLoadsTimed(500);
    hiddenJobGame(HIDDEN_JOB_SET, source, &mount, ps1, name, wantHide); // the lookup above has finished: the slot is free
    const int done = hiddenJobStart();
    if (done == 0)
        return; // Cancel: dropped, or finished on the worker, which rebuilds the pages itself
    if (done < 0 || hiddenJob.result == 0) {
        guiMsgBox(_l(_STR_HIDDEN_SAVE_FAILED), 0, NULL);
    } else if (hiddenJob.result == HIDDEN_DEVICE_CHANGED) {
        guiMsgBox(_l(_STR_HIDDEN_DEVICE_CHANGED), 0, NULL);
    } else if (hiddenJob.result < 0) {
        guiMsgBox(_l(_STR_HIDDEN_NO_LIST), 0, NULL);
    } else {
        snprintf(msg, sizeof(msg), _l(wantHide ? _STR_GAME_HIDDEN : _STR_GAME_UNHIDDEN), name);
        guiShowToast(msg);
    }
}

// Delete everything: two questions, then the game's parts and its CFG, art and cheats unless another
// copy uses them. VMC saves stay. Returns 0 when the row is not a game this can delete, so the caller
// keeps the plain delete.
static int menuDeleteEverything(submenu_list_t **submenu, const menu_row_t *row)
{
    char name[HIDDEN_NAME_MAX], prefix[256], partPath[256], sepStr[2], msg[700];
    item_list_t *support = row->support;
    int id = row->id;
    gm_delete_plan_t *plan = static_cast<gm_delete_plan_t *>(malloc(sizeof(*plan)));

    if (plan == NULL)
        return 0;
    // The plan, the name and the copies below all read the device's list.
    if (!menuRowBeginEdit(row)) {
        free(plan);
        return 1; // the row is gone or the wait was cancelled: the plain delete must not run either
    }
    if (!gmPlanDelete(support, id, plan)) {
        menuRowEndEdit();
        free(plan);
        return 0;
    }
    GameSource *gs = gsOf(support);
    const char *rowName = gs->name(support, id);
    snprintf(name, sizeof(name), "%s", rowName != NULL ? rowName : "");
    sepStr[0] = support->mode == ETH_MODE ? '\\' : '/';
    sepStr[1] = '\0';
    // a copy of the row and its prefix: the delete rebuilds the list they live in
    base_game_info_t game = *static_cast<base_game_info_t *>(gs->game(support, id));
    snprintf(prefix, sizeof(prefix), "%s", gs->prefix(support));
    menuRowEndEdit();

    snprintf(msg, sizeof(msg), _l(_STR_DELETE_GAME_PLAN), name, plan->parts, plan->cfg, plan->art, plan->cht);
    if (plan->shared)
        snprintf(msg + strlen(msg), sizeof(msg) - strlen(msg), " %s", _l(_STR_DELETE_GAME_SHARED));
    if (guiMsgBox(msg, 1, NULL) != 1) {
        free(plan);
        return 1;
    }
    snprintf(msg, sizeof(msg), _l(_STR_DELETE_GAME_LAST_CHECK), name);
    if (guiMsgBox(msg, 1, NULL) != 1) {
        free(plan);
        return 1;
    }

    menuCloseItemMenu(submenu);
    // The list may have been rebuilt while the questions were up: the id must still be this game.
    if (!menuRowBeginEdit(row)) {
        free(plan);
        return 1;
    }
    hidden_mount_t mount; // the device the game is deleted from: its name leaves that one's hidden list below
    const int keepsList = hiddenMountOf(support, &mount);
    gs->deleteGame(support, id); // every part, and a UL game's ul.cfg made again
    menuRowEndEdit();
    // every part has to be gone before the CFG, art and cheats go: a part left behind keeps them
    int partLeft = 0, part, fd;
    for (part = 0; part < game.parts && !partLeft; part++) {
        sbCreatePath(&game, partPath, prefix, sepStr, part);
        if ((fd = open(partPath, O_RDONLY)) >= 0) {
            close(fd);
            partLeft = 1;
        }
    }
    if (partLeft) {
        snprintf(msg, sizeof(msg), _l(_STR_GAME_DELETE_FAILED), name);
        guiMsgBox(msg, 0, NULL);
    } else {
        int failed = gmDeleteExtras(plan);
        // Its place on the hidden list goes with it. The list is the I/O worker's: the job takes the name off and
        // rebuilds the pages itself, while the menu draws frames. Cancel, or another device in its place by now,
        // leaves the name on the list, where Manage Hidden Games still shows it.
        if (keepsList && hiddenJobWait()) {
            hiddenJobGame(HIDDEN_JOB_FORGET, support, &mount, 0, name, 0);
            (void)hiddenJobStart();
        }
        snprintf(msg, sizeof(msg), _l(failed ? _STR_GAME_DELETED_PARTLY : _STR_GAME_DELETED), name);
        guiShowToast(msg);
    }
    free(plan);
    ioPutRequest(IO_MENU_UPDATE_DEFFERED, &support->mode);
    return 1;
}

static void menuDeleteGame(submenu_list_t **submenu)
{
    menu_row_t row;

    if (!gEnableWrite || !menuRowCopy(&row))
        return;

    item_list_t *support = row.support;

    if (support && support->mode == FAV_MODE) {
        char text[128];
        snprintf(text, sizeof(text), _l(_STR_FAV_MSG), _l(_STR_DELETE));
        guiMsgBox(text, 0, NULL);
        return;
    }
    if (row.favourited) {
        char text[256];
        snprintf(text, sizeof(text), _l(_STR_FAV_PERSISTENCE_MSG), _l(_STR_DELETE));
        guiMsgBox(text, 0, NULL);
        return;
    }

    if (support) {
        if (gsOf(support)->hasDelete()) {
            if (menuCheckParentalLock() == 0) {
                if (support->mode != APP_MODE && menuDeleteEverything(submenu, &row))
                    return;
                if (guiMsgBox(_l(_STR_DELETE_WARNING), 1, NULL)) {
                    menuCloseItemMenu(submenu);
                    if (menuRowBeginEdit(&row)) {
                        gsOf(support)->deleteGame(support, row.id);
                        menuRowEndEdit();
                        ioPutRequest(IO_MENU_UPDATE_DEFFERED, &support->mode);
                    }
                }
            }
        }
    } else
        guiMsgBox("NULL Support object. Please report", 0, NULL);
}

// Waited-on load for the game-settings dialog path (gameMenuLoadConfig). Launch-time
// menuLoadConfig deliberately bypasses ioman below so foreground launch configuration can never
// sit behind queued device/list work. This queued variant stays for settings UI transitions.
static void _menuLoadConfig()
{
    WaitSema(menuSemaId);
    if (!itemConfig) {
        item_list_t *list = static_cast<item_list_t *>(selected_item->item->userdata);
        itemConfig = gsOf(list)->config(list, itemConfigId);
        if (itemConfig != NULL)
            itemConfigList = list;
    }
    actionStatus = 0;
    SignalSema(menuSemaId);
}

// Caller holds menuSemaId.
static bool menuSerialConfigRefreshPending()
{
    return itemConfig != NULL && !itemConfigBorrowed && !itemConfig->modified() &&
           itemConfigSerialRefreshGeneration == itemConfigGeneration;
}

// A confirmed-missing CFG still gets the serial marker. A failed read omits it.
static bool menuSerialConfigReadSucceeded(config_set_t *config)
{
    const char *id = NULL;
    return config != NULL && configGetStr(config, CONFIG_ITEM_PS1_CFG_ID, &id) &&
           id != NULL && id[0] != '\0';
}

// Read outside the menu semaphore so a slow device cannot stall the render loop.
// The generation and selection must still match when publishing the result.
static void _menuLoadConfigAsync()
{
    for (;;) {
        item_list_t *list = NULL;
        config_set_t *loadedConfig = NULL;
        int configId = -1;
        unsigned int generation;
        bool serialRefresh;
        {
            raii::SemaLock lock(menuSemaId);
            serialRefresh = menuSerialConfigRefreshPending() &&
                            (unsigned int)guiFrameId >= itemConfigRetryFrame;
            if ((itemConfig == NULL || serialRefresh) && itemConfigId >= 0 && selected_item != NULL &&
                selected_item->item != NULL && selected_item->item->current != NULL &&
                !selected_item->item->current->item.isFolder &&
                selected_item->item->userdata == itemConfigList &&
                selected_item->item->current->item.id == itemConfigId) {
                list = itemConfigList;
                configId = itemConfigId;
            }
            generation = itemConfigGeneration;
        }
        if (list != NULL) {
            loadedConfig = gsOf(list)->config(list, configId);
            {
                raii::SemaLock lock(menuSemaId);
                const bool replace = serialRefresh && menuSerialConfigRefreshPending() &&
                                     menuSerialConfigReadSucceeded(loadedConfig);
                if (loadedConfig != NULL && (replace || (!serialRefresh && itemConfig == NULL)) &&
                    itemConfigGeneration == generation &&
                    itemConfigId == configId && itemConfigList == list && selected_item != NULL &&
                    selected_item->item != NULL && selected_item->item->current != NULL &&
                    !selected_item->item->current->item.isFolder &&
                    selected_item->item->userdata == list && selected_item->item->current->item.id == configId) {
                    config_set_t *previous = itemConfig;
                    itemConfig = loadedConfig;
                    loadedConfig = previous;
                    if (replace)
                        generation = ++itemConfigGeneration;
                }
            }
            if (loadedConfig != NULL)
                configFree(loadedConfig);
        }
        raii::SemaLock lock(menuSemaId);
        if (itemConfigGeneration == generation) {
            if (list != NULL && (itemConfig == NULL || menuSerialConfigRefreshPending()))
                itemConfigRetryFrame = (unsigned int)guiFrameId + 60;
            itemConfigWorkerPending = 0;
            return;
        }
        // The target changed during IO. Keep the latch and process the newest target
        // directly instead of queuing a second worker behind unrelated device work.
    }
}

// True while this request is still the newest target AND its row is still the selected one.
// Caller holds menuSemaId.
static bool menuInfoSizeStillWanted(item_list_t *list, int configId, unsigned int generation)
{
    return infoSizeRequestGeneration == generation && infoSizeRequestList == list &&
           infoSizeRequestId == configId && selected_item != NULL &&
           selected_item->item != NULL && selected_item->item->current != NULL &&
           selected_item->item->userdata == list &&
           selected_item->item->current->item.id == configId;
}

// Resolve #Size for one request and publish it if the request is still wanted. Returns early (leaving
// nothing to clean up) when the target was superseded or abandoned.
static void menuResolveInfoSizeRequest(item_list_t *list, int configId, unsigned int generation)
{
    if (list == NULL || configId < 0)
        return;

    // Reuse a direct PS1 row's CFG only if the serial fallback is still current.
    // The memo lookup is string-only and runs on the existing I/O worker.
    bool formatPending = false;
    const auto reusablePs1Config = [&]() {
        if (itemConfig == NULL || itemConfigList != list || itemConfigId != configId ||
            libListRowView(list, configId) != LIB_VIEW_PS1 ||
            !((list->mode >= BDM_MODE && list->mode <= BDM_MODE_LAST) ||
              isMmceMode(list->mode) || list->mode == ETH_MODE ||
              list->mode == UDPFS_MODE || list->mode == HDD_MODE))
            return false;
        const char *loadedId = NULL;
        if (!configGetStr(itemConfig, CONFIG_ITEM_PS1_CFG_ID, &loadedId) || loadedId == NULL)
            return false;
        int ember = 0;
        if (!gsOf(list)->ps1RowKind(list, configId, &ember))
            return false;
        const base_game_info_t *game = static_cast<const base_game_info_t *>(gsOf(list)->game(list, configId));
        char partition[64];
        const char *root = gsOf(list)->ps1IdRoot(list, configId, partition, sizeof(partition));
        if (game == NULL || root == NULL)
            return false;
        formatPending = ember && game->media == CUE_IMAGE_PENDING;
        char id[VCD_ID_MAX] = {0};
        ps1RowIdCached(game->name, ember ? PS1_ROW_CUE : PS1_ROW_VCD, id, sizeof(id), root);
        return strcmp(loadedId, id) == 0;
    };

    // A measured size and current metadata need no further I/O.
    {
        raii::SemaLock lock(menuSemaId);
        if (itemConfigBorrowed || !menuInfoSizeStillWanted(list, configId, generation))
            return;
        int size = 0;
        if (libListRowView(list, configId) != LIB_VIEW_PS1) {
            if (itemConfig != NULL && itemConfigList == list && itemConfigId == configId &&
                configGetInt(itemConfig, CONFIG_ITEM_SIZE, &size) && size > 0)
                return;
        } else if (reusablePs1Config() && !formatPending && configGetInt(itemConfig, CONFIG_ITEM_SIZE, &size) && size > 0) {
            return;
        }
    }

    // An already-loaded PS1 CFG needs only its size. Direct device sources own
    // the row and know the appropriate POPS/Ember root. Keep proxy rows on the
    // existing path. Publish only into the exact config generation we observed.
    unsigned int configGeneration = 0;
    bool sizeOnly = false;
    bool serialRefresh;
    {
        raii::SemaLock lock(menuSemaId);
        if (itemConfigBorrowed || !menuInfoSizeStillWanted(list, configId, generation))
            return;
        configGeneration = itemConfigGeneration;
        serialRefresh = itemConfigList == list && itemConfigId == configId && menuSerialConfigRefreshPending();
        if (reusablePs1Config()) {
            int size = 0;
            if (!formatPending && configGetInt(itemConfig, CONFIG_ITEM_SIZE, &size) && size > 0)
                return;
            sizeOnly = true;
        }
    }
    if (sizeOnly) {
        base_game_info_t *game = static_cast<base_game_info_t *>(gsOf(list)->game(list, configId));
        config_set_t *sizeConfig = configAlloc(0, NULL, NULL);
        if (game != NULL && sizeConfig != NULL) {
            sbSetConfigStatSize(1);
            gsOf(list)->ps1Size(list, game, sizeConfig);
            sbSetConfigStatSize(0);
            // The row may already have a cached size; ps1Size then does no I/O
            // and need not populate the temporary config.
            int size = 0;
            if (!configGetInt(sizeConfig, CONFIG_ITEM_SIZE, &size))
                size = game->sizeMB;
            const char *format = NULL;
            configGetStr(sizeConfig, CONFIG_ITEM_FORMAT, &format);
            if (size > 0 || format != NULL) {
                raii::SemaLock lock(menuSemaId);
                if (!itemConfigBorrowed && menuInfoSizeStillWanted(list, configId, generation) &&
                    itemConfig != NULL && itemConfigList == list && itemConfigId == configId &&
                    itemConfigGeneration == configGeneration) {
                    bool changed = size > 0 && configSetInt(itemConfig, CONFIG_ITEM_SIZE, size);
                    if (format != NULL)
                        changed = configSetStr(itemConfig, CONFIG_ITEM_FORMAT, format) || changed;
                    if (changed)
                        itemConfig->refreshUid();
                }
            }
        }
        if (sizeConfig != NULL)
            configFree(sizeConfig);
        return;
    }

    // itemGetConfig runs outside menuSemaId: it is the slow CFG+stat operation.
    sbSetConfigStatSize(1);
    config_set_t *loadedConfig = gsOf(list)->config(list, configId);
    sbSetConfigStatSize(0);

    // Publish only if this request is STILL the newest target and the same row is selected.
    {
        raii::SemaLock lock(menuSemaId);
        if (!itemConfigBorrowed && menuInfoSizeStillWanted(list, configId, generation) &&
            (!serialRefresh || (itemConfigGeneration == configGeneration && menuSerialConfigRefreshPending()))) {
            if (loadedConfig != NULL && (!serialRefresh || menuSerialConfigReadSucceeded(loadedConfig))) {
                config_set_t *previous = itemConfig;
                itemConfig = loadedConfig;
                itemConfigId = configId;
                itemConfigList = list;
                itemConfigGeneration++;
                loadedConfig = previous;
            } else if (serialRefresh) {
                itemConfigRetryFrame = (unsigned int)guiFrameId + 60;
            }
        }
    }

    if (loadedConfig != NULL)
        configFree(loadedConfig);
}

// Opening the info screen needs #Size, which the scroll-time config load deliberately skips.
// The worker is single-instance but the TARGET is replaceable: if the user opens Info for B while A
// is still resolving, A is discarded when stale and the same worker immediately processes B.
static void _menuResolveInfoSize()
{
    for (;;) {
        item_list_t *list = NULL;
        int configId = -1;
        unsigned int generation = 0;

        {
            raii::SemaLock lock(menuSemaId);
            list = infoSizeRequestList;
            configId = infoSizeRequestId;
            generation = infoSizeRequestGeneration;
        }

        menuResolveInfoSizeRequest(list, configId, generation);

        raii::SemaLock lock(menuSemaId);
        if (infoSizeRequestGeneration == generation) {
            // A foreground launch may have interrupted this worker. Retain its
            // target until release, but never block the I/O queue on a dialog.
            infoSizeWorkerPending = 0;
            if (!itemConfigBorrowed || !menuInfoSizeStillWanted(list, configId, generation)) {
                infoSizeRequestList = NULL;
                infoSizeRequestId = -1;
            }
            return;
        }
        // A newer target arrived while this one ran. Leave the worker latch set and loop directly;
        // no second IO request is needed and the newest request cannot be lost behind a queue failure.
    }
}

// Queued when the info screen opens: resolve #Size without blocking the UI. Same-row repeats dedupe;
// a different row replaces the target even when the worker is already active.
static void menuQueueInfoSize(const char *resolvedName, int resolvedKind, const char *resolvedId)
{
    int queueWorker = 0;

    WaitSema(menuSemaId);
    if (selected_item == NULL || selected_item->item == NULL || selected_item->item->current == NULL) {
        SignalSema(menuSemaId);
        return;
    }

    item_list_t *list = static_cast<item_list_t *>(selected_item->item->userdata);
    int configId = selected_item->item->current->item.id;

    // Folder rows have no size; HDL rows already carry it in APA metadata (total_size_in_kb), so the
    // CFG+stat pass would be a redundant read. HDD PS1 rows go through: a one-game PP. partition is
    // only measured on demand.
    if (list == NULL || selected_item->item->current->item.isFolder ||
        (list->mode == HDD_MODE && libListRowView(list, configId) != LIB_VIEW_PS1)) {
        SignalSema(menuSemaId);
        return;
    }

    if (resolvedName != NULL) {
        // A late serial is an event, not a periodic retry. Never reopen CFGs for
        // background rows or while the game settings dialog owns the config.
        if (libListRowView(list, configId) != LIB_VIEW_PS1 ||
            itemConfig == NULL || itemConfigList != list || itemConfigId != configId ||
            itemConfig->modified()) {
            SignalSema(menuSemaId);
            return;
        }
        int ember = 0;
        const base_game_info_t *game = static_cast<const base_game_info_t *>(gsOf(list)->game(list, configId));
        char partition[64];
        const char *root = gsOf(list)->ps1IdRoot(list, configId, partition, sizeof(partition));
        char currentId[VCD_ID_MAX] = {0};
        const char *loadedId = NULL;
        if (game == NULL || root == NULL || strcmp(game->name, resolvedName) ||
            !gsOf(list)->ps1RowKind(list, configId, &ember) || resolvedKind != (ember ? PS1_ROW_CUE : PS1_ROW_VCD) ||
            !ps1RowIdCached(game->name, resolvedKind, currentId, sizeof(currentId), root) ||
            strcmp(currentId, resolvedId) ||
            (configGetStr(itemConfig, CONFIG_ITEM_PS1_CFG_ID, &loadedId) && loadedId != NULL && !strcmp(loadedId, currentId))) {
            SignalSema(menuSemaId);
            return;
        }
        itemConfigSerialRefreshGeneration = itemConfigGeneration;
        itemConfigRetryFrame = 0;
        if (!guiScreenInInfo()) {
            // Browse-time config is refreshed only if the theme requests it again.
            SignalSema(menuSemaId);
            return;
        }
    }

    if (itemConfigBorrowed) {
        infoSizeRequestList = list;
        infoSizeRequestId = configId;
        infoSizeRequestGeneration++;
        SignalSema(menuSemaId);
        return;
    }

    if (infoSizeWorkerPending && infoSizeRequestList == list && infoSizeRequestId == configId) {
        SignalSema(menuSemaId);
        return; // exact same work is already active/queued
    }

    infoSizeRequestList = list;
    infoSizeRequestId = configId;
    infoSizeRequestGeneration++;
    if (!infoSizeWorkerPending) {
        infoSizeWorkerPending = 1;
        queueWorker = 1;
    }
    SignalSema(menuSemaId);

    if (queueWorker && resolvedName == NULL && list->mode >= BDM_MODE && list->mode <= BDM_MODE_LAST &&
        libListRowView(list, configId) == LIB_VIEW_PS1) {
        const char *name = gsOf(list)->startup(list, configId);
        if (name != NULL && name[0] != '\0') {
            char serial[VCD_ID_MAX];
            cacheUpdateSelectedFocus(list, name);
            gsOf(list)->ps1ArtId(list, configId, name, serial, sizeof(serial), true, true, true);
        }
    }

    if (queueWorker && ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&_menuResolveInfoSize)) != IO_OK) {
        WaitSema(menuSemaId);
        infoSizeWorkerPending = 0;
        infoSizeRequestList = NULL;
        infoSizeRequestId = -1;
        SignalSema(menuSemaId);
    }
}

void menuRequestInfoSize(void)
{
    menuQueueInfoSize(NULL, 0, NULL);
}

void menuPs1IdResolved(const char *name, int kind, const char *id)
{
    menuQueueInfoSize(name, kind, id);
}

static void _menuSaveConfig()
{
    int result;
    bdm_config_diag_snapshot_t diag;

    // bdmLogConfigWrite* report device identity by OPENING every BDM root -- up to nine blocking
    // device probes, most of them failed opens, which cost seconds apiece on a slow stick. Holding
    // menuSemaId across device I/O is the exact trap documented on _menuLoadConfigAsync above:
    // menuRenderElements takes that sema every frame, so the whole UI freezes for the duration.
    //
    // Nor may they keep borrowing itemConfigList/itemConfig once the sema is released -- either can
    // be freed the moment it is. So capture every value the report needs into a plain-value stack
    // snapshot while the sema IS held, then report from the copy with no lock and no borrowed
    // pointers. In a release build all three calls are no-ops; a diagnostic build is the one we hand
    // to a tester, and it has to measure the save rather than itself.
    WaitSema(menuSemaId);
    if (itemConfig == NULL) {
        actionStatus = 0;
        menuSaveResult = 0;
        SignalSema(menuSemaId);
        return;
    }
    bdmCaptureConfigWriteDiag(itemConfigList, itemConfig, &diag);
    SignalSema(menuSemaId);

    bdmLogConfigWriteEntry(&diag);

    WaitSema(menuSemaId);
    result = configWrite(itemConfig);
    itemConfigBorrowed = false;
    itemConfigId = -1; // to invalidate cache and force reload
    itemConfigGeneration++;
    menuSaveResult = result; // publish BEFORE actionStatus=0 -- that flag is the waiter's release signal
    actionStatus = 0;
    SignalSema(menuSemaId);

    bdmLogConfigWriteResult(&diag, result);

    if (!result) {
        // gLastSaveErrno was latched inside configWrite at the real failure site.
        setErrorMessagePathCode(_STR_ERROR_SAVING_SETTINGS_TO, itemConfig ? itemConfig->filename() : "", gLastSaveErrno);
        diagLog("game settings: not saved to %s, error %d", itemConfig ? itemConfig->filename() : "", gLastSaveErrno);
    }
}

// Every path out of here MUST either queue a load that will clear actionStatus, or clear it itself.
// The old version had two paths that did neither: the selection changed but the idle-frame gate was
// not met, or the row was current with itemConfig still NULL. Both left actionStatus=1 with nothing
// in flight, so guiHandleDeferedIO span on a load that was never requested -- an outright hang
// before rebuild-38, and a 30s freeze plus a bogus error toast after it.
// NOTE(rebuild): the fork also swaps list->delay for MENU_APP_CONFIG_IDLE_FRAMES on APP_MODE. That
// constant does not exist here and is a separate tuning change, so the idle gate is left exactly as
// it was; only the completion contract is repaired.
static void _menuRequestConfig()
{
    int shouldQueueLoad = 0;
    int waiterPending;

    WaitSema(menuSemaId);
    // Which load variant to queue. A waiter (dialog path) needs the publish-unconditionally
    // in-sema load; the browse/settle path has none and gets the async one that keeps the sema
    // free across the device read. Read under the sema with everything else it decides on.
    waiterPending = (actionStatus != 0);
    if (selected_item == NULL || selected_item->item == NULL || selected_item->item->current == NULL) {
        // The list can be rebuilt out from under us between the GUI's check and this callback.
        actionStatus = 0;
    } else if (selected_item->item->current->item.isFolder) {
        actionStatus = 0;
    } else if (itemConfigId != selected_item->item->current->item.id ||
               itemConfigList != selected_item->item->userdata) {
        if (itemConfig) {
            configFree(itemConfig);
            itemConfig = NULL;
            itemConfigBorrowed = false;
        }
        item_list_t *list = static_cast<item_list_t *>(selected_item->item->userdata);
        if (waiterPending || itemConfigId == -1 || guiInactiveFrames >= list->delay) {
            itemConfigId = selected_item->item->current->item.id;
            itemConfigList = list;
            itemConfigGeneration++;
            itemConfigRetryFrame = 0;
            if (waiterPending || !itemConfigWorkerPending) {
                if (!waiterPending)
                    itemConfigWorkerPending = 1;
                shouldQueueLoad = 1;
            }
        } else
            actionStatus = 0; // still settling: nothing queued, so release the waiter now
    } else if ((itemConfig == NULL || (!waiterPending && menuSerialConfigRefreshPending())) &&
               (waiterPending || (!itemConfigWorkerPending && (unsigned int)guiFrameId >= itemConfigRetryFrame))) {
        if (itemConfig == NULL)
            itemConfigGeneration++;
        if (!waiterPending)
            itemConfigWorkerPending = 1;
        shouldQueueLoad = 1;
    } else
        actionStatus = 0;

    SignalSema(menuSemaId);

    // Queue OUTSIDE the sema: both load variants take it too.
    if (shouldQueueLoad && ioPutRequest(IO_CUSTOM_SIMPLEACTION, waiterPending ? (void *)&_menuLoadConfig : (void *)&_menuLoadConfigAsync) != IO_OK) {
        WaitSema(menuSemaId);
        if (!waiterPending)
            itemConfigWorkerPending = 0;
        if (menuSerialConfigRefreshPending())
            itemConfigRetryFrame = (unsigned int)guiFrameId + 60;
        if (itemConfig == NULL) {
            itemConfigId = -1; // let the next pass retry rather than caching a row that never loaded
            itemConfigGeneration++;
            itemConfigList = NULL;
        }
        actionStatus = 0;
        SignalSema(menuSemaId);
    }
}

// Favorites retain their own row IDs but use the owning device for bus policy.
static int menuConfigSourceMode(item_list_t *list)
{
    if (list != NULL && list->mode == FAV_MODE && selected_item != NULL &&
        selected_item->item != NULL && selected_item->item->userdata == list &&
        selected_item->item->current != NULL)
        return favGetItemSourceMode(selected_item->item->current->item.id);
    return list != NULL ? list->mode : -1;
}

// Launch and settings borrow this object outside menuSemaId. Invalidate any
// in-flight read but keep the serial refresh pending until the CFG is released.
static config_set_t *menuBorrowItemConfig()
{
    if (itemConfig != NULL) {
        itemConfigBorrowed = true;
        if (itemConfigSerialRefreshGeneration == itemConfigGeneration) {
            itemConfigGeneration++;
            itemConfigSerialRefreshGeneration = itemConfigGeneration;
        }
    }
    return itemConfig;
}

config_set_t *menuLoadConfig()
{
    item_list_t *list = NULL;
    config_set_t *loadedConfig = NULL;
    config_set_t *result = NULL;
    int configId = -1;

    // Launch configuration is foreground work. Sending it through the single ioman FIFO makes a
    // game launch wait behind unrelated device/list rescans and browse-time metadata; on MX4SIO
    // that can pin the UI at "Loading config..." before the game-side IOP reset is even reached.
    WaitSema(menuSemaId);
    if (selected_item != NULL && selected_item->item != NULL && selected_item->item->current != NULL) {
        list = static_cast<item_list_t *>(selected_item->item->userdata);
        configId = selected_item->item->current->item.id;

        if (itemConfig != NULL && itemConfigId == configId && itemConfigList == list) {
            result = menuBorrowItemConfig();
        } else {
            if (itemConfig != NULL) {
                configFree(itemConfig);
                itemConfig = NULL;
                itemConfigBorrowed = false;
            }
            itemConfigId = configId;
            itemConfigList = list;
            itemConfigGeneration++;
        }
    } else {
        if (itemConfig != NULL) {
            configFree(itemConfig);
            itemConfig = NULL;
            itemConfigBorrowed = false;
        }
        itemConfigId = -1;
        itemConfigGeneration++;
        itemConfigList = NULL;
    }
    actionStatus = 0;
    SignalSema(menuSemaId);

    if (list == NULL || configId < 0)
        return result;

    // Launch owns the storage path now. Drop speculative art before any launch I/O or cached return.
    // A zero wait requests cancellation but never kills or waits on an in-flight fileXio/SIO2 RPC;
    // that transaction is allowed to finish cleanly while no new queued art can get in front.
    if (isMmceMode(menuConfigSourceMode(list)))
        (void)cacheAbortMmceImageLoadsTimed(0);
    else
        (void)cacheCancelPendingImageLoadsTimed(0);

    if (result != NULL)
        return result;

    loadedConfig = gsOf(list)->config(list, configId);

    // A browse-time load may have completed while the direct read was running. Publish only if this
    // selection still owns the cache; otherwise free the duplicate/stale result.
    WaitSema(menuSemaId);
    if (itemConfig == NULL && itemConfigId == configId && itemConfigList == list) {
        itemConfig = loadedConfig;
        loadedConfig = NULL;
    }
    if (itemConfigId == configId && itemConfigList == list)
        result = menuBorrowItemConfig();
    SignalSema(menuSemaId);

    if (loadedConfig != NULL)
        configFree(loadedConfig);

    return result;
}

// Caller holds menuSemaId. A worker that has not drained yet will loop
// on the new generation, even if it already stopped for the borrow.
static bool menuResumeInfoSize()
{
    if (infoSizeRequestList == NULL)
        return false;
    const bool resume = guiScreenInInfo() && itemConfigList == infoSizeRequestList && itemConfigId == infoSizeRequestId &&
                        menuInfoSizeStillWanted(itemConfigList, itemConfigId, infoSizeRequestGeneration);
    if (infoSizeWorkerPending) {
        if (resume)
            infoSizeRequestGeneration++;
        return false;
    }
    infoSizeRequestList = NULL;
    infoSizeRequestId = -1;
    return resume;
}

void menuReleaseConfig(config_set_t *expected)
{
    if (menuSemaId < 0)
        return;
    {
        raii::SemaLock lock(menuSemaId);
        if (!itemConfigBorrowed || itemConfig != expected)
            return;
        itemConfigBorrowed = false;
        if (!menuResumeInfoSize())
            return;
    }
    menuRequestInfoSize();
}

config_set_t *menuTakeLaunchConfig(config_set_t *expected, item_list_t *list, int id)
{
    config_set_t *owned = NULL;
    WaitSema(menuSemaId);
    if (itemConfig == expected && itemConfigList == list && itemConfigId == id) {
        owned = itemConfig;
        itemConfig = NULL;
        itemConfigBorrowed = false;
        itemConfigId = -1;
        itemConfigGeneration++;
        itemConfigList = NULL;
    }
    SignalSema(menuSemaId);
    return owned;
}

void menuInvalidateConfig()
{
    WaitSema(menuSemaId);
    itemConfigBorrowed = false;
    itemConfigId = -1; // a modal launch may have persisted after an old prefetch completed
    itemConfigGeneration++;
    SignalSema(menuSemaId);
}

// we don't want a pop up when transitioning to or refreshing Game Menu gui.
config_set_t *gameMenuLoadConfig(struct UIItem *ui)
{
    (void)ui;
    // Settings are foreground work too: the browse settle gate can return without
    // loading, and the shared worker may be occupied by unrelated device scans.
    padRumbleFlush();
    return menuLoadConfig();
}

int menuSaveConfig()
{
    actionStatus = 1;
    menuSaveResult = 0;
    guiHandleDeferedIO(&actionStatus, _l(_STR_SAVING_SETTINGS), IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&_menuSaveConfig), OPL_DEFERRED_IO_TIMEOUT_MS);
    return menuSaveResult;
}

int menuSaveEmberGameSettings(config_set_t *configSet)
{
    item_list_t *support;
    int id;
    char *name;

    if (selected_item == NULL || selected_item->item == NULL ||
        selected_item->item->current == NULL || configSet == NULL)
        return 0;
    support = static_cast<item_list_t *>(selected_item->item->userdata);
    id = selected_item->item->current->item.id;
    if (support == NULL || !gsOf(support)->hasSaveCueSettings())
        return 0;
    name = gsOf(support)->name(support, id);
    if (name == NULL || name[0] == '\0')
        return 0;

    guiRenderTextScreen(_l(_STR_SAVING_SETTINGS));
    return gsOf(support)->saveCueSettings(support, id, name, configSet);
}

static int menuSaveAllSettings(void)
{
    int result;

    guiGameSaveOSDLanguageGlobalConfig(configGetByType(CONFIG_GAME));
#ifdef PADEMU
    guiGameSavePadEmuGlobalConfig(configGetByType(CONFIG_GAME));
    guiGameSavePadMacroGlobalConfig(configGetByType(CONFIG_GAME));
#endif
    // CONFIG_LAST is in the list for the remembered L3 positions (_saveConfig folds them in there).
    // It is otherwise only written when a game launches, and that write is gated on Remember Last
    // Played -- so without this a user with that setting off could never persist a view. It costs
    // nothing when nothing changed: configWrite skips an unmodified set without touching the disk.
    result = saveConfig(CONFIG_OPL | CONFIG_NETWORK | CONFIG_GAME | CONFIG_LAST, 1);
    menuSetParentalLockCheckState(1); // Re-enable parental lock check.

    return result;
}

int menuSaveSettings(void)
{
    int result;

    if (menuCheckParentalLock() != 0)
        return 0;

    result = menuSaveAllSettings();

    // SMB, UDPFS and UDPBD share the one SMAP NIC and cannot coexist -- each loader refuses to
    // start while either of the others is resident, and each loads its IOP chain once per boot.
    // Once a stack is up, a changed protocol applies after a restart.
    if (result > 0 && guiNetProtocolNeedsRestart() && guiMsgBox(_l(_STR_NETBOOT_RESTART), 1, NULL))
        sysExecExit(0);

    return result;
}

// The network page's "restart now?" Yes: the user already agreed, so save and restart without asking
// again. A failed save stays in OPL -- restarting would throw the protocol change away.
void menuSaveSettingsAndRestart(void)
{
    if (menuCheckParentalLock() != 0)
        return;

    if (menuSaveAllSettings() > 0)
        sysExecExit(0);
}

#ifdef RETROACHIEVEMENTS
/* The RA achievement browser (adapted from Rian6/caduceus-opl 2a98a9d, AFL-3.0, via the original):
   the account library ('G') and one game's set ('A'), three rows a page, from a game card or the
   main menu. The I/O thread fetches; this screen draws the latest snapshot. */
static int achFromCard, achKind, achPage, achLibraryPage, achFilter, achSelected, achNeedsPage;
static int achImageVcd, achReturnScreen; // the card's image is a PS1 VCD; the menu it was opened from
static char achTarget[33], achImagePath[256], achImageStartup[16], achImagePrefix[256];
static image_cache_t *achIcons;
static int achIconIds[ACH_PAGE_SIZE] = {-1, -1, -1}, achIconUids[ACH_PAGE_SIZE];

static void menuCardText(int x, int y, int w, int h, const char *text, u64 color)
{
    fntRenderString(gTheme->fonts[0], x, y, ALIGN_NONE, w, h, text, color);
}

// hash: NULL for the account library, "image" for the set of the image already requested.
static void menuOpenAchievements(const char *hash)
{
    achFromCard = hash != NULL;
    achReturnScreen = GUI_SCREEN_GAME_MENU;
    achImageVcd = 0;
    achKind = hash ? 'A' : 'G';
    snprintf(achTarget, sizeof(achTarget), "%s", hash ? hash : "0");
    achPage = achLibraryPage = achFilter = achSelected = 0;
    achNeedsPage = hash == NULL;
    guiSwitchScreen(GUI_SCREEN_ACHIEVEMENTS);
}

static void achievementReload(void)
{
    achNeedsPage = 1;
    achSelected = 0;
    for (int i = 0; i < ACH_PAGE_SIZE; i++)
        achIconIds[i] = -1;
}

// Badge images live under ART/ on the same share as ART/CADUCEUS.KEY.
static GSTEXTURE *achievementIcon(int row, const char *key)
{
    if (!key[0])
        return NULL;
    item_list_t *provider = gNetworkProtocol == NET_PROTO_UDPFS ? udpfsGetObject(0) : ethGetObject(0);
    if (!provider)
        return NULL;
    if (!achIcons)
        achIcons = cacheInitCache(-1, "ART", 1, "RA", ACH_PAGE_SIZE);
    if (!achIcons)
        return NULL;
    return cacheGetTexture(achIcons, provider, &achIconIds[row], &achIconUids[row], (char *)key);
}

void menuRenderAchievements()
{
    // The Settings colours: text and selected text for writing, their fills for the lines, bars and cards.
    const u64 text = setuiText(), accent = setuiLit(), rule = setuiInk(0x1C), fill = setuiAccent(0x80);
    const char *filters[] = {_l(_STR_CAD_FILTER_ALL), _l(_STR_CAD_EARNED), _l(_STR_CAD_LOCKED), _l(_STR_CAD_HARDCORE)};
    achievement_page_t page;
    char line[160];

    if (guiDrawBGSettings() == 0)
        guiDrawBGPlasma();
    guiDrawAmbientEffects();
    setuiDialogBox(24, 16, 592, 454);
    if (achNeedsPage && !discCheckBusy() && achievementsRequest(achKind, achPage, achFilter, achTarget)) {
        achNeedsPage = 0;
        for (int i = 0; i < ACH_PAGE_SIZE; i++)
            achIconIds[i] = -1;
    }
    achievementsSnapshot(&page);
    if (achNeedsPage)
        page.state = ACH_LOADING;
    menuCardText(36, 28, 380, 24, _l(_STR_CAD_HEADING), accent);
    menuCardText(436, 28, 170, 24, page.user, text);
    rmDrawRect(36, 59, 568, 1, rule);
    menuCardText(36, 74, 560, 42, achKind == 'G' ? _l(_STR_CAD_LIBRARY) : page.title, text);
    if (page.state == ACH_READY) {
        if (achFromCard && page.gameId > 0)
            snprintf(achTarget, sizeof(achTarget), "%d", page.gameId);
        int pages = (page.total + ACH_PAGE_SIZE - 1) / ACH_PAGE_SIZE;
        snprintf(line, sizeof(line), "%d / %d", page.total ? page.page + 1 : 0, pages);
        menuCardText(518, 132, 90, 20, line, text);
        if (achKind == 'A') {
            snprintf(line, sizeof(line), _l(_STR_CAD_PROGRESS), page.earned, page.maximum, filters[achFilter]);
            menuCardText(36, 132, 470, 22, line, accent);
            rmDrawRect(36, 120, 568, 3, rule);
            if (page.maximum)
                rmDrawRect(36, 120, (int)(568LL * page.earned / page.maximum), 3, fill);
        } else {
            snprintf(line, sizeof(line), _l(page.total == 1 ? _STR_CAD_ONE_GAME : _STR_CAD_GAMES), page.total);
            menuCardText(36, 132, 460, 22, line, text);
        }
        if (achSelected >= page.count)
            achSelected = 0;
        for (int i = 0; i < page.count; i++) {
            achievement_entry_t *entry = &page.entries[i];
            int y = 164 + i * 65;
            if (i == achSelected) // the selected card is the bar, as a selected row is
                setuiBox(36, y, 568, 59, setuiAccent(0x30 + setuiPulse()), setuiAccent(0x60));
            else
                setuiBox(36, y, 568, 59, setuiInk(0x12), rule);
            GSTEXTURE *icon = achievementIcon(i, entry->icon);
            if (icon && icon->Mem)
                rmDrawPixmap(icon, 45, y + 5, ALIGN_NONE, 48, 48, SCALING_RATIO, gDefaultCol, 0);
            else { // a padlock
                rmDrawRect(58, y + 13, 20, 17, setuiInk(0x60));
                rmDrawRect(65, y + 30, 6, 10, setuiInk(0x60));
                rmDrawRect(58, y + 40, 20, 3, setuiInk(0x60));
            }
            menuCardText(108, y + 7, 480, 20, entry->title, text);
            if (achKind == 'G')
                snprintf(line, sizeof(line), _l(_STR_CAD_GAME_PROGRESS), entry->earned, entry->total, entry->hardcore);
            else
                snprintf(line, sizeof(line), _l(_STR_CAD_POINTS), entry->points,
                         _l(entry->hardcore ? _STR_CAD_HARDCORE : entry->earned ? _STR_CAD_EARNED :
                                                                                  _STR_CAD_LOCKED));
            menuCardText(108, y + 32, 480, 20, line, entry->earned ? accent : text);
        }
        if (page.count) {
            achievement_entry_t *entry = &page.entries[achSelected];
            menuCardText(36, 367, 560, 42, entry->description, text);
            if (achKind == 'A' && entry->date[0])
                menuCardText(36, 408, 560, 20, entry->date, text);
        } else
            menuCardText(36, 195, 555, 60, _l(achKind == 'G' ? _STR_CAD_EMPTY_LIBRARY : _STR_CAD_EMPTY_FILTER), text);
    } else {
        const int xera = gRAMode == RA_MODE_XERABORA;
        int message = xera ? _STR_XERA_CONNECTION_ERROR : _STR_CAD_CONNECTION_ERROR;
        if (page.state == ACH_LOADING)
            message = _STR_CAD_LOADING;
        else if (page.state == ACH_UNSUPPORTED)
            message = xera ? _STR_XERA_UNKNOWN_GAME : _STR_CAD_UNKNOWN_GAME;
        else if (page.state == ACH_NOT_PLAYED)
            message = achievementsClockUnset() ? _STR_XERA_SET_CLOCK : _STR_XERA_NOT_PLAYED;
        else if (page.state == ACH_OFFLINE) {
            if (xera) // the xeRAbora list travels over TCP: no UDP transport may own the NIC
                message = raNetNicReserved() ? _STR_RA_NET_BUSY : _STR_XERA_OPEN_NETWORK;
            else if (raNetUdpfsNotLoaded())
                message = _STR_RA_UDPFS_LOAD_FIRST;
            else
                message = gNetworkProtocol == NET_PROTO_UDPFS   ? _STR_CAD_PAIR_UDPFS :
                          gNetworkProtocol == NET_PROTO_UDPFSBD ? _STR_CAD_UDPFS_IMG :
                                                                  _STR_CAD_PAIR;
        }
        menuCardText(48, 188, 535, 110, _l(message), text);
        menuCardText(48, 315, 535, 40, _l(_STR_CAD_BACK_REFRESH), text);
    }
    rmDrawRect(36, 433, 568, 1, rule);
    menuCardText(36, 442, 465, 22, _l(achKind == 'G' ? _STR_CAD_LIBRARY_CONTROLS : _STR_CAD_GAME_CONTROLS), text);
    GSTEXTURE *back = thmGetTexture(gSelectButton == KEY_CIRCLE ? CROSS_ICON : CIRCLE_ICON);
    if (back && back->Mem)
        rmDrawPixmap(back, 519, 442, ALIGN_NONE, 16, 16, SCALING_RATIO, gDefaultCol, 0);
    menuCardText(542, 442, 65, 22, _l(_STR_CAD_BACK), text);
}

void menuHandleInputAchievements()
{
    achievement_page_t page;
    achievementsSnapshot(&page);
    if (getKeyOn(gSelectButton == KEY_CIRCLE ? KEY_CROSS : KEY_CIRCLE) || (getKeyOn(KEY_START) && !achFromCard && achKind == 'G')) {
        if (achFromCard)
            guiSwitchScreen(achReturnScreen);
        else if (achKind == 'A') { // back from a game to the library page it was opened from
            achKind = 'G';
            achPage = achLibraryPage;
            achFilter = 0;
            strcpy(achTarget, "0");
            achievementReload();
        } else
            guiSwitchScreen(GUI_SCREEN_MENU);
        return;
    }
    if (discCheckBusy() || achNeedsPage)
        return;
    if (getKeyOn(KEY_SELECT)) {
        if (achFromCard && !strcmp(achTarget, "image")) {
            if (achImageVcd)
                achievementsRequestVcd(achImagePath);
            else
                achievementsRequestImage(achImagePath, achImageStartup, achImagePrefix);
        } else {
            achievementsForget();
            achievementReload();
        }
        return;
    }
    if (page.state != ACH_READY)
        return;
    if (getKeyOn(KEY_SQUARE) && achKind == 'A') {
        achFilter = (achFilter + 1) % 4;
        achPage = 0;
        achievementReload();
    } else if (getKeyOn(KEY_L1) && achPage > 0) {
        achPage--;
        achievementReload();
    } else if (getKeyOn(KEY_R1) && (achPage + 1) * ACH_PAGE_SIZE < page.total) {
        achPage++;
        achievementReload();
    } else if (getKey(KEY_UP) && page.count) {
        achSelected = (achSelected + page.count - 1) % page.count;
        sfxPlay(SFX_CURSOR);
    } else if (getKey(KEY_DOWN) && page.count) {
        achSelected = (achSelected + 1) % page.count;
        sfxPlay(SFX_CURSOR);
    } else if (getKeyOn(gSelectButton) && achKind == 'G' && page.count) {
        achLibraryPage = achPage;
        snprintf(achTarget, sizeof(achTarget), "%d", page.entries[achSelected].id);
        achKind = 'A';
        achPage = achFilter = 0;
        achievementReload();
    }
}
#endif

static void menuInitMainMenu(void)
{
    if (mainMenu)
        submenuDestroy(&mainMenu);

    // initialize the menu: Settings first, then the ways to play
    submenuAppendItem(&mainMenu, -1, NULL, MENU_SETTINGS, _STR_SETTINGS);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_LAUNCH_PS2_DISC, _STR_LAUNCH_PS2_DISC);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_LAUNCH_NEUTRINO_DISC, _STR_LAUNCH_NEUTRINO_DISC);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_RANDOM_GAME, _STR_RANDOM_GAME);
#ifdef RETROACHIEVEMENTS
    // The label follows RA Mode: a mode change rebuilds this menu (guisettings).
    submenuAppendItem(&mainMenu, -1, NULL, MENU_RA_ACHIEVEMENTS, gRAMode == RA_MODE_CADUCEUS ? _STR_CAD_ACHIEVEMENTS : _STR_XERA_ACHIEVEMENTS);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_RA_DISC_CHECK, _STR_RA_DISC_CHECK);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_RA_DISC_LAUNCH, _STR_RA_DISC_LAUNCH);
#endif
#if LITE_HAS_NBD
    submenuAppendItem(&mainMenu, -1, NULL, MENU_NBD, _STR_STARTNBD);
#endif
    submenuAppendItem(&mainMenu, -1, NULL, MENU_DRIVE_STATUS, _STR_DRIVE_STATUS);
    bool hasWritableGames = false;
    if (gEnableWrite) {
        for (int m = 0; m < MODE_COUNT && !hasWritableGames; m++) {
            opl_io_module_t *mod = oplGetModule(m);
            if (mod != NULL && mod->support != NULL && mod->support->enabled &&
                hiddenSourceWritable(mod->support) &&
                (gsOf(mod->support)->count(mod->support) > 0 || hiddenCachedCount(mod->support) > 0))
                hasWritableGames = true;
        }
    }
    if (hasWritableGames)
        submenuAppendItem(&mainMenu, -1, NULL, MENU_HIDE_GAMES, _STR_MANAGE_HIDDEN_GAMES);
    if (gMMCEStartMode || gMMCEEnableGameID)
        submenuAppendItem(&mainMenu, -1, NULL, MENU_MMCE, _STR_MMCE_BOOTCARD);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_FILE_MANAGER, _STR_FILE_MANAGER);
#ifdef RIPTOPL_UPDATER
    submenuAppendItem(&mainMenu, -1, NULL, MENU_UPDATE, _STR_UPDATE_CHECK);
#endif
    submenuAppendItem(&mainMenu, -1, NULL, MENU_DATE_TIME, _STR_DATE_TIME);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_ABOUT, _STR_ABOUT);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_EXIT, _STR_EXIT);
    submenuAppendItem(&mainMenu, -1, NULL, MENU_POWER_OFF, _STR_POWEROFF);

    mainMenuCurrent = mainMenu;
}

void menuReinitMainMenu(void)
{
    menuInitMainMenu();
}

#ifdef RETROACHIEVEMENTS
static bool menuPatchSource(int mode)
{
    return mode == HDD_MODE || isMmceMode(mode) || mode == UDPFS_MODE || bdmModeTracksRA(mode);
}
#endif

void menuInitGameMenu(item_list_t *support)
{
    if (gameMenu)
        submenuDestroy(&gameMenu);

    // initialize the menu
    submenuAppendItem(&gameMenu, -1, NULL, GAME_COMPAT_SETTINGS, _STR_COMPAT_SETTINGS);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_CHEAT_SETTINGS, _STR_CHEAT_SETTINGS);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_GSM_SETTINGS, _STR_GSCONFIG);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_VMC_SETTINGS, _STR_VMC_SCREEN);
#ifdef PADEMU
    submenuAppendItem(&gameMenu, -1, NULL, GAME_PADEMU_SETTINGS, _STR_PADEMUCONFIG);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_PADMACRO_SETTINGS, _STR_PADMACROCONFIG);
#endif
    submenuAppendItem(&gameMenu, -1, NULL, GAME_OSD_LANGUAGE_SETTINGS, _STR_OSD_SETTINGS);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_SAVE_CHANGES, _STR_SAVE_CHANGES);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_TEST_CHANGES, _STR_TEST);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_REMOVE_CHANGES, _STR_REMOVE_ALL_SETTINGS);
    if (gEnableWrite) {
        // Offer only what the page can do; Rename and Favorites explain why not. The APA HDD page
        // does not delete PS2 games: that would edit the partition table.
        // A read-only server would only seem to rename or delete (YAOPL 9f556b55).
        int fav = support != NULL && support->mode == FAV_MODE;
        int readOnly = support != NULL && !fav && (support->flags & MODE_FLAG_READ_ONLY);
        if (fav || (support != NULL && !readOnly))
            submenuAppendItem(&gameMenu, -1, NULL, GAME_RENAME_GAME, _STR_RENAME);
        if (fav || (support != NULL && gsOf(support)->hasDelete() && !readOnly))
            submenuAppendItem(&gameMenu, -1, NULL, GAME_DELETE_GAME, _STR_DELETE);
        int hidden;
        if (menuHiddenState(&hidden))
            submenuAppendItem(&gameMenu, -1, NULL, GAME_HIDE_GAME, hidden ? _STR_UNHIDE_GAME : _STR_HIDE_GAME);
    }
#ifdef RETROACHIEVEMENTS
    submenuAppendItem(&gameMenu, -1, NULL, GAME_RA_CHECK, _STR_RA_CHECK_GAME);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_RA_TEST, _STR_RA_TEST_LINK);
    submenuAppendItem(&gameMenu, -1, NULL, GAME_RA_ACHIEVEMENTS, _STR_CAD_VIEW_ACHIEVEMENTS);
    if (gRAMode == RA_MODE_XERABORA && support &&
        (menuPatchSource(support->mode) || support->mode == FAV_MODE))
        submenuAppendItem(&gameMenu, -1, NULL, GAME_RA_PATCHES, _STR_RA_PATCHES);
#endif

    gameMenuCurrent = gameMenu;
}

void menuInitAppMenu(void)
{
    if (appMenu)
        submenuDestroy(&appMenu);

    // initialize the menu
    submenuAppendItem(&appMenu, -1, NULL, APP_RENAME, _STR_RENAME);
    submenuAppendItem(&appMenu, -1, NULL, APP_DELETE, _STR_DELETE);

    appMenuCurrent = appMenu;
}

void menuInitVcdMenu(int isEmber, int readOnly)
{
    if (appMenu)
        submenuDestroy(&appMenu);

    // PS1 titles are handed off to POPSTARTER or Ember, so this menu must not imply that RiptOPL
    // owns per-game emulator settings. Link to the existing GLOBAL PS emulation page instead, and
    // keep this item-operation path free of PS2 per-game CFG reads/creation.
    submenuAppendItem(&appMenu, -1, NULL, APP_GLOBAL_PS_SETTINGS, _STR_GLOBAL_PS_EMULATION_SETTINGS);
    // Ember reads a per-game settings.txt; POPSTARTER has nothing equivalent, so only Ember rows get it.
    // Both write to the game's device, which a read-only server would only seem to keep.
    if (isEmber && !readOnly)
        submenuAppendItem(&appMenu, -1, NULL, APP_EMBER_GAME_SETTINGS, _STR_EMBER_GAME_SETTINGS);
    if (gEnableWrite && !readOnly)
        submenuAppendItem(&appMenu, -1, NULL, APP_RENAME, _STR_RENAME);
    int hidden;
    if (menuHiddenState(&hidden))
        submenuAppendItem(&appMenu, -1, NULL, APP_HIDE_GAME, hidden ? _STR_UNHIDE_GAME : _STR_HIDE_GAME);
#ifdef RETROACHIEVEMENTS
    // POPStarter VCDs can be tracked (which drives: said on use); Ember launches carry no telemetry.
    if (!isEmber) {
        submenuAppendItem(&appMenu, -1, NULL, GAME_RA_CHECK, _STR_RA_CHECK_GAME);
        submenuAppendItem(&appMenu, -1, NULL, GAME_RA_TEST, _STR_RA_TEST_LINK);
        submenuAppendItem(&appMenu, -1, NULL, GAME_RA_ACHIEVEMENTS, _STR_CAD_VIEW_ACHIEVEMENTS);
    }
#endif

    appMenuCurrent = appMenu;
}

// -------------------------------------------------------------------------------------------
// ---------------------------------------- Menu manipulation --------------------------------
// -------------------------------------------------------------------------------------------
void menuInit()
{
    menu = NULL;
    selected_item = NULL;
    itemConfigId = -1;
    itemConfigGeneration++;
    itemConfig = NULL;
    itemConfigBorrowed = false;
    itemConfigList = NULL;
    itemConfigWorkerPending = 0;
    infoSizeWorkerPending = 0;
    infoSizeRequestList = NULL;
    infoSizeRequestId = -1;
    infoSizeRequestGeneration = 0;
    mainMenu = NULL;
    mainMenuCurrent = NULL;
    gameMenu = NULL;
    gameMenuCurrent = NULL;
    appMenu = NULL;
    appMenuCurrent = NULL;
    menuInitMainMenu();

    // Create once; recreating on a second menuInit would leak the prior semaphore.
    if (menuSemaId < 0) {
        menuSema.init_count = 1;
        menuSema.max_count = 1;
        menuSema.option = 0;
        menuSemaId = CreateSema(&menuSema);
    }
    if (menuHintSemaId < 0) {
        menuHintSema.init_count = 1;
        menuHintSema.max_count = 1;
        menuHintSema.option = 0;
        menuHintSemaId = CreateSema(&menuHintSema);
    }
    if (menuListSemaId < 0) {
        menuListSemaId = sbCreateSemaphore();
    }
}

void menuEnd()
{
    // destroy menu
    menu_list_t *cur = menu;

    while (cur) {
        menu_list_t *td = cur;
        cur = cur->next;

        if (td->item)
            submenuDestroy(&(td->item->submenu));

        menuHintsLock();
        menuRemoveHints(td->item);
        menuHintsUnlock();

        free(td);
    }

    submenuDestroy(&mainMenu);
    submenuDestroy(&gameMenu);
    submenuDestroy(&appMenu);

    if (itemConfig) {
        configFree(itemConfig);
        itemConfig = NULL;
        itemConfigBorrowed = false;
    }

    DeleteSema(menuSemaId);
    menuSemaId = -1;

    // PUBLISH "GONE" BEFORE DELETING, not after. ioEnd() only sets gIOTerminate and wakes the io
    // worker -- it does not join it -- so a queued moduleUpdateMenuInternal() can still be running
    // when we get here. Clearing the id first means such a caller either reads -1 and no-ops
    // (menuHintsLock's not-ready guard) or has already sampled a live id; deleting first would
    // additionally let it sample an id we are in the middle of destroying.
    //
    // This narrows the window rather than closing it, and the same race already exists for
    // menuSemaId above -- which ioman handlers (_menuSaveConfig, _menuLoadConfig,
    // _menuLoadConfigAsync) take directly with no not-ready guard at all. Closing it properly means
    // joining the io worker before support cleanup, which is a shutdown-ordering change and does
    // not belong in a hint-list lock.
    {
        s32 hintSema = menuHintSemaId;
        menuHintSemaId = -1;
        if (hintSema >= 0)
            DeleteSema(hintSema);
    }
    DeleteSema(menuListSemaId);
    menuListSemaId = -1;
}

static menu_list_t *AllocMenuItem(menu_item_t *item)
{
    menu_list_t *it;

    it = static_cast<menu_list_t *>(malloc(sizeof(menu_list_t)));
    if (it == NULL)
        return NULL;

    it->prev = NULL;
    it->next = NULL;
    it->item = item;

    return it;
}

static int menuDevicePageRank(const menu_item_t *item)
{
    item_list_t *support = item != NULL ? static_cast<item_list_t *>(item->userdata) : NULL;
    if (support == NULL)
        return 6;

    if (support->mode >= BDM_MODE && support->mode <= BDM_MODE_LAST)
        return 0;
    if (isMmceMode(support->mode))
        return 1;
    if (support->mode == HDD_MODE)
        return 2;
    if (support->mode == ETH_MODE || support->mode == UDPFS_MODE || support->mode == HTTP_MODE)
        return 3;
    if (support->mode == APP_MODE)
        return 4;
    if (support->mode == FAV_MODE)
        return 5;

    return 6;
}

void menuAppendItem(menu_item_t *item)
{
    assert(item);

    WaitSema(menuListSemaId);

    menu_list_t *newitem = AllocMenuItem(item);
    if (newitem == NULL) {
        SignalSema(menuListSemaId);
        return;
    }
    if (menu == NULL) {
        menu = newitem;
        selected_item = menu;
    } else {
        // The GUI page order is independent of support initialization order. List and Coverflow
        // share this same ring, so keep both views in the Korium order:
        // BDM, MMCE, APA HDD, NET, APPS, FAV.
        const int rank = menuDevicePageRank(item);
        if (rank < menuDevicePageRank(menu->item)) {
            newitem->next = menu;
            menu->prev = newitem;
            menu = newitem;
        } else {
            menu_list_t *cur = menu;
            while (cur->next != NULL && menuDevicePageRank(cur->next->item) <= rank)
                cur = cur->next;

            newitem->next = cur->next;
            newitem->prev = cur;
            if (cur->next != NULL)
                cur->next->prev = newitem;
            cur->next = newitem;
        }
    }

    SignalSema(menuListSemaId);
}

static int menuIsFavPage(const menu_list_t *page)
{
    const item_list_t *support = page != NULL && page->item != NULL ? static_cast<const item_list_t *>(page->item->userdata) : NULL;
    return support != NULL && support->mode == FAV_MODE;
}

static void refreshMenuPosition(void)
{
    // Returning from Start/menu/settings must retain the page the user paused on. The old helper
    // always selected the first visible tab here, which is commonly USB, even when the current page
    // remained present. Fall back only when that exact menu vanished or became invisible.
    if (menu == NULL)
        return;

    menu_list_t *cur = menu;
    while (cur != NULL) {
        if (cur == selected_item && cur->item != NULL && menuItemShown(cur->item))
            return;
        cur = cur->next;
    }

    // The retained page is no longer usable. With All Games on that is usually a device tab that
    // just stepped aside, so go to the All Games page. With it off it is usually the Favourites page
    // All Games left behind, so go to the startup page, as a boot would; otherwise the first visible.
    int target = gAllGames ? FAV_MODE : (menuIsFavPage(selected_item) ? gDefaultDevice : -1);
    for (cur = menu; cur != NULL; cur = cur->next) {
        item_list_t *support = cur->item != NULL ? static_cast<item_list_t *>(cur->item->userdata) : NULL;
        if (support != NULL && support->mode == target && menuItemShown(cur->item)) {
            selected_item = cur;
            return;
        }
    }
    cur = menu;
    while (!menuItemShown(cur->item) && cur->next)
        cur = cur->next;

    if (!menuItemShown(cur->item)) {
        // No visible menu was found, just set the current menu to the first one in the list.
        selected_item = menu;
    } else
        selected_item = cur;
}

void menuResetPageStarts(void)
{
    for (menu_list_t *cur = menu; cur != NULL; cur = cur->next) {
        if (cur->item != NULL)
            cur->item->pagestart = cur->item->current;
    }
}

// True once the global menu list contains a registered device/mode tab (returns menu != NULL).
// initSupport uses the FALSE case to spot "user enabled the FIRST tab from the start menu",
// where nothing would otherwise take them to it (#254).
int menuHasRegisteredItems(void)
{
    return menu != NULL;
}

int menuHasVisibleItems(void)
{
    for (menu_list_t *cur = menu; cur != NULL; cur = cur->next) {
        if (cur->item != NULL && menuItemShown(cur->item))
            return 1;
    }
    return 0;
}

menu_item_t *menuSelectedItem(void)
{
    return selected_item != NULL ? selected_item->item : NULL;
}

void menuReconcileSelectionAfterSourceRestore(menu_item_t *priorSelected, int enteredFromStartMenu)
{
    if (!menuHasVisibleItems()) {
        gScreens.setCurrent(GUI_SCREEN_MENU);
        return;
    }
    if (priorSelected != NULL && menuItemShown(priorSelected))
        menuSetSelectedItem(priorSelected);
    else if (selected_item == NULL || selected_item->item == NULL || !menuItemShown(selected_item->item))
        refreshMenuPosition();
    if (enteredFromStartMenu)
        gScreens.setCurrent(GUI_SCREEN_MENU);
}

static submenu_list_t *submenuAllocItem(int icon_id, char *text, int id, int text_id)
{
    submenu_list_t *it = (submenu_list_t *)malloc(sizeof(submenu_list_t));
    if (it == NULL)
        return NULL;

    it->prev = NULL;
    it->next = NULL;
    it->item.icon_id = icon_id;
    it->item.text = text;
    it->item.text_id = text_id;
    it->item.id = id;
    it->item.cache_id = NULL;
    it->item.cache_uid = NULL;
    it->item.cache_count = 0;
    it->item.cache_gen = 0;
    it->item.favourited = 0;
    it->item.isFolder = 0;
    it->item.lastPlayed = 0;
    it->item.hideState = 0;
#ifdef RETROACHIEVEMENTS
    it->item.raBadged = 0;
    it->item.raText = NULL;
#endif

    return it;
}

submenu_list_t *submenuAppendItem(submenu_list_t **submenu, int icon_id, char *text, int id, int text_id)
{
    if (*submenu == NULL) {
        *submenu = submenuAllocItem(icon_id, text, id, text_id);
        return *submenu;
    }

    submenu_list_t *cur = *submenu;

    // traverse till the end
    while (cur->next)
        cur = cur->next;

    // create new item
    submenu_list_t *newitem = submenuAllocItem(icon_id, text, id, text_id);
    if (newitem == NULL)
        return NULL;

    // link
    cur->next = newitem;
    newitem->prev = cur;

    return newitem;
}

static void submenuDestroyItem(submenu_list_t *submenu)
{
    gridForgetItem(submenu);
#ifdef RETROACHIEVEMENTS
    free(submenu->item.raText);
#endif
    free(submenu->item.cache_id);
    free(submenu->item.cache_uid);

    free(submenu);
}

void submenuDestroy(submenu_list_t **submenu)
{
    // destroy sub menu
    submenu_list_t *cur = *submenu;

    while (cur) {
        submenu_list_t *td = cur;
        cur = cur->next;

        submenuDestroyItem(td);
    }

    *submenu = NULL;
}

void menuAddHint(menu_item_t *menu, int text_id, int icon_id)
{
    // allocate a new hint item
    menu_hint_item_t *hint = static_cast<menu_hint_item_t *>(malloc(sizeof(menu_hint_item_t)));
    if (hint == NULL)
        return;

    hint->text_id = text_id;
    hint->icon_id = icon_id;
    hint->next = NULL;

    if (menu->hints) {
        menu_hint_item_t *top = menu->hints;

        // rewind to end
        for (; top->next; top = top->next)
            ;

        top->next = hint;
    } else {
        menu->hints = hint;
    }
}

void menuRemoveHints(menu_item_t *menu)
{
    while (menu->hints) {
        menu_hint_item_t *hint = menu->hints;
        menu->hints = hint->next;
        free(hint);
    }
}

char *menuItemGetText(menu_item_t *it)
{
    if (it->text_id >= 0)
        return _l(it->text_id);
    else
        return it->text;
}

char *submenuItemGetText(submenu_item_t *it)
{
#ifdef RETROACHIEVEMENTS
    if (it->raText != NULL)
        return it->raText;
#endif
    if (it->text_id >= 0)
        return _l(it->text_id);
    else
        return it->text;
}

// The source text, never the RA mark: badged and plain rows sort by the same clean title.
static const char *submenuSortText(const submenu_list_t *row, item_list_t *support)
{
    const char *text = row->item.text_id >= 0 ? _l(row->item.text_id) : row->item.text;
    return row->item.isFolder ? text : cfgTitleSortName(support, row->item.id, text);
}

// Folder browsing: folders group ahead of games; within each group sort by the on-screen title.
static int submenuSortCompare(submenu_list_t *a, submenu_list_t *b, item_list_t *support)
{
    if (a->item.isFolder != b->item.isFolder)
        return a->item.isFolder ? -1 : 1;

    // Sort Games: Last played (RIPPS2 build 115): recent games first, newest first, then the rest A to Z.
    if (gAutosort == AUTOSORT_LAST_PLAYED && !a->item.isFolder && a->item.lastPlayed != b->item.lastPlayed) {
        if (a->item.lastPlayed == 0 || b->item.lastPlayed == 0)
            return a->item.lastPlayed == 0 ? 1 : -1;
        return a->item.lastPlayed - b->item.lastPlayed;
    }

    return strcasecmp(submenuSortText(a, support), submenuSortText(b, support));
}

/* Sorts the given submenu by comparing the on-screen titles.

   A bottom-up merge sort over the linked list: O(n log n) comparisons and no extra memory. This was
   a bubble sort, O(n^2), and it runs on every list rebuild while Sort Games Alphabetically is on
   (the default) -- a rescan, an L3 view change, a device attach. The scan hands rows over in REVERSE
   directory order (scanForISO prepends), which on a library copied in alphabetical order is the
   bubble sort's worst case: its passes ran the whole list every time, so 1000 games cost ~1,000,000
   comparisons, each a strcasecmp behind two display-name lookups, drained by the GUI thread between
   frames. The merge sort needs about 5,000 for the same list, and a list already in order still
   costs one pass, as it did before.

   Both sorts are stable -- a tie keeps its current order -- and use the same comparison, so the
   resulting order is identical, row for row. */
void submenuSort(submenu_list_t **submenu, int mode)
{
    submenu_list_t *list, *p, *q, *e, *tail;
    int insize, nmerges, psize, qsize, i;

    if ((submenu == NULL) || (*submenu == NULL) || ((*submenu)->next == NULL))
        return;

    item_list_t *support = NULL;
    if (mode >= 0 && mode < MODE_COUNT) {
        opl_io_module_t *mod = oplGetModule(mode);
        if (mod != NULL)
            support = mod->support;
    }

    // Already in order (a rebuild of an unchanged, sorted source): one pass and done.
    for (p = *submenu; p->next != NULL; p = p->next)
        if (submenuSortCompare(p, p->next, support) > 0)
            break;
    if (p->next == NULL)
        return;

    // Merge runs of insize, doubling each pass, until one pass makes a single merge. Taking from the
    // left run on a tie is what keeps the sort stable. prev links are rebuilt as each row is placed.
    list = *submenu;
    for (insize = 1;; insize *= 2) {
        p = list;
        list = NULL;
        tail = NULL;
        nmerges = 0;

        while (p != NULL) {
            nmerges++;
            q = p;
            psize = 0;
            for (i = 0; i < insize && q != NULL; i++) {
                psize++;
                q = q->next;
            }
            qsize = insize;

            while (psize > 0 || (qsize > 0 && q != NULL)) {
                if (psize == 0) {
                    e = q;
                    q = q->next;
                    qsize--;
                } else if (qsize == 0 || q == NULL || submenuSortCompare(p, q, support) <= 0) {
                    e = p;
                    p = p->next;
                    psize--;
                } else {
                    e = q;
                    q = q->next;
                    qsize--;
                }

                if (tail != NULL)
                    tail->next = e;
                else
                    list = e;
                e->prev = tail;
                tail = e;
            }

            p = q;
        }

        tail->next = NULL;
        if (nmerges <= 1)
            break;
    }

    *submenu = list;
}

// Folder browsing: return the device page we are leaving to its folder root, so a device is never
// parked inside a subfolder while off-screen. This keeps folder navigation a per-visit affair and
// guarantees the Favourites tab / last-played always resolve against a device's root list. It also
// frees the single shared breadcrumb buffer for the next device by restoring the device-name title.
static void menuFolderResetLeaving(struct menu_list *leaving)
{
    if (leaving == NULL || leaving->item == NULL || leaving->item->userdata == NULL)
        return;
    item_list_t *support = (item_list_t *)leaving->item->userdata;
    if (!folderModeSupported(support->mode) || folderDepth(support->mode) == 0)
        return;
    folderReset(support->mode);
    leaving->item->text = NULL;
    leaving->item->text_id = gsOf(support)->textId(support); // restore the device name (was the breadcrumb)
    // Queue the rebuild now (folderReset marked the mode dirty) so the device is back at its root list
    // promptly -- the Favourites tab / last-played resolve against that root, not the subfolder we left.
    ioPutRequest(IO_MENU_UPDATE_DEFFERED, &support->mode);
}

static void menuActivateH(struct menu_list *target)
{
    int moved = 0;
    {
        raii::SemaLock lock(menuSemaId);
        if (target != NULL && target != selected_item && menuItemShown(target->item)) {
            menuFolderResetLeaving(selected_item);
            selected_item = target;
            itemConfigId = -1;
            itemConfigGeneration++;
            moved = 1;
        }
    }
    if (moved) {
        gGridSidebarCursor = selected_item;
        sfxPlay(SFX_CURSOR);
    }
}

// With All Games on, its lists take the place of the device pages: Left and Right go through them, and on to
// another page only from the first and the last one.
static bool menuStepAllGames(int dir)
{
    if (!gAllGames || !menuIsFavPage(selected_item))
        return false;
    if (!libViewPending(FAV_MODE)) {
        if (libViewActive(FAV_MODE) == (dir < 0 ? LIB_VIEW_ALL : LIB_VIEW_RECENT))
            return false;
        itemStepView(selected_item->item, dir);
    }
    return true;
}

static void menuNextH()
{
    if (menuStepAllGames(1))
        return;
    int moved = 0;
    {
        // Match the async config worker's snapshot/publish lock, including traversal.
        raii::SemaLock lock(menuSemaId);
        struct menu_list *next = selected_item != NULL ? selected_item->next : NULL;
        while (next != NULL && !menuItemShown(next->item))
            next = next->next;

        // If we found a valid menu transition to it.
        if (next != NULL) {
            menuFolderResetLeaving(selected_item);
            selected_item = next;
            itemConfigId = -1;
            itemConfigGeneration++;
            moved = 1;
        }
    }
    if (moved)
        sfxPlay(SFX_CURSOR); // audio RPCs must not hold up config publication
}

static void menuPrevH()
{
    if (menuStepAllGames(-1))
        return;
    int moved = 0;
    {
        // Match the async config worker's snapshot/publish lock, including traversal.
        raii::SemaLock lock(menuSemaId);
        struct menu_list *prev = selected_item != NULL ? selected_item->prev : NULL;
        while (prev != NULL && !menuItemShown(prev->item))
            prev = prev->prev;

        if (prev != NULL) {
            menuFolderResetLeaving(selected_item);
            selected_item = prev;
            itemConfigId = -1;
            itemConfigGeneration++;
            moved = 1;
        }
    }
    if (moved)
        sfxPlay(SFX_CURSOR); // audio RPCs must not hold up config publication
}

// Random Game (RIPPS2 build 115, akilluminati47): put the cursor on a random game of the page the
// user paused on. It never launches; X does that, after the user has seen what came up.
static int menuRandomGame(void)
{
    static unsigned int seed;
    submenu_list_t *cur;
    int count = 0;

    if (selected_item == NULL || selected_item->item == NULL || !selected_item->item->visible)
        return 0;
    for (cur = selected_item->item->submenu; cur != NULL; cur = cur->next)
        if (!cur->item.isFolder)
            count++;
    if (count == 0)
        return 0;

    // xorshift, stirred with the clock on every pick so each boot gives a different run.
    seed ^= (unsigned int)clock() * 2654435761u + 1;
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    int pick = (int)(seed % (unsigned int)count);
    for (cur = selected_item->item->submenu; cur != NULL; cur = cur->next)
        if (!cur->item.isFolder && pick-- == 0)
            break;
    selected_item->item->current = cur;
    selected_item->item->pagestart = cur;
    return 1;
}

static void menuFirstPage()
{
    submenu_list_t *cur = selected_item->item->current;
    if (cur) {
        if (cur->prev) {
            sfxPlay(SFX_CURSOR);
        }

        selected_item->item->current = selected_item->item->submenu;
        selected_item->item->pagestart = selected_item->item->current;
    }
}

static void menuLastPage()
{
    submenu_list_t *cur = selected_item->item->current;
    if (cur) {
        if (cur->next) {
            sfxPlay(SFX_CURSOR);
        }
        while (cur->next)
            cur = cur->next; // go to end

        selected_item->item->current = cur;

        int itms = ((items_list_t *)gTheme->itemsList->extended)->displayedItems;
        while (--itms && cur->prev) // and move back to have a full page
            cur = cur->prev;

        selected_item->item->pagestart = cur;
    }
}

static void menuNextV()
{
    submenu_list_t *cur = selected_item->item->current;

    if (cur && cur->next) {
        selected_item->item->current = cur->next;
        sfxPlay(SFX_CURSOR);
        // coverflow slide animation; the wrap branch below stays instant
        if (gTheme->coverflow)
            thmTriggerCoverflowAnim(1);

        // if the current item is beyond the page start, move the page start one page down
        cur = selected_item->item->pagestart;
        int itms = ((items_list_t *)gTheme->itemsList->extended)->displayedItems + 1;
        while (--itms && cur)
            if (selected_item->item->current == cur)
                return;
            else
                cur = cur->next;

        selected_item->item->pagestart = selected_item->item->current;
    } else { // wrap to start
        menuFirstPage();
        /*
          Animate the wrap too, but ONLY in coverflow (#271).

          The carousel's visible window already wraps -- drawCoverFlow fans covers[] out through
          menu->item->last / ->submenu -- so last->first is a single VISUAL step there, exactly like
          every other move. Leaving it instant (10c19f1b's documented intent) therefore singled out
          the two entries at the seam: stepping onto the first game, and the step immediately after
          it, got no slide and no scale transfer while every other step did. That is what the
          reporter sees as the selection "clipping/skipping on the first game and the one following
          it", and it is also the most likely source of "the 3D effect drops to a flat 2D scroll" --
          because at the seam it literally does.

          The flat list views keep the instant jump: there the wrap really is an N-item page jump,
          not one step, so a one-step slide would misrepresent it.
        */
        if (gTheme->coverflow)
            thmTriggerCoverflowAnim(1);
    }
}

static void menuPrevV()
{
    submenu_list_t *cur = selected_item->item->current;

    if (cur && cur->prev) {
        selected_item->item->current = cur->prev;
        sfxPlay(SFX_CURSOR);

        // if the current item is on the page start, move the page start one page up
        if (selected_item->item->pagestart == cur) {
            int itms = ((items_list_t *)gTheme->itemsList->extended)->displayedItems + 1; // +1 because the selection will move as well
            while (--itms && selected_item->item->pagestart->prev)
                selected_item->item->pagestart = selected_item->item->pagestart->prev;
        }

        // coverflow slide animation; the wrap branch below stays instant
        if (gTheme->coverflow)
            thmTriggerCoverflowAnim(-1);
    } else { // wrap to end
        menuLastPage();
        // Mirror of the wrap in menuNextV -- see the rationale there (#271).
        if (gTheme->coverflow)
            thmTriggerCoverflowAnim(-1);
    }
}

static constexpr int carouselPageStep = 15;
static constexpr int listPageMinRows = 3; // a shorter list pages as the flow views do

// L1 (dir < 0) / R1 (dir > 0): `step` titles back or on, the page of `rows` titles moving with the cursor, so the
// cursor keeps its row on screen: a whole page in a list, a small step in Coverflow and PSBBN Flow (menuCarouselPage).
// A jump that would pass the first or last title stops on it; the next press wraps to the other end. A page never
// moves past the last title, so a short list keeps all its rows (#48). Only a fresh press wraps: the key repeats
// about every 0.1 s, so a held L1/R1 used to stop on the end and wrap round on the very next repeat.
// A library no bigger than one jump steps one title, as the D-pad does: a jump there only ever landed on an end,
// which is what L2/R2 are for (zackcage6, Beta-4238 Coverflow stepped one title).
static void menuPageJump(int dir, int step, int rows)
{
    menu_item_t *page = selected_item->item;
    submenu_list_t *previous = page->current, *cur = previous, *top = page->pagestart, *bottom;
    if (cur == NULL)
        return;
    int i = 0;
    for (bottom = page->submenu; bottom != NULL && i <= step; bottom = bottom->next)
        i++;
    if (i <= step)
        step = 1;
    i = 0;
    for (bottom = top; bottom != NULL && bottom != cur && i < rows; bottom = bottom->next)
        i++;
    if (bottom != cur || i >= rows) // the page does not hold the cursor (one title shows, or Info kept a page start)
        top = cur;
    for (bottom = top, i = 1; i < rows && bottom->next != NULL; i++)
        bottom = bottom->next;
    if ((dir > 0 ? cur->next : cur->prev) == NULL) { // at an end: wrap, on a fresh press only
        if (!getKeyOn(dir > 0 ? KEY_R1 : KEY_L1))
            return;
        if (dir > 0)
            cur = top = page->submenu;
        else {
            while (cur->next != NULL)
                cur = cur->next;
            for (top = cur, i = 1; i < rows && top->prev != NULL; i++)
                top = top->prev;
        }
    } else {
        for (i = 0; i < step && (dir > 0 ? cur->next : cur->prev) != NULL; i++) {
            if (dir > 0) {
                cur = cur->next;
                if (bottom->next != NULL) {
                    top = top->next;
                    bottom = bottom->next;
                }
            } else {
                cur = cur->prev;
                if (top->prev != NULL)
                    top = top->prev;
            }
        }
    }
    page->current = cur;
    page->pagestart = top;
    if (cur != previous) {
        sfxPlay(SFX_CURSOR);
        if (gTheme->coverflow)
            thmTriggerCoverflowAnim(dir);
    }
}

// Coverflow and PSBBN Flow: a small step, whatever rows the theme's ItemsList has. Coverflow moves one title less
// than it shows (2 in Coverflow (3), 4 in Coverflow (5)), so the last cover in view stays in view on the other
// side; PSBBN Flow moves one title. 15 titles at a time flew past games you could not see (FifthFox, Beta-4403).
static void menuCarouselPage(int dir)
{
    const int step = gTheme->psbbnFlow != NULL ? 1 : (gCoverflowCount == 5 ? 4 : 2);
    menuPageJump(dir, step, 1);
}

// A list (and Info): a page of the rows on screen. A hidden list (a theme that shows the titles some other way; the
// flow views page with menuCarouselPage) has no page on screen: its row count only follows the font size, so a small font gave two titles a
// jump. It takes 15, as the flow views do, and so does a list of one or two rows.
static void menuListPage(int dir)
{
    const items_list_t *list = (items_list_t *)gTheme->itemsList->extended;
    const int rows = list->hidden ? 1 : list->displayedItems;
    menuPageJump(dir, rows < listPageMinRows ? carouselPageStep : rows, rows);
}

void menuSetSelectedItem(menu_item_t *item)
{
    menu_list_t *itm = menu;

    while (itm) {
        if (itm->item == item) {
            selected_item = itm;
            return;
        }

        itm = itm->next;
    }
}

void menuRenderMenu()
{
    // Optional themed settings background (use_settings_bg): guiDrawBGSettings draws it and
    // returns non-zero; 0 means the theme has none, so fall back to the plasma. dia.c already
    // did this for dialogs -- these three menu screens did not, so a theme that shipped a
    // settings background got it on its dialogs and the plasma on its menus.
    if (guiDrawBGSettings() == 0)
        guiDrawBGPlasma();
    guiDrawAmbientEffects();

    if (!mainMenu)
        return;

    // draw the animated menu
    if (!mainMenuCurrent)
        mainMenuCurrent = mainMenu;

    // The rows in the panel Settings' category list will take over (setuiSideMenu). It slides in when the
    // menu opens and fades back in after a full screen it opened.
    if (menuStartFrame < MENU_START_FRAMES)
        menuStartFrame++;
    if (menuStartBack < MENU_START_FRAMES)
        menuStartBack++;
    const int alpha = 0x80 * menuStartBack / MENU_START_FRAMES;
    setuiSideMenu(alpha, alpha, -16 * (MENU_START_FRAMES - menuStartFrame) / MENU_START_FRAMES, 1);

    // Interface > Clock and Console Temperature (both off by default): the top right corner.
    char status[40];
    const char *clockText = thmClockText(), *tempText = thmTemperatureText();
    snprintf(status, sizeof(status), "%s%s%s", clockText, clockText[0] && tempText[0] ? "   " : "", tempText);
    if (status[0] != '\0')
        fntRenderString(gTheme->fonts[0], gGuiScreenWidth - 24 - rmUnScaleX(fntCalcDimensions(gTheme->fonts[0], status)), 20, ALIGN_NONE, 0, 0, status, setuiText());

    // hints
    guiDrawSubMenuHints();
}

void menuStartOpening(void)
{
    menuStartFrame = 0;
}

int menuStartRows(const char **names, unsigned char *group, int max, int *sel)
{
    int count = 0, prev = -1;

    *sel = 0;
    for (submenu_list_t *it = mainMenu; it != NULL && count < max; it = it->next, count++) {
        const int id = it->item.id;
        names[count] = submenuItemGetText(&it->item);
        // Settings, then play, then the tools, then what is about RiptOPL itself, then the ways out.
        group[count] = count > 0 && (prev == MENU_SETTINGS || id == MENU_NBD || prev == MENU_FILE_MANAGER || id == MENU_EXIT);
        if (it == mainMenuCurrent)
            *sel = count;
        prev = id;
    }
    return count;
}

// The Start menu fading out under a full screen it opened (diaFadeNextOpen).
static void menuStartUnder(int alpha)
{
    setuiSideMenu(alpha, alpha, 0, 0);
}

// Exit and Power Off ask over the menu itself: it dims and stays where it is, and the question fades in.
// Accept fades the screen to black on the way out.
class StartMenuQuestion: public ModalScreen
{
public:
    explicit StartMenuQuestion(const char *text) { lines_ = fntWrapText(gTheme->fonts[0], text, W - 40, wrapped_, sizeof(wrapped_)); }

private:
    static constexpr int W = 340, FRAMES = 6;

    bool onKeys() override
    {
        if (frame_ < FRAMES) // the pad waits for the box
            return false;
        if (getKeyOn(guiCancelKey()))
            answer_ = 0;
        else if (getKeyOn(guiConfirmKey()))
            answer_ = 1;
        return answer_ >= 0;
    }

    void draw() override
    {
        if (frame_ < FRAMES)
            frame_++;
        const int a = 0x80 * frame_ / FRAMES, h = 76 + lines_ * MENU_ITEM_HEIGHT;
        const int x = (gGuiScreenWidth - W) / 2, y = (gTheme->usedHeight - h) / 2 + 6 * (FRAMES - frame_) / FRAMES;

        menuRenderMenu();
        rmDrawRect(0, 0, gGuiScreenWidth, gGuiScreenHeight, GS_SETREG_RGBA(0, 0, 0, a / 2));
        rmSetFade(a, 0);
        setuiBox(x, y, W, h, setuiPanel(0x7A), setuiInk(0x30));
        fntRenderString(gTheme->fonts[0], x + 20, y + 20, ALIGN_NONE, W - 20, lines_ * MENU_ITEM_HEIGHT, wrapped_, setuiText());
        guiDrawIconAndText(gSelectButton == KEY_CIRCLE ? CIRCLE_ICON : CROSS_ICON, _STR_ACCEPT, gTheme->fonts[0], x + 24, y + h - 34, gTheme->textColor);
        guiDrawIconAndText(gSelectButton == KEY_CIRCLE ? CROSS_ICON : CIRCLE_ICON, _STR_BACK, gTheme->fonts[0], x + W / 2 + 24, y + h - 34, gTheme->textColor);
        rmSetFade(0x80, 0);
    }

    int finish() override
    {
        sfxPlay(answer_ ? SFX_CONFIRM : SFX_CANCEL);
        for (int f = 1; answer_ && f <= MENU_START_FRAMES; f++) { // to black
            guiStartFrame();
            menuRenderMenu();
            rmDrawRect(0, 0, gGuiScreenWidth, gGuiScreenHeight, GS_SETREG_RGBA(0, 0, 0, 0x80 * f / MENU_START_FRAMES));
            guiEndFrame();
        }
        return answer_;
    }

    int frame_ = 0, answer_ = -1, lines_ = 0;
    char wrapped_[512];
};

static int menuStartAsk(const char *text)
{
    StartMenuQuestion box(text);
    return box.run();
}

int menuSetParentalLockCheckState(int enabled)
{
    int wasEnabled;

    wasEnabled = parentalLockCheckEnabled;
    parentalLockCheckEnabled = enabled ? 1 : 0;

    return wasEnabled;
}

// Returns the configured parental lock password, or NULL if the parental lock is not set up.
static const char *menuGetParentalLockPassword(void)
{
    const char *parentalLockPassword;
    config_set_t *configOPL = configGetByType(CONFIG_OPL);

    if (configGetStr(configOPL, CONFIG_OPL_PARENTAL_LOCK_PWD, &parentalLockPassword) && (parentalLockPassword[0] != '\0'))
        return parentalLockPassword;

    return NULL;
}

int menuIsParentalLockPasswordSet(void)
{
    return menuGetParentalLockPassword() != NULL;
}

// Prompts for the parental lock password. Returns 0 if access was granted, EACCES otherwise.
static int menuPromptParentalLockPassword(const char *parentalLockPassword)
{
    char password[CONFIG_KEY_VALUE_LEN];
    int result;

    password[0] = '\0';
    if (diaShowKeyb(password, CONFIG_KEY_VALUE_LEN, 1, _STR_PARENLOCK_ENTER_PASSWORD_TITLE)) {
        if (strncmp(parentalLockPassword, password, CONFIG_KEY_VALUE_LEN) == 0) {
            result = 0;
        } else if (strncmp(OPL_PARENTAL_LOCK_MASTER_PASS, password, CONFIG_KEY_VALUE_LEN) == 0) {
            guiMsgBox(_l(_STR_PARENLOCK_DISABLE_WARNING), 0, NULL);

            configRemoveKey(configGetByType(CONFIG_OPL), CONFIG_OPL_PARENTAL_LOCK_PWD);
            saveConfig(CONFIG_OPL, 1);

            result = 0;
        } else {
            guiMsgBox(_l(_STR_PARENLOCK_PASSWORD_INCORRECT), 0, NULL);
            result = EACCES;
        }
    } else // User aborted.
        result = EACCES;

    return result;
}

int menuCheckParentalLock(void)
{
    const char *parentalLockPassword;
    int result;

    result = 0; // Default to unlocked.
    if (parentalLockCheckEnabled) {
        // Prompt for password, only if one was set.
        parentalLockPassword = menuGetParentalLockPassword();
        if (parentalLockPassword != NULL) {
            result = menuPromptParentalLockPassword(parentalLockPassword);
            if (result == 0)
                parentalLockCheckEnabled = 0; // Stop asking for the password.
        }
    }

    return result;
}

int menuGameRequiresParentalLock(config_set_t *configSet)
{
    int locked = 0;
    if (configSet != NULL)
        configGetInt(configSet, CONFIG_ITEM_PARENTAL_LOCK, &locked);
    return locked != 0 && menuIsParentalLockPasswordSet();
}

int menuCheckGameParentalLock(config_set_t *configSet)
{
    const char *parentalLockPassword;
    int locked = 0;

    if (configSet != NULL)
        configGetInt(configSet, CONFIG_ITEM_PARENTAL_LOCK, &locked);
    if (!locked)
        return 0;

    parentalLockPassword = menuGetParentalLockPassword();
    if (parentalLockPassword == NULL)
        return 0; // No password configured, so there is nothing to enforce.

    // A locked game always asks for the password, even if the settings menus were unlocked earlier in this session.
    return menuPromptParentalLockPassword(parentalLockPassword);
}

typedef struct
{
    item_list_t *source;
    int sameHash; // only while the rows are collected: the row + 1 before this one with its name hash, 0 none
    unsigned char ps1;
    unsigned char hidden;
    unsigned char initialHidden;
    char dev[24];
    char name[HIDDEN_NAME_MAX];
    char display[HIDDEN_NAME_MAX + 32];
} hidden_manager_row_t;

static int hiddenManagerRowCmp(const void *a, const void *b)
{
    const hidden_manager_row_t *ra = static_cast<const hidden_manager_row_t *>(a);
    const hidden_manager_row_t *rb = static_cast<const hidden_manager_row_t *>(b);
    int d = strcasecmp(ra->display, rb->display);
    if (d != 0)
        return d;
    d = strcasecmp(ra->dev, rb->dev);
    if (d != 0)
        return d;
    return (int)ra->ps1 - (int)rb->ps1;
}

// The manager's rows while they are collected. The index finds a game already listed by its name: a library can
// hold thousands, and no frame is drawn meanwhile.
constexpr int HIDDEN_ROW_HASHES = 1024;
typedef struct
{
    hidden_manager_row_t *rows;
    int count, capacity;
    bool noMemory;                // a row did not fit: the list is not whole
    int byHash[HIDDEN_ROW_HASHES]; // the last row + 1 with that name hash, 0 none
} hidden_rows_t;

static int hiddenRowHash(const char *name)
{
    unsigned int h = 2166136261u;
    for (; *name != '\0'; name++)
        h = (h ^ (unsigned char)*name) * 16777619u;
    return (int)((h ^ (h >> 16)) % HIDDEN_ROW_HASHES);
}

// Adds a game once: the first row of it stays.
static void hiddenRowsAdd(hidden_rows_t *list, item_list_t *src, int ps1, const char *rawName, const char *dispName,
                          const char *devLabel, int isHidden)
{
    if (src == NULL || rawName == NULL || rawName[0] == '\0')
        return;
    const int hash = hiddenRowHash(rawName);
    for (int k = list->byHash[hash]; k != 0; k = list->rows[k - 1].sameHash) {
        const hidden_manager_row_t *r = &list->rows[k - 1];
        if (r->source == src && r->ps1 == (ps1 ? 1 : 0) && !strcmp(r->name, rawName))
            return;
    }
    if (list->count >= list->capacity) {
        int nextCap = list->capacity > 0 ? list->capacity * 2 : 64;
        hidden_manager_row_t *grown = static_cast<hidden_manager_row_t *>(realloc(list->rows, (size_t)nextCap * sizeof(hidden_manager_row_t)));
        if (grown == NULL) {
            list->noMemory = true;
            return;
        }
        list->rows = grown;
        list->capacity = nextCap;
    }
    hidden_manager_row_t *r = &list->rows[list->count++];
    memset(r, 0, sizeof(*r));
    r->source = src;
    r->sameHash = list->byHash[hash];
    list->byHash[hash] = list->count;
    r->ps1 = ps1 ? 1 : 0;
    r->hidden = isHidden ? 1 : 0;
    r->initialHidden = r->hidden;
    snprintf(r->dev, sizeof(r->dev), "%s", devLabel != NULL ? devLabel : "");
    snprintf(r->name, sizeof(r->name), "%s", rawName);
    if (r->ps1)
        snprintf(r->display, sizeof(r->display), "[PS1] %s", dispName != NULL ? dispName : rawName);
    else
        snprintf(r->display, sizeof(r->display), "%s", dispName != NULL ? dispName : rawName);
}

class HiddenGamesScreen: public ModalScreen
{
public:
    HiddenGamesScreen(hidden_manager_row_t *rows, int count)
        : rows_(rows)
        , count_(count)
    {
        for (int i = 0; i < count_; i++)
            if (rows_[i].hidden)
                hiddenCount_++;
    }

    int hiddenCount() const { return hiddenCount_; }

    bool hasDirty() const
    {
        for (int i = 0; i < count_; i++)
            if (rows_[i].hidden != rows_[i].initialHidden)
                return true;
        return false;
    }

private:
    static constexpr int VISIBLE = 11;

    bool onKeys() override
    {
        if (getKey(KEY_UP) && count_ > 0) {
            sfxPlay(SFX_CURSOR);
            selected_ = (selected_ > 0) ? (selected_ - 1) : (count_ - 1);
        } else if (getKey(KEY_DOWN) && count_ > 0) {
            sfxPlay(SFX_CURSOR);
            selected_ = (selected_ + 1 < count_) ? (selected_ + 1) : 0;
        } else if (getKey(KEY_L1) && count_ > 0) {
            sfxPlay(SFX_CURSOR);
            selected_ -= VISIBLE;
            if (selected_ < 0)
                selected_ = 0;
        } else if (getKey(KEY_R1) && count_ > 0) {
            sfxPlay(SFX_CURSOR);
            selected_ += VISIBLE;
            if (selected_ >= count_)
                selected_ = count_ - 1;
        } else if (getKeyOn(guiConfirmKey()) && selected_ >= 0 && selected_ < count_) {
            rows_[selected_].hidden = !rows_[selected_].hidden;
            hiddenCount_ += rows_[selected_].hidden ? 1 : -1;
            sfxPlay(SFX_CURSOR);
        } else if (getKeyOn(KEY_START)) {
            action_ = 1;
            return true;
        } else if (getKeyOn(guiCancelKey())) {
            action_ = 2;
            return true;
        }

        if (selected_ < offset_)
            offset_ = selected_;
        else if (selected_ >= offset_ + VISIBLE)
            offset_ = selected_ - VISIBLE + 1;
        return false;
    }

    void draw() override
    {
        guiShow();
        setuiMessageFrame(SETUI_MSG_PLASMA);

        const int frameX = 50;
        const int frameY = 75;
        const int frameW = gGuiScreenWidth - 100;
        const int frameH = 336;

        fntRenderString(gTheme->fonts[0], gGuiScreenWidth >> 1, 28, ALIGN_CENTER, 0, 0,
                        _l(_STR_MANAGE_HIDDEN_GAMES), setuiText());

        char subtitle[64];
        snprintf(subtitle, sizeof(subtitle), _l(_STR_HIDDEN_MANAGER_COUNT), hiddenCount_, count_);
        fntRenderString(gTheme->fonts[0], gGuiScreenWidth >> 1, 52, ALIGN_CENTER, 0, 0, subtitle, setuiDim());

        const int rowStep = 28;
        const int listH = VISIBLE * rowStep;
        const int startY = frameY + (frameH - listH) / 2;
        const int selX = frameX + 10;
        const int selW = frameW - 20;
        const int selH = rowStep - 2;
        const int boxW = rmWideScale(16);
        const int boxH = 16;
        const int boxX = selX + 10;
        const int textX = boxX + boxW + 10;
        const int textRoom = (selX + selW - 10) - textX;

        for (int n = 0; n < VISIBLE && (offset_ + n) < count_; n++) {
            const int idx = offset_ + n;
            const hidden_manager_row_t &row = rows_[idx];
            const bool sel = (idx == selected_);
            const int selY = startY + n * rowStep + 1;
            const int cy = selY + selH / 2;
            const int boxY = cy - boxH / 2;

            if (sel)
                setuiBox(selX, selY, selW, selH, setuiAccent(0x30 + setuiPulse()), setuiAccent(0x60));

            const u64 fg = sel ? setuiLit() : setuiText();
            const int bw = rmWideScale(2) > 0 ? rmWideScale(2) : 1;
            const int bh = 2;
            rmDrawRect(boxX, boxY, boxW, bh, fg);
            rmDrawRect(boxX, boxY + boxH - bh, boxW, bh, fg);
            rmDrawRect(boxX, boxY + bh, bw, boxH - 2 * bh, fg);
            rmDrawRect(boxX + boxW - bw, boxY + bh, bw, boxH - 2 * bh, fg);
            if (row.hidden && boxW > 2 * bw + 2 && boxH > 2 * bh + 2)
                rmDrawRect(boxX + bw + 1, boxY + bh + 1, boxW - 2 * (bw + 1), boxH - 2 * (bh + 1), fg);

            char label[HIDDEN_NAME_MAX + 64];
            snprintf(label, sizeof(label), "[%s] %s", row.dev, row.display);
            fntRenderStringFit(gTheme->fonts[0], textX, cy, ALIGN_VCENTER, textRoom, label, fg, sel);
        }

        if (count_ > VISIBLE) {
            const int trackX = frameX + frameW - 6;
            const int thumbH = (listH * VISIBLE) / count_ < 16 ? 16 : (listH * VISIBLE) / count_;
            const int maxOffset = count_ - VISIBLE;
            const int thumbY = startY + ((listH - thumbH) * offset_) / maxOffset;
            rmDrawRect(trackX, startY, 3, listH, setuiInk(0x18));
            rmDrawRect(trackX, thumbY, 3, thumbH, setuiAccent(0x58));
        }

        const int confIcon = (gSelectButton == KEY_CIRCLE) ? CIRCLE_ICON : CROSS_ICON;
        const int backIcon = (gSelectButton == KEY_CIRCLE) ? CROSS_ICON : CIRCLE_ICON;
        int hints[3] = {_STR_HIDDEN_MANAGER_TOGGLE, _STR_HIDDEN_MANAGER_SAVE, _STR_BACK};
        int icons[3] = {confIcon, START_ICON, backIcon};
        setuiHints(3, hints, icons, 0);
    }

    int finish() override
    {
        sfxPlay(action_ == 1 ? SFX_CONFIRM : SFX_CANCEL);
        return action_;
    }

    hidden_manager_row_t *rows_;
    int count_;
    int hiddenCount_ = 0;
    int selected_ = 0;
    int offset_ = 0;
    int action_ = 2;
};

// hiddenHas's answer from a copy of the list (hiddenCopyEntries): the menu never takes the list's lock.
static int hiddenEntriesHave(const hidden_entry_t *entries, int count, int ps1, const char *name)
{
    for (int k = 0; k < count; k++)
        if ((entries[k].ps1 != 0) == (ps1 != 0) && !strcmp(entries[k].name, name))
            return 1;
    return 0;
}

static void menuShowHiddenGamesManager(void)
{
    if (!gEnableWrite)
        return;

    // Read every list fresh on the I/O worker (hidden.txt may have been edited on a PC), waiting with the screen
    // drawn and Cancel live: an SMB share that stops answering holds the worker, never the menu. A list the
    // worker did not read (the job could not be queued) is left out as unreadable, not read here.
    if (!hiddenJobWait())
        return;
    hiddenJob.kind = HIDDEN_JOB_READ;
    hiddenJob.applyCount = 0;
    hiddenJob.readCount = 0;
    for (int m = 0; m < MODE_COUNT; m++) {
        opl_io_module_t *mod = oplGetModule(m);
        if (mod != NULL && mod->support != NULL && mod->support->enabled && hiddenSourceWritable(mod->support))
            hiddenJob.readSources[hiddenJob.readCount++] = mod->support;
    }
    const int readAgain = hiddenJobStart();
    if (readAgain == 0)
        return; // Cancel: the worker stops after the list it is at

    // The rows below come from the pages' own lists: pause the worker that rebuilds them.
    ioBlockOpsTimed(1, 0);
    while (ioHasPendingRequests()) {
        if (guiRenderProbeFrame()) {
            ioBlockOps(0);
            return;
        }
    }

    hidden_rows_t *list = static_cast<hidden_rows_t *>(calloc(1, sizeof(*list)));
    // Each list as the worker just read it. The rows' hidden state comes from here, never from the list, whose
    // lock the worker may hold across a device read.
    hidden_entry_t *saved = static_cast<hidden_entry_t *>(malloc((size_t)HIDDEN_MAX * sizeof(hidden_entry_t)));
    if (list == NULL || saved == NULL) {
        free(list);
        free(saved);
        ioBlockOps(0);
        guiMsgBox(_l(_STR_FM_ERR_MEMORY), 0, NULL);
        return;
    }

    // The device each list was collected from: Save writes only to that one, so swapping USB stick A for B while
    // this is open cannot put A's choices in B's hidden.txt.
    static hidden_mount_t collected[MODE_COUNT];
    bool readFailed = false, tooLong = false;
    int refreshModes[MODE_COUNT], refreshCount = 0;

    for (int m = 0; m < MODE_COUNT; m++) {
        opl_io_module_t *mod = oplGetModule(m);
        if (mod == NULL || mod->support == NULL || !mod->support->enabled || !hiddenSourceWritable(mod->support))
            continue;
        // Read the saved list first: a list that cannot be read leaves the whole device out, rather than
        // showing it with no hidden games. Without the fresh read, a cached list may be older than the file.
        if (readAgain < 0) {
            readFailed = true;
            continue;
        }
        int fileChanged = 0;
        const int nSaved = hiddenCopyEntries(mod->support, saved, HIDDEN_MAX, &fileChanged);
        if (fileChanged) // edited on a PC since the pages were built: they show the old hidden state
            refreshModes[refreshCount++] = m;
        if (nSaved == -2) {
            readFailed = true;
            continue;
        }
        if (nSaved == -3) {
            tooLong = true;
            continue;
        }
        // The rows below are the page's list: Save checks they were built from the device it writes to.
        if (!hiddenMountOf(mod->support, &collected[m]))
            continue;

        item_list_t *support = mod->support;
        GameSource *gs = gsOf(support);
        const char *devLabel = menuItemGetText(&mod->menuItem);
        const int srcCount = gs->count(support);

        for (int id = 0; id < srcCount; id++) {
            if (folderModeSupported(m) && gs->hasGame()) {
                base_game_info_t *g = static_cast<base_game_info_t *>(gs->game(support, id));
                if (g == NULL || g->format == GAME_FORMAT_FOLDER)
                    continue;
            }
            const int view = gs->hasRowView() ? gs->rowView(support, id) : libViewActive(m);
            if (view == LIB_VIEW_ELF || view == LIB_VIEW_PS1_ELF)
                continue;
            const int ps1 = (view == LIB_VIEW_PS1) ? 1 : 0;
            const char *name = gs->name(support, id);
            if (name == NULL || name[0] == '\0')
                continue;
            const char *disp = ps1 ? vcdDisplayNameForRow(support, id, name) : name;
            hiddenRowsAdd(list, support, ps1, name, disp, devLabel, hiddenEntriesHave(saved, nSaved, ps1, name));
        }

        for (int k = 0; k < nSaved; k++) {
            const char *disp = saved[k].ps1 ? vcdDisplayName(m, saved[k].name) : saved[k].name;
            hiddenRowsAdd(list, support, saved[k].ps1, saved[k].name, disp, devLabel, 1);
        }
    }

    free(saved);
    ioBlockOps(0);
    hidden_manager_row_t *rows = list->rows;
    const int count = list->count;
    const bool noMemory = list->noMemory;
    free(list);
    // Pages whose hidden.txt changed underneath them are rebuilt, as after a Save.
    for (int i = 0; i < refreshCount; i++) {
        opl_io_module_t *mod = oplGetModule(refreshModes[i]);
        libViewMarkDirty(refreshModes[i]);
        if (mod != NULL && mod->support != NULL && mod->support->enabled)
            ioPutRequest(IO_MENU_UPDATE_DEFFERED, &mod->support->mode);
    }

    if (readFailed)
        guiMsgBox(_l(_STR_HIDDEN_LIST_READ_FAILED), 0, NULL);
    if (tooLong) { // the limits, the file's size among them: a file of comments alone can pass it
        char limits[512];
        snprintf(limits, sizeof(limits), _l(_STR_HIDDEN_LIST_TOO_LONG), HIDDEN_MAX, HIDDEN_NAME_MAX - 1,
                 HIDDEN_FILE_MAX / 1024);
        guiMsgBox(limits, 0, NULL);
    }
    if (noMemory) // what fits is shown: Save writes only what was changed, so the games left out stay as they are
        guiMsgBox(_l(_STR_HIDDEN_LIST_NO_MEMORY), 0, NULL);
    if (count == 0) {
        free(rows);
        if (!readFailed && !tooLong && !noMemory)
            guiShowToast(_l(_STR_HIDDEN_MANAGER_EMPTY));
        return;
    }

    qsort(rows, count, sizeof(hidden_manager_row_t), &hiddenManagerRowCmp);

    HiddenGamesScreen screen(rows, count);
    const int action = screen.run();
    const bool dirty = screen.hasDirty();
    if (!dirty) {
        if (action == 1) {
            char msg[128];
            snprintf(msg, sizeof(msg), _l(_STR_HIDDEN_MANAGER_SAVED), screen.hiddenCount());
            guiShowToast(msg);
        }
        free(rows);
        return;
    }

    if (action == 2 && guiMsgBox(_l(_STR_HIDDEN_MANAGER_SAVE_PROMPT), 1, NULL) != 1) {
        free(rows);
        return;
    }

    // The writes are the I/O worker's: one job takes every device's changes, each in a copy it owns with the
    // prefix and list build its rows came from, and checks those just before it writes. The menu draws frames.
    if (!hiddenJobWait()) {
        free(rows);
        return;
    }
    int finalHidden = 0; // hidden games after the save: the lists as they were saved, and those left alone
    bool saveError = false, sharesSio2 = false;
    hiddenJob.kind = HIDDEN_JOB_APPLY;
    hiddenJob.applyCount = 0;
    for (int m = 0; m < MODE_COUNT; m++) {
        opl_io_module_t *mod = oplGetModule(m);
        if (mod == NULL || mod->support == NULL)
            continue;
        item_list_t *src = mod->support;
        int srcChanges = 0, srcHidden = 0;
        for (int i = 0; i < count; i++) {
            if (rows[i].source != src)
                continue;
            srcHidden += rows[i].hidden;
            srcChanges += rows[i].hidden != rows[i].initialHidden;
        }
        if (srcChanges == 0) {
            finalHidden += srcHidden;
            continue;
        }
        hidden_apply_t *a = &hiddenJob.apply[hiddenJob.applyCount];
        a->changes = static_cast<hidden_entry_t *>(malloc((size_t)srcChanges * sizeof(hidden_entry_t)));
        if (a->changes == NULL) {
            saveError = true;
            guiMsgBox(_l(_STR_HIDDEN_SAVE_FAILED), 0, NULL);
            continue;
        }
        a->count = 0;
        for (int i = 0; i < count; i++) {
            if (rows[i].source != src || rows[i].hidden == rows[i].initialHidden)
                continue; // only what was changed here: an untouched row must not undo another writer's edit
            hidden_entry_t *c = &a->changes[a->count++];
            c->ps1 = rows[i].ps1;
            c->hidden = rows[i].hidden;
            snprintf(c->name, sizeof(c->name), "%s", rows[i].name);
        }
        a->source = src;
        a->mount = collected[m];
        a->result = 0;
        hiddenJob.applyCount++;
        sharesSio2 = sharesSio2 || isMmceMode(m) || bdmModeIsSIO2(m);
    }
    free(rows);

    if (hiddenJob.applyCount > 0) {
        // Ask a cover read on the same cards to stop, so the writes come sooner (see menuHideGame).
        if (sharesSio2)
            (void)cacheAbortMmceImageLoadsTimed(500);
        const int done = hiddenJobStart();
        if (done == 0)
            return; // Cancel: dropped, or finished on the worker, which rebuilds the pages it saved itself
        for (int i = 0; i < hiddenJob.applyCount; i++) {
            const int res = done < 0 ? 0 : hiddenJob.apply[i].result;
            if (res > 0) {
                finalHidden += hiddenJob.apply[i].hidden;
                continue;
            }
            saveError = true;
            guiMsgBox(_l(res == HIDDEN_DEVICE_CHANGED ? _STR_HIDDEN_DEVICE_CHANGED : res < 0 ? _STR_HIDDEN_NO_LIST :
                                                                                               _STR_HIDDEN_SAVE_FAILED),
                      0, NULL);
        }
    }
    if (!saveError) {
        char msg[128];
        snprintf(msg, sizeof(msg), _l(_STR_HIDDEN_MANAGER_SAVED), finalHidden);
        guiShowToast(msg);
    }
}

void menuHandleInputMenu()
{
    if (!mainMenu)
        return;

    if (!mainMenuCurrent)
        mainMenuCurrent = mainMenu;

    if (getKey(KEY_UP)) {
        sfxPlay(SFX_CURSOR);
        if (mainMenuCurrent->prev)
            mainMenuCurrent = mainMenuCurrent->prev;
        else // rewind to the last item
            while (mainMenuCurrent->next)
                mainMenuCurrent = mainMenuCurrent->next;
    }

    if (getKey(KEY_DOWN)) {
        sfxPlay(SFX_CURSOR);
        if (mainMenuCurrent->next)
            mainMenuCurrent = mainMenuCurrent->next;
        else
            mainMenuCurrent = mainMenu;
    }

    if (getKeyOn(gSelectButton)) {
        // execute the item via looking at the id of it
        int id = mainMenuCurrent->item.id;

        sfxPlay(SFX_CONFIRM);

        // These open a full screen: it fades in over the menu (the parental lock's keyboard is not a dialog).
        if (id == MENU_DRIVE_STATUS || id == MENU_FILE_MANAGER || id == MENU_DATE_TIME || id == MENU_ABOUT)
            diaFadeNextOpen(&menuStartUnder);

#ifdef RETROACHIEVEMENTS
        if (id == MENU_RA_ACHIEVEMENTS) {
            menuOpenAchievements(NULL);
        } else if (id == MENU_RA_DISC_CHECK) {
            if (discCheckSupportDeferred())
                guiShowRANotice(_l(_STR_RA_DISC_CHECKING), NULL);
            else
                guiShowRANotice(_l(_STR_RA_CHECK_RUNNING), NULL);
        } else if (id == MENU_RA_DISC_LAUNCH) {
            discLaunch(&guiRenderProbeFrame);
        } else
#endif
            if (id == MENU_LAUNCH_PS2_DISC) {
            // Pump a frame per poll: the drive can take seconds to answer with an empty tray, and
            // this runs on the GUI thread, so without it the menu simply stops dead (issue #465).
            // That same callback carries the cancel press back, and a wait the user ended on
            // purpose is not an error -- returning quietly to the menu IS the acknowledgement.
            int discResult = sysLaunchDisc(&guiRenderProbeFrame); // success never returns; <0 -> stay in OPL
            if (discResult < 0 && discResult != SYS_DISC_CANCELLED)
                guiMsgBox(_l(_STR_DISC_LAUNCH_ERR), 0, NULL);
        } else if (id == MENU_LAUNCH_NEUTRINO_DISC) {
            struct UIItem discMethods[] = {
                {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {NULL, _STR_LAUNCH_NEUTRINO_DISC}}},
                {UI_BREAK},
                {UI_BUTTON, 1, 1, 1, -1, 0, 0, {.label = {NULL, _STR_DISC_NEUTRINO}}},
                {UI_BREAK},
                {UI_BUTTON, 2, 1, 1, -1, 0, 0, {.label = {NULL, _STR_DISC_NEUTRINO_ESR}}},
                {UI_TERMINATOR},
            };
            const int method = diaExecuteDialog(discMethods, 1, 1, NULL);
            if (method == 1 || method == 2) {
                const int result = sbLaunchDiscNeutrino(&guiRenderProbeFrame, method == 2);
                if (result < 0 && result != SYS_DISC_CANCELLED)
                    guiMsgBox(_l(_STR_DISC_LAUNCH_ERR), 0, NULL);
            }
        } else if (id == MENU_RANDOM_GAME) {
            refreshMenuPosition();
            guiLock(); // the IO worker replaces a device's list under this lock; the pick walks it twice
            int picked = menuRandomGame();
            guiUnlock();
            if (picked)
                guiSwitchScreen(GUI_SCREEN_MAIN);
            else
                guiMsgBox(_l(_STR_RANDOM_GAME_NONE), 0, NULL);
        } else if (id == MENU_SETTINGS) {
            if (menuCheckParentalLock() == 0)
                guiShowSettings();
#if LITE_HAS_NBD
        } else if (id == MENU_NBD) {
            if (menuCheckParentalLock() == 0)
                handleLwnbdSrv();
#endif
        } else if (id == MENU_DRIVE_STATUS) {
            guiShowDriveStatus();
        } else if (id == MENU_MMCE) {
            mmceLoadBootCard();
        } else if (id == MENU_FILE_MANAGER) {
            if (menuCheckParentalLock() == 0) // it can delete and run anything
                guiShowFileManager();
        } else if (id == MENU_HIDE_GAMES) {
            if (menuCheckParentalLock() == 0)
                menuShowHiddenGamesManager();
#ifdef RIPTOPL_UPDATER
        } else if (id == MENU_UPDATE) {
            if (menuCheckParentalLock() == 0) // it replaces the ELF
                selfUpdateMenu();
#endif
        } else if (id == MENU_DATE_TIME) {
            if (menuCheckParentalLock() == 0)
                guiShowDateTime();
        } else if (id == MENU_ABOUT) {
            guiShowAbout();
        } else if (id == MENU_SAVE_CHANGES) {
            menuSaveSettings();
        } else if (id == MENU_EXIT) {
            if (menuStartAsk(_l(_STR_CONFIRMATION_EXIT_APP)))
                sysExecExit(1);
        } else if (id == MENU_POWER_OFF) {
            if (menuStartAsk(_l(_STR_CONFIRMATION_POFF)))
                sysPowerOff();
        }
        // Not left armed for some later dialog. A screen that did fade in over the menu: the menu fades back.
        if (diaFadeNextOpen(NULL))
            menuStartBack = 0;

        // so the exit press wont propagate twice
        readPads();
    }

    if (getKeyOn(KEY_START) || getKeyOn(gSelectButton == KEY_CIRCLE ? KEY_CROSS : KEY_CIRCLE)) {
        // Check if there is anything to show the user, at all. This MUST list every tab that can
        // hold rows, or the user gets trapped in the settings menu with no way back to the list:
        // gFAVStartMode was missing, so a Favourites-only setup could not escape at all.
        // bdmEffectiveStartMode() rather than raw gBDMStartMode: UDPBD floors the BDM start mode, so
        // a UDPBD-only rig has rows while gBDMStartMode itself is still disabled.
        int netActive = (gNetworkProtocol == NET_PROTO_SMB) ? gETHStartMode : (gNetworkProtocol == NET_PROTO_UDPFS ? gNetStartMode : 0);
        if (gAPPStartMode || gETHStartMode || netActive || bdmEffectiveStartMode() || gHDDStartMode || gFAVStartMode || gAllGames || gMMCEStartMode) {
            guiSwitchScreen(GUI_SCREEN_MAIN);
            refreshMenuPosition();
        }
    }
}

// May this list be asked for per-game config right now? Keeps automatic metadata off the active
// scroll for the two modes where fetching it is expensive: APPS reads a config per app, and MMCE
// talks to the memory-card bus that also carries the pad. master's predicate.
constexpr int MENU_APP_CONFIG_IDLE_FRAMES = 1;
constexpr int MENU_MMCE_CONFIG_IDLE_FRAMES = 3;
constexpr int MENU_BROWSE_CONFIG_IDLE_FRAMES = 15;
constexpr int MENU_BROWSE_CONFIG_BGM_FALLBACK_FRAMES = 90;

static int menuCanRequestItemConfig(item_list_t *list)
{
    int mode = menuConfigSourceMode(list);
    if (mode == APP_MODE)
        return guiInactiveFrames >= MENU_APP_CONFIG_IDLE_FRAMES;

    if (isMmceMode(mode))
        return guiInactiveFrames >= MENU_MMCE_CONFIG_IDLE_FRAMES;

    return 1;
}

static int menuSelectedRowView(item_list_t *list)
{
    if (list != NULL && selected_item != NULL && selected_item->item != NULL &&
        selected_item->item->current != NULL)
        return libListRowView(list, selected_item->item->current->item.id);
    return list != NULL ? libListViewActive(list) : LIB_VIEW_ISO;
}

// Caller holds menuSemaId. A folder may share the previous game's row ID.
static config_set_t *menuConfigForRow(item_list_t *list, const submenu_list_t *row)
{
    if (row == NULL || row->item.isFolder || itemConfigList != list || itemConfigId != row->item.id)
        return NULL;
    return itemConfig;
}

// Non-blocking Tap L3 library-view transition (PS2 <-> PS1 <-> Mixed, Apps <-> PS1ELF, Favs ring).
// Phase 1 dims & slightly lifts outgoing content while the IO worker rebuilds the list; Phase 2 smoothly
// fades & rises the new list into place once libViewPending clears.
static int menuLibTransMode = -1;
static int menuLibTransPhase = 0; // 0 = idle, 1 = waiting/outgoing, 2 = incoming reveal
static int menuLibTransFrame = 0;
static u8 menuLibFrameFade = 0x80;
static float menuLibFrameRise = 0.0f;

void menuNotifyLibViewStart(int mode)
{
    menuLibTransMode = mode;
    menuLibTransPhase = 1;
    menuLibTransFrame = 0;
}

static void menuLibTransReset(void)
{
    menuLibTransMode = -1;
    menuLibTransPhase = 0;
    menuLibTransFrame = 0;
    menuLibFrameFade = 0x80;
    menuLibFrameRise = 0.0f;
}

static void menuLibTransTick(const item_list_t *list, u8 *outFade, float *outRise)
{
    *outFade = 0x80;
    *outRise = 0.0f;
    if (menuLibTransPhase == 0)
        return;
    if (list == NULL || list->mode != menuLibTransMode) {
        menuLibTransReset();
        return;
    }

    constexpr int OUT_FRAMES = 7;
    constexpr int IN_FRAMES = 10;
    constexpr int HOLD_ALPHA = 0x28;

    if (menuLibTransPhase == 1) {
        if (!libViewPending(list->mode)) {
            menuLibTransPhase = 2;
            menuLibTransFrame = 0;
        } else {
            if (menuLibTransFrame < OUT_FRAMES)
                menuLibTransFrame++;
            const float u = (float)menuLibTransFrame / OUT_FRAMES;
            const float t = u * u * (3.0f - 2.0f * u);
            *outFade = (u8)(0x80 - (int)((0x80 - HOLD_ALPHA) * t));
            *outRise = -8.0f * t;
            return;
        }
    }

    if (menuLibTransPhase == 2) {
        menuLibTransFrame++;
        if (menuLibTransFrame >= IN_FRAMES) {
            menuLibTransReset();
            return;
        }
        const float u = (float)menuLibTransFrame / IN_FRAMES;
        const float inv = 1.0f - u;
        const float t = 1.0f - inv * inv * inv; // cubic ease-out
        *outFade = (u8)(HOLD_ALPHA + (int)((0x80 - HOLD_ALPHA) * t));
        *outRise = 12.0f * (1.0f - t);
    }
}

static void menuRenderElements(theme_elems_t *elems, bool info = false)
{
    // selected_item can't be NULL here as we only allow to switch to "Main" rendering when there is at least one device activated
    theme_element_t *elem = elems->first;
    item_list_t *list = (selected_item != NULL && selected_item->item != NULL) ? static_cast<item_list_t *>(selected_item->item->userdata) : NULL;

    // ONLY IF SOMETHING ON SCREEN ACTUALLY READS IT. This was unconditional: every settled row
    // enqueued an IO_CUSTOM_SIMPLEACTION that opens CFG/<game>.cfg on the game device, whether or not
    // the theme has a single element capable of displaying it. On the stock theme that is every row's
    // worth of storage traffic bought for nothing -- and a per-game cfg usually does NOT exist, so it
    // is the expensive kind of file operation: a lookup that must walk the whole directory before it
    // can answer "no". Measured on hardware at ~3 accepted actions/sec while merely browsing, on the
    // ioman worker (priority 32), which outranks the art thread (64) and shares the one process-wide
    // fileXio RPC channel with it. That is the queue the art was waiting behind.
    //
    // elems->needsItemConfig has been set by the theme parser all along and READ BY NOTHING -- the
    // third field in this tree to ship with its data half and no code half, after cache_entry_t.key
    // and gArtShutdownAbandoned. It is exact rather than approximate: the parser sets it for
    // AttributeText, GameCountText and AttributeImage (themes.c), and those are precisely the only
    // three draw functions that consume the config argument. It is per-FAMILY, so the info screen
    // still loads what it needs the moment it is shown.
    // SaveIcon reads the row's VMC names from that config too -- but only while 3D Save Icons is on.
    const bool listCfgTextShown = thmListCfgTextShown(gListCfgText, gTheme->hideListCfgText);
    const bool wantsItemConfig = elems->needsItemConfig || (elems->needsCfgTextConfig && (info || listCfgTextShown));
    const bool saveIconOnlyCfg = !wantsItemConfig && elems->needsSaveIconConfig && gEnableSaveIcons;
    const bool bgmAllowsCfg = bgmDiscretionaryIoAllowed() ||
                              guiInactiveFrames >= MENU_BROWSE_CONFIG_BGM_FALLBACK_FRAMES;
    const bool browseCfgReady = info || (guiInactiveFrames >= MENU_BROWSE_CONFIG_IDLE_FRAMES &&
                                         !cacheHasPendingArt() && bgmAllowsCfg);
    const bool infoWorkerCoversRow = info && infoSizeWorkerPending && list != NULL &&
        selected_item != NULL && selected_item->item != NULL && selected_item->item->current != NULL &&
        infoSizeRequestList == list && infoSizeRequestId == selected_item->item->current->item.id;
    if ((wantsItemConfig || (elems->needsSaveIconConfig && gEnableSaveIcons)) && menuCanRequestItemConfig(list) &&
        !infoWorkerCoversRow &&
        (saveIconOnlyCfg ? (guiInactiveFrames >= 30 && !cacheHasPendingArt()) : browseCfgReady))
        _menuRequestConfig();

    // The selected CFG may be keyed by disc ID even when art is set to filename-only
    // or the theme has no art. Use the same one-slot request as the highlighted cover.
    if (wantsItemConfig && browseCfgReady && list != NULL && list->mode != FAV_MODE &&
        guiInactiveFrames >= list->delay && menuSelectedRowView(list) == LIB_VIEW_PS1 &&
        selected_item->item->current != NULL) {
        const int id = selected_item->item->current->item.id;
        const char *name = gsOf(list)->startup(list, id);
        if (name != NULL && name[0] != '\0') {
            char serial[VCD_ID_MAX];
            cacheUpdateSelectedFocus(list, name);
            gsOf(list)->ps1ArtId(list, id, name, serial, sizeof(serial), true, true, true);
        }
    }

    // Deep VCD ID inspection is cosmetic and must be explicit-theme-demand only. ItemText is
    // the sole render element that consumes the caption id, so a family without ItemText does
    // zero .VCD opens/seeks here. The resolver itself is opportunistic and yields to art/BGM.
    const int ps1CaptionDelay = list != NULL && list->delay > 2 ? list->delay : 2;
    if (elems->needsVcdDisplayId && list != NULL && menuSelectedRowView(list) == LIB_VIEW_PS1 &&
        selected_item->item->current != NULL && guiInactiveFrames >= ps1CaptionDelay) {
        const int id = selected_item->item->current->item.id;
        const char *name = gsOf(list)->startup(list, id);
        if (name != NULL) {
            if (list->mode != FAV_MODE) {
                char serial[VCD_ID_MAX];
                cacheUpdateSelectedFocus(list, name);
                gsOf(list)->ps1ArtId(list, id, name, serial, sizeof(serial), true, true, true);
            } else {
                int ember = 0;
                char partition[64];
                const char *root = gsOf(list)->ps1IdRoot(list, id, partition, sizeof(partition));
                if (root != NULL && gsOf(list)->ps1RowKind(list, id, &ember))
                    vcdRequestDisplayId(name, ember ? PS1_ROW_CUE : PS1_ROW_VCD, root);
            }
        }
    }

    // A content fade (guiContentFade) covers what is in front of the background, not the background.
    float rise;
    u8 fade = guiContentFade(&rise);
    if (!info && (menuLibFrameFade < 0x80 || menuLibFrameRise != 0.0f)) {
        if (menuLibFrameFade < fade)
            fade = menuLibFrameFade;
        rise += menuLibFrameRise;
    }
    int backdrop = fade < 0x80 || rise != 0.0f;

    WaitSema(menuSemaId);

    submenu_list_t *row = selected_item->item->current;
    config_set_t *rowConfig = menuConfigForRow(list, row);

    while (elem) {
        if (backdrop && !thmIsBackdropElem(elems, elem)) {
            backdrop = 0;
            rmSetFade(fade, rise);
        }
        if (elem->drawElem)
            elem->drawElem(selected_item, row, rowConfig, elem);

        elem = elem->next;
    }
    if (fade < 0x80 || rise != 0.0f)
        rmSetFade(0x80, 0.0f);
    SignalSema(menuSemaId);
}

// True when the highlighted Favourites row is an app favourite -- the same test the theme's per-row
// cover redirect uses (thmGetElemForItem), so the info page and its cover always agree on the kind.
static int menuFavSelectedIsApp(item_list_t *list, int rowView)
{
    if (rowView == LIB_VIEW_ELF || rowView == LIB_VIEW_PS1_ELF)
        return 1;
    if (list != NULL && list->mode == FAV_MODE && selected_item != NULL && selected_item->item != NULL &&
        selected_item->item->current != NULL)
        return favGetItemSourceMode(selected_item->item->current->item.id) == APP_MODE;
    return 0;
}

// Per-page element families fall back to the GAMES family when the theme defines none. Neither
// built-in theme (<OPL>, <Coverflow>) declares a single appsInfo*/favsInfo*/vcdInfo* element, and
// validateBackgroundElems only auto-adds a background to a NON-empty info group -- so dispatching
// straight to .first handed menuRenderElements a NULL list and the info screen (Square) drew
// NOTHING for apps, favourites and the PS1/VCD view. The main families are unaffected in practice
// (validateBackgroundElems seeds them a background, so .first is never NULL) but take the same
// guard so the two paths cannot drift again.
static theme_elems_t *menuGetInfoElems(item_list_t *list)
{
    // Favourites per-kind info families (opt-in, see theme_t): a PS1 or app favourite's info page uses
    // favsVcdInfo* / favsAppsInfo* when the theme declares them. Empty families fall through unchanged.
    if (list != NULL && list->mode == FAV_MODE) {
        int rowView = menuSelectedRowView(list);
        if (rowView == LIB_VIEW_PS1 && gTheme->favsVcdInfoElems.first)
            return &gTheme->favsVcdInfoElems;
        if (rowView != LIB_VIEW_PS1 && gTheme->favsAppsInfoElems.first && menuFavSelectedIsApp(list, rowView))
            return &gTheme->favsAppsInfoElems;
    }
    if (list != NULL && menuSelectedRowView(list) == LIB_VIEW_PS1)
        return gTheme->vcdInfoElems.first ? &gTheme->vcdInfoElems : &gTheme->infoElems;
    if (list != NULL && list->mode == FAV_MODE)
        return gTheme->favsInfoElems.first ? &gTheme->favsInfoElems : &gTheme->infoElems;
    if (list != NULL && list->mode == APP_MODE)
        return gTheme->appsInfoElems.first ? &gTheme->appsInfoElems : &gTheme->infoElems;
    return &gTheme->infoElems;
}

static theme_elems_t *menuGetMainElems(item_list_t *list)
{
    // Favourites per-kind main families (opt-in): the Favourites PS1 view draws favsVcdMain* and the ELF
    // view favsAppsMain* when the theme declares them. The All and PS2 views keep favsMain*.
    if (list != NULL && list->mode == FAV_MODE) {
        int view = libViewActive(FAV_MODE);
        if (view == LIB_VIEW_PS1 && gTheme->favsVcdMainElems.first)
            return &gTheme->favsVcdMainElems;
        if (view == LIB_VIEW_ELF && gTheme->favsAppsMainElems.first)
            return &gTheme->favsAppsMainElems;
    }
    if (list != NULL && (libViewActive(list->mode) == LIB_VIEW_PS1))
        return gTheme->vcdMainElems.first ? &gTheme->vcdMainElems : &gTheme->mainElems;
    if (list != NULL && list->mode == FAV_MODE)
        return gTheme->favsMainElems.first ? &gTheme->favsMainElems : &gTheme->mainElems;
    if (list != NULL && list->mode == APP_MODE)
        return gTheme->appsMainElems.first ? &gTheme->appsMainElems : &gTheme->mainElems;
    return &gTheme->mainElems;
}

// After a layout switch, a list shows a full page around the cursor. Grid and the flow views leave the page start on
// the cursor, so a List entered on the last game drew that one row. menuRenderMain runs it before the page draws: on
// the page on screen after hold L3, and on each page the first time it is drawn after a theme load (a layout picked
// in Settings, or a device tab opened after the switch).
static int menuViewSwitched;
static void menuFillPage(void)
{
    menu_item_t *page = selected_item->item;
    const items_list_t *list = (items_list_t *)gTheme->itemsList->extended;
    if (list->hidden)
        return;
    WaitSema(menuSemaId); // the rows can be replaced by a list refresh
    submenu_list_t *top = page->current, *walk;
    if (top != NULL) {
        int shown = 1;
        for (walk = top; walk->next != NULL && shown < list->displayedItems; walk = walk->next)
            shown++;
        for (; shown < list->displayedItems && top->prev != NULL; shown++)
            top = top->prev;
        page->pagestart = top;
    }
    SignalSema(menuSemaId);
}

// A USB/network scan, a requested cover or a new selection always goes first.
// Check again on the worker since the player can move after the frame queues it.
// Sample selection on the GUI thread. The I/O worker must not follow menu pointers.
static volatile int titleMode = -1;
static volatile unsigned int lastTitleFrame;

static bool menuCanReadIdleTitle(int mode)
{
    if (!gCfgTitlesInLists || !gCfgTitles.ready(mode, guiFrameId) || guiInactiveFrames < 180 ||
        libViewPending(mode) || cacheHasPendingArt())
        return false;

    if (bgmDiscretionaryIoAllowed())
        return true;
    if (isMmceMode(mode) || bdmModeIsSIO2(mode))
        return false;

    // A slow music stream can stay below its resume watermark indefinitely.
    // Allow one idle step per 240 frames on non-SIO2 devices, only after art drains.
    return guiInactiveFrames >= 240 && (unsigned int)guiFrameId - lastTitleFrame >= 240;
}

static void menuReadIdleTitle()
{
    const int mode = titleMode;
    if (!menuCanReadIdleTitle(mode))
        return;
    opl_io_module_t *mod = oplGetModule(mode);
    if (mod == NULL || mod->support == NULL || !mod->support->enabled || mod->support->mode != mode)
        return;
    if (mode >= BDM_MODE && mode <= BDM_MODE_LAST && !bdmModeMountedRoot(mode))
        return;
    lastTitleFrame = guiFrameId;
    if (!gCfgTitles.resolveNext(mod->support))
        return;
    if (libViewSorted(mode)) {
        gui_update_t *sort = guiOpCreate(GUI_OP_SORT);
        if (sort == NULL)
            return;
        sort->menu.menu = &mod->menuItem;
        sort->menu.subMenu = &mod->subMenu;
        sort->menu.preserveSelection = true;
        if (guiDeferUpdate(sort) < 0)
            return;
    }
    gCfgTitles.finishPass(mode);
}

void menuQueueIdleTitle()
{
    // Called after the frame has requested visible art and the update hook has queued due scans.
    const item_list_t *list = selected_item && selected_item->item ? static_cast<const item_list_t *>(selected_item->item->userdata) : NULL;
    titleMode = list ? list->mode : -1;
    if (menuCanReadIdleTitle(titleMode) && !ioHasPendingRequests())
        ioPutRequest(IO_IDLE_TITLE, reinterpret_cast<void *>(&menuReadIdleTitle));
}

// ---- The letter menu: hold L1 / R1 in a list sorted by title ---------------------------------------------------
// The held button's own repeat opens it and goes on through the letters. L1 / R1 and Left / Right take over at a press:
// one letter, then more while the button is held. Letting go of the one that opened it lands on the first title of the
// letter, so nothing loads for the letters in between. With Letter Menu Stays Open the confirm button does that, and the
// other one closes it.
static struct
{
    char text[5];
    int row; // the number of its first title
} letters[256];                                 // the list's letters, in its order
static int letterCount, letterSel, letterStart; // letterCount is 0 while the menu is closed
static int letterKey, letterRunKey;             // the button that opened it, and the one that picks
static uint32_t letterNext;                     // when that one picks again while it is held

// Letter Menu Speed is the letters a second (a settings file can hold anything).
static uint32_t letterWait() { return CLOCKS_PER_SEC / std::clamp(gLetterMenuSpeed, 1, 20); }

// Not in an unsorted list, or one with a single letter or too many: L1 / R1 go on turning pages there. The folders and
// the last played games stand in front of the sorted titles, each under a sign of their own. Titles with tags are sorted
// by tag first, so there the letters start again with each tag.
static bool menuLettersOpen(int key)
{
    const menu_item_t *page = selected_item->item;
    item_list_t *list = static_cast<item_list_t *>(page->userdata);
    const submenu_list_t *row = libViewSorted(list->mode) ? page->submenu : NULL;
    const char *before = "";
    char letter[sizeof(letters[0].text)];
    int count = 0, tagBefore = 0;
    letterSel = letterStart = 0;
    for (int number = 0; row != NULL; row = row->next, number++) {
        const bool front = row->item.isFolder || row->item.lastPlayed;
        const char *title = front ? "" : submenuSortText(row, list);
        const int tag = titleLetter(title, letter);
        if (front)
            strcpy(letter, row->item.isFolder ? "/" : "*");
        if (count == 0 || strcmp(letter, letters[count - 1].text) != 0 || tag != tagBefore || strncasecmp(title, before, tag) != 0) {
            if (count == (int)(sizeof(letters) / sizeof(letters[0])))
                return false;
            strcpy(letters[count].text, letter);
            letters[count++].row = number;
        }
        if (row == page->current)
            letterSel = letterStart = count - 1;
        before = title;
        tagBefore = tag;
    }
    if (count < 2)
        return false;
    letterCount = count;
    letterKey = letterRunKey = key;
    letterNext = (uint32_t)clock() + letterWait();
    return true;
}

static void menuLettersInput(void)
{
    menu_item_t *page = selected_item->item;
    if (page->page_gen != gTheme->artGeneration) { // a refresh since the page was drawn (menuRenderMain sees the others)
        letterCount = 0;
        return;
    }
    const bool cancel = gLetterMenuStays && getKeyOn(gSelectButton == KEY_CIRCLE ? KEY_CROSS : KEY_CIRCLE);
    if (gLetterMenuStays ? !cancel && !getKeyOn(gSelectButton) : getKeyPressed(letterKey)) {
        const uint32_t now = (uint32_t)clock();
        bool pick = getKeyHeld(letterRunKey) && (int32_t)(now - letterNext) >= 0;
        if (pick)
            letterNext = now + letterWait() - (now - letterNext) % letterWait(); // in step with the clock, not with the frames
        for (int key : {KEY_LEFT, KEY_RIGHT, KEY_L1, KEY_R1}) {
            if (getKeyOn(key)) {
                pick = true;
                letterRunKey = key;
                letterNext = now + 600 * (CLOCKS_PER_SEC / 1000); // a tap is one letter
            }
        }
        const int dir = letterRunKey == KEY_LEFT || letterRunKey == KEY_L1 ? -1 : 1;
        if (pick && letterSel + dir >= 0 && letterSel + dir < letterCount) {
            letterSel += dir;
            sfxPlay(SFX_CURSOR);
        }
        return;
    }
    letterCount = 0;
    if (cancel || letterSel == letterStart)
        return;
    submenu_list_t *row = page->submenu;
    for (int n = letters[letterSel].row; n > 0 && row != NULL; n--)
        row = row->next;
    if (row == NULL)
        return;
    page->current = page->pagestart = row;
    menuFillPage();
    if (gTheme->coverflow)
        thmTriggerCoverflowAnim(letterSel > letterStart ? 1 : -1);
}

static void menuDrawLetters(void)
{
    if (letterCount == 0)
        return;
    const int font = gTheme->fonts[0], cell = rmUnScaleX(fntCalcDimensions(font, "W")) + 8, h = 32;
    const int shown = std::min(letterCount, (gGuiScreenWidth - 60) / cell);
    const int first = std::max(0, std::min(letterSel - shown / 2, letterCount - shown));
    const int x = (gGuiScreenWidth - shown * cell) / 2, y = (gTheme->usedHeight - h) / 2;
    setuiBox(x - 8, y, shown * cell + 16, h, setuiPanel(0x7A), setuiInk(0x30));
    setuiBox(x + (letterSel - first) * cell, y + 4, cell, h - 8, setuiAccent(0x30 + setuiPulse()), setuiAccent(0x60));
    for (int i = 0; i < shown; i++)
        fntRenderString(font, x + i * cell + cell / 2, y + h / 2, ALIGN_CENTER, 0, 0, letters[first + i].text,
                        first + i == letterSel ? setuiLit() : setuiText());
}

void menuRenderMain(void)
{
    coverGlideFrame();
    item_list_t *list = static_cast<item_list_t *>(selected_item->item->userdata);
    menuLibTransTick(list, &menuLibFrameFade, &menuLibFrameRise);
    theme_elems_t *kindElems = menuGetMainElems(list);

    if (kindElems == &gTheme->favsVcdMainElems || kindElems == &gTheme->favsAppsMainElems) {
        // A Favourites per-kind family page. Its lists own no global slot, so navigation takes the list
        // the theme declared in the family (the one drawn), falling back to the slot this view used
        // before the family existed: the VCD list for the PS1 view, the favourites list for the ELF view.
        theme_element_t *slot = (kindElems == &gTheme->favsVcdMainElems) ? (gTheme->vcdItemsList ? gTheme->vcdItemsList : gTheme->gamesItemsList) : (gTheme->favsItemsList ? gTheme->favsItemsList : gTheme->gamesItemsList);
        gTheme->itemsList = thmFamilyItemsList(kindElems, slot, selected_item->item->icon_id);
    } else if (libViewActive(list->mode) == LIB_VIEW_PS1) {
        // VCD/PS1 listings render with the vcd family (vcdMain*; each slot falls back at parse time to
        // appsMain* then main*). The VCD list uses its OWN items-list slot (vcdItemsList) so it keeps a
        // SEPARATE cover cache from the device's ISO list -- the view reuses the device's game list
        // (same item ids), so a shared cache thrashes on every L3 toggle. This also covers the
        // Favourites tab's own VCD view: VCD favourites render with the PS1 family, not the favs one.
        gTheme->itemsList = thmResolveItemsList(&gTheme->vcdMainElems, gTheme->vcdItemsList ? gTheme->vcdItemsList : gTheme->gamesItemsList, selected_item->item->icon_id);
    } else if (list->mode == FAV_MODE) {
        gTheme->itemsList = thmResolveItemsList(&gTheme->favsMainElems, gTheme->favsItemsList ? gTheme->favsItemsList : gTheme->gamesItemsList, selected_item->item->icon_id);
    } else if (list->mode == APP_MODE) {
        gTheme->itemsList = thmResolveItemsList(&gTheme->appsMainElems, gTheme->appsItemsList ? gTheme->appsItemsList : gTheme->gamesItemsList, selected_item->item->icon_id);
    } else {
        // Always falls back to gamesItemsList, never NULL: the scroll/paging code (menuNextV/PrevV/
        // Page) derefs gTheme->itemsList->extended with no NULL check.
        gTheme->itemsList = thmResolveItemsList(&gTheme->mainElems, gTheme->gamesItemsList, selected_item->item->icon_id);
    }
    // The list is resolved before the page draws, so the first frame after a layout switch already shows the full page.
    if (menuViewSwitched || selected_item->item->page_gen != gTheme->artGeneration) {
        menuViewSwitched = 0;
        selected_item->item->page_gen = gTheme->artGeneration;
        letterCount = 0; // its rows have other numbers now
        menuFillPage();
    }
    menuRenderElements(kindElems);
    menuDrawLetters();
}

int menuRenderLaunchCover(float in, int end)
{
    int drawn = 0;
    WaitSema(menuSemaId);
    if (gTheme != NULL && selected_item != NULL && selected_item->item != NULL && selected_item->item->current != NULL) {
        submenu_item_t *item = &selected_item->item->current->item;
        GSTEXTURE *cover = thmResidentCover(menuGetMainElems(static_cast<item_list_t *>(selected_item->item->userdata)), selected_item,
                                            selected_item->item->current);
        const int x = gGuiScreenWidth / 2;
        int titleY = std::min(gGuiScreenHeight / 2, end - MENU_ITEM_HEIGHT);
        rmSetFade((u8)(in * 0x80), 0.0f);
        const int bottom = end - MENU_ITEM_HEIGHT - 8, top = 24;
        if (cover != NULL && cover->Height > 0 && bottom > 2 * top) {
            // 45% of the screen's height when in, growing from nine tenths of that.
            int h = std::min((int)(gGuiScreenHeight * 0.45f * (0.9f + 0.1f * in)), bottom - top), w = h * (int)cover->Width / (int)cover->Height;
            // Cover Shape: the art cropped as the page draws it, in the built-in theme's PS2 case (184 by 256) or square.
            float uv[4] = {0.0f, 0.0f, (float)cover->Width, (float)cover->Height};
            int ps2Box = gCoverShape == COVER_SHAPE_PS2 || gCoverArt == COVER_ART_CROP;
            thmCoverCropBegin(selected_item, selected_item->item->current, cover, ps2Box ? 184.0f / 256.0f : 1.0f);
            if (rmCoverCropUV(cover, uv) && uv[3] > uv[1])
                w = (int)(h * (uv[2] - uv[0]) / (uv[3] - uv[1]));
            if (w > gGuiScreenWidth - 80) { // wide art (an app banner): fit the screen's width instead
                h = h * (gGuiScreenWidth - 80) / w;
                w = gGuiScreenWidth - 80;
            }
            // Leave black space around the optional GameID scan lines.
            const int y = std::min(gGuiScreenHeight * (gApplyGameID ? 35 : 42) / 100, bottom - h / 2);
            rmDrawPixmap(cover, x, y, ALIGN_CENTER, w, h, SCALING_RATIO, gDefaultCol, 0);
            thmCoverCropEnd();
            titleY = y + h / 2 + 8;
            drawn = 1;
        }
        // The title stands alone when artwork is off or still loading.
        const char *title = submenuItemGetText(item);
        if (title != NULL && title[0]) {
            fntRenderStringFit(gTheme->fonts[0], x, titleY, ALIGN_HCENTER, gGuiScreenWidth - 80, title, gColWhite, 0);
            drawn = 1;
        }
        rmSetFade(0x80, 0.0f);
    }
    SignalSema(menuSemaId);
    return drawn;
}

// Coverflow rotates the nav axis on the MAIN screen only: Left/Right step through the
// carousel (a vertical list move) while Up/Down switch device menus. Non-coverflow themes
// behave exactly as before. The info screen is intentionally NOT rotated (menuHandleInputInfo).
// The Grid view: Left/Right step one cover, Up/Down one row of covers. With the device sidebar (the
// default) Up/Down wraps between the first and last rows and Left from the first column opens the sidebar;
// a theme without it (<block>_devices=0) leaves for the previous/next device menu from the top/bottom row.
static void menuGridRow(int dir)
{
    submenu_list_t *cur = selected_item->item->current, *walk;
    int count = 0, index = 0;
    for (walk = selected_item->item->submenu; walk != NULL; walk = walk->next) {
        if (walk == cur)
            index = count;
        count++;
    }
    if (!gTheme->gridDevices && (count == 0 || cur == NULL)) {
        if (dir < 0)
            menuPrevH();
        else
            menuNextH();
        return;
    }
    if (!gTheme->gridDevices && count > 0 && cur != NULL) {
        int firstRow = index < gTheme->gridColumns;
        int lastRow = index / gTheme->gridColumns == (count - 1) / gTheme->gridColumns;
        if ((dir < 0 && firstRow) || (dir > 0 && lastRow)) {
            if (dir < 0)
                menuPrevH();
            else
                menuNextH();
            return;
        }
    }
    int target = cur != NULL ? gridRowStep(count, index, gTheme->gridColumns, dir) : -1;
    if (target < 0)
        return;
    for (walk = selected_item->item->submenu; target > 0 && walk != NULL; target--)
        walk = walk->next;
    if (walk == NULL)
        return;
    selected_item->item->current = walk;
    selected_item->item->pagestart = walk; // the grid's items list shows the selected title
    sfxPlay(SFX_CURSOR);
}

// Whether the page on screen draws a Grid. A theme can mix views per family (a Coverflow games page and
// a Grid apps page), so this follows the family the page draws, not the theme-wide gTheme->grid.
// The game list and its Info page draw the same background (the Info page's fade over it, ScreenManager::switchTo).
int menuMainInfoShareBackdrop(void)
{
    if (gTheme == NULL || selected_item == NULL || selected_item->item == NULL)
        return 0;
    item_list_t *list = (item_list_t *)selected_item->item->userdata;
    return thmSameBackdrop(menuGetMainElems(list), menuGetInfoElems(list));
}

static int menuPageIsGrid(void)
{
    if (gTheme->grid == NULL || selected_item == NULL || selected_item->item == NULL)
        return 0;
    return menuGetMainElems((item_list_t *)selected_item->item->userdata)->hasGrid;
}

// L1/R1 on a Grid page turn a whole page of covers, the cursor keeping its place on the page (RIPPS2 build
// 98, akilluminati47). Through the list's own paging they moved one cover: the grid's items list is one row
// high. With no page that way they stop on the first / last cover, then wrap, as L1/R1 do in the list.
static void menuGridPage(int dir)
{
    submenu_list_t *cur = selected_item->item->current, *walk;
    int count = 0, index = 0;
    for (walk = selected_item->item->submenu; walk != NULL; walk = walk->next) {
        if (walk == cur)
            index = count;
        count++;
    }
    int target = cur != NULL ? gridPageStep(count, index, gTheme->gridRows, gTheme->gridColumns, dir) : -1;
    if (cur != NULL && count <= gTheme->gridRows * gTheme->gridColumns) // one page: a cover at a time (menuPageJump)
        target = index + dir >= 0 && index + dir < count ? index + dir : -1;
    if (target < 0 && !gTheme->gridDevices && (count == 0 || cur == NULL)) {
        if (dir < 0)
            menuPrevH();
        else
            menuNextH();
        return;
    }
    if (target < 0) { // no page that way: stop on the first / last cover, and wrap from there on the next press
        if (dir < 0 ? index > 0 : index < count - 1)
            target = dir < 0 ? 0 : count - 1;
        else {
            if (!getKeyOn(dir < 0 ? KEY_L1 : KEY_R1))
                return; // a held key stops on the end; a fresh press wraps (menuPageJump)
            if (dir < 0)
                menuLastPage();
            else
                menuFirstPage();
            return;
        }
    }
    for (walk = selected_item->item->submenu; target > 0 && walk != NULL; target--)
        walk = walk->next;
    if (walk == NULL)
        return;
    selected_item->item->current = walk;
    selected_item->item->pagestart = walk; // the grid's items list shows the selected title
    sfxPlay(SFX_CURSOR);
}

// The Grid's device sidebar (RIPPS2 build 113's category sidebar, akilluminati47): while it has the pad,
// Up/Down move its highlight without changing the active page. The confirm button (Controller settings) or
// Right activates an inactive highlight and returns to the covers; the other face button only returns to the
// covers. Drawn by grid.cpp.
int menuGridSidebarFocused(void)
{
    return gGridSidebarOpen && gTheme != NULL && gTheme->gridDevices && menuPageIsGrid();
}

static int menuGridAtRowStart(void)
{
    submenu_list_t *cur = selected_item->item->current, *walk;
    int count = 0, index = 0;
    for (walk = selected_item->item->submenu; walk != NULL; walk = walk->next) {
        if (walk == cur)
            index = count;
        count++;
    }
    return gridAtRowStart(count, index, gTheme->gridColumns);
}

static void menuGridSidebarInput(void)
{
    if (gGridSidebarCursor == NULL || !menuItemShown(gGridSidebarCursor->item))
        gGridSidebarCursor = selected_item;

    if (getKey(KEY_UP) || getKey(KEY_DOWN)) {
        int dir = getKey(KEY_UP) ? -1 : 1;
        struct menu_list *walk = dir < 0 ? gGridSidebarCursor->prev : gGridSidebarCursor->next;
        while (walk != NULL && !menuItemShown(walk->item))
            walk = dir < 0 ? walk->prev : walk->next;
        if (walk != NULL) {
            gGridSidebarCursor = walk;
            sfxPlay(SFX_CURSOR);
        }
    } else if (getKeyOn(gSelectButton) || getKeyOn(KEY_RIGHT)) {
        if (gGridSidebarCursor != selected_item)
            menuActivateH(gGridSidebarCursor);
        else
            sfxPlay(SFX_CURSOR);
        gGridSidebarOpen = 0;
    } else if (getKeyOn(gSelectButton == KEY_CIRCLE ? KEY_CROSS : KEY_CIRCLE)) {
        gGridSidebarOpen = 0;
        sfxPlay(SFX_CURSOR);
    } else if (getKeyOn(KEY_START)) {
        gGridSidebarOpen = 0;
        menuInitMainMenu();
        guiSwitchScreen(GUI_SCREEN_MENU);
    }
    if (!menuPageIsGrid())
        gGridSidebarOpen = 0; // a device page another view draws has no sidebar
}

static int menuCoverflowDeviceBarAvailable(void)
{
    if (gTheme == NULL || gTheme->coverflow == NULL || gTheme->psbbnFlow != NULL ||
        menuPageIsGrid() || selected_item == NULL || selected_item->item == NULL)
        return 0;
    return menuGetMainElems((item_list_t *)selected_item->item->userdata)->hasDeviceBar;
}

static int menuGridAtRowEnd(void)
{
    if (selected_item == NULL || selected_item->item == NULL || selected_item->item->current == NULL)
        return 1;
    if (selected_item->item->current->next == NULL)
        return 1;
    submenu_list_t *cur = selected_item->item->current, *walk;
    int index = 0;
    for (walk = selected_item->item->submenu; walk != NULL && walk != cur; walk = walk->next)
        index++;
    return (index + 1) % gTheme->gridColumns == 0;
}

static void menuNavigateLeft()
{
    if (menuPageIsGrid()) {
        if (menuGridAtRowStart()) {
            if (gTheme->gridDevices && getKeyOn(KEY_LEFT)) { // a fresh press, so a held Left stops at the first column
                gGridSidebarCursor = selected_item;
                gGridSidebarOpen = 1;
                sfxPlay(SFX_CURSOR);
            }
            return;
        }
        menuPrevV();
        return;
    }
    if (gTheme->coverflow)
        menuPrevV();
    else
        menuPrevH();
}

static void menuNavigateRight()
{
    if (menuPageIsGrid()) {
        if (!menuGridAtRowEnd())
            menuNextV();
        return;
    }
    if (gTheme->coverflow)
        menuNextV();
    else
        menuNextH();
}

static void menuNavigateUp()
{
    if (menuPageIsGrid())
        menuGridRow(-1);
    else if (menuCoverflowDeviceBarAvailable())
        menuPrevH();
    else if (gTheme->coverflow)
        menuPrevH();
    else
        menuPrevV();
}

static void menuNavigateDown()
{
    if (menuPageIsGrid())
        menuGridRow(1);
    else if (menuCoverflowDeviceBarAvailable())
        menuNextH();
    else if (gTheme->coverflow)
        menuNextH();
    else
        menuNextV();
}

// L3 on the main page: a tap advances the page's library-view ring, as before. When the theme offers
// more than one view (multi-view themes, docs/MULTI-VIEW-THEMES-PLAN.md), holding L3 switches to the
// next view instead, so the tap acts on release.
#define MENU_VIEW_HOLD_MS 500
static clock_t menuL3Down;
static int menuL3State; // 0 idle, 1 held (tap so far), 2 hold already handled

static int menuL3HoldReached(void)
{
    return (uint32_t)clock() - (uint32_t)menuL3Down >= (uint32_t)MENU_VIEW_HOLD_MS * (CLOCKS_PER_SEC / 1000);
}

static void menuL3Tap(int viewPending)
{
    if (viewPending)
        return;
    const auto *support = static_cast<const item_list_t *>(selected_item->item->userdata);
    if (support && selected_item->item->toggleView && libViewRingUsable(support->mode))
        selected_item->item->toggleView(selected_item->item);
    else if (thmCanCycleView())
        guiShowToast(_l(_STR_L3_HOLD_FOR_THEME), L3_ICON);
}

static void menuBeforeViewChange(int reload)
{
    if (reload)
        guiFadeViewContent(1);
    coverGlideStart();
}

// Hold L3: the next layout of the theme. Its covers fly from where they were to their new places (coverglide.h).
static void menuCycleThemeView(void)
{
    if (selected_item == NULL || selected_item->item == NULL)
        return;
    const item_list_t *support = static_cast<item_list_t *>(selected_item->item->userdata);
    if (support != NULL && libViewPending(support->mode))
        return;
    const bool canFilter = support != NULL && support->enabled && selected_item->item->toggleView &&
                           libViewRingUsable(support->mode);
    int reloaded = 0;
    if (!thmCycleView(menuBeforeViewChange, &reloaded)) {
        if (reloaded)
            guiStartContentReveal(8, 8.0f);
        return;
    }
    menuViewSwitched = 1; // the list of the new view is resolved by the next menuRenderMain
    if (reloaded)
        guiStartContentReveal(12, 14.0f);
    if (canFilter)
        guiShowToast(_l(_STR_L3_TAP_FOR_FILTER), L3_ICON);
}

static void menuHandleViewHold(int viewPending)
{
    if (menuL3State == 0)
        return;
    if (!getKeyPressed(KEY_L3)) {
        // A release after the hold time (say, on another screen) is not a tap.
        if (menuL3State == 1 && !menuL3HoldReached())
            menuL3Tap(viewPending);
        menuL3State = 0;
    } else if (menuL3State == 1 && menuL3HoldReached()) {
        menuL3State = 2;
        if (!viewPending && thmCanCycleView())
            menuCycleThemeView();
    }
}

// L1 / R1: a page back or on at the press. Held, they open the letter menu, or go on turning pages without one.
static void menuPageKey(int key)
{
    const int dir = key == KEY_L1 ? -1 : 1;
    if (!getKeyOn(key)) {
        guiLock(); // the IO worker replaces a device's list and titles under this lock
        const bool letters = menuLettersOpen(key);
        guiUnlock();
        if (letters)
            return;
    }
    if (menuPageIsGrid())
        menuGridPage(dir);
    else if (gTheme->coverflow)
        menuCarouselPage(dir);
    else
        menuListPage(dir);
}

void menuHandleInputMain()
{
    // A device tab steps aside once All Games holds its games; never leave the user on it. Turning
    // All Games off can hide the page the user is on too: the Favourites page, when its own start
    // mode is Off. A hidden Favourites page never comes back by itself (only Settings shows it), so
    // leave it as well. Device tabs are left alone with All Games off: a BDM page hides for a poll
    // or two during a settings apply or a stall and comes back, and moving the user then is #806.
    if (selected_item != NULL && !menuItemShown(selected_item->item) && (gAllGames || menuIsFavPage(selected_item)))
        refreshMenuPosition();
    item_list_t *support = selected_item != NULL && selected_item->item != NULL ? static_cast<item_list_t *>(selected_item->item->userdata) : NULL;
    int viewPending = support != NULL && libViewPending(support->mode);

    if (menuGridSidebarFocused()) {
        // R3 still marks the selected game (read before the sidebar can move to another device this frame)
        if (getKeyOn(KEY_R3) && !viewPending && selected_item->item->fav)
            selected_item->item->fav(selected_item->item);
        menuGridSidebarInput();
        return;
    }
    gGridSidebarOpen = 0;

    if (letterCount > 0) {
        guiLock(); // as in menuPageKey
        menuLettersInput();
        guiUnlock();
        return;
    }

    if (getKey(KEY_LEFT)) {
        menuNavigateLeft();
    } else if (getKey(KEY_RIGHT)) {
        menuNavigateRight();
    } else if (getKey(KEY_UP)) {
        menuNavigateUp();
    } else if (getKey(KEY_DOWN)) {
        menuNavigateDown();
    } else if (getKeyOn(KEY_CROSS)) {
        if (!viewPending)
            selected_item->item->execCross(selected_item->item);
    } else if (getKeyOn(KEY_TRIANGLE)) {
        if (!viewPending)
            selected_item->item->execTriangle(selected_item->item);
    } else if (getKeyOn(KEY_CIRCLE)) {
        if (!viewPending)
            selected_item->item->execCircle(selected_item->item);
    } else if (getKeyOn(KEY_SQUARE)) {
        if (!viewPending)
            selected_item->item->execSquare(selected_item->item);
    } else if (getKeyOn(KEY_START)) {
        // reinit main menu - show/hide items valid in the active context
        menuInitMainMenu();
        guiSwitchScreen(GUI_SCREEN_MENU);
    } else if (getKeyOn(KEY_SELECT)) {
        if (!viewPending)
            selected_item->item->refresh(selected_item->item);
    } else if (getKey(KEY_L1)) {
        menuPageKey(KEY_L1);
    } else if (getKey(KEY_R1)) {
        menuPageKey(KEY_R1);
    } else if (getKeyOn(KEY_L2)) { // home
        menuFirstPage();
    } else if (getKeyOn(KEY_R2)) { // end
        menuLastPage();
    } else if (getKeyOn(KEY_R3)) { // toggle favourite
        if (!viewPending && selected_item->item->fav)
            selected_item->item->fav(selected_item->item);
    } else if (getKeyOn(KEY_L3)) { // advance the current page's library-view ring; hold = next theme view
        if (thmCanCycleView()) {
            menuL3Down = clock();
            menuL3State = 1;
        } else
            menuL3Tap(viewPending);
    }
    menuHandleViewHold(viewPending);

    // Last Played Auto Start
    if (gRememberLastPlayed && gAutoStartLastPlayed > 0 && RemainSecs < 0 && DisableCron == 0 && !viewPending) {
        DisableCron = 1; // Disable Counter
        if (gSelectButton == KEY_CIRCLE)
            selected_item->item->execCircle(selected_item->item);
        else
            selected_item->item->execCross(selected_item->item);
    }
}

void menuRenderInfo(void)
{
    coverGlideFrame(); // a layout switch's covers keep flying while Info is shown
    item_list_t *list = static_cast<item_list_t *>(selected_item->item->userdata);
    theme_elems_t *kindElems = menuGetInfoElems(list);
    menuRenderElements(kindElems, true);

    if (kindElems == &gTheme->favsVcdInfoElems || kindElems == &gTheme->favsAppsInfoElems) {
        // Favourites per-kind info page: same slot-free list resolution as menuRenderMain.
        theme_element_t *slot = (kindElems == &gTheme->favsVcdInfoElems) ? (gTheme->vcdItemsList ? gTheme->vcdItemsList : gTheme->gamesItemsList) : (gTheme->favsItemsList ? gTheme->favsItemsList : gTheme->gamesItemsList);
        gTheme->itemsList = thmFamilyItemsList(kindElems, slot, selected_item->item->icon_id);
    } else if (menuSelectedRowView(list) == LIB_VIEW_PS1) {
        gTheme->itemsList = thmResolveItemsList(&gTheme->vcdInfoElems, gTheme->vcdItemsList ? gTheme->vcdItemsList : gTheme->gamesItemsList, selected_item->item->icon_id);
    } else if (list->mode == FAV_MODE) {
        gTheme->itemsList = thmResolveItemsList(&gTheme->favsInfoElems, gTheme->favsItemsList ? gTheme->favsItemsList : gTheme->gamesItemsList, selected_item->item->icon_id);
    } else if (list->mode == APP_MODE) {
        gTheme->itemsList = thmResolveItemsList(&gTheme->appsInfoElems, gTheme->appsItemsList ? gTheme->appsItemsList : gTheme->gamesItemsList, selected_item->item->icon_id);
    } else {
        gTheme->itemsList = thmResolveItemsList(&gTheme->infoElems, gTheme->gamesItemsList, selected_item->item->icon_id);
    }
}

static int getInfoNavigationKey(int key)
{
    return getKey(key);
}

void menuHandleInputInfo()
{
    if (getKeyOn(KEY_CROSS)) {
        if (gSelectButton == KEY_CIRCLE)
            guiSwitchScreen(GUI_SCREEN_MAIN);
        else
            selected_item->item->execCross(selected_item->item);
    } else if (getInfoNavigationKey(KEY_UP)) {
        menuPrevV();
        menuRequestInfoSize(); // each row reached from the info page needs its own #Size
    } else if (getInfoNavigationKey(KEY_DOWN)) {
        menuNextV();
        menuRequestInfoSize(); // each row reached from the info page needs its own #Size
    } else if (getKeyOn(KEY_CIRCLE)) {
        if (gSelectButton == KEY_CROSS)
            guiSwitchScreen(GUI_SCREEN_MAIN);
        else
            selected_item->item->execCircle(selected_item->item);
    } else if (getInfoNavigationKey(KEY_L1)) {
        menuListPage(-1);
        menuRequestInfoSize(); // each row reached from the info page needs its own #Size
    } else if (getInfoNavigationKey(KEY_R1)) {
        menuListPage(1);
        menuRequestInfoSize(); // each row reached from the info page needs its own #Size
    } else if (getKeyOn(KEY_L2)) {
        menuFirstPage();
        menuRequestInfoSize(); // each row reached from the info page needs its own #Size
    } else if (getKeyOn(KEY_R2)) {
        menuLastPage();
        menuRequestInfoSize(); // each row reached from the info page needs its own #Size
    }
}

void menuRenderGameMenu()
{
    // Optional themed settings background (use_settings_bg): guiDrawBGSettings draws it and
    // returns non-zero; 0 means the theme has none, so fall back to the plasma. dia.c already
    // did this for dialogs -- these three menu screens did not, so a theme that shipped a
    // settings background got it on its dialogs and the plasma on its menus.
    if (guiDrawBGSettings() == 0)
        guiDrawBGPlasma();
    guiDrawAmbientEffects();

    if (!gameMenu)
        return;

    // If the device menu that has the selected game suddenly goes invisible (device was removed), switch
    // back to the game list menu.
    if (!menuItemShown(selected_item->item)) {
        guiSwitchScreen(GUI_SCREEN_MAIN);
        return;
    }

    // If we enter the game settings menu and there's no selected item bail out. I'm not entirely sure how we get into
    // this state but it seems to happen on some consoles when transitioning from the game settings menu back to the game
    // list menu.
    if (selected_item->item->current == NULL)
        return;

    // draw the animated menu
    if (!gameMenuCurrent)
        gameMenuCurrent = gameMenu;

    submenu_list_t *it = gameMenu;

    // calculate the number of items
    int count = 0;
    int sitem = 0;
    for (; it; count++, it = it->next) {
        if (it == gameMenuCurrent)
            sitem = count;
    }

    int spacing = 25;
    int y = (gTheme->usedHeight >> 1) - (spacing * (count >> 1));
    int cp = 0; // current position

    // The title (y 20) and config source (y 40) sit above the list. A long menu (the RA build adds three
    // rows) centred from the middle reached y 40 and drew its first row over them, so start it below
    // them and close the spacing until the rows, plus the two half-row gaps, end above the hints.
    if (y < 60 && count > 0) {
        y = 60;
        spacing = (gTheme->usedHeight - 40 - y) / count;
        if (spacing > 25)
            spacing = 25;
    }

    // game title: a name can run to 160 characters, about twice the screen, and nothing stopped it at either edge.
    // Scroll a long one through the same 600 the PS1 note below the app menu's title gets.
    fntRenderStringFit(gTheme->fonts[0], 320, 20, ALIGN_CENTER, 600, cfgTitleDisplayName((item_list_t *)selected_item->item->userdata, selected_item->item->current->item.id, submenuItemGetText(&selected_item->item->current->item)), gTheme->selTextColor, 1);

    // config source
    char *cfgSource = gameConfigSource();
    fntRenderString(gTheme->fonts[0], 320, 40, ALIGN_CENTER, 0, 0, cfgSource, gTheme->textColor);

    // The rows' panel and the selected row's bar, as the Start menu has them: where the rows below will land.
    int selY = y, endY = y;
    for (cp = 0; cp < count; cp++) {
        if (cp == sitem)
            selY = endY;
        endY += spacing;
        if (cp == (GAME_SAVE_CHANGES - 1) || cp == (GAME_REMOVE_CHANGES - 1))
            endY += spacing / 2;
    }
    setuiMenuPanel(y - spacing / 2 - 4, endY - spacing / 2 + 4, selY);

    // settings list
    for (it = gameMenu, cp = 0; it; it = it->next, cp++) {
        // render, advance
        fntRenderString(gTheme->fonts[0], 320, y, ALIGN_CENTER, 0, 0, submenuItemGetText(&it->item), (cp == sitem) ? setuiLit() : setuiText());
        y += spacing;
        if (cp == (GAME_SAVE_CHANGES - 1) || cp == (GAME_REMOVE_CHANGES - 1))
            y += spacing / 2;
    }

    // hints
    guiDrawSubMenuHints();
}

// Is the effective launch core for the selected game Neutrino? Per-game Cheats/GSM/PADEMU/OSD are
// OPL-core features, so under Neutrino they must say so rather than opening a panel that cannot
// take effect (checklist item 22's guidance half).
static int gameMenuCoreIsNeutrino(void)
{
    int coreLoader = 2; // Default
    int sourceMode = -1;
    if (itemConfig != NULL)
        configGetInt(itemConfig, CONFIG_ITEM_CORE_LOADER, &coreLoader);
    // VCD (PS1) games launch ONLY via POPSTARTER -- never Neutrino -- so a keyless VCD must not
    // inherit a Neutrino global default here, or its Cheats/GSM/OSD menu entries get blocked with
    // the wrong "not available under Neutrino" message. SMB follows the global core with
    // per-game overrides, just like its launch leg (ethTryNeutrino).
    // HTTP and CF are native-only too.
    // Favorites follow the device that owns the row.
    if (selected_item != NULL && selected_item->item != NULL) {
        item_list_t *support = (item_list_t *)selected_item->item->userdata;
        if (support != NULL) {
            sourceMode = menuConfigSourceMode(support);
            if (menuSelectedRowView(support) == LIB_VIEW_PS1 || sourceMode == HTTP_MODE || bdmModeIsPCCF(sourceMode))
                return 0;
        }
    }
    return coreLoader == 2 ? bdmDefaultCoreForMode(sourceMode) : coreLoader;
}

#ifdef RETROACHIEVEMENTS
// The RA actions read the selected row and its device's list, then copy what they need into the
// hash or achievements request. They run under guiLock with the row present: the IO thread clears a
// device's rows under that lock before it rereads the device, and the new rows only arrive once the
// reread is done, so the list cannot change under them. Nothing they call takes guiLock or opens a
// dialog.
static void menuCheckSelectedGameSupportLocked(void)
{
    /* RA: hash the selected image, on demand. Hashing every image during the scan would
       hold the console on the splash screen: the scan runs before the menu appears and
       each image has to be opened and read.
       Every refusal SAYS why -- a silent no-op reads as broken. OPL-core launches carry
       ee_core's telemetry, Neutrino and UDPFS launches the RA kit's ORBIT agent, and USB VCDs
       their own POPStarter module; Ember and the PC CARD CF device carry none. */
    item_list_t *support = static_cast<item_list_t *>(selected_item->item->userdata);
    int gid = selected_item->item->current->item.id;
    int rowView = menuSelectedRowView(support);
    item_list_t sourceView;

    // A PS2 favourite is checked on its source device, by its current id there.
    if (support->mode == FAV_MODE && rowView != LIB_VIEW_PS1) {
        support = gFavSupport.sourceItem(gid, &sourceView, &gid);
        if (support == NULL) {
            guiShowRANotice(_l(gRAMode == RA_MODE_CADUCEUS ? _STR_CAD_USE_LIBRARY : _STR_XERA_USE_LIBRARY), NULL);
            return;
        }
    }
    if (rowView == LIB_VIEW_PS1) {
        /* PS1 rows never reach ee_core. A tracked BDM VCD carries its own telemetry module into
           POPStarter (rapopslaunch.cpp); Ember rows and other devices are untracked. */
        item_list_t ownerView;
        item_list_t *owner = support->mode == FAV_MODE ? gFavSupport.ownerView(gid, &ownerView) : support;
        base_game_info_t *g = NULL;
        const char *prefix = owner != NULL && gsOf(owner)->hasPrefix() ? gsOf(owner)->prefix(owner) : NULL;
        base_game_info_t favorite;

        if (support->mode == FAV_MODE) {
            if (favGetItemKind(gid) == FAV_KIND_VCD) {
                memset(&favorite, 0, sizeof(favorite));
                snprintf(favorite.name, sizeof(favorite.name), "%s", gsOf(support)->name(support, gid));
                strcpy(favorite.extension, ".VCD");
                favorite.format = GAME_FORMAT_ISO;
                g = &favorite;
            }
        } else if (gsOf(support)->hasGame())
            g = (base_game_info_t *)gsOf(support)->game(support, gid);
        if (owner != NULL && bdmModeTracksRA(owner->mode) && g && g->name[0] && prefix && !strcasecmp(g->extension, ".VCD")) {
            if (sbHashGameDeferred(prefix, g->name, g->extension, g->startup, g->format))
                guiShowRANotice(_l(_STR_RA_CHECKING_IMAGE), NULL);
            else
                guiShowRANotice(_l(_STR_RA_CHECK_RUNNING), NULL);
        } else
            guiShowRANotice(_l(_STR_PS1_RA_USB_REQUIRED), NULL);
    } else if (bdmModeIsPCCF(support->mode)) {
        // CF owns DEV9 in game, so the RA network modules never load beside it.
        guiShowRANotice(_l(_STR_PCCF_UNSUPPORTED_GAME), NULL);
    } else if (support->mode == HDD_MODE) {
        /* An HDLoader install has no image file: hash through its partition map, read-only,
           on the I/O worker. */
        hdl_game_info_t *g = gsOf(support)->hasGame() ? (hdl_game_info_t *)gsOf(support)->game(support, gid) : NULL;
        const char *prefix = gsOf(support)->hasPrefix() ? gsOf(support)->prefix(support) : NULL;

        if (g && g->start_sector && g->startup[0] && prefix && prefix[0]) {
            if (sbHashHdlDeferred(prefix, g->name, g->startup, g->start_sector))
                guiShowRANotice(_l(_STR_RA_CHECKING_IMAGE), NULL);
            else
                guiShowRANotice(_l(_STR_RA_CHECK_RUNNING), NULL);
        } else
            guiShowRANotice(_l(_STR_RA_NA_HDD), _l(_STR_RA_NA_HDD2));
    } else if (gsOf(support)->hasGame() && gsOf(support)->hasPrefix()) {
        base_game_info_t *g = (base_game_info_t *)gsOf(support)->game(support, gid);
        const char *prefix = gsOf(support)->prefix(support);

        if (g != NULL && prefix != NULL && g->format != GAME_FORMAT_FOLDER) {
            if (sbHashGameDeferred(prefix, g->name, g->extension, g->startup, g->format))
                guiShowRANotice(_l(_STR_RA_CHECKING_IMAGE), NULL);
            else
                guiShowRANotice(_l(_STR_RA_CHECK_RUNNING), NULL);
        }
    }
}

static void menuCheckSelectedGameSupport(void)
{
    guiLock();
    if (selected_item != NULL && selected_item->item != NULL && selected_item->item->current != NULL &&
        selected_item->item->userdata != NULL)
        menuCheckSelectedGameSupportLocked();
    guiUnlock();
}

static void menuPatchSelectedGame()
{
    char root[256] = "", startup[16] = "", image[256] = "", alternate[32];
    unsigned int sector = 0;
    guiLock();
    if (selected_item && selected_item->item && selected_item->item->current &&
        selected_item->item->userdata && gRAMode == RA_MODE_XERABORA && !gameMenuCoreIsNeutrino() &&
        !(configGetStrCopy(itemConfig, CONFIG_ITEM_ALTSTARTUP, alternate, sizeof(alternate)) && alternate[0])) {
        item_list_t *support = static_cast<item_list_t *>(selected_item->item->userdata), source;
        int id = selected_item->item->current->item.id;
        if (menuSelectedRowView(support) == LIB_VIEW_PS1)
            support = NULL;
        if (support && support->mode == FAV_MODE)
            support = gFavSupport.sourceItem(id, &source, &id);
        if (support && menuPatchSource(support->mode) && !(support->flags & MODE_FLAG_READ_ONLY) &&
            gsOf(support)->hasGame() && gsOf(support)->hasPrefix()) {
            const char *prefix = gsOf(support)->prefix(support);
            if (prefix && prefix[0]) {
                snprintf(root, sizeof(root), "%s", prefix);
                if (support->mode == HDD_MODE) {
                    const auto *game = hddRaHdlGame(support, id);
                    if (game) {
                        sector = game->start_sector;
                        snprintf(startup, sizeof(startup), "%s", game->startup);
                    }
                } else {
                    const auto *game = static_cast<const base_game_info_t *>(gsOf(support)->game(support, id));
                    if (game && (game->format == GAME_FORMAT_ISO || game->format == GAME_FORMAT_OLD_ISO) &&
                        !strcasecmp(game->extension, ".iso")) {
                        sbCreatePath(game, image, root, "/", 0);
                        snprintf(startup, sizeof(startup), "%s", game->startup);
                    }
                }
            }
        }
    }
    guiUnlock();
    if (root[0] && startup[0] && (sector || image[0]))
        raPatchMenu(root, startup, image, sector);
    else
        guiShowRANotice(_l(_STR_RA_PATCH_UNAVAILABLE), NULL);
}

// A tracked BDM VCD's set, from the PS1 menu (or a VCD favourite). Other PS1 rows cannot be tracked.
// Under guiLock, as menuCheckSelectedGameSupportLocked.
static void menuOpenSelectedVcdAchievementsLocked(void)
{
    item_list_t *support = static_cast<item_list_t *>(selected_item->item->userdata);
    int gid = selected_item->item->current->item.id;
    item_list_t ownerView;
    item_list_t *owner = support->mode == FAV_MODE ? gFavSupport.ownerView(gid, &ownerView) : support;
    const char *prefix = owner != NULL && gsOf(owner)->hasPrefix() ? gsOf(owner)->prefix(owner) : NULL;
    const char *name = gsOf(support)->name(support, gid);
    const char *colon = prefix ? strchr(prefix, ':') : NULL;
    char path[256], root[64];

    if (owner == NULL || !bdmModeTracksRA(owner->mode) || colon == NULL || name == NULL || !name[0] ||
        menuSelectedRowView(support) != LIB_VIEW_PS1 || (support->mode == FAV_MODE && favGetItemKind(gid) != FAV_KIND_VCD) ||
        snprintf(root, sizeof(root), "%.*s/", (int)(colon - prefix) + 1, prefix) >= (int)sizeof(root) ||
        !vcdBuildGamePath(root, name, vcdLaunchGameFolder(owner, root, name), ".VCD", path, sizeof(path))) {
        guiShowRANotice(_l(_STR_CAD_HASH_UNSUPPORTED), NULL);
        return;
    }
    if (achievementsRequestVcd(path)) {
        snprintf(achImagePath, sizeof(achImagePath), "%s", path);
        achImageStartup[0] = '\0';
        menuOpenAchievements("image");
        achImageVcd = 1;
        achReturnScreen = GUI_SCREEN_APP_MENU;
    } else
        guiShowRANotice(_l(_STR_RA_CHECK_RUNNING), NULL);
}

static void menuOpenSelectedVcdAchievements(void)
{
    guiLock();
    if (selected_item != NULL && selected_item->item != NULL && selected_item->item->current != NULL &&
        selected_item->item->userdata != NULL)
        menuOpenSelectedVcdAchievementsLocked();
    guiUnlock();
}
#endif

void menuHandleInputGameMenu()
{
    if (!gameMenu)
        return;

    if (!gameMenuCurrent)
        gameMenuCurrent = gameMenu;

    if (getKey(KEY_UP)) {
        sfxPlay(SFX_CURSOR);
        if (gameMenuCurrent->prev)
            gameMenuCurrent = gameMenuCurrent->prev;
        else // rewind to the last item
            while (gameMenuCurrent->next)
                gameMenuCurrent = gameMenuCurrent->next;
    }

    if (getKey(KEY_DOWN)) {
        sfxPlay(SFX_CURSOR);
        if (gameMenuCurrent->next)
            gameMenuCurrent = gameMenuCurrent->next;
        else
            gameMenuCurrent = gameMenu;
    }

    if (getKeyOn(gSelectButton)) {
        // execute the item via looking at the id of it
        int menuID = gameMenuCurrent->item.id;
        const bool usesRetroplore = guiGameUsesRetroplore();

        sfxPlay(SFX_CONFIRM);

#ifdef RETROACHIEVEMENTS
        if (menuID == GAME_RA_CHECK) {
            menuCheckSelectedGameSupport();
        } else if (menuID == GAME_RA_PATCHES) {
            menuPatchSelectedGame();
        } else if (menuID == GAME_RA_ACHIEVEMENTS) {
            // A whole ISO hashes; HDLoader entries and PS1 rows have no image to read here.
            // Under guiLock with the row present, as menuCheckSelectedGameSupport.
            guiLock();
            item_list_t *support = NULL;
            base_game_info_t *g = NULL;
            const char *prefix = NULL;
            if (selected_item != NULL && selected_item->item != NULL && selected_item->item->current != NULL)
                support = static_cast<item_list_t *>(selected_item->item->userdata);
            if (support != NULL && menuSelectedRowView(support) != LIB_VIEW_PS1 && support->mode != HDD_MODE &&
                gsOf(support)->hasGame() && gsOf(support)->hasPrefix()) {
                g = (base_game_info_t *)gsOf(support)->game(support, selected_item->item->current->item.id);
                prefix = gsOf(support)->prefix(support);
            }
            if (support == NULL) {
                // no row: its list is being rebuilt
            } else if (g == NULL || prefix == NULL)
                guiShowRANotice(_l(gRAMode == RA_MODE_CADUCEUS ? _STR_CAD_USE_LIBRARY : _STR_XERA_USE_LIBRARY), NULL);
            else if (g->format != GAME_FORMAT_ISO && g->format != GAME_FORMAT_OLD_ISO)
                guiShowRANotice(_l(_STR_CAD_HASH_UNSUPPORTED), NULL);
            else {
                char path[256];
                const char *save = (support->flags & MODE_FLAG_READ_ONLY) ? "" : prefix; // no .ach write on a read-only device
                sbCreatePath(g, path, prefix, "/", 0);
                if (achievementsRequestImage(path, g->startup, save)) {
                    snprintf(achImagePath, sizeof(achImagePath), "%s", path);
                    snprintf(achImageStartup, sizeof(achImageStartup), "%s", g->startup);
                    snprintf(achImagePrefix, sizeof(achImagePrefix), "%s", save);
                    menuOpenAchievements("image");
                } else
                    guiShowRANotice(_l(_STR_RA_CHECK_RUNNING), NULL);
            }
            guiUnlock();
        } else if (menuID == GAME_RA_TEST) {
            sbTestPCLinkDeferred();
            guiShowRANotice(_l(_STR_RA_LOOKING_FOR_PC), NULL);
        } else
#endif
            if (menuID == GAME_COMPAT_SETTINGS) {
            guiGameShowCompatConfig(selected_item->item->current->item.id, static_cast<item_list_t *>(selected_item->item->userdata), itemConfig);
        } else if (menuID == GAME_CHEAT_SETTINGS) {
            if (usesRetroplore)
                guiMsgBox(_l(_STR_RETROPLORE_SETTING_UNAVAILABLE), 0, NULL);
            else
                guiGameShowCheatConfig(gameMenuCoreIsNeutrino());
        } else if (usesRetroplore &&
                   (menuID == GAME_GSM_SETTINGS || menuID == GAME_VMC_SETTINGS ||
#ifdef PADEMU
                    menuID == GAME_PADEMU_SETTINGS || menuID == GAME_PADMACRO_SETTINGS ||
#endif
                    menuID == GAME_OSD_LANGUAGE_SETTINGS)) {
            if (menuID == GAME_GSM_SETTINGS || menuID == GAME_VMC_SETTINGS)
                guiMsgBox(_l(_STR_RETROPLORE_SETTING_ARGS), 0, NULL);
            else
                guiMsgBox(_l(_STR_RETROPLORE_SETTING_UNAVAILABLE), 0, NULL);
        } else if (menuID == GAME_GSM_SETTINGS) {
            // Neutrino's video and GSM compatibility rows live in the Compatibility dialog.
            // Keep the OPL-specific GSM page for games using the OPL core.
            if (gameMenuCoreIsNeutrino())
                guiGameShowCompatConfig(selected_item->item->current->item.id, static_cast<item_list_t *>(selected_item->item->userdata), itemConfig);
            else
                guiGameShowGSConfig(0);
        } else if (menuID == GAME_VMC_SETTINGS) {
            guiGameShowVMCMenu(selected_item->item->current->item.id, static_cast<item_list_t *>(selected_item->item->userdata), itemConfig);
#ifdef PADEMU
        } else if (menuID == GAME_PADEMU_SETTINGS) {
            if (gameMenuCoreIsNeutrino())
                guiMsgBox(_l(_STR_NEUTRINO_SETTING_NA), 0, NULL);
            else
                guiGameShowPadEmuConfig(0);
        } else if (menuID == GAME_PADMACRO_SETTINGS) {
            if (gameMenuCoreIsNeutrino())
                guiMsgBox(_l(_STR_NEUTRINO_SETTING_NA), 0, NULL);
            else
                guiGameShowPadMacroConfig(0);
#endif
        } else if (menuID == GAME_OSD_LANGUAGE_SETTINGS) {
            if (gameMenuCoreIsNeutrino())
                guiMsgBox(_l(_STR_NEUTRINO_SETTING_NA), 0, NULL);
            else
                guiGameShowOSDLanguageConfig(0);
        } else if (menuID == GAME_SAVE_CHANGES) {
            if (itemConfig == NULL) {
                guiMsgBox(_l(_STR_ERROR_SAVING_SETTINGS), 0, NULL);
                return;
            }
            int changed = guiGameSaveConfig(itemConfig, static_cast<item_list_t *>(selected_item->item->userdata));
            if (changed < 0)
                return; // Denied lock removal must not write either configuration or report success.
            if (changed)
                configSetInt(itemConfig, CONFIG_ITEM_CONFIGSOURCE, CONFIG_SOURCE_USER);
            int okItem = menuSaveConfig();           // per-game CFG/<id>.cfg (itemConfig)
            int okGame = saveConfig(CONFIG_GAME, 0); // the global game config set
            // #245: claim "saved" only when BOTH writes actually persisted. This modal was
            // UNCONDITIONAL, so a failed write showed "Game settings saved" immediately followed
            // by the async "error writing settings!" toast -- the exact contradiction Andrew
            // reported. On failure the error toast already names the path and errno; don't also
            // lie that it saved.
            menuSetParentalLockCheckState(1);
            if (okItem && okGame)
                guiMsgBox(_l(_STR_GAME_SETTINGS_SAVED), 0, NULL);
            guiGameLoadConfig(selected_item->item->current->item.id, static_cast<item_list_t *>(selected_item->item->userdata), gameMenuLoadConfig(NULL));
        } else if (menuID == GAME_TEST_CHANGES) {
            guiGameTestSettings(selected_item->item->current->item.id, static_cast<item_list_t *>(selected_item->item->userdata), itemConfig);
        } else if (menuID == GAME_REMOVE_CHANGES) {
            if (guiGameShowRemoveSettings(itemConfig, configGetByType(CONFIG_GAME))) {
                menuSetParentalLockCheckState(1);
                guiGameLoadConfig(selected_item->item->current->item.id, static_cast<item_list_t *>(selected_item->item->userdata), gameMenuLoadConfig(NULL));
            }
        } else if (menuID == GAME_RENAME_GAME) {
            menuRenameGame(&gameMenu);
        } else if (menuID == GAME_DELETE_GAME) {
            menuDeleteGame(&gameMenu);
        } else if (menuID == GAME_HIDE_GAME) {
            menuHideGame(&gameMenu, gameMenuCurrent->item.text_id == _STR_HIDE_GAME); // what the menu offered
        }
        // so the exit press wont propagate twice
        readPads();
    }

    if (getKeyOn(KEY_START) || getKeyOn(gSelectButton == KEY_CIRCLE ? KEY_CROSS : KEY_CIRCLE)) {
        menuReleaseConfig(itemConfig);
        guiSwitchScreen(GUI_SCREEN_MAIN);
    }
}

void menuRenderAppMenu()
{
    // Optional themed settings background (use_settings_bg): guiDrawBGSettings draws it and
    // returns non-zero; 0 means the theme has none, so fall back to the plasma. dia.c already
    // did this for dialogs -- these three menu screens did not, so a theme that shipped a
    // settings background got it on its dialogs and the plasma on its menus.
    if (guiDrawBGSettings() == 0)
        guiDrawBGPlasma();
    guiDrawAmbientEffects();

    if (!appMenu) {
        guiSwitchScreen(GUI_SCREEN_MAIN);
        return;
    }

    // The IO thread clears the apps list when it rereads it (a device plugged in, SMB coming up, a refresh), so
    // the app this menu was opened for is gone. Go back to the list, as the game menu does when its device goes
    // away, instead of dereferencing NULL here. (YAOPL c6fc06f, Roman Kelesidis)
    if (selected_item == NULL || selected_item->item == NULL || selected_item->item->current == NULL) {
        guiSwitchScreen(GUI_SCREEN_MAIN);
        return;
    }

    // draw the animated menu
    if (!appMenuCurrent)
        appMenuCurrent = appMenu;

    submenu_list_t *it = appMenu;

    // calculate the number of items
    int count = 0;
    int sitem = 0;
    for (; it; count++, it = it->next) {
        if (it == appMenuCurrent)
            sitem = count;
    }

    int spacing = 25;
    int y = (gTheme->usedHeight >> 1) - (spacing * (count >> 1));
    int cp = 0; // current position

    // app title, scrolled when it is wider than the screen, like the game menu's
    fntRenderStringFit(gTheme->fonts[0], 320, 20, ALIGN_CENTER, 600, cfgTitleDisplayName((item_list_t *)selected_item->item->userdata, selected_item->item->current->item.id, submenuItemGetText(&selected_item->item->current->item)), gTheme->selTextColor, 1);

    // A PS1 row opens this smaller menu, not the PS2 VMC editor. Say why the missing PS2 control
    // is intentional without claiming that Ember and POPSTARTER store their cards identically.
    if (appMenu->item.id == APP_GLOBAL_PS_SETTINGS)
        fntRenderStringFit(gTheme->fonts[0], 320, 43, ALIGN_CENTER, 600,
                           _l(_STR_PS1_SAVE_GUIDANCE), gTheme->textColor, 0);

    setuiMenuPanel(y - spacing / 2 - 4, y + count * spacing - spacing / 2 + 4, y + sitem * spacing);
    for (it = appMenu; it; it = it->next, cp++) {
        // render, advance
        fntRenderString(gTheme->fonts[0], 320, y, ALIGN_CENTER, 0, 0, submenuItemGetText(&it->item), (cp == sitem) ? setuiLit() : setuiText());
        y += spacing;
    }

    // hints
    guiDrawSubMenuHints();
}

void menuHandleInputAppMenu()
{
    // Same guard as the render path: the app list can be reread between frames. The actions below take
    // their own copy of the row and check it again before they act on it (menuRowCopy).
    menu_row_t row;
    if (!appMenu || !menuRowCopy(&row)) {
        guiSwitchScreen(GUI_SCREEN_MAIN);
        return;
    }

    if (!appMenuCurrent)
        appMenuCurrent = appMenu;

    if (getKey(KEY_UP)) {
        sfxPlay(SFX_CURSOR);
        if (appMenuCurrent->prev)
            appMenuCurrent = appMenuCurrent->prev;
        else // rewind to the last item
            while (appMenuCurrent->next)
                appMenuCurrent = appMenuCurrent->next;
    }

    if (getKey(KEY_DOWN)) {
        sfxPlay(SFX_CURSOR);
        if (appMenuCurrent->next)
            appMenuCurrent = appMenuCurrent->next;
        else
            appMenuCurrent = appMenu;
    }

    if (getKeyOn(gSelectButton)) {
        // execute the item via looking at the id of it
        int menuID = appMenuCurrent->item.id;

        sfxPlay(SFX_CONFIRM);

        if (menuID == APP_RENAME) {
            menuRenameGame(&appMenu);
        } else if (menuID == APP_DELETE) {
            menuDeleteGame(&appMenu);
        } else if (menuID == APP_GLOBAL_PS_SETTINGS) {
            guiShowPsEmulationSettings();
        } else if (menuID == APP_EMBER_GAME_SETTINGS) {
            guiShowEmberGameSettings();
            menuReleaseConfig(itemConfig);
        } else if (menuID == APP_HIDE_GAME) {
            menuHideGame(&appMenu, appMenuCurrent->item.text_id == _STR_HIDE_GAME); // what the menu offered
#ifdef RETROACHIEVEMENTS
        } else if (menuID == GAME_RA_CHECK) {
            menuCheckSelectedGameSupport();
        } else if (menuID == GAME_RA_TEST) {
            sbTestPCLinkDeferred();
            guiShowRANotice(_l(_STR_RA_LOOKING_FOR_PC), NULL);
        } else if (menuID == GAME_RA_ACHIEVEMENTS) {
            menuOpenSelectedVcdAchievements();
#endif
        }
        // so the exit press wont propagate twice
        readPads();
    }

    if (getKeyOn(KEY_START) || getKeyOn(gSelectButton == KEY_CIRCLE ? KEY_CROSS : KEY_CIRCLE)) {
        guiSwitchScreen(GUI_SCREEN_MAIN);
    }
}
