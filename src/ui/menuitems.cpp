/*
  Copyright 2009, Volca
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.
*/

#include "include/settings.h"
#include "include/oplint.h"
#include "include/opl.h"
#include "include/ioman.h"
#include "include/launchdiag.h" // UDPBD hang-triage stage markers (gated on gLaunchDiag)
#include "include/gui.h"
#include "include/guigame.h"
#include "include/renderman.h"
#include "include/lang.h"
#include "include/themes.h"
#include "include/textures.h"
#include "include/artindex.h"
#include "include/pad.h"
#include "include/texcache.h"
#include "include/dia.h"
#include "include/dialogs.h"
#include "include/menusys.h"
#include "include/raii.h"
#include "include/system.h"
#include "include/debug.h"
#ifdef __OPLDIAG
#include "include/fntsys.h"
#include <delaythread.h>
#endif
#include "include/config.h"
#include "include/util.h"
#include "include/extern_irx.h"

#include "include/supportbase.h"
#include "include/bdmsupport.h"
#include "include/ethsupport.h"
#include "include/udpfssupport.h"
#include "include/httpsupport.h"
#include "include/hddsupport.h"
#include "include/appsupport.h"
#include "include/favsupport.h"
#include "include/folderbrowse.h" // folderDepth -- favourites suppression inside subfolders
#include "include/mmcesupport.h"  // mmceLoadModules() -- MMCE boot branch of resolveBootDirToMass
#include "include/tar.h"          // tarInvalidate -- re-arm the .tar probe on a settings apply
#include "include/vcdsupport.h"
#include "include/cuesupport.h" // cueIsCueEntry -- a PS1 row names its own core   // VCD display naming + POPSTARTER launch helpers
#include "include/libview.h"    // libViewActive / libListViewActive -- which list this page shows
#ifdef RETROACHIEVEMENTS
#include "include/rabadge.h" // RA: "tracked game" badge in the list
#include "include/achievements.h"
#endif

#include "include/cheatman.h"
#include "include/sound.h"
#include "include/xparam.h"
#include "include/gamesource.h"

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h> // fileXioDopen/fileXioIoctl2/fileXioDclose used by BDM autolaunch
#include <unistd.h>
#include <sys/stat.h> // mkdir() -- create mc?:/OPL before mirroring the settings-path redirect.
                      // Explicit rather than transitive on purpose: this tree builds WITHOUT -Wall,
                      // so an implicitly declared mkdir would compile silently and only go wrong at
                      // runtime. bdmsupport.c includes it for the same reason.
#ifdef PADEMU
#include <libds34bt.h>
#include <libds34usb.h>
#endif


// Per-source menu button handlers (select, refresh, view toggle, favourites, ...). Split out of opl.cpp.

static void itemInitSupport(item_list_t *support)
{
    gsOf(support)->init(support);
    moduleUpdateMenuInternal((opl_io_module_t *)support->owner, 0, 0);

    // A support that was just started has no populated submenu yet, so always build it once now.
    // Automatic Refresh controls later periodic rescans; it must never suppress this first list
    // population and leave a Manual source enabled-but-empty until a background cadence happens.
    ioPutRequest(IO_MENU_UPDATE_DEFFERED, &support->mode);
}

static int itemFavKind(item_list_t *support, int id, const char *text);

// Put the game about to launch at the front of recents.bin. Only when something reads it: the
// Favourites Recent stop or Sort Games: Last played. Otherwise a launch writes nothing new.
static void itemRecordRecent(item_list_t *support, submenu_item_t *it)
{
    if (!gFAVStartMode && !gAllGames && gAutosort != AUTOSORT_LAST_PLAYED)
        return;
    if (support->mode == FAV_MODE) {
        const fav_rec_t *fav = gFavSupport.entry(it->id); // the game itself, not its Favourites row
        if (fav != NULL)
            recentRecord(fav->mode, fav->id, fav->icon_id, fav->text_id, fav->text, fav->kind);
        return;
    }
    int kind = itemFavKind(support, it->id, it->text);
    int sourceId = libListSourceId(support, it->id);
    if (kind >= 0 && sourceId >= 0)
        recentRecord(support->mode, sourceId, it->icon_id, it->text_id, it->text, kind);
}

