// Services the application provides to the layers below it.
//
// Support backends (bdm, hdd, eth, app, mmce, udpfs, http, ...) and the modules under them used to call straight
// into opl.cpp (deinit, saveConfig, error messages), gui.cpp (message boxes, boot status) and libview.cpp. That made
// 43 of 55 modules one dependency cycle. They now talk to these three small interfaces instead; src/host.cpp is the
// only place that knows the concrete implementations (it forwards to the existing functions), and tests substitute
// their own.
//
//     host::ui().warning(_l(_STR_FOO), 6);
//     host::app().saveConfig(CONFIG_OPL, 0);
//     if (host::library().viewActive(mode)) ...
//
// C++ only. The accessors return references to objects with static storage and trivial construction, so they are
// usable at any point after load (including before main touches anything).
#ifndef HOST_H
#define HOST_H

#include <tamtypes.h>
#include "include/config.h"

typedef struct _item_list_t item_list_t;
struct UIItem;
struct cue_disc_list;
struct EECoreConfig_t;

// Dialogs, notices and boot status on the user-facing side.
class UiServices
{
public:
    virtual ~UiServices() = default;
    virtual int msgBox(const char *text, int addAccept, struct UIItem *ui) = 0;
    virtual void missingFile(const char *message, const char *path) = 0;
    virtual void missingFileId(int strId, const char *path) = 0;
    virtual void warning(const char *text, int count) = 0;
    // Same, for a translatable string id (the UI layer owns the language tables).
    virtual void warningId(int strId, int count) = 0;
    virtual void raNotice(const char *line1, const char *line2) = 0;
    virtual void bootStatusSticky(const char *label) = 0;
    virtual void bootStatusStickyCopy(const char *label) = 0;
    virtual void renderTextScreen(const char *message) = 0;
    // A long job's text with its percentage and the button that stops it. False once the player has pressed that.
    virtual bool progressId(int strId, unsigned int percent) = 0;
    virtual void manageCheats(config_set_t *configSet) = 0;
    // A resolved PS1 serial may update the selected Info row; no device I/O in this notification.
    virtual void ps1IdResolved(const char *name, int kind, const char *id) = 0;
    virtual int showVcdUsbMode() = 0;
    // Ember starting disc from a discs.txt list: its index, or -1 for Back.
    virtual int pickEmberDisc(const char *folder, const struct cue_disc_list *list) = 0;
    virtual int promptRebootIop() = 0;
    // 1 while the menu can answer a question (0 during autolaunch, before the GUI exists).
    virtual int active() = 0;
    // Ask a yes/no question: the string, then (unless NULL) a blank line and detail. 1 = Accept.
    virtual int confirmId(int strId, const char *detail) = 0;
    // The GUI-wide lock (no-op before the GUI exists).
    // The animated plasma behind the menu (a theme can ask for it as its background).
    virtual void drawBackgroundPlasma() = 0;
    // The procedural ambient layer a theme draws over its backdrop, below foreground elements.
    virtual void drawAmbientEffects() = 0;
    // A short message at the bottom of the screen for a few seconds (the theme loader's User Wallpaper notices).
    virtual void toastId(int strId) = 0;
    virtual void lock() = 0;
    virtual void unlock() = 0;
};

// Application lifecycle, persistence, error reporting and menu refresh.
class AppServices
{
public:
    virtual ~AppServices() = default;
    virtual void deinit(int exception, int modeSelected) = 0;
    virtual void deinitTerminal(int exception, int modeSelected) = 0;
    virtual void deinitEx(int exception, int modeSelected, int modeSelected2) = 0;
    virtual void miniDeinit(config_set_t *configSet) = 0;
    virtual int saveConfig(int types, int showUI) = 0;
    virtual void applyConfig(int themeID, int langID, int skipDeviceRefresh) = 0;
    virtual void initSupport(item_list_t *itemList, int mode, int forceReinit) = 0;
    virtual void moduleUpdateMenu(int mode, int themeChanged, int langChanged) = 0;
    virtual void bootPageArrived(int mode) = 0; // a massN: page became visible (oplBootPageArrived)
    virtual int pathToMode(const char *path) = 0;
    virtual item_list_t *page(int mode) = 0; // the device page registered for this mode; NULL if its start mode was never Manual or Auto

    virtual void setError(int strId, int error) = 0;
    virtual void appendError(int strId, int error) = 0;
    virtual void setErrorDetail(int strId, int error, const char *detail) = 0;
    virtual void setErrorPath(int strId, const char *path, int error) = 0;
    virtual void clearErrorIf(int strId) = 0;

