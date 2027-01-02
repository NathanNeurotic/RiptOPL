#ifndef __MENUSYS_H
#define __MENUSYS_H

#include "include/config.h"
#include "include/dia.h"

// dia.h defines struct UIItem, but dia.h -> opl.h -> menusys.h is a real include CYCLE: when a .c
// includes dia.h FIRST, dia.h's guard is already set by the time menusys.h is re-entered, so the
// struct definition has not been reached yet and gameMenuLoadConfig's prototype below sees an
// incomplete type ("declared inside parameter list will not be visible outside"). Forward-declare
// it so the prototype refers to the SAME type either way.
struct UIItem;

/// a single submenu item
typedef struct submenu_item
{
    /// Icon used for rendering of this item
    int icon_id;

    /// item description
    char *text;

    /// item description in localized form (used if value is not negative)
    int text_id;

    /// item id (MUST BE VALID, we assert it is != -1 to optimize rendering)
    int id;

    int *cache_id;
    int *cache_uid;
    /// entries in cache_id/cache_uid, and the theme load (theme_t::artGeneration) they were made for
    int cache_count;
    unsigned int cache_gen;

    /// 1 when the item is marked as a favourite (a star is drawn next to it) -- checklist item 33
    int favourited;
    /// 1 when this row is a browsable folder, not a launchable game -- checklist item 34
    int isFolder;
    /// Sort Games: Last played -- 1 for the last game launched .. RECENT_MAX_ITEMS, 0 when not recent.
    /// Resolved on the I/O thread when the row is built, so the sort never reads recents.bin.
    int lastPlayed;
    /// The game menu's Hide Game entry: 0 none, 1 Hide Game, 2 Show Game Again. Resolved on the I/O thread
    /// when the row is built: the menu thread can neither read the source's rows (the worker rewrites them
    /// outside guiLock) nor hidden.txt (a device read would stop the frame).
    int hideState;
#ifdef RETROACHIEVEMENTS
    /// Watch-list presence, resolved on the I/O thread. The renderer never reads the badge cache
    /// (raBadgeRefresh frees and reallocates it); raText is the row's own display snapshot.
    int raBadged;
    char *raText; // owned "RA Name" / "Name [RA]"; text stays the source identity
#endif
} submenu_item_t;

typedef struct submenu_list
{
    struct submenu_item item;

    struct submenu_list *prev, *next;
} submenu_list_t;

typedef struct menu_hint_item
{
    int icon_id;
    int text_id;

    struct menu_hint_item *next;
} menu_hint_item_t;

/// a single menu item. Linked list impl (for the ease of rendering)
typedef struct menu_item
{
    /// Icon used for rendering of this item
    int icon_id;

    /// item description
    char *text;

    /// item description in localised form (used if value is not negative)
    int text_id;

    // Indicates if the menu item should be drawn or not.
    int visible;

    void *userdata;

    /// submenu, selection and page start (only used in static mode)
    /// submenu, selection, page start, and list tail (the coverflow wrap walks last<->first)
    struct submenu_list *submenu, *current, *pagestart, *last;

    short remindLast;

    /// the theme load (theme_t::artGeneration) this page was last filled for (menuRenderMain)
    unsigned int page_gen;

    void (*refresh)(struct menu_item *curMenu);

    void (*execCross)(struct menu_item *curMenu);

    void (*execTriangle)(struct menu_item *curMenu);

    void (*execCircle)(struct menu_item *curMenu);

    /// R3: toggle favourite on the current row (checklist item 33)
    void (*fav)(struct menu_item *curMenu);
    /// L3: toggle the device's VCD (PS1) view (checklist item 12; NULL until it lands)
    void (*toggleView)(struct menu_item *curMenu);

    void (*execSquare)(struct menu_item *curMenu);

    /// hint list
    struct menu_hint_item *hints;
} menu_item_t;

typedef struct menu_list
{
    struct menu_item *item;

    struct menu_list *prev, *next;
} menu_list_t;

void menuInit();
void menuEnd();
// True once the global menu list contains a registered device/mode tab; initSupport uses the FALSE
// case to spot "user enabled the FIRST tab from the start menu" (#254).
int menuHasRegisteredItems(void);
int menuHasVisibleItems(void);
menu_item_t *menuSelectedItem(void);
void menuReconcileSelectionAfterSourceRestore(menu_item_t *priorSelected, int enteredFromStartMenu);
// Whether a page's tab is shown: visible, and not a started device whose games the All Games list
// holds. Navigation and the tab bar use this; `visible` itself keeps its device-present meaning.
// Defined in src/gfx/themeelems.cpp so the tab bar can use it without reaching up a layer.
int menuItemShown(const struct menu_item *item);
void menuReinitMainMenu(void);
int menuMainInfoShareBackdrop(void);
struct _item_list_t;
void menuInitGameMenu(struct _item_list_t *support);
void menuInitAppMenu(void);
// Reuses the lightweight item-operation menu, but exposes Rename only. VCD/POPSTARTER entries
// must never enter the PS2 per-game configuration menu.
void menuInitVcdMenu(int isEmber, int readOnly); // isEmber: the row launches through Ember (adds Ember Game Settings);
                                                 // readOnly: the row is on a read-only server (no Rename or Ember settings)