static void itemExecSelect(struct menu_item *curMenu)
{
#ifdef RETROACHIEVEMENTS
    if (achievementsBusy()) { // a browser page still owns the network and the share
        guiShowRANotice(_l(_STR_RA_CHECK_RUNNING), NULL);
        return;
    }
#endif
    item_list_t *support = static_cast<item_list_t *>(curMenu->userdata);
    sfxPlay(SFX_CONFIRM);
    // That confirm just armed a rumble pulse, and everything below blocks the GUI thread without
    // polling readPads() -- config load, GameID hold, the whole itemLaunch chain. The IOP LATCHES
    // the actuator, so without this the motor buzzes through the entire loading screen. GUI-thread
    // call site, which is the only kind pad.c allows.
    padRumbleFlush();

    if (support) {
        if (support->enabled) {
            if (curMenu->current) {
                // Folder browsing: a folder row DESCENDS (rescan one level deeper) instead of
                // launching. folderDescend marks the mode dirty; the deferred update rebuilds the list.
                if (curMenu->current->item.isFolder) {
                    if (folderDescend(support->mode, curMenu->current->item.text))
                        ioPutRequest(IO_MENU_UPDATE_DEFFERED, &support->mode);
                    return;
                }
                config_set_t *configSet = menuLoadConfig();
                if (configSet == NULL)
                    return;
                auto releaseConfig = raii::scopeExit([configSet] {
                    menuReleaseConfig(configSet);
                });
                guiLock();
                if (curMenu->current == NULL) {
                    guiUnlock();
                    return; // a deferred source refresh replaced the row while config IO was pending
                }
                int launchId = curMenu->current->item.id;
                char gameIdStartup[APP_STARTUP_MAX + 1] = {0};
                char launchIdentity[APP_STARTUP_MAX + 1] = {0};
                char *startup = !curMenu->current->item.isFolder ? gsOf(support)->startup(support, launchId) : NULL;
                if (startup != NULL) {
                    if ((unsigned int)snprintf(launchIdentity, sizeof(launchIdentity), "%s", startup) >= sizeof(launchIdentity)) {
                        guiUnlock();
                        return;
                    }
                    snprintf(gameIdStartup, sizeof(gameIdStartup), "%s", startup);
                }
                guiUnlock();
                if (menuCheckGameParentalLock(configSet) != 0)
                    return;
                if (gameIdStartup[0] != '\0') {
                    guiLock();
                    startup = curMenu->current != NULL && !curMenu->current->item.isFolder ? gsOf(support)->startup(support, curMenu->current->item.id) : NULL;
                    int sameGame = startup != NULL && strcmp(startup, gameIdStartup) == 0;
                    if (sameGame)
                        launchId = curMenu->current->item.id;
                    guiUnlock();
                    if (!sameGame)
                        return;
                }
                int ownsConfig = 0;
                if (gAutoCreateVmc) {
                    configSet = menuTakeLaunchConfig(configSet, support, launchId);
                    if (configSet == NULL)
                        return;
                    releaseConfig.dismiss();
                    ownsConfig = 1;
                    if (!guiGameAutoCreateVmc(support, launchId, configSet)) {
                        configFree(configSet);
                        return;
                    }
                    menuInvalidateConfig();
                }
                // Check row validity before playing the launch transition.
                if (!support->enabled || curMenu->userdata != support || curMenu->current == NULL ||
                    curMenu->current->item.id != launchId) {
                    if (ownsConfig)
                        configFree(configSet);
                    return;
                }
                startup = gsOf(support)->startup(support, launchId);
                if (startup == NULL || strcmp(startup, launchIdentity) != 0) {
                    if (ownsConfig)
                        configFree(configSet);
                    return;
                }
                // Keep queued covers off the device during preparation. A cancelled
                // launch or a changed row must immediately let the menu load art again.
                cacheHoldArtStarts();
                auto restoreLaunch = raii::scopeExit([] {
                    guiMarkLaunchTransitionPlayed(0);
                    cacheResumeArtStarts();
                });
                if (cacheRequestIsSIO2(support, gameIdStartup) && !cacheAbortMmceImageLoadsTimed(500)) {
                    guiWarning(_l(_STR_ERR_FILE_INVALID), 8);
                    if (ownsConfig)
                        configFree(configSet);
                    return;
                }
                guiPlayLaunchTransition();
                // Flash the GameID barcode (Pixel FX/RetroGEM HDMI auto-profile) before handoff. Use
                // the stack copy: the hold renders/unlocks for many frames while source lists may refresh.
                guiShowGameID(gameIdStartup);
                // Modal progress/GameID screens yield to source refreshes. A numeric ID alone
                // can now name another row; refuse that handoff while still in the menu.
                if (!support->enabled || curMenu->userdata != support || curMenu->current == NULL ||
                    curMenu->current->item.id != launchId) {
                    if (ownsConfig)
                        configFree(configSet);
                    return;
                }
                startup = gsOf(support)->startup(support, launchId);
                if (startup == NULL || strcmp(startup, launchIdentity) != 0) {
                    if (ownsConfig)
                        configFree(configSet);
                    return;
                }
                guiMarkLaunchTransitionPlayed(1);
                itemRecordRecent(support, &curMenu->current->item);
                gsOf(support)->launch(support, launchId, configSet);
                if (ownsConfig)
                    configFree(configSet); // successful handoff never returns
            }
        } else {
            // If we're trying to enable BDM support we need to enable it for all BDM menu slots.
            if (support->mode == BDM_MODE) {
                // Initialize support for all bdm modules.
                for (int i = BDM_MODE; i <= BDM_MODE_LAST; i++) {
                    opl_io_module_t *mod = &(*oplGetModule(i));
                    itemInitSupport(mod->support);
                }
            } else if (isMmceMode(support->mode)) {
                // mmceman startup takes the global module-loader semaphore and its driver start
                // takes the shared SIO2 lock. Never make the GUI wait for either one while a Manual
                // MMCE page is being entered.
                if (mmceQueueManualInit(support) != IO_OK) {
                    LOG("MMCESUPPORT: could not queue Manual initialization for mode %d\n", support->mode);
                    return;
                }
                moduleUpdateMenuInternal((opl_io_module_t *)support->owner, 0, 0);
                // The menu keeps running, so Select can be pressed again before the worker gets here.
                // Each list update asks both cards; one that is still waiting covers every press.
                ioPutRequestUnlessWaiting(IO_MENU_UPDATE_DEFFERED, &support->mode);
            } else {
                // Normal initialization.
                itemInitSupport(support);
            }
        }
    } else
        guiMsgBox("NULL Support object. Please report", 0, NULL);
}

