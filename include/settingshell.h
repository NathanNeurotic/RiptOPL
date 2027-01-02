#ifndef __SETTINGSHELL_H
#define __SETTINGSHELL_H

#include "include/opl.h" // gMMCEPrefix (sizes SourceState::mmcePrefix)
#include "include/dia.h" // struct UIItem, DIA_RESULT_*

// The Settings shell (src/ui/guisettings.cpp). Owns the composed-page scratch buffers, the
// shell/page/save-pending flags and the transactional source-selection snapshot taken when
// Settings opens, so "Exit without saving" can restore the device/network state that was active
// at entry (#806, zackcage6) instead of leaving an applied-but-unsaved source empty. Pages stay
// free functions in guisettings.cpp and reach the shell through gSettingsShell. One instance.
constexpr int SETTINGS_DIALOG_CAPACITY = 256;

// The pages. The Settings layout (src/ui/settingsnav.cpp) shows them as the tabs of its categories.
enum gui_settings_page {
    SETTINGS_SOURCES = 0,
    SETTINGS_GENERAL,
    SETTINGS_LANGUAGE,
    SETTINGS_NETWORK,
#ifdef RETROACHIEVEMENTS
    SETTINGS_RA, // RetroAchievements builds only
#endif
    SETTINGS_INTERFACE,
    SETTINGS_THEME,
    SETTINGS_LAUNCH,
    SETTINGS_POPSTARTER,
    SETTINGS_CONTROLLERS,
    SETTINGS_AUDIO,
    SETTINGS_PAGE_COUNT
};

// Runs one page (guisettings.cpp): fills its dialog, shows it, applies what changed. Returns its pageResult.
int guiSettingsRunPage(int page);

struct SourceState
{
    int defaultDevice;
    int bdmStartMode, hddStartMode, appStartMode, mmceStartMode, favStartMode, liteStartMode, allGames, showHidden;
    int enableUSB, enableILK, enableMX4SIO, enablePCCF, enableDVR, enableBdmHDD;
    int networkProtocol, netStartMode, netProtocolPick, smbDialect, udpfsAccessMode, netAdapter;
    int ethStartMode, enableUDPBD, netBootProtocol;
    int mmceSlot, mmceIgrSlot, mmceEnableGameID, mmceAckWaitCycles, mmceUseAlarms;
    char mmcePrefix[sizeof(gMMCEPrefix)];
};

class SettingsShell
{
public:
    // Enter Settings: on the category list when showIndexFirst, else in the rows of `page`. The only way in.
    void showFromPage(int page, int showIndexFirst);
    // Save / Exit without saving / Continue-editing prompt (SETTINGS_PROMPT_*).
    int promptSave();

    // Back/L1/R1 off a page whose rows the user did not change: such an exit applies nothing,
    // so an untouched Back cannot re-apply every source (#806).
    int leftUntouched(struct UIItem *ui, int result, const char *pathEdit, const char *pathValue);
    // The same for a page that applies on every way out: the page was only looked at (one pass, no row
    // changed, left for another tab or category), so there is nothing to apply.
    int looked(struct UIItem *ui, int result);
    // Every page returns through here: the layout's own moves pass back, anything else (a page's own
    // button) reads as DIA_RESULT_INDEX and arms the save prompt (Cancel is the only exception).
    int pageResult(int result);
    int isShellResult(int result);
    // A page that cannot open right now says why: the layout shows it in the empty panel. Returns 0 outside
    // the layout, where the page shows its own notice.
    int unavailable(const char *why);
    int isPeerResult(int result);

    // Compose a peer page into the shared scratch buffer (or mmceDialog() for the MMCE child).
    struct UIItem *compose(const struct UIItem *const *parts, int partCount, const int *skipIDs,
                           int skipCount, int skipPart, int suppressSecondaryHeaders);
    struct UIItem *composeInto(struct UIItem *dialog, const struct UIItem *const *parts, int partCount,
                               const int *skipIDs, int skipCount, int skipPart, int suppressSecondaryHeaders);
    struct UIItem *mmceDialog() { return mmceDialog_; }

    // Puts the page in the layout's panel, showing the rows of the current tab, and on the way out notes
    // what was changed. No-ops when the shell is not active, so standalone callers of a page keep theirs.
    void beginDialog(struct UIItem *ui);
    void endDialog();

    // State the pages (free functions) legitimately share with the shell.
    struct UIItem *activeDialog() const { return activeDialog_; }
    void setActiveDialog(struct UIItem *ui) { activeDialog_ = ui; }
    bool shellActive() const { return shellActive_; }
    void markSavePending() { savePending_ = 1; }
    int savePending() const { return savePending_; }

    // The entry snapshot and its restore (bdm refresh + config re-apply only when it changed).
    void captureSourceState();
    void restoreSourceState();

private:
    void readSourceState(SourceState *state);
    bool sourceStateChanged();

    struct UIItem dialog_[SETTINGS_DIALOG_CAPACITY];
    // MMCE Settings can open from the composed Game Sources page; its editor stays separate so
    // returning from that child cannot overwrite the parent's dialog contents.
    struct UIItem mmceDialog_[SETTINGS_DIALOG_CAPACITY];
    struct UIItem *activeDialog_ = NULL;
    bool shellActive_ = false;
    int currentPage_ = 0;
    int savePending_ = 0;
    // The page dialog on screen and the dialog-run count when it opened (see endDialog).
    struct UIItem *shownDialog_ = NULL;
    unsigned int shownAtRun_ = 0;
    SourceState sourceState_ = {};
    menu_item_t *priorSelectedMenuItem_ = NULL;
    int enteredFromStartMenu_ = 0;
};

extern SettingsShell gSettingsShell;

#endif