void menuAppendItem(menu_item_t *item);

submenu_list_t *submenuAppendItem(submenu_list_t **submenu, int icon_id, char *text, int id, int text_id);
void submenuDestroy(submenu_list_t **submenu);
void submenuSort(submenu_list_t **submenu, int mode);

char *submenuItemGetText(submenu_item_t *it);
char *menuItemGetText(menu_item_t *it);
config_set_t *menuLoadConfig();
void menuReleaseConfig(config_set_t *expected);
// Transfer the current cached config to a modal launch; later list refreshes cannot free it.
config_set_t *menuTakeLaunchConfig(config_set_t *expected, item_list_t *list, int id);
void menuInvalidateConfig();
config_set_t *gameMenuLoadConfig(struct UIItem *ui);
int menuSaveConfig();
int menuSaveEmberGameSettings(config_set_t *configSet);
int menuSaveSettings(void);
void menuSaveSettingsAndRestart(void);
// Queue an async re-read of the current item's config WITH the #Size stat enabled. The scroll-path
// load skips that stat (see sbSetConfigStatSize); the info screen calls this so #Size still resolves.
void menuRequestInfoSize(void);
// Successful background PS1 serial resolution: refresh only the matching Info row.
void menuPs1IdResolved(const char *name, int kind, const char *id);

void menuRenderMain();
void menuQueueIdleTitle();
// The game launch animation: the selected game's cover in the middle of the screen with its name under it, `in`
// of the way in (0..1). Uses the title alone for an uncached cover and never requests a load. The name ends above `end`:
// a message below it moves the cover up, and makes it smaller once there is no more room above.
int menuRenderLaunchCover(float in, int end);
void menuRenderMenu();
// The Start menu's rows, for setuiSideMenu: their names, which ones begin a group, and the selected one.
int menuStartRows(const char **names, unsigned char *group, int max, int *sel);
// The Start menu is about to be shown (ScreenManager::switchTo): its panel slides in.
void menuStartOpening(void);
void menuNotifyLibViewStart(int mode);
void itemStepView(menu_item_t *curMenu, int dir); // menuitems.cpp
void menuRenderInfo();
void menuRenderGameMenu();
void menuRenderAppMenu();
void menuHandleInputMain();
int menuGridSidebarFocused(void); // the Grid's device sidebar has the pad (grid.cpp draws it open)
void menuHandleInputMenu();
void menuHandleInputInfo();
void menuHandleInputGameMenu();
void menuHandleInputAppMenu();
#ifdef RETROACHIEVEMENTS
// The RA achievement browser screen.
void menuRenderAchievements();
void menuHandleInputAchievements();
#endif

// Sets the selected item if it is found in the menu list
void menuSetSelectedItem(menu_item_t *item);

/** Keep each selected row visible after list geometry changes. Caller holds guiLock. */
void menuResetPageStarts(void);

/** Serialize menu_item_t::hints against the renderer.
 *
 * ⚠ EVERY toucher of a hint list must bracket itself with these -- readers included. The list is
 * rebuilt on the IO WORKER (moduleUpdateMenuInternal) while the GUI thread walks it every frame in
 * themes.c drawHintText(), twice per frame. Without this, a draw landing mid-rebuild follows a
 * freed ->next.
 *
 * These are CALLER-LOCKED on purpose: menuAddHint()/menuRemoveHints() do not lock internally,
 * because a rebuild is many calls that must be atomic as a whole and the semaphore is not
 * recursive. Do not nest them.
 *
 * Not guiLock(): that is held across rmEndFrame()'s vsync wait, so borrowing it here stalls the IO
 * worker for a whole frame on every device change. This lock is held only for the list work itself.
 */
void menuHintsLock(void);
void menuHintsUnlock(void);

// Call with menuHintsLock() held -- see above.
void menuAddHint(menu_item_t *menu, int text_id, int icon_id);
void menuRemoveHints(menu_item_t *menu);

int menuSetParentalLockCheckState(int enabled);
int menuCheckParentalLock(void);
int menuIsParentalLockPasswordSet(void);
int menuGameRequiresParentalLock(config_set_t *configSet);
int menuCheckGameParentalLock(config_set_t *configSet);

#endif