void itemExecRefresh(struct menu_item *curMenu)
{
    item_list_t *support = static_cast<item_list_t *>(curMenu->userdata);

    if (support && support->enabled) {
        // Explicit Refresh is a request to look again at artwork too: reopen cached misses and directory
        // listings (newly added art). Automatic list rebuilds never do this, so they keep their caches.
        artIndexInvalidate();
        cacheInvalidateFailMemo();
        bgmInvalidateDefault(); // per-game music found missing is asked for again too (bgm.cpp sMissHash)
        bgmRefreshFocus();      // ...including the highlighted game's, without moving off it
        // ...and for artwork removed or replaced since it was loaded: drop the loaded pictures, so each is read
        // again or shows as missing (a removed cover stayed until the console restarted).
        cacheDropLoadedArt();
        ps1CacheForceRefresh(support->mode);
        // FAV has no device to rescan: loadFavourites() re-reads favourites.bin and schedules its
        // own rebuild. HDD's VCD view is intentionally cached across ordinary L3 flips, so an
        // explicit user Refresh must invalidate that cache before posting the deferred update.
        if (support->mode == FAV_MODE) {
            loadFavourites();
        } else if (support->mode == ETH_MODE) {
            // A server restart can leave startup marked successful with a stale TCP session.
            // Probe on the IO worker and preserve healthy ART/BGM handles; reconnect only on failure.
            ethRequestCheckedRefresh();
        } else {
            if (support->mode == HDD_MODE &&
                (libListViewActive(support) == LIB_VIEW_PS1 || libListViewActive(support) == LIB_VIEW_MIXED))
                hddVcdInvalidateCache();
            if (support->mode == HDD_MODE && libListViewActive(support) != LIB_VIEW_PS1)
                hddRequestHdlRescan(); // an L3 flip reuses the PS2 list; only a PS2/Mixed Refresh rescans it
            // Explicit Refresh must bypass per-device scan caches. This also ensures a Mixed list
            // refreshes both of its backing stores instead of merely rebuilding the same rows.
            libViewMarkDirty(support->mode);
            ioPutRequest(IO_MENU_UPDATE_DEFFERED, &support->mode);
        }
        sfxPlay(SFX_CONFIRM);
    }
}