    // Legacy "apps" discovery owned by the application.
    virtual config_set_t *legacyAppsConfig() = 0;
    virtual config_set_t *legacyAppsInfo(char *name) = 0;
    virtual int scanApps(int (*callback)(const char *path, config_set_t *appConfig, void *arg), void *arg) = 0;
    virtual int shouldAppsUpdate() = 0;
};

// Which game-library page/view is showing, and the dirty flags that make a page rescan.
class LibraryServices
{
public:
    virtual ~LibraryServices() = default;
    virtual int listViewActive(const item_list_t *itemList) = 0;
    virtual int viewActive(int mode) = 0;
    virtual int consumeDirty(int mode) = 0;
    virtual void markDirty(int mode) = 0;
    virtual int viewPending(int mode) = 0;
    virtual int viewCanReusePending(int mode) = 0;
    virtual int listRowView(item_list_t *itemList, int id) = 0;
    virtual int listSourceId(item_list_t *itemList, int id) = 0;
    // Borrowed presentation text; caller holds the GUI frame lock. Never reads CFG files.
    virtual const char *listDisplayName(item_list_t *itemList, int id, const char *text) = 0;
    virtual void bdmAttach(int mode, int bdmType) = 0;
};

// What optional features (cheats, GSM, RetroAchievements) contribute to a game launch. system.cpp builds the ee_core
// configuration but must not know those feature modules.
class LaunchServices
{
public:
    virtual ~LaunchServices() = default;
    // Fill the feature-derived fields of the ee_core config: cheat list, PS2RD image, RetroAchievements watch
    // list/buffers, GSM. discMode launches carry none of cheats/image/GSM.
    virtual void fillCoreConfig(struct EECoreConfig_t *config, bool discMode, void *raWorkArea, unsigned int raWorkBytes) = 0;
    // ee_core's RA work area for the list loaded now, placed at 'at' in module storage.
    // Non-zero cardLimit caps optional experimental-card reservation (e.g. IGROVL_BASE) so cards
    // fall back to the pulse rather than crowding out the in-game menu overlay.
    virtual unsigned int raWorkBytes(const void *at, unsigned int cardLimit = 0) = 0;
    // Entries in the loaded RetroAchievements watch list (0 outside that flavour or for an untracked game).
    virtual int raWatchCount() = 0;
    // xeRAbora 2.5.0 hardcore: once GameID and every launch field are set, append the mods and the build's proof
    // behind the image hash in config->raHost (nothing without a key or a hash, or outside RetroAchievements builds).
    virtual void raHardcoreProof(struct EECoreConfig_t *config) = 0;
    // The in-game menu's CHEATS page (ee_core igrcheats.h): with the menu and the game's cheats on, every cheat of
    // the file is packed at 'at' (room bytes); returns the bytes used (0: none). fillCoreConfig then hands it to
    // ee_core. Always 0 in builds without IGR_MENU.
    virtual unsigned int igrCheatsPlace(void *at, unsigned int room) = 0;
    // Packed per-ELF .pnach boot/both patch blob: copies into 'at' (up to room bytes) and returns
    // bytes used (0: none). fillCoreConfig hands the placed pointer to ee_core.
    virtual unsigned int pnachBlobPlace(void *at, unsigned int room) = 0;
    // The menu's ACHIEVEMENTS page: what the launch read from RA/<file>.ach, packed for the menu (supportbase
    // sbGetRaHunt); NULL when there was none for this file. Always NULL outside RetroAchievements builds.
    virtual const unsigned char *igrRaHunt(const char *file, int *count, int *bytes, int *total, int *unlocked) = 0;
    virtual bool discCheckBusy() = 0;
    // A disc launched without per-launch PADEMU settings uses the user's saved global ones (conf_game.cfg), never
    // the runtime globals. Returns whether PADEMU is enabled there; always false in builds without PADEMU.
    virtual bool discPadEmuDefaults(unsigned int &pad, unsigned int &macros) = 0;
    // Before a PADEMU disc goes through the EE core: the IGR USB drivers fetched while mc0: is still the boot card,
    // and no RetroAchievements watch list left from an earlier game (a plain disc launch carries none).
    virtual void discCorePrepare() = 0;
};

namespace host
{
UiServices &ui();
AppServices &app();
LaunchServices &launch();
LibraryServices &library();
} // namespace host

#endif // HOST_H