// L3: stage the page's next list and let the deferred worker commit it only after clearing the old
// submenu. Until that clear, callbacks and rendering must continue resolving the visible row ids
// through the old view; otherwise a valid row 0 from one list can silently become row 0 of another.
void itemExecToggleView(struct menu_item *curMenu)
{
    item_list_t *support = static_cast<item_list_t *>(curMenu->userdata);
    if (!support || !libViewRingUsable(support->mode) || libViewPending(support->mode))
        return;

    // Queue before changing any view state. The IO worker is deliberately lower priority than this
    // GUI thread, so it cannot inspect the request until this handler has staged its target. If the
    // queue rejects the request, the visible view and its rows remain completely untouched.
    if (ioPutRequest(IO_MENU_UPDATE_DEFFERED, &support->mode) != IO_OK)
        return;

    // Folder browsing: the VCD/POPS list has no folder tree, so drop any ISO-view subfolder position
    // back to root on a view toggle (the deferred rebuild below restores the plain device title).
    folderReset(support->mode);
    if (!libViewStageAdvance(support->mode))
        return;

    // libViewStageAdvance already marks this page dirty, including at the device root.
    // Do not mark it as an explicit refresh: a completed source may reuse its PS1 rows.

    // Every cover already queued belongs to the view being discarded, and none of them will be
    // cancelled on their own: the loader's per-row cancellation keys on a row having scrolled away,
    // and here nothing scrolls -- the old rows keep being drawn until the rebuild below lands, so
    // their stamps stay fresh. They are FIFO ahead of that rebuild and art shares the single ioman
    // worker with it, so without this the device has to serve every cover of the OLD list before the
    // NEW one can even be built. That is why the page took so long to become correct.
    cacheDropQueuedArt();

    sfxPlay(SFX_CONFIRM);

    // Favorites has five stops (PS2 -> PS1 -> ELF -> All -> Recent), so the toast names the
    // one you landed on rather than reading as an on/off flag.
    {
        int view = libViewPendingTarget(support->mode);
        int msg;
        if (support->mode == FAV_MODE && gAllGames)
            msg = (view == LIB_VIEW_ISO) ? _STR_VCD_OFF : (view == LIB_VIEW_PS1) ? _STR_VCD_ON :
                                                      (view == LIB_VIEW_ELF)     ? _STR_VIEW_APPS :
                                                      (view == LIB_VIEW_FAVS)    ? _STR_VIEW_FAVORITES :
                                                      (view == LIB_VIEW_RECENT)  ? _STR_VIEW_RECENT :
                                                                                   _STR_VIEW_ALL_GAMES;
        else if (support->mode == FAV_MODE)
            msg = (view == LIB_VIEW_PS1) ? _STR_VIEW_PS1 : (view == LIB_VIEW_ELF) ? _STR_VIEW_ELF :
                                                       (view == LIB_VIEW_ALL)     ? _STR_VIEW_ALL :
                                                       (view == LIB_VIEW_RECENT)  ? _STR_VIEW_RECENT :
                                                                                    _STR_VIEW_PS2;
        else if (support->mode == APP_MODE)
            msg = view == LIB_VIEW_PS1_ELF ? _STR_VIEW_PS1_ELF : _STR_VIEW_APPS;
        else if (view == LIB_VIEW_MIXED)
            msg = _STR_VIEW_MIXED;
        else
            msg = (view == LIB_VIEW_PS1) ? _STR_VCD_ON : _STR_VCD_OFF;
        guiShowToast(_l(msg), L3_ICON);
    }
}

// Folder browsing: the cancel button (whichever of Cross/Circle is not Select) ascends a level.
static void itemFolderAscend(struct menu_item *curMenu)
{
    item_list_t *support = curMenu ? static_cast<item_list_t *>(curMenu->userdata) : NULL;
    if (support == NULL || folderDepth(support->mode) == 0)
        return;
    if (folderAscend(support->mode)) {
        sfxPlay(SFX_CANCEL);
        ioPutRequest(IO_MENU_UPDATE_DEFFERED, &support->mode);
    }
}

void itemExecCross(struct menu_item *curMenu)
{
    if (gSelectButton == KEY_CROSS)
        itemExecSelect(curMenu);
    else
        itemFolderAscend(curMenu); // Cross is the cancel button here -> ascend a folder level
}

void itemExecCircle(struct menu_item *curMenu)
{
    if (gSelectButton == KEY_CIRCLE)
        itemExecSelect(curMenu);
    else
        itemFolderAscend(curMenu); // Circle is the cancel button here -> ascend a folder level
}

void itemExecSquare(struct menu_item *curMenu)
{
    // Folder browsing: a folder row has no info screen (#Size/#DiscType would stat a directory).
    if (curMenu->current && curMenu->current->item.isFolder)
        return;
    if (curMenu->current && gTheme->infoElems.first) {
        // Drop any stale in-flight cover from an earlier selection before Info artwork queues.
        cacheAbortStaleFocusArt();
        // #Size is skipped while scrolling so the badges paint instantly; resolve it now (async).
        // menuRequestInfoSize decides which rows need it (and is re-run on every info-page move).
        // PS1 rows are measured under their PS1 root and cached, so a revisit costs no IO.
        menuRequestInfoSize();
        guiSwitchScreen(GUI_SCREEN_INFO);
    }
}

// Which favourite kind is the row at `id` on this page? The SHELF comes from the page (APPS rows
// are ELF favourites, a PS1 page's rows are PS1 favourites), but for PS1 the CORE comes from the
// ROW -- both cores share that one list, so asking the page which core to record would file every
// Ember title as a POPSTARTER one and it would then launch through the wrong core.
// `text` is the row as DRAWN. Comparing the looked-up row's name against it is a final identity
// check across asynchronous source refreshes: they agree only when the row on screen is the row we
// resolved. Returns -1 when they disagree, and the caller declines the action rather than writing a
// record that names one game and launches another.
static int itemFavKind(item_list_t *support, int id, const char *text)
{
    const base_game_info_t *game;
    int rowView;

    if (support == NULL)
        return FAV_KIND_ISO;
    if (support->mode == APP_MODE)
        return FAV_KIND_ELF;
    rowView = libListRowView(support, id);
    if (rowView != LIB_VIEW_PS1)
        return FAV_KIND_ISO;

    // A PS1 page holds both cores, so the CORE comes from the row. Without itemGet there is nothing
    // to read it from; POPSTARTER is the right assumption, being what every pre-Ember library is.
    if (!gsOf(support)->hasGame() || text == NULL)
        return FAV_KIND_VCD;

    game = (const base_game_info_t *)gsOf(support)->game(support, id);
    if (game == NULL)
        return -1;
    // Split-store guards hand back a static EMPTY entry for an id the list cannot honour; its name is
    // "", which no drawn row has, so the mismatch below catches that case too.
    if (strcmp(game->name, text) != 0)
        return -1;

    return cueIsCueEntry(game) ? FAV_KIND_CUE : FAV_KIND_VCD;
}

// R3: toggle the current row's favourite star (checklist item 33). On the Favourites tab
// itself R3 removes; on any source list it adds/removes by (mode, id, text).
void itemExecFav(struct menu_item *curMenu)
{
    if (!gFAVStartMode && !gAllGames) // Favourites and All Games both off -> R3 is a no-op (no hidden writes)
        return;

    if (!curMenu->current)
        return;

    item_list_t *support = static_cast<item_list_t *>(curMenu->userdata);
    if (!support)
        return;

    submenu_item_t *it = &curMenu->current->item;

    // Folder browsing: on a source list a folder row is not favouritable, and a game favourited
    // from INSIDE a subfolder would resolve by index against the wrong (root) view later --
    // suppress both. Root favourites are unchanged; the FAV tab's own removals are unaffected.
    if (support->mode != FAV_MODE && (it->isFolder || folderDepth(support->mode) > 0))
        return;

    if (support->mode == FAV_MODE && favListsAllGames()) {
        // All Games: R3 stars or unstars the row as a favourite, as it does on a device page.
        int starred = favToggleByIndex(it->id);
        if (starred < 0) {
            guiShowToast(_l(it->favourited ? _STR_FAV_REMOVE_FAILED : _STR_FAV_SAVE_FAILED));
            return;
        }
        it->favourited = starred;
        guiShowToast(_l(starred ? _STR_FAV_SAVED : _STR_FAV_REMOVED));
        sfxPlay(SFX_CONFIRM);
        return; // the stars live in this list; nothing else to rebuild
    } else if (support->mode == FAV_MODE && libViewActive(FAV_MODE) == LIB_VIEW_RECENT) {
        // A Recent row is not a favourite, so R3 stars it instead of removing anything.
        const fav_rec_t *fav = gFavSupport.entry(it->id);
        if (fav == NULL)
            return;
        guiShowToast(_l(_STR_FAV_SAVING));
        if (!addFavouriteItem(fav->mode, fav->id, fav->icon_id, fav->text_id, fav->text, fav->kind)) {
            guiShowToast(_l(_STR_FAV_SAVE_FAILED));
            return;
        }
        guiShowToast(_l(_STR_FAV_SAVED));
    } else if (support->mode == FAV_MODE) {
        if (!favRemoveByIndex(it->id)) {
            guiShowToast(_l(_STR_FAV_REMOVE_FAILED));
            return;
        }
        guiShowToast(_l(_STR_FAV_REMOVED));
    } else {
        int kind = itemFavKind(support, it->id, it->text);
        int sourceId = libListSourceId(support, it->id);
        // Mid-rebuild: the row on screen is not the row the backing list would give us. Storing it
        // now would file the favourite under the wrong core, or under a name that is about to move.
        // Do nothing and let the user press R3 again once the list has settled -- the star is not
        // touched either, so nothing on screen lies about what was saved.
        if (kind < 0 || sourceId < 0)
            return;
        // Only store a favourite this device can actually resolve and launch later. A PS1 record
        // whose source has no hook for that core would be a permanently-hidden, unlaunchable entry.
        if (kind == FAV_KIND_VCD && !gsOf(support)->hasLaunchVcd())
            return;
        if (kind == FAV_KIND_CUE && !gsOf(support)->hasLaunchCue())
            return;
        if (it->favourited) {
            if (!removeFavouriteByIdAndText(support->mode, sourceId, it->text, kind)) {
                guiShowToast(_l(_STR_FAV_REMOVE_FAILED));
                return;
            }
            it->favourited = 0;
            guiShowToast(_l(_STR_FAV_REMOVED));
        } else {
            guiShowToast(_l(_STR_FAV_SAVING));
            if (!addFavouriteItem(support->mode, sourceId, it->icon_id, it->text_id, it->text, kind)) {
                guiShowToast(_l(_STR_FAV_SAVE_FAILED));
                return;
            }
            it->favourited = 1;
            guiShowToast(_l(_STR_FAV_SAVED));
        }
    }

    sfxPlay(SFX_CONFIRM);
    ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&loadFavourites));
}

// Triangle acts on the highlighted row, and queued list work (a sort, a rebuild) can replace that row
// whenever deferred ops run: here, and in the frames a parental-lock prompt or a config read runs. Drain
// the queue first, then remember which row was asked for; after each step that may run frames or I/O,
// drain again and go on only if the same row (id and name) is still the one highlighted.
// The name is copied whole (no fixed cap): itemFavKind compares it with the full stored name.
struct triangle_row_t
{
    int id;
    char *text;
    triangle_row_t()
        : id(-1)
        , text(NULL)
    {
    }
    ~triangle_row_t() { free(text); }
    triangle_row_t(const triangle_row_t &) = delete;
    triangle_row_t &operator=(const triangle_row_t &) = delete;
};

static bool itemTriangleTakeRow(struct menu_item *curMenu, triangle_row_t *row)
{
    guiLock();
    guiExecDeferredOps();
    bool ok = curMenu->current != NULL && !curMenu->current->item.isFolder;
    if (ok) {
        free(row->text);
        row->id = curMenu->current->item.id;
        row->text = strdup(curMenu->current->item.text != NULL ? curMenu->current->item.text : "");
        ok = row->text != NULL;
    }
    guiUnlock();
    return ok;
}

static bool itemTriangleSameRow(struct menu_item *curMenu, const triangle_row_t *row)
{
    guiLock();
    guiExecDeferredOps();
    const bool same = curMenu->current != NULL && !curMenu->current->item.isFolder && curMenu->current->item.id == row->id &&
                      strcmp(curMenu->current->item.text != NULL ? curMenu->current->item.text : "", row->text) == 0;
    guiUnlock();
    return same;
}

void itemExecTriangle(struct menu_item *curMenu)
{
    triangle_row_t row;

    // Folder browsing: a folder row has no per-game settings menu.
    if (!itemTriangleTakeRow(curMenu, &row))
        return;

    item_list_t *support = static_cast<item_list_t *>(curMenu->userdata);

    if (support) {
        // A VCD is a POPSTARTER title, not a PS2-loader title. Route before the generic per-game
        // settings branch: that branch loads/creates CFG state and exposes controls that can never
        // affect a POPSTARTER handoff. libListViewActive also covers a forced-VCD Favourites proxy.
        if (libListRowView(support, row.id) == LIB_VIEW_PS1) { // the row taken above, not whatever is highlighted now
            if (menuCheckParentalLock() == 0 && itemTriangleSameRow(curMenu, &row)) {
                // The row names its core: a favourite by its stored kind, a device row by its extension.
                guiLock();
                int kind = (support->mode == FAV_MODE) ? favGetItemKind(row.id) :
                                                         itemFavKind(support, row.id, row.text);
                int sourceMode = (support->mode == FAV_MODE) ? favGetItemSourceMode(row.id) : support->mode;
                guiUnlock();
                menuInitVcdMenu(kind == FAV_KIND_CUE, bdmModeIsReadOnly(sourceMode) || (sourceMode == ETH_MODE && ethIsReadOnly()));
                guiSwitchScreen(GUI_SCREEN_APP_MENU);
            }
            return;
        }

        unsigned char flags = (support->mode == FAV_MODE) ? favGetFlags(support) : support->flags;

        if (!(flags & MODE_FLAG_NO_COMPAT)) {
            if (menuCheckParentalLock() == 0 && itemTriangleSameRow(curMenu, &row)) {
                // No config (allocation failed): stay on the list rather than open a menu of stale values.
                config_set_t *configSet = gameMenuLoadConfig(NULL);
                if (configSet == NULL)
                    return;
                // The read ran frames: the config is this row's only if this row is still the one shown.
                if (!itemTriangleSameRow(curMenu, &row)) {
                    menuReleaseConfig(configSet);
                    return;
                }
                menuInitGameMenu(support);
                guiSwitchScreen(GUI_SCREEN_GAME_MENU);
                guiGameLoadConfig(row.id, support, configSet);
            }
        } else {
            // The app menu has only Rename and Delete, which a read-only server would drop
            if (menuCheckParentalLock() == 0 && itemTriangleSameRow(curMenu, &row) && gEnableWrite &&
                !(support->mode == APP_MODE && appIsReadOnly(support, row.id))) {
                menuInitAppMenu();
                guiSwitchScreen(GUI_SCREEN_APP_MENU);
            }
        }
    } else
        guiMsgBox("NULL Support object. Please report", 0, NULL);
}
