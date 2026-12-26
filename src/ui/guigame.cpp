/*
 Per Game Integration by BatRastard
 PADEMU by belek666
*/

#include "include/ilinkid.h"
#include "include/opl.h"
#include "include/gui.h"
#include "include/ioman.h"
#include "include/lang.h"
#ifdef RETROACHIEVEMENTS
#include "include/achievements.h"
#endif
#include "include/pad.h"
#include "include/config.h"
#include "include/ethsupport.h"
#include "include/appsupport.h"
#include "include/favsupport.h"
#include "include/bdmsupport.h"
#include "include/supportbase.h"
#include "include/vcdsupport.h" // VCD games are POPSTARTER-only (Loader Core is N/A)
#include "include/libview.h"    // libViewActive / libListViewActive -- which list this page shows
#include "include/cheatman.h"
#include "include/system.h"
#include "include/texcache.h"   // the Test launch's cover hold and SIO2 cancel, as the menu launch
#include "include/hddsupport.h" // hddVMCMapFits
#include "include/retroplore.h"
#include "include/retroplore_args.h"
#include "include/guigame.h"
#include "include/ds34common.h"
#include "include/vmc_groups.h"
#include "include/gamesource.h"
#include "include/pggsm.h"
#include "include/vmcrebuild.h"
#include "include/vmcsaves.h"

#ifdef PADEMU
#include <libds34bt.h>
#include <libds34usb.h>
#endif

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h> // fileXioDevctl("genvmc:", ***)

static int configSourceID;
static int dmaMode;
static int coreLoader;
static bool retroploreAvailable;
static int retroploreModes;
static char retroploreArgs[256];

enum { RETROPLORE_FIRST_CHOICE = 3, RETROPLORE_MODE_ROW = 20, RETROPLORE_EDIT_ARGS = 28 };

static void guiGameShowRetroploreSettings(int profile, bool ata)
{
    static struct UIItem dialog[] = {
        {UI_HEADER, 0, 1, 1, -1, 0, 0, {.label = {"retrOPLore settings", -1}}},
        {UI_SPLITTER},
        {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"1 Accurate Reads", -1}}},
        {UI_SPACER},
        {UI_BOOL, RETROPLORE_MODE_ROW, 1, 1, -1, 0, 0, {.intvalue = {0, 0}}},
        {UI_BREAK},
        {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"2 Synchronous Reads", -1}}},
        {UI_SPACER},
        {UI_BOOL, RETROPLORE_MODE_ROW + 1, 1, 1, -1, 0, 0, {.intvalue = {0, 0}}},
        {UI_BREAK},
        {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"3 Unhook Syscalls", -1}}},
        {UI_SPACER},
        {UI_BOOL, RETROPLORE_MODE_ROW + 2, 1, 1, -1, 0, 0, {.intvalue = {0, 0}}},
        {UI_BREAK},
        {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"4 Skip Videos", -1}}},
        {UI_SPACER},
        {UI_BOOL, RETROPLORE_MODE_ROW + 3, 1, 1, -1, 0, 0, {.intvalue = {0, 0}}},
        {UI_BREAK},
        {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"5 Emulate DVD-DL", -1}}},
        {UI_SPACER},
        {UI_BOOL, RETROPLORE_MODE_ROW + 4, 1, 1, -1, 0, 0, {.intvalue = {0, 0}}},
        {UI_BREAK},
        {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"6 Disable IGR", -1}}},
        {UI_SPACER},
        {UI_BOOL, RETROPLORE_MODE_ROW + 5, 1, 1, -1, 0, 0, {.intvalue = {0, 0}}},
        {UI_BREAK},
        {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"7 High Module Storage", -1}}},
        {UI_SPACER},
        {UI_BOOL, RETROPLORE_MODE_ROW + 6, 1, 1, -1, 0, 0, {.intvalue = {0, 0}}},
        {UI_BREAK},
        {UI_LABEL, 0, 1, 1, -1, 0, 0, {.label = {"8 Hide DEV9 (093 only)", -1}}},
        {UI_SPACER},
        {UI_BOOL, RETROPLORE_MODE_ROW + 7, 1, 1, -1, 0, 0, {.intvalue = {0, 0}}},
        {UI_SPLITTER},
        {UI_BUTTON, RETROPLORE_EDIT_ARGS, 1, 1, -1, 0, 0, {.label = {"Additional retrOPLore arguments", -1}}},
        {UI_BREAK},
        {UI_OK, 1, 1, 1, -1, 0, 0, {.label = {NULL, _STR_OK}}},
        {UI_TERMINATOR},
    };

    char options[sizeof(retroploreArgs)];
    strcpy(options, retroploreArgs);
    for (int i = 0; i < 8; ++i)
        diaSetInt(dialog, RETROPLORE_MODE_ROW + i, !!(retroploreModes & (1 << i)));
    diaSetEnabled(dialog, RETROPLORE_MODE_ROW + 7, profile == RETROPLORE_093);

    while (true) {
        const int selected = diaExecuteDialog(dialog, -1, 1, NULL);
        if (selected == RETROPLORE_EDIT_ARGS) {
            guiShowKeyboard(options, sizeof(options));
            continue;
        }
        if (!selected)
            return;
        RetroploreArgs check{};
        if (const char *error = check.appendOptions(options, profile, ata)) {
            guiMsgBox(error, 0, NULL);
            continue;
        }
        retroploreModes = 0;
        for (int i = 0; i < 8; ++i) {
            int enabled = 0;
            diaGetInt(dialog, RETROPLORE_MODE_ROW + i, &enabled);
            if (enabled)
                retroploreModes |= 1 << i;
        }
        strcpy(retroploreArgs, options);
        return;
    }
}

static int EnableGSM;
static int GSMVMode;
static int GSMXOffset;
static int GSMYOffset;
static int GSMFIELDFix;
// Set while the GSM page is being shown as the GLOBAL defaults page (Settings -> Display Settings),
// where there is no game and therefore no per-game config set: the load/save legs must stay off
// configSet entirely, because configGetInt() dereferences it without a NULL check.
static int forceGlobalGSM = 0;

static int EnableCheat;
static int CheatMode;
static int EnableImage; // PS2RD prebuilt cheat-image (.img) $EnableImage toggle
static int EnablePnach; // Per-ELF PCSX2 .pnach patches $EnablePnach toggle

static int forceGlobalOSDLanguage;

#ifdef PADEMU
static int EnablePadEmu;
static int PadEmuSettings;
static union
{
    struct
    {
        unsigned int left_stick_slowdown  : 4;
        unsigned int right_stick_slowdown : 4;
        unsigned int l_slowdown_enable    : 1;
        unsigned int l_slowdown_toggle    : 1;
        unsigned int r_slowdown_enable    : 1;
        unsigned int r_slowdown_toggle    : 1;
        unsigned int lx_invert            : 1;
        unsigned int ly_invert            : 1;
        unsigned int rx_invert            : 1;
        unsigned int ry_invert            : 1;
        unsigned int turbo_speed          : 2;
    };
    int raw;
} PadMacroSettings;
#endif

static char hexid[32];
static char altStartup[32];
static char neutrinoArgs[256]; // per-game Neutrino extra flags (edited via the structured args sub-screen)
static char vmc1[32];
static char vmc2[32];
static int vmc1Disabled; // per-slot VMC disable (parity-audit #14): keep the card name, skip the Neutrino -mc arg
static int vmc2Disabled;
static char hexDiscID[15];
static char configSource[128];

// forward declarations.
static void guiGameLoadGSMConfig(config_set_t *configSet, config_set_t *configGame);
static void guiGameSaveGSMGlobalConfig(config_set_t *configGame);
static void guiGameLoadCheatsConfig(config_set_t *configSet, config_set_t *configGame);
#ifdef PADEMU
static void guiGameLoadPadEmuConfig(config_set_t *configSet, config_set_t *configGame);
static void guiGameLoadPadMacroConfig(config_set_t *configSet, config_set_t *configGame);
#endif
static int guiGameSaveOSDLanguageGameConfig(config_set_t *configSet, int result);
static void guiGameLoadOSDLanguageConfig(config_set_t *configSet, config_set_t *configGame);

int guiGameAltStartupNameHandler(char *text, int maxLen)
{
    int i;

    int result = diaShowKeyb(text, maxLen, 0, -1);
    if (result) {
        for (i = 0; text[i]; i++) {
            if (text[i] > 96 && text[i] < 123)
                text[i] -= 32;
        }
    }

    return result;
}

char *gameConfigSource(void)
{
    char *source = configSource;
    return source;
}

// VMC
typedef struct
{                   // size = 76
    int VMC_status; // 0=available, 1=busy
    int VMC_error;
    int VMC_progress;
    char VMC_msg[64];
} statusVMCparam_t;

constexpr int OPERATION_CREATE = 0;
constexpr int OPERATION_CREATING = 1;
constexpr int OPERATION_ABORTING = 2;
constexpr int OPERATION_ENDING = 3;
constexpr int OPERATION_END = 4;

static short vmc_refresh;
static int vmc_operation;
static statusVMCparam_t vmc_status;
// Armed when the user starts a creation, cleared if they abort it. Gates the one-shot contiguity
// report below so an aborted job -- whose file is gone -- never draws a complaint about its layout.
static short vmc_check_layout;
// The card shown can be rebuilt (original #1015), and a rebuild job is the one running.
static short vmc_rebuild_offer, vmc_rebuilding;

int guiGameVmcNameHandler(char *text, int maxLen)
{
    int result = diaShowKeyb(text, maxLen, 0, -1);

    if (result)
        vmc_refresh = 1;

    return result;
}

static int guiGameRefreshVMCConfig(item_list_t *support, char *name)
{
    int size = gsOf(support)->checkVmc(support, name, 0);

    if (size != -1) {
        diaSetLabel(diaVMC, VMC_STATUS, _l(_STR_VMC_FILE_EXISTS));

        if (size == 8)
            diaSetInt(diaVMC, VMC_SIZE, 0);
        else if (size == 16)
            diaSetInt(diaVMC, VMC_SIZE, 1);
        else if (size == 32)
            diaSetInt(diaVMC, VMC_SIZE, 2);
        else if (size == 64)
            diaSetInt(diaVMC, VMC_SIZE, 3);
        else {
            diaSetInt(diaVMC, VMC_SIZE, 0);
            diaSetLabel(diaVMC, VMC_STATUS, _l(_STR_VMC_FILE_ERROR));
        }

        diaSetLabel(diaVMC, VMC_BUTTON_CREATE, _l(_STR_MODIFY));
        diaSetVisible(diaVMC, VMC_BUTTON_DELETE, 1);
        diaSetVisible(diaVMC, VMC_BUTTON_SAVES, 1);
        diaSetEnabled(diaVMC, VMC_BUTTON_SAVES, 1);
        if (gEnableWrite) {
            diaSetEnabled(diaVMC, VMC_SIZE, 1);
            diaSetEnabled(diaVMC, VMC_BUTTON_CREATE, 1);
            diaSetEnabled(diaVMC, VMC_BUTTON_DELETE, 1);
        } else {
            diaSetEnabled(diaVMC, VMC_SIZE, 0);
            diaSetEnabled(diaVMC, VMC_BUTTON_CREATE, 0);
            diaSetEnabled(diaVMC, VMC_BUTTON_DELETE, 0);
        }
    } else {
        diaSetLabel(diaVMC, VMC_BUTTON_CREATE, _l(_STR_CREATE));
        diaSetLabel(diaVMC, VMC_STATUS, _l(_STR_VMC_FILE_NEW));

        diaSetInt(diaVMC, VMC_SIZE, 0);
        diaSetEnabled(diaVMC, VMC_SIZE, 1);
        diaSetEnabled(diaVMC, VMC_BUTTON_CREATE, 1);
        diaSetVisible(diaVMC, VMC_BUTTON_DELETE, 0);
        diaSetVisible(diaVMC, VMC_BUTTON_SAVES, 0);
        diaSetEnabled(diaVMC, VMC_BUTTON_SAVES, 0);
    }

    return size;
}

// What to tell the user about the VMC whose creation just finished for the native core: a language
// string id, or -1 for nothing (usable, or the store cannot tell). BDM needs a file whose fragments fit
// the core's table (sysVMCMapFits); a card on the HDD needs a PFS block map native mcemu can hold (hddVMCMapFits).
static int guiGameVMCLayoutWarning(void)
{
    const char *path = sysVMCCreatePath();
    if (!strncmp(path, "pfs", 3))
        return hddVMCMapFits(path) == 0 ? _STR_VMC_PFS_LIMIT_ON_CREATE : -1;
    return sysVMCMapFits() == 0 ? _STR_VMC_FRAGMENTED_ON_CREATE : -1;
}

static int guiGameVMCUpdater(int modified)
{
    if (vmc_refresh) {
        vmc_refresh = 0;
        return VMC_REFRESH;
    }

    if ((vmc_operation == OPERATION_CREATING) || (vmc_operation == OPERATION_ABORTING)) {
        int result = fileXioDevctl("genvmc:", 0xC0DE0003, NULL, 0, (void *)&vmc_status, sizeof(vmc_status));
        if (result == 0) {
            diaSetLabel(diaVMC, VMC_STATUS, vmc_status.VMC_msg);
            diaSetInt(diaVMC, VMC_PROGRESS, vmc_status.VMC_progress);

            if (vmc_status.VMC_error != 0)
                LOG("GUI VMCUpdater: %d\n", vmc_status.VMC_error);

            if (vmc_status.VMC_status == 0x00) {
                diaSetLabel(diaVMC, VMC_BUTTON_CREATE, _l(_STR_OK));
                vmc_operation = OPERATION_ENDING;
                return VMC_BUTTON_CREATE;
            }
        } else
            LOG("GUI Status result: %d\n", result);
    }

    return 0;
}

int guiGameResolveEffectiveCore(config_set_t *configSet, item_list_t *support, int id)
{
    int key = 2; // the game's own $CoreLoader; 2 = use the source's default
    int sourceMode = support == NULL           ? -1 :
                     support->mode == FAV_MODE ? favGetItemSourceMode(id) :
                                                 support->mode;
    if (configSet != NULL)
        configGetInt(configSet, CONFIG_ITEM_CORE_LOADER, &key);
    else if (support != NULL && support->source != NULL) {
        config_set_t *gameConfig = gsOf(support)->config(support, id);
        if (gameConfig != NULL)
            configGetInt(gameConfig, CONFIG_ITEM_CORE_LOADER, &key);
    }
    if (support != NULL && libListRowView(support, id) == LIB_VIEW_PS1)
        return 0;
    return key == 2 ? bdmDefaultCoreForMode(sourceMode) : key;
}

// <device>VMC/<name>.bin on the row's own device (a favourite's owner) -- the file the native launch
// maps. The owner's mode goes to sourceMode. 0 if there is none.
static int guiGameVMCCardPath(int id, item_list_t *support, const char *name, char *path, int size, int *sourceMode)
{
    item_list_t ownerView;
    item_list_t *owner = support->mode == FAV_MODE ? gFavSupport.ownerView(id, &ownerView) : support;
    const char *prefix = owner != NULL ? gsOf(owner)->prefix(owner) : NULL;
    if (sourceMode != NULL)
        *sourceMode = owner != NULL ? owner->mode : -1;
    return prefix != NULL && (unsigned int)snprintf(path, size, "%sVMC/%s.bin", prefix, name) < (unsigned int)size;
}

// Offer Rebuild for a valid card the native core would skip at launch: a fragmented one on BDM, one
// with too long a PFS map on the HDD. Only a definite verdict offers it; Neutrino maps cards its own
// way, and other stores cannot say how a card lies.
static void guiGameRefreshVMCRebuild(int id, item_list_t *support, config_set_t *configSet, const char *name, int sizeMb)
{
    char path[256];
    int sourceMode = -1;

    vmc_rebuild_offer = (sizeMb == 8 || sizeMb == 16 || sizeMb == 32 || sizeMb == 64) && gEnableWrite &&
                        guiGameResolveEffectiveCore(configSet, support, id) != 1 &&
                        guiGameVMCCardPath(id, support, name, path, sizeof(path), &sourceMode) &&
                        (sourceMode == HDD_MODE || (sourceMode >= BDM_MODE && sourceMode <= BDM_MODE_LAST)) &&
                        vmcRebuildLayout(path, sizeMb) == 0;
    diaSetVisible(diaVMC, VMC_BUTTON_REBUILD, vmc_rebuild_offer);
    diaSetEnabled(diaVMC, VMC_BUTTON_REBUILD, vmc_rebuild_offer);
    if (vmc_rebuild_offer)
        diaSetLabel(diaVMC, VMC_STATUS, _l(_STR_VMC_FILE_NEEDS_REBUILD));
}

static int guiGameVMCRebuildMessage(int outcome)
{
    switch (outcome) {
        case VMC_REBUILD_DONE:
            return _STR_VMC_REBUILD_DONE;
        case VMC_REBUILD_NO_ROOM:
            return _STR_VMC_REBUILD_NO_ROOM;
        case VMC_REBUILD_ABORTED:
            return _STR_VMC_REBUILD_ABORTED;
        case VMC_REBUILD_STUCK:
            return _STR_VMC_REBUILD_STUCK;
        case VMC_REBUILD_UNSYNCED:
            return _STR_VMC_REBUILD_UNSYNCED;
        default:
            return _STR_VMC_REBUILD_FAILED;
    }
}

// VMC > Saves (RIPPS2 builds 98-115, akilluminati47): the saves on the card beside the save folders and .psu
// files in <the card's folder>SAVES/, copied either way (out as a folder or a .psu), or deleted off the card.
// vmcsaves.c does the card.
#define VMCSAVES_SHOWN 64

static vmc_save_t vmcSavesCard[VMCSAVES_SHOWN], vmcSavesFolder[VMCSAVES_SHOWN];
static const char *vmcSavesCardItems[VMCSAVES_SHOWN + 1], *vmcSavesFolderItems[VMCSAVES_SHOWN + 1];
static char vmcSavesFolderLabels[VMCSAVES_SHOWN][sizeof(vmcSavesFolder[0].title) + 8];
static int vmcSavesCardCount, vmcSavesFolderCount;

int guiGameVMCSavesErrorText(void)
{
    switch (vmcSavesError()) {
        case VMCSAVES_ERR_NOT_CARD:
            return _STR_VMC_SAVES_ERR_NOT_CARD;
        case VMCSAVES_ERR_READ_ONLY:
            return _STR_VMC_SAVES_ERR_READ_ONLY;
        case VMCSAVES_ERR_NO_ROOM:
            return _STR_VMC_SAVES_ERR_NO_ROOM;
        case VMCSAVES_ERR_EXISTS:
            return _STR_VMC_SAVES_ERR_EXISTS;
        case VMCSAVES_ERR_TOO_BIG:
        case VMCSAVES_ERR_NAME:
            return _STR_VMC_SAVES_ERR_TOO_BIG;
        case VMCSAVES_ERR_WRITE:
            return _STR_VMC_SAVES_ERR_WRITE;
        case VMCSAVES_ERR_PSU:
            return _STR_VMC_SAVES_ERR_PSU;
        default:
            return _STR_VMC_SAVES_ERR_READ;
    }
}

// A list's row: the save's title, or its folder name when it has none; a .psu file's row says so
static void guiGameVMCSavesItems(vmc_save_t *saves, int count, const char **items, char (*labels)[sizeof(vmcSavesFolder[0].title) + 8])
{
    int i;

    for (i = 0; i < count; i++) {
        items[i] = saves[i].title[0] != '\0' ? saves[i].title : saves[i].name;
        if (labels != NULL && saves[i].file[0] != '\0') {
            snprintf(labels[i], sizeof(labels[i]), "%s (PSU)", items[i]);
            items[i] = labels[i];
        }
    }
    items[count] = NULL;
}

static void guiGameRefreshVMCSaves(const char *card, const char *folder, int cardWritable)
{
    static char freeText[32];
    unsigned int freeKb = 0;
    int cur;

    vmcSavesCardCount = vmcSavesList(card, vmcSavesCard, VMCSAVES_SHOWN, &freeKb);
    if (vmcSavesCardCount < 0)
        vmcSavesCardCount = 0;
    vmcSavesFolderCount = vmcSavesListFolder(folder, vmcSavesFolder, VMCSAVES_SHOWN);
    guiGameVMCSavesItems(vmcSavesCard, vmcSavesCardCount, vmcSavesCardItems, NULL);
    guiGameVMCSavesItems(vmcSavesFolder, vmcSavesFolderCount, vmcSavesFolderItems, vmcSavesFolderLabels);
    diaSetEnum(diaVMCSaves, VMCSAVES_CARD, vmcSavesCardItems);
    diaSetEnum(diaVMCSaves, VMCSAVES_FOLDER, vmcSavesFolderItems);
    if (diaGetInt(diaVMCSaves, VMCSAVES_CARD, &cur) && cur >= vmcSavesCardCount)
        diaSetInt(diaVMCSaves, VMCSAVES_CARD, 0);
    if (diaGetInt(diaVMCSaves, VMCSAVES_FOLDER, &cur) && cur >= vmcSavesFolderCount)
        diaSetInt(diaVMCSaves, VMCSAVES_FOLDER, 0);
    snprintf(freeText, sizeof(freeText), "%u KB", freeKb);
    diaSetLabel(diaVMCSaves, VMCSAVES_FREE, freeText);
    // copying out writes to the drive; copying in and deleting write to the card
    diaSetEnabled(diaVMCSaves, VMCSAVES_EXPORT, gEnableWrite && vmcSavesCardCount > 0);
    diaSetEnabled(diaVMCSaves, VMCSAVES_EXPORT_PSU, gEnableWrite && vmcSavesCardCount > 0);
    diaSetEnabled(diaVMCSaves, VMCSAVES_IMPORT, cardWritable && vmcSavesFolderCount > 0);
    diaSetEnabled(diaVMCSaves, VMCSAVES_DELETE, cardWritable && vmcSavesCardCount > 0);
}

// pfs0: is write-back: what an action wrote (the card, or a save copied out beside it) is only in PFS's RAM
// cache until it is synced, so commit it before the dialog moves on
static void guiGameVMCSavesSync(const char *path)
{
    char device[16];
    const char *colon = strchr(path, ':');

    if (strncmp(path, "pfs", 3) || colon == NULL || (size_t)(colon - path) + 1 >= sizeof(device))
        return;
    memcpy(device, path, colon - path + 1);
    device[colon - path + 1] = '\0';
    if (fileXioSync(device, 0) < 0)
        LOG("VMC saves: sync of %s failed\n", device);
}

static void guiGameShowVMCSaves(const char *card)
{
    static char folder[256];
    char msg[256];
    const char *slash = strrchr(card, '/');
    int probe, cardWritable, result = -1, pick, r;

    if (slash == NULL || (unsigned int)snprintf(folder, sizeof(folder), "%.*sSAVES/", (int)(slash - card + 1), card) >= sizeof(folder))
        return;
    probe = vmcSavesProbe(card);
    if (probe == 0) {
        guiMsgBox(_l(guiGameVMCSavesErrorText()), 0, diaVMC);
        return;
    }
    cardWritable = probe == 1 && gEnableWrite; // 2: an image with ECC, read only here
    diaSetLabel(diaVMCSaves, VMCSAVES_PATH, folder);
    diaSetInt(diaVMCSaves, VMCSAVES_CARD, 0);
    diaSetInt(diaVMCSaves, VMCSAVES_FOLDER, 0);
    guiGameRefreshVMCSaves(card, folder, cardWritable);
    if (probe == 2)
        guiMsgBox(_l(_STR_VMC_SAVES_ERR_READ_ONLY), 0, diaVMCSaves);

    while ((result = diaExecuteDialog(diaVMCSaves, result, 1, NULL)) > UIID_BTN_CANCEL) {
        if ((result == VMCSAVES_EXPORT || result == VMCSAVES_EXPORT_PSU) && diaGetInt(diaVMCSaves, VMCSAVES_CARD, &pick) && pick < vmcSavesCardCount) {
            char shown[48];
            if (result == VMCSAVES_EXPORT_PSU) {
                r = vmcSavesExportPsu(card, vmcSavesCard[pick].name, folder);
                snprintf(shown, sizeof(shown), "%s.psu", vmcSavesCard[pick].name);
            } else {
                r = vmcSavesExport(card, vmcSavesCard[pick].name, folder);
                snprintf(shown, sizeof(shown), "%s", vmcSavesCard[pick].name);
            }
            guiGameVMCSavesSync(folder);
            if (r == 1) {
                snprintf(msg, sizeof(msg), _l(_STR_VMC_SAVE_EXPORTED), shown, folder);
                guiMsgBox(msg, 0, diaVMCSaves);
            } else
                guiMsgBox(_l(guiGameVMCSavesErrorText()), 0, diaVMCSaves);
        } else if (result == VMCSAVES_IMPORT && diaGetInt(diaVMCSaves, VMCSAVES_FOLDER, &pick) && pick < vmcSavesFolderCount) {
            if (vmcSavesFolder[pick].file[0] != '\0') {
                char psu[sizeof(folder) + sizeof(vmcSavesFolder[0].file)];
                snprintf(psu, sizeof(psu), "%s%s", folder, vmcSavesFolder[pick].file);
                r = vmcSavesImportPsu(psu, card);
            } else
                r = vmcSavesImport(folder, vmcSavesFolder[pick].name, card);
            guiGameVMCSavesSync(card);
            if (r == 1) {
                snprintf(msg, sizeof(msg), _l(_STR_VMC_SAVE_IMPORTED), vmcSavesFolder[pick].name);
                guiMsgBox(msg, 0, diaVMCSaves);
            } else
                guiMsgBox(_l(guiGameVMCSavesErrorText()), 0, diaVMCSaves);
        } else if (result == VMCSAVES_DELETE && diaGetInt(diaVMCSaves, VMCSAVES_CARD, &pick) && pick < vmcSavesCardCount) {
            snprintf(msg, sizeof(msg), _l(_STR_VMC_SAVE_DELETE_CONFIRM), vmcSavesCard[pick].name);
            if (guiMsgBox(msg, 1, diaVMCSaves)) {
                r = vmcSavesDelete(card, vmcSavesCard[pick].name);
                guiGameVMCSavesSync(card);
                if (!r)
                    guiMsgBox(_l(guiGameVMCSavesErrorText()), 0, diaVMCSaves);
            }
        }
        guiGameRefreshVMCSaves(card, folder, cardWritable);
    }
}

// Under the name, say who shares the card the name points at, so a series ID such as
// XEBP_100.01_0 (the whole Jak and Daxter series) does not read as a typo of the game's own ID.
// startup is the game's ID. Only the generated names count (<ID>_0 / <ID>_1, generic_0 / generic_1):
// a custom name such as XEBP_100.01_backup is not shared by the series, so it shows nothing.
static int guiGameIsVMCSlotName(const char *name, const char *prefix)
{
    size_t len = strlen(prefix);

    return !strncmp(name, prefix, len) && name[len] == '_' && (name[len + 1] == '0' || name[len + 1] == '1') && name[len + 2] == '\0';
}

static void guiGameRefreshVMCKind(const char *startup, const char *name)
{
    int text = -1;

    if (startup != NULL && startup[0] != '\0') {
        const char *group = getGroupIdForTitleId(startup);

        if (group != startup && guiGameIsVMCSlotName(name, group))
            text = _STR_VMC_KIND_SERIES;
        else if (guiGameIsVMCSlotName(name, startup))
            text = _STR_VMC_KIND_GAME;
    }
    if (text < 0 && guiGameIsVMCSlotName(name, "generic"))
        text = _STR_VMC_KIND_GENERIC;

    if (text >= 0)
        diaSetLabel(diaVMC, VMC_KIND, _l(text));
    diaSetVisible(diaVMC, VMC_KIND, text >= 0);
}

static int guiGameShowVMCConfig(int id, item_list_t *support, config_set_t *configSet, char *VMCName, int slot, int validate)
{
    int result = validate ? VMC_BUTTON_CREATE : 0;
    char vmc[32], startup[64] = "";

    if (strlen(VMCName))
        strncpy(vmc, VMCName, sizeof(vmc));
    else if (validate)
        return 1; // nothing to validate if no user input

    // A copy from the game's own config, not the source's game array: an IO-worker refresh can free
    // that array while this dialog is open. The array is only read, as before, when a default name is needed.
    const char *now = NULL;
    if (configSet != NULL && configGetStr(configSet, CONFIG_ITEM_STARTUP, &now) && now != NULL)
        snprintf(startup, sizeof(startup), "%s", now);
    if (!strlen(VMCName)) {
        if (startup[0] == '\0') {
            now = gsOf(support)->startup(support, id);
            if (now != NULL)
                snprintf(startup, sizeof(startup), "%s", now);
        }
        const char *vmcTitle = getGroupIdForTitleId(startup);
        snprintf(vmc, sizeof(vmc), "%s_%d", vmcTitle, slot);
    }

    vmc_refresh = 0;
    vmc_rebuilding = 0;
    vmc_operation = OPERATION_CREATE;
    diaSetEnabled(diaVMC, VMC_NAME, 1);
    diaSetEnabled(diaVMC, VMC_SIZE, 1);
    diaSetInt(diaVMC, VMC_PROGRESS, 0);

    const char *VMCSizes[] = {"8 Mb", "16 Mb", "32 Mb", "64 Mb", NULL};
    diaSetEnum(diaVMC, VMC_SIZE, VMCSizes);
    int size = guiGameRefreshVMCConfig(support, vmc);
    guiGameRefreshVMCRebuild(id, support, configSet, vmc, validate ? 0 : size); // never offered while validating
    diaSetString(diaVMC, VMC_NAME, vmc);
    guiGameRefreshVMCKind(startup, vmc);

    do {
        if (result == VMC_BUTTON_CREATE) {
            if (vmc_operation == OPERATION_CREATE) { // User start creation of VMC
                int sizeUI;
                diaGetInt(diaVMC, VMC_SIZE, &sizeUI);
                if (sizeUI == 1)
                    sizeUI = 16;
                else if (sizeUI == 2)
                    sizeUI = 32;
                else if (sizeUI == 3)
                    sizeUI = 64;
                else
                    sizeUI = 8;

                if (sizeUI != size) {
                    int effectiveCore = guiGameResolveEffectiveCore(configSet, support, id);
                    int createResult = gsOf(support)->createVmc(support, vmc, sizeUI, effectiveCore != 1);
                    if (createResult == SYS_VMC_REPLACE_REQUIRES_DELETE) {
                        guiMsgBox(_l(_STR_VMC_REPLACE_REQUIRES_DELETE), 0, diaVMC);
                    } else if (createResult == SYS_VMC_CREATE_FAILED) {
                        guiMsgBox(_l(_STR_VMC_CREATE_FAILED), 0, diaVMC);
                    } else {
                        diaSetEnabled(diaVMC, VMC_NAME, 0);
                        diaSetEnabled(diaVMC, VMC_SIZE, 0);
                        diaSetLabel(diaVMC, VMC_BUTTON_CREATE, _l(_STR_ABORT));
                        vmc_operation = OPERATION_CREATING;
                        vmc_check_layout = 1;
                    }
                } else
                    break;
            } else if (vmc_operation == OPERATION_ENDING && vmc_rebuilding) {
                // The copy job is over. The swap (or the clean-up of a copy that cannot be used)
                // happens here, once, and the dialog then shows the card as it now is.
                int outcome = vmcRebuildFinish(vmc_status.VMC_error);
                vmc_rebuilding = 0;
                guiMsgBox(_l(guiGameVMCRebuildMessage(outcome)), 0, diaVMC);
                vmc_operation = OPERATION_CREATE;
                diaSetEnabled(diaVMC, VMC_NAME, 1);
                size = guiGameRefreshVMCConfig(support, vmc);
                guiGameRefreshVMCRebuild(id, support, configSet, vmc, size);
            } else if (vmc_operation == OPERATION_ENDING) {
                // Creation finished: a fragmented VMC (on the HDD, one with too long a PFS map) is
                // dropped at launch, so say so now, in the dialog that made it. Raised from the loop, not guiGameVMCUpdater, which
                // runs inside diaExecuteDialog and cannot open a message box.
                //
                // Only a definite verdict speaks: -1 means the backing store cannot answer. VMC_error
                // must be clear too -- the updater lands here on a FAILED creation as well, and
                // blaming "fragmented" for an out-of-space would point at the wrong fix.
                if (vmc_check_layout) {
                    int warning;
                    vmc_check_layout = 0;
                    coreLoader = guiGameResolveEffectiveCore(configSet, support, id);
                    if ((coreLoader == 2 ? gDefaultCoreLoader : coreLoader) != 1 &&
                        vmc_status.VMC_error == 0 && (warning = guiGameVMCLayoutWarning()) >= 0)
                        guiMsgBox(_l(warning), 0, diaVMC);
                }

                if (validate)
                    break; // directly close VMC config dialog

                vmc_operation = OPERATION_END;
            } else if (vmc_operation == OPERATION_END) { // User closed creation dialog of VMC
                break;
            } else if (vmc_operation == OPERATION_CREATING) { // User canceled creation of VMC
                fileXioDevctl("genvmc:", 0xC0DE0002, NULL, 0, NULL, 0);
                vmc_operation = OPERATION_ABORTING;
                vmc_check_layout = 0; // nothing was finished; do not report on a cancelled file
            }
        } else if (result == VMC_BUTTON_REBUILD) {
            if (vmc_operation == OPERATION_CREATE && vmc_rebuild_offer && guiMsgBox(_l(_STR_VMC_REBUILD_CONFIRM), 1, diaVMC)) {
                char path[256];
                int started = guiGameVMCCardPath(id, support, vmc, path, sizeof(path), NULL) ? vmcRebuildStart(path, size) : VMC_REBUILD_FAILED;
                if (started == 0) {
                    diaSetEnabled(diaVMC, VMC_NAME, 0);
                    diaSetEnabled(diaVMC, VMC_SIZE, 0);
                    diaSetEnabled(diaVMC, VMC_BUTTON_DELETE, 0);
                    diaSetEnabled(diaVMC, VMC_BUTTON_REBUILD, 0);
                    diaSetEnabled(diaVMC, VMC_BUTTON_SAVES, 0);
                    diaSetLabel(diaVMC, VMC_BUTTON_CREATE, _l(_STR_ABORT));
                    diaSetEnabled(diaVMC, VMC_BUTTON_CREATE, 1);
                    vmc_operation = OPERATION_CREATING;
                    vmc_rebuilding = 1;
                } else
                    guiMsgBox(_l(guiGameVMCRebuildMessage(started)), 0, diaVMC);
            }
        } else if (result == VMC_BUTTON_SAVES && vmc_operation == OPERATION_CREATE) {
            char card[256];
            if (guiGameVMCCardPath(id, support, vmc, card, sizeof(card), NULL))
                guiGameShowVMCSaves(card);
        } else if (result == VMC_BUTTON_DELETE && vmc_operation == OPERATION_CREATE) {
            if (guiMsgBox(_l(_STR_DELETE_WARNING), 1, diaVMC)) {
                gsOf(support)->checkVmc(support, vmc, -1);
                diaSetString(diaVMC, VMC_NAME, "");
                break;
            }
        } else if (result == VMC_REFRESH) { // User changed the VMC name
            diaGetString(diaVMC, VMC_NAME, vmc, sizeof(vmc));
            guiGameRefreshVMCKind(startup, vmc);
            size = guiGameRefreshVMCConfig(support, vmc);
            guiGameRefreshVMCRebuild(id, support, configSet, vmc, size);
        }

        result = diaExecuteDialog(diaVMC, result, 1, &guiGameVMCUpdater);
        if ((result == 0) && (vmc_operation == OPERATION_CREATE))
            break;

    } while (1);

    return result;
}

// Opt-in first-launch card creation. The caller owns configSet across this modal
// operation and revalidates the selected row before handing off to its source.
constexpr int AUTO_VMC_SIZE_MB = 8;
constexpr unsigned AUTO_VMC_CANCEL_FRAMES = 10 * 60;
int guiGameAutoCreateVmc(item_list_t *support, int id, config_set_t *configSet)
{
    if (!gAutoCreateVmc || support == NULL || configSet == NULL || !guiIsActive())
        return 1;
    item_list_t ownerView;
    item_list_t *backing = support;
    if (support->mode == FAV_MODE) {
        if (favGetItemKind(id) != FAV_KIND_ISO)
            return 1;
        backing = gFavSupport.ownerView(id, &ownerView);
    } else if (support->mode == APP_MODE || libListRowView(support, id) == LIB_VIEW_PS1)
        return 1;
    // A read-only server launches without a VMC, so there is nothing to create.
    if (backing == NULL || !backing->enabled || !gsOf(backing)->hasCheckVmc() || backing->mode == HTTP_MODE || bdmModeIsPCCF(backing->mode) ||
        bdmModeIsReadOnly(backing->mode) || (backing->mode == ETH_MODE && ethIsReadOnly()))
        return 1;
    int loader = 2;
    configGetInt(configSet, CONFIG_ITEM_CORE_LOADER, &loader);
    if (loader == 2)
        loader = bdmDefaultCoreForMode(backing->mode);
    if (backing->mode == ETH_MODE)
        loader = 0; // a game with a VMC stays on the OPL core on SMB, whatever its key (ethTryNeutrino)
    if (backing->mode == HDD_MODE && loader == 1)
        return 1;
    char assigned[32] = {}, vmc[32], progress[96];
    int disabled = 0;
    configGetVMC(configSet, assigned, sizeof(assigned), 0);
    configGetVMCDisable(configSet, 0, &disabled);
    if (assigned[0] || disabled)
        return 1;
    const char *startup = gsOf(support)->startup(support, id);
    if (startup == NULL || startup[0] == '\0')
        return 1;
    char identity[APP_STARTUP_MAX + 1];
    if ((unsigned int)snprintf(identity, sizeof(identity), "%s", startup) >= sizeof(identity))
        return 0;
    snprintf(vmc, sizeof(vmc), "%s_0", getGroupIdForTitleId(identity));
    void *const backingState = backing->priv;
    void *const backingSource = backing->source;
    const int backingMode = backing->mode;
    statusVMCparam_t activeJob = {};
    if (sysLoadGenVmcModule() < 0 ||
        fileXioDevctl("genvmc:", 0xC0DE0003, NULL, 0, &activeJob, sizeof(activeJob)) != 0) {
        guiMsgBox(_l(_STR_AUTO_VMC_FAILED), 0, NULL);
        return 1;
    }
    if (activeJob.VMC_status) {
        guiMsgBox(_l(_STR_AUTO_VMC_STILL_RUNNING), 0, NULL);
        return 0; // a previous timeout/cancel may still be cleaning a partial image
    }
    int size = gsOf(backing)->checkVmc(backing, vmc, SYS_VMC_PROBE_FORMAT);
    bool formatted = false;
    if (size == -1) {
        int submitted = gsOf(backing)->createVmc(backing, vmc, AUTO_VMC_SIZE_MB, loader != 1);
        if (submitted != -1 && submitted != AUTO_VMC_SIZE_MB) {
            guiMsgBox(_l(_STR_AUTO_VMC_FAILED), 0, NULL);
            return 1;
        }
        if (submitted == -1) {
            formatted = true;
            statusVMCparam_t status = {};
            status.VMC_status = 1;
            bool aborted = false;
            unsigned cancelFrames = 0;
            while (status.VMC_status) {
                // A slow working job can take minutes. Only cancellation has
                // a bounded wait; never reset the IOP under an unfinished job.
                if (aborted && cancelFrames++ >= AUTO_VMC_CANCEL_FRAMES) {
                    guiMsgBox(_l(_STR_AUTO_VMC_STILL_RUNNING), 0, NULL);
                    return 0; // never launch or assign an unconfirmed in-flight image
                }
                if (fileXioDevctl("genvmc:", 0xC0DE0003, NULL, 0, &status, sizeof(status)) != 0)
                    status.VMC_status = 1;
                readPads();
                if (!aborted && getKeyOn(guiCancelKey())) {
                    fileXioDevctl("genvmc:", 0xC0DE0002, NULL, 0, NULL, 0);
                    aborted = true;
                }
                snprintf(progress, sizeof(progress), "%s %d%%", _l(_STR_AUTO_VMC_CREATING), status.VMC_progress);
                guiRenderTextScreen(progress);
            }
            if (aborted)
                return 0;
            if (status.VMC_error) {
                guiMsgBox(_l(_STR_AUTO_VMC_FAILED), 0, NULL);
                return 1;
            }
        }
    } else if (size < 0 || (loader != 1 && size != 8 && size != 16 && size != 32 && size != 64)) {
        // Neutrino accepts an existing formatted odd-size card as is. The native
        // core requires supported sizes; neither path replaces an existing file.
        guiMsgBox(_l(_STR_AUTO_VMC_INVALID), 0, NULL);
        return 1;
    }
    // Modal progress yields to source refreshes. Re-resolve a Favorites proxy
    // before using its private state again, and refuse a changed source or row.
    if (!support->enabled || id < 0 || id >= gsOf(support)->count(support))
        return 0;
    startup = gsOf(support)->startup(support, id);
    if (startup == NULL || strcmp(startup, identity) != 0)
        return 0;
    if (support->mode == FAV_MODE)
        backing = gFavSupport.ownerView(id, &ownerView);
    if (backing == NULL || !backing->enabled || backing->source != backingSource ||
        backing->priv != backingState || backing->mode != backingMode)
        return 0;
    if (size == -1 && gsOf(backing)->checkVmc(backing, vmc, SYS_VMC_PROBE_FORMAT) != AUTO_VMC_SIZE_MB) {
        guiMsgBox(_l(_STR_AUTO_VMC_FAILED), 0, NULL);
        return 1;
    }
    int warning = formatted && loader != 1 ? guiGameVMCLayoutWarning() : -1;
    if (warning >= 0)
        guiMsgBox(_l(warning), 0, NULL);
    configSetVMC(configSet, vmc, 0);
    configGetVMC(configSet, assigned, sizeof(assigned), 0);
    if (strcmp(assigned, vmc) != 0) {
        guiMsgBox(_l(_STR_AUTO_VMC_FAILED), 0, NULL);
        return 1;
    }
    // Persist the owned launch config, never a menu cache that a refresh can replace.
    if (!configWrite(configSet))
        guiMsgBox(_l(_STR_ERROR_SAVING_SETTINGS), 0, NULL);
    return 1;
}

void guiGameShowVMCMenu(int id, item_list_t *support, config_set_t *configSet)
{
    int result = -1;

    // HTTP has no writable side. The server is read-only by profile and there is no http: ioman
    // device to put a card image on, so every button in here would be inert. Refuse at the door
    // rather than showing a dialog whose Create silently does nothing -- and do it HERE, because
    // this menu is reachable from Favourites too, where the per-device compat lock cannot see it.
    int sourceMode = support == NULL           ? -1 :
                     support->mode == FAV_MODE ? favGetItemSourceMode(id) :
                                                 support->mode;
    if (sourceMode == HTTP_MODE) {
        guiMsgBox(_l(_STR_HTTP_NO_VMC), 0, NULL);
        return;
    }
    if (bdmModeIsPCCF(sourceMode)) {
        guiMsgBox(_l(_STR_PCCF_UNSUPPORTED_GAME), 0, NULL);
        return;
    }
    // A VMC is a file on the game's device: none can be created or used on a read-only server (YAOPL 9f556b55).
    if (bdmModeIsReadOnly(sourceMode)) {
        guiMsgBox(_l(_STR_NET_READ_ONLY_VMC), 0, NULL);
        return;
    }
    if (sourceMode == ETH_MODE && ethIsReadOnly()) { // NFS with NFS Writes Off
        guiMsgBox(_l(_STR_NFS_READ_ONLY_VMC), 0, NULL);
        return;
    }

    coreLoader = guiGameResolveEffectiveCore(configSet, support, id);

    // show dialog
    do {
        diaSetLabel(diaVMCConfig, COMPAT_VMC1_DEFINE, vmc1);
        diaSetLabel(diaVMCConfig, COMPAT_VMC2_DEFINE, vmc2);
        diaSetInt(diaVMCConfig, COMPAT_VMC1_DISABLE, vmc1Disabled);
        diaSetInt(diaVMCConfig, COMPAT_VMC2_DISABLE, vmc2Disabled);

        if (strlen(vmc1))
            diaSetLabel(diaVMCConfig, COMPAT_VMC1_ACTION, _l(_STR_RESET));
        else
            diaSetLabel(diaVMCConfig, COMPAT_VMC1_ACTION, _l(_STR_USE_GENERIC));
        if (strlen(vmc2))
            diaSetLabel(diaVMCConfig, COMPAT_VMC2_ACTION, _l(_STR_RESET));
        else
            diaSetLabel(diaVMCConfig, COMPAT_VMC2_ACTION, _l(_STR_USE_GENERIC));

        result = diaExecuteDialog(diaVMCConfig, result, 1, NULL);
        // UI_BOOL state persists across the button-driven do/while re-entries; read it back each pass
        diaGetInt(diaVMCConfig, COMPAT_VMC1_DISABLE, &vmc1Disabled);
        diaGetInt(diaVMCConfig, COMPAT_VMC2_DISABLE, &vmc2Disabled);
        if (result == COMPAT_VMC1_DEFINE) {
            if (menuCheckParentalLock() == 0) {
                if (guiGameShowVMCConfig(id, support, configSet, vmc1, 0, 0))
                    diaGetString(diaVMC, VMC_NAME, vmc1, sizeof(vmc1));
            }
        } else if (result == COMPAT_VMC2_DEFINE) {
            if (menuCheckParentalLock() == 0) {
                if (guiGameShowVMCConfig(id, support, configSet, vmc2, 1, 0))
                    diaGetString(diaVMC, VMC_NAME, vmc2, sizeof(vmc2));
            }
        } else if (result == COMPAT_VMC1_ACTION) {
            if (menuCheckParentalLock() == 0) {
                if (strlen(vmc1))
                    vmc1[0] = '\0';
                else
                    snprintf(vmc1, sizeof(vmc1), "generic_%d", 0);
            }
        } else if (result == COMPAT_VMC2_ACTION) {
            if (menuCheckParentalLock() == 0) {
                if (strlen(vmc2))
                    vmc2[0] = '\0';
                else
                    snprintf(vmc2, sizeof(vmc2), "generic_%d", 1);
            }
        }
    } while (result >= COMPAT_NOEXIT);

    guiGameShowVMCConfig(id, support, configSet, vmc1, 0, 1);
    guiGameShowVMCConfig(id, support, configSet, vmc2, 1, 1);
}

// GSM
// UI-only sentinel for "this row follows the global". Appended LAST to gsmvmodeNames below, so it
// sits one past the final real mode. It is NEVER written to disk -- picking it REMOVES $GSMVMode --
// so unlike the real modes its index does not have to stay stable across builds.
// Index of the last REAL mode in gsmvmodeNames[] / predef_vmode[]: 28 for the 29 base modes, 30 when
// the 1080p and 1080p 4:3 rows are compiled in (which is every shipped build -- Makefile GSM1080P ?= 1).
#ifdef GSM_1080P
#define GSM_VMODE_LAST_REAL_IDX 30
#else
#define GSM_VMODE_LAST_REAL_IDX 28
#endif
#define GSM_VMODE_DEFAULT_IDX (GSM_VMODE_LAST_REAL_IDX + 1)

// Pixel perfect: the keys, their rows, the labels that hide with a row while Automatic is on, and what a missing key means.
static const struct
{
    const char *key;
    int row, label, value;
} gsmPixelPerfect[] = {
    {CONFIG_ITEM_GSMPPAUTO, GSMCFG_GSMPPAUTO, 0, 0},
    {CONFIG_ITEM_GSMPIXELPERFECT, GSMCFG_GSMPIXELPERFECT, GSMCFG_LBL_GSMPIXELPERFECT, 0},
    {CONFIG_ITEM_GSMWIDTH, GSMCFG_GSMWIDTH, GSMCFG_LBL_GSMWIDTH, GSM_PP_WIDTH},
    {CONFIG_ITEM_GSMVCK, GSMCFG_GSMVCK, GSMCFG_LBL_GSMVCK, GSM_PP_VCK},
    {CONFIG_ITEM_GSMDW, GSMCFG_GSMDW, GSMCFG_LBL_GSMDW, GSM_PP_DW},
    {CONFIG_ITEM_GSMDX, GSMCFG_GSMDX, GSMCFG_LBL_GSMDX, GSM_PP_DX},
};
// VCK, DW and DX, the width and the video mode the page shows with them, and the width and the mode they are for.
// Those differ when the page shows no width or a mode without pixel perfect: then the three stay as they were.
struct GsmNumbers
{
    int width, mode;
    int forWidth, forMode;
    int vck, dw, dx;
};
static struct GsmNumbers gsmPage;   // at the last look at the page
static struct GsmNumbers gsmBefore; // when the row that has the focus took it
static struct GsmNumbers gsmLoaded; // when the page was filled

// The video mode a game gets with the page as it stands: "Default" is the global one.
static int guiGameGetGSMMode(void)
{
    int mode = 0;

    diaGetInt(diaGSConfig, GSMCFG_GSMVMODE, &mode);
    if (mode == GSM_VMODE_DEFAULT_IDX) {
        mode = 0;
        configGetInt(configGetByType(CONFIG_GAME), CONFIG_ITEM_GSMVMODE, &mode);
    }
    return mode;
}

// An edit that comes to nothing goes back to the page as it is now.
static void guiGameKeepGSMNumbers(void)
{
    gsmBefore = gsmPage;
    diaGetInt(diaGSConfig, GSMCFG_GSMVCK, &gsmBefore.vck);
    diaGetInt(diaGSConfig, GSMCFG_GSMDW, &gsmBefore.dw);
    diaGetInt(diaGSConfig, GSMCFG_GSMDX, &gsmBefore.dx);
}

static void guiGameLoadGSMPixelPerfect(config_set_t *configSet, config_set_t *configGame)
{
    for (const auto &pp : gsmPixelPerfect) {
        int value = pp.value;
        if (gGSMSource != SETTINGS_PERGAME)
            configGetInt(configGame, pp.key, &value);
        if (gGSMSource != SETTINGS_GLOBAL)
            configGetInt(configSet, pp.key, &value);
        diaSetInt(diaGSConfig, pp.row, value);
    }
    diaGetInt(diaGSConfig, GSMCFG_GSMWIDTH, &gsmPage.width);
    gsmPage.mode = guiGameGetGSMMode();
    gsmPage.forWidth = gsmPage.width;
    gsmPage.forMode = gsmPage.mode;
    guiGameKeepGSMNumbers();
    gsmLoaded = gsmBefore;
}

// changedOnly: a row that says what a missing key means anyway leaves no key.
static int guiGameSaveGSMPixelPerfect(config_set_t *configSet, bool changedOnly)
{
    int result = 0;

    for (const auto &pp : gsmPixelPerfect) {
        int value = pp.value;
        diaGetInt(diaGSConfig, pp.row, &value);
        if (changedOnly && value == pp.value)
            configRemoveKey(configSet, pp.key);
        else
            result = configSetInt(configSet, pp.key, value);
    }
    return result;
}

static void guiGameRemoveGSMPixelPerfect(config_set_t *configSet)
{
    for (const auto &pp : gsmPixelPerfect)
        configRemoveKey(configSet, pp.key);
}

// Which rows are on offer, and VCK, DW and DX for the width and the video mode the page says now.
static void guiGameUpdateGSMRows(void)
{
    const int mode = guiGameGetGSMMode();
    const int offered = EnableGSM && GSMIsPixelPerfectMode(mode);
    int automatic = 0, manual = 0, width = 0;

    diaSetEnabled(diaGSConfig, GSMCFG_GSMVMODE, EnableGSM);
    diaSetEnabled(diaGSConfig, GSMCFG_GSMXOFFSET, EnableGSM);
    diaSetEnabled(diaGSConfig, GSMCFG_GSMYOFFSET, EnableGSM);
    diaSetEnabled(diaGSConfig, GSMCFG_GSMFIELDFIX, EnableGSM);

    diaGetInt(diaGSConfig, GSMCFG_GSMPPAUTO, &automatic);
    diaGetInt(diaGSConfig, GSMCFG_GSMPIXELPERFECT, &manual);
    for (const auto &pp : gsmPixelPerfect) {
        const bool isSwitch = pp.row == GSMCFG_GSMPPAUTO || pp.row == GSMCFG_GSMPIXELPERFECT;
        diaSetEnabled(diaGSConfig, pp.row, offered && (isSwitch || manual));
        if (pp.label) {
            diaSetVisible(diaGSConfig, pp.label, !automatic);
            diaSetVisible(diaGSConfig, pp.row, !automatic);
        }
    }

    diaGetInt(diaGSConfig, GSMCFG_GSMWIDTH, &width);
    // Cancel gives a row what the page was filled with, also when another value was accepted since.
    if (getKeyOn(guiCancelKey()) && (width != gsmBefore.width || mode != gsmBefore.mode) && width == gsmLoaded.width && mode == gsmLoaded.mode)
        gsmBefore = gsmLoaded;
    else if (width == gsmPage.width && mode == gsmPage.mode)
        return; // the numbers stay, the ones typed by hand too
    // The numbers go by where the edit began and where it stands, not by the values it passed on the way.
    if (width <= 0 || !GSMIsPixelPerfectMode(mode) || (width == gsmBefore.forWidth && mode == gsmBefore.forMode)) {
        gsmPage = gsmBefore;
        gsmPage.width = width;
        gsmPage.mode = mode;
    } else {
        const struct GsmScale_t numbers = GSMCalcFromWidth(mode, width);
        gsmPage = {width, mode, width, mode, numbers.vck, numbers.dw, numbers.dx};
    }
    diaSetInt(diaGSConfig, GSMCFG_GSMVCK, gsmPage.vck);
    diaSetInt(diaGSConfig, GSMCFG_GSMDW, gsmPage.dw);
    diaSetInt(diaGSConfig, GSMCFG_GSMDX, gsmPage.dx);
}

static void guiGameSetGSMSettingsState(void)
{
    int previousSource = gGSMSource;

    diaGetInt(diaGSConfig, GSMCFG_GSMSOURCE, &gGSMSource);

    // update GUI to display per-game or global settings if changed
    if (previousSource != gGSMSource && gGSMSource == SETTINGS_GLOBAL) {
        config_set_t *configSet = gameMenuLoadConfig(diaGSConfig);
        configRemoveKey(configSet, CONFIG_ITEM_GSMSOURCE);
        // Also drop the game's own GSM keys. They were inert before only because the old resolver
        // never looked at them once $GSMSource was gone -- but per-key inheritance DOES look, so a
        // leftover key would silently keep overriding the global the user just switched to.
        configRemoveKey(configSet, CONFIG_ITEM_ENABLEGSM);
        configRemoveKey(configSet, CONFIG_ITEM_GSMVMODE);
        configRemoveKey(configSet, CONFIG_ITEM_GSMXOFFSET);
        configRemoveKey(configSet, CONFIG_ITEM_GSMYOFFSET);
        configRemoveKey(configSet, CONFIG_ITEM_GSMFIELDFIX);
        guiGameRemoveGSMPixelPerfect(configSet);
        guiGameLoadGSMConfig(configSet, configGetByType(CONFIG_GAME));
    } else if (previousSource != gGSMSource && gGSMSource == SETTINGS_PERGAME_MIXED) {
        // 1 -> 2 must NOT reload: the rows already hold the resolved values and saving pins them
        // all explicitly, so switching is a behavioural no-op until a row is set to Default.
        config_set_t *configSet = gameMenuLoadConfig(diaGSConfig);
        configSetInt(configSet, CONFIG_ITEM_GSMSOURCE, gGSMSource);
    } else if (previousSource != gGSMSource && gGSMSource == SETTINGS_PERGAME) {
        config_set_t *configSet = gameMenuLoadConfig(diaGSConfig);
        configSetInt(configSet, CONFIG_ITEM_GSMSOURCE, gGSMSource);
        guiGameLoadGSMConfig(configSet, configGetByType(CONFIG_GAME));
    }

    diaGetInt(diaGSConfig, GSMCFG_ENABLEGSM, &EnableGSM);
    guiGameUpdateGSMRows();
}

static int guiGameGSMUpdater(int modified)
{
    if (modified) {
        guiGameSetGSMSettingsState();
    }
    // This key gives a row the focus, and accepts what was done in it.
    if (getKeyOn(guiConfirmKey()))
        guiGameKeepGSMNumbers();

    return 0;
}

// forceGlobal: shown from Settings -> Display Settings as the GLOBAL defaults page instead of from a
// game's settings. Same dialog, source row pinned to Global, values read from and written back to
// the global config set -- that block is what every game inherits when it has no GSM keys of its own.
int guiGameShowGSConfig(int forceGlobal)
{
    // configure the enumerations
    // Third source: per-KEY inheritance. Only offered here (the GSM page); the cheats/VMC/etc
    // pages keep the original two-way choice.
    const char *settingsSource[] = {_l(_STR_GLOBAL_SETTINGS), _l(_STR_PERGAME_SETTINGS), _l(_STR_PERGAME_MIXED_SETTINGS), NULL};
    // clang-format off
    const char *gsmvmodeNames[] = {
        "NTSC",
        "NTSC Non Interlaced",
        "PAL",
        "PAL Non Interlaced",
        "PAL @60Hz",
        "PAL @60Hz Non Interlaced",
        "PS1 NTSC (HDTV 480p @60Hz)",
        "PS1 PAL (HDTV 576p @50Hz)",
        "HDTV 480p @60Hz",
        "HDTV 576p @50Hz",
        "HDTV 720p @60Hz",
        "HDTV 1080i @60Hz",
        "HDTV 1080i @60Hz Non Interlaced",
        "VGA 640x480p @60Hz",
        "VGA 640x480p @72Hz",
        "VGA 640x480p @75Hz",
        "VGA 640x480p @85Hz",
        "VGA 640x960i @60Hz",
        "VGA 800x600p @56Hz",
        "VGA 800x600p @60Hz",
        "VGA 800x600p @72Hz",
        "VGA 800x600p @75Hz",
        "VGA 800x600p @85Hz",
        "VGA 1024x768p @60Hz",
        "VGA 1024x768p @70Hz",
        "VGA 1024x768p @75Hz",
        "VGA 1024x768p @85Hz",
        "VGA 1280x1024p @60Hz",
        "VGA 1280x1024p @75Hz",
        // APPENDED last (index 29) to keep every existing $GSMVMode index
        // pointing at the same mode; stays 1:1 index-aligned with predef_vmode[] (gsm.c), which
        // guards the matching row under the SAME #ifdef. Selecting it triggers the triple-confirm
        // gate in the save path below.
#ifdef GSM_1080P
        "HDTV 1080p @60Hz (EXPERIMENTAL)",
        // Index 30: the same 1080p raster with a 4:3 window centred in it, so 4:3 games are
        // pillarboxed instead of stretched to 16:9 (issue #80). Same triple-confirm as 1080p.
        "HDTV 1080p @60Hz 4:3 (EXPERIMENTAL)",
#endif
        // "Default" = follow the global $GSMVMode. LAST, after every real mode, and never stored
        // (the save leg removes the key instead), so it cannot disturb the raw indices above.
        _l(_STR_DEFAULT),
        NULL};
    // clang-format on

    forceGlobalGSM = forceGlobal;
    if (forceGlobal) {
        // "Default" means "follow the global", which is meaningless on the page that IS the global.
        // Drop it: its index is one past the last real mode, and the global save leg writes
        // $GSMVMode verbatim, so leaving it selectable here would put an out-of-range raw index on
        // disk. diaSetEnum stops at the first NULL, so this just shortens the list.
        gsmvmodeNames[GSM_VMODE_DEFAULT_IDX] = NULL;
    }

    diaSetEnum(diaGSConfig, GSMCFG_GSMSOURCE, settingsSource);
    diaSetEnum(diaGSConfig, GSMCFG_GSMVMODE, gsmvmodeNames);
    diaSetEnabled(diaGSConfig, GSMCFG_GSMSOURCE, !forceGlobal);

    if (forceGlobal)
        guiGameLoadGSMConfig(NULL, configGetByType(CONFIG_GAME));

    guiGameUpdateGSMRows();

    int ret = diaExecuteDialog(diaGSConfig, -1, 1, &guiGameGSMUpdater);

    if (forceGlobal) {
        // The per-game page is read back later by guiGameSaveConfig; the global one has no such
        // caller, so it commits its own rows here. Only on OK -- matching guiSettingsShowLaunch().
        if (ret)
            guiGameSaveGSMGlobalConfig(configGetByType(CONFIG_GAME));
        forceGlobalGSM = 0;
    }

    return ret;
}

// CHEATS
static void guiGameSetCheatSettingsState(void)
{
    int previousSource = gCheatSource;

    diaGetInt(diaCheatConfig, CHTCFG_CHEATSOURCE, &gCheatSource);

    // update GUI to display per-game or global settings if changed
    if (previousSource != gCheatSource && gCheatSource == SETTINGS_GLOBAL) {
        config_set_t *configSet = gameMenuLoadConfig(diaCheatConfig);
        configRemoveKey(configSet, CONFIG_ITEM_CHEATSSOURCE);
        guiGameLoadCheatsConfig(configSet, configGetByType(CONFIG_GAME));
    } else if (previousSource != gCheatSource && gCheatSource == SETTINGS_PERGAME) {
        config_set_t *configSet = gameMenuLoadConfig(diaCheatConfig);
        configSetInt(configSet, CONFIG_ITEM_CHEATSSOURCE, gCheatSource);
        guiGameLoadCheatsConfig(configSet, configGetByType(CONFIG_GAME));
    }

    diaGetInt(diaCheatConfig, CHTCFG_ENABLECHEAT, &EnableCheat);
    diaGetInt(diaCheatConfig, CHTCFG_CHEATMODE, &CheatMode);
    diaGetInt(diaCheatConfig, CHTCFG_ENABLEIMAGE, &EnableImage);
    diaGetInt(diaCheatConfig, CHTCFG_ENABLEPNACH, &EnablePnach);
    diaSetEnabled(diaCheatConfig, CHTCFG_CHEATMODE, EnableCheat);
}

static int guiGameCheatUpdater(int modified)
{
    if (modified) {
        guiGameSetCheatSettingsState();
    }

    return 0;
}

void guiGameShowCheatConfig(int neutrinoCore)
{
    // configure the enumerations
    const char *settingsSource[] = {_l(_STR_GLOBAL_SETTINGS), _l(_STR_PERGAME_SETTINGS), NULL};
    const char *cheatmodeNames[] = {_l(_STR_CHEATMODEAUTO), _l(_STR_CHEATMODESELECT), NULL};

    diaSetEnum(diaCheatConfig, CHTCFG_CHEATSOURCE, settingsSource);
    diaSetEnum(diaCheatConfig, CHTCFG_CHEATMODE, cheatmodeNames);
    diaSetEnabled(diaCheatConfig, CHTCFG_CHEATMODE, EnableCheat);
    // Neutrino takes .cht codes but has no PS2RD cheat image: that row only applies to the OPL core.
    diaSetEnabled(diaCheatConfig, CHTCFG_ENABLEIMAGE, !neutrinoCore);
    diaSetEnabled(diaCheatConfig, CHTCFG_ENABLEPNACH, !neutrinoCore);

    diaExecuteDialog(diaCheatConfig, -1, 1, &guiGameCheatUpdater);
}

// PADEMU
#ifdef PADEMU
// from https://www.bluetooth.com/specifications/assigned-numbers/host-controller-interface
static const char *const bt_ver_str[] = {
    "1.0b",
    "1.1",
    "1.2",
    "2.0 + EDR",
    "2.1 + EDR",
    "3.0 + HS",
    "4.0",
    "4.1",
    "4.2",
    "5.0",
};

static const char *PadEmuPorts_enums[][5] = {
    {"1P", "2P", NULL, NULL, NULL},
    {"1A", "1B", "1C", "1D", NULL},
    {"2A", "2B", "2C", "2D", NULL},
};

constexpr int BtnBit_Off = 16;
// This enum, along with lookup tables, can be re-used anywhere an enum containing all PS2 buttons is necessary.
static const char *button_names_enum[] = {
    "Off",
    "Up", "Down", "Left", "Right",
    "L1", "R1", "L2", "R2",
    "Cross", "Circle", "Square", "Triangle",
    "L3", "R3", "Start", "Select",
    NULL};

static const char button_enum_to_bit_number[] = {
    BtnBit_Off, // Off
    DS2BtnBit_Up,
    DS2BtnBit_Down,
    DS2BtnBit_Left,
    DS2BtnBit_Right,
    DS2BtnBit_L1,
    DS2BtnBit_R1,
    DS2BtnBit_L2,
    DS2BtnBit_R2,
    DS2BtnBit_Cross,
    DS2BtnBit_Circle,
    DS2BtnBit_Square,
    DS2BtnBit_Triangle,
    DS2BtnBit_L3,
    DS2BtnBit_R3,
    DS2BtnBit_Start,
    DS2BtnBit_Select,
};

// Inverse of button_enum_to_bit_number (C++ has no out-of-order array designators, so the old
// [DS2BtnBit_x] = n table is derived instead). Unmapped bits and BtnBit_Off give 0 ("Off").
static int bitNumberToButtonEnum(int bit)
{
    for (size_t i = 1; i < sizeof(button_enum_to_bit_number); i++) {
        if (button_enum_to_bit_number[i] == bit)
            return (int)i;
    }
    return 0;
}


static u8 ds3_mac[6];
static u8 dg_mac[6];
static char ds3_str[18];
static char dg_str[18];
static char vid_str[5];
static char pid_str[5];
static char rev_str[5];
static char hci_str[26];
static char lmp_str[26];
static char man_str[5];
static int ds3macset = 0;
static int dgmacset = 0;
static int dg_discon = 0;
static int ver_set = 0, feat_set = 0;

static int forceGlobalPadEmu;
static int forceGlobalPadMacro;

static char *bdaddr_to_str(u8 *bdaddr, char *addstr)
{
    snprintf(addstr, 18, "%02X:%02X:%02X:%02X:%02X:%02X", bdaddr[0], bdaddr[1], bdaddr[2], bdaddr[3], bdaddr[4], bdaddr[5]);

    return addstr;
}

static char *hex_to_str(char *str, u16 hex)
{
    sprintf(str, "%04X", hex);

    return str;
}

static char *ver_to_str(char *str, u8 ma, u16 mi)
{
    if (ma > 9)
        ma = 9;

    sprintf(str, "%X.%04X    BT %s", ma, mi, bt_ver_str[ma]);

    return str;
}

static int oldPadEmuMode = -1;

static int guiGamePadEmuUpdater(int modified)
{
    int PadEmuMode, PadPort, PadEmuVib, PadEmuPort, PadEmuMtap, PadEmuMtapPort, PadEmuWorkaround, PadEmuDs4Clone;
    static int oldPadPort;
    int previousSource = gPadEmuSource;

    diaGetInt(diaPadEmuConfig, PADCFG_PADEMU_SOURCE, &gPadEmuSource);

    // update GUI to display per-game or global settings if changed
    if (previousSource != gPadEmuSource && gPadEmuSource == SETTINGS_GLOBAL) {
        config_set_t *configSet = gameMenuLoadConfig(diaPadEmuConfig);
        configRemoveKey(configSet, CONFIG_ITEM_PADEMUSOURCE);
        guiGameLoadPadEmuConfig(configSet, configGetByType(CONFIG_GAME));
    } else if (previousSource != gPadEmuSource && gPadEmuSource == SETTINGS_PERGAME) {
        config_set_t *configSet = gameMenuLoadConfig(diaPadEmuConfig);
        configSetInt(configSet, CONFIG_ITEM_PADEMUSOURCE, gPadEmuSource);
        guiGameLoadPadEmuConfig(configSet, configGetByType(CONFIG_GAME));
    }

    diaGetInt(diaPadEmuConfig, PADCFG_PADEMU_ENABLE, &EnablePadEmu);
    diaGetInt(diaPadEmuConfig, PADCFG_PADEMU_MODE, &PadEmuMode);
    diaGetInt(diaPadEmuConfig, PADCFG_PADPORT, &PadPort);
    diaGetInt(diaPadEmuConfig, PADCFG_PADEMU_PORT, &PadEmuPort);
    diaGetInt(diaPadEmuConfig, PADCFG_PADEMU_VIB, &PadEmuVib);

    diaGetInt(diaPadEmuConfig, PADCFG_PADEMU_MTAP, &PadEmuMtap);
    diaGetInt(diaPadEmuConfig, PADCFG_PADEMU_MTAP_PORT, &PadEmuMtapPort);
    diaGetInt(diaPadEmuConfig, PADCFG_PADEMU_WORKAROUND, &PadEmuWorkaround);
    diaGetInt(diaPadEmuConfig, PADCFG_PADEMU_DS4CLONE, &PadEmuDs4Clone);

    int isNetPad = 0;
#ifdef RETROACHIEVEMENTS
    isNetPad = (PadEmuMode == PADEMU_SOURCE_NET);
#endif
    if (PadEmuMode != oldPadEmuMode) {
        modified = 1;
        oldPadEmuMode = PadEmuMode;
    }
    int activeMtap = PadEmuMtap && !isNetPad;

    diaSetEnabled(diaPadEmuConfig, PADCFG_PADEMU_MTAP, EnablePadEmu && !isNetPad);
    diaSetEnabled(diaPadEmuConfig, PADCFG_PADEMU_MTAP_PORT, EnablePadEmu && activeMtap);

    diaSetEnabled(diaPadEmuConfig, PADCFG_PADEMU_MODE, EnablePadEmu);

    diaSetEnabled(diaPadEmuConfig, PADCFG_PADPORT, EnablePadEmu);
    diaSetEnabled(diaPadEmuConfig, PADCFG_PADEMU_VIB, PadEmuPort & EnablePadEmu);

    diaSetVisible(diaPadEmuConfig, PADCFG_USBDG_MAC, (PadEmuMode == 1) & EnablePadEmu);
    diaSetVisible(diaPadEmuConfig, PADCFG_PAD_MAC, (PadEmuMode == 1) & EnablePadEmu);
    diaSetVisible(diaPadEmuConfig, PADCFG_PAIR, (PadEmuMode == 1) & EnablePadEmu);

    diaSetVisible(diaPadEmuConfig, PADCFG_USBDG_MAC_STR, (PadEmuMode == 1) & EnablePadEmu);
    diaSetVisible(diaPadEmuConfig, PADCFG_PAD_MAC_STR, (PadEmuMode == 1) & EnablePadEmu);
    diaSetVisible(diaPadEmuConfig, PADCFG_PAIR_STR, (PadEmuMode == 1) & EnablePadEmu);

    diaSetVisible(diaPadEmuConfig, PADCFG_BTINFO, (PadEmuMode == 1) & EnablePadEmu);
    diaSetVisible(diaPadEmuConfig, PADCFG_PADEMU_WORKAROUND, (PadEmuMode == 1) & EnablePadEmu);
    diaSetVisible(diaPadEmuConfig, PADCFG_PADEMU_WORKAROUND_STR, (PadEmuMode == 1) & EnablePadEmu);
    // USB mode only, and usable only while Controller Emulation is on (set globally it also covers the OPL menu).
    diaSetVisible(diaPadEmuConfig, PADCFG_PADEMU_DS4CLONE, PadEmuMode == 0);
    diaSetVisible(diaPadEmuConfig, PADCFG_PADEMU_DS4CLONE_STR, PadEmuMode == 0);
    diaSetEnabled(diaPadEmuConfig, PADCFG_PADEMU_DS4CLONE, EnablePadEmu);

    if (modified) {
        if (activeMtap) {
            diaSetEnum(diaPadEmuConfig, PADCFG_PADPORT, PadEmuPorts_enums[PadEmuMtapPort]);
            diaSetEnabled(diaPadEmuConfig, PADCFG_PADEMU_PORT, (PadPort == 0) & EnablePadEmu);
            PadEmuSettings |= 0x00000E00;
        } else {
            diaSetEnum(diaPadEmuConfig, PADCFG_PADPORT, PadEmuPorts_enums[0]);
            diaSetEnabled(diaPadEmuConfig, PADCFG_PADEMU_PORT, EnablePadEmu);
            PadEmuSettings &= 0xFFFF03FF;
            if (PadPort > 1) {
                PadPort = 0;
                diaSetInt(diaPadEmuConfig, PADCFG_PADPORT, PadPort);
            }
        }

        if (PadPort != oldPadPort) {
            diaSetInt(diaPadEmuConfig, PADCFG_PADEMU_PORT, (PadEmuSettings >> (8 + PadPort)) & 1);
            diaSetInt(diaPadEmuConfig, PADCFG_PADEMU_VIB, (PadEmuSettings >> (16 + PadPort)) & 1);

            oldPadPort = PadPort;
        }
    }

    PadEmuSettings &= ~0xFF; // the source is a value, not bits: Bluetooth (1) then network (2) must not make 3
    PadEmuSettings |= PadEmuMode | (PadEmuPort << (8 + PadPort)) | (PadEmuVib << (16 + PadPort)) | (activeMtap << 24) | ((PadEmuMtapPort - 1) << 25) | (PadEmuWorkaround << 26) | (PadEmuDs4Clone << 27);
    PadEmuSettings &= (~(PadEmuMode ? 0 : 1) & ~(!PadEmuPort << (8 + PadPort)) & ~(!PadEmuVib << (16 + PadPort)) & ~(!activeMtap << 24) & ~(!(PadEmuMtapPort - 1) << 25) & ~(!PadEmuWorkaround << 26) & ~(!PadEmuDs4Clone << 27));
    if (isNetPad)
        PadEmuSettings &= 0xFFFF03FF;

    if (PadEmuMode == 1) {
        if (ds34bt_get_status(0) & DS34BT_STATE_USB_CONFIGURED) {
            if (dg_discon) {
                dgmacset = 0;
                dg_discon = 0;
            }
            if (!dgmacset) {
                if (ds34bt_get_bdaddr(dg_mac)) {
                    dgmacset = 1;
                    diaSetLabel(diaPadEmuConfig, PADCFG_USBDG_MAC, bdaddr_to_str(dg_mac, dg_str));
                } else {
                    dgmacset = 0;
                }
            }
        } else {
            dg_discon = 1;
        }

        if (!dgmacset) {
            diaSetLabel(diaPadEmuConfig, PADCFG_USBDG_MAC, _l(_STR_NOT_CONNECTED));
        }

        if (ds34usb_get_status(0) & DS34USB_STATE_RUNNING) {
            if (!ds3macset) {
                if (ds34usb_get_bdaddr(0, ds3_mac)) {
                    ds3macset = 1;
                    diaSetLabel(diaPadEmuConfig, PADCFG_PAD_MAC, bdaddr_to_str(ds3_mac, ds3_str));
                } else {
                    ds3macset = 0;
                }
            }
        } else {
            diaSetLabel(diaPadEmuConfig, PADCFG_PAD_MAC, _l(_STR_NOT_CONNECTED));
            ds3macset = 0;
        }
    }

    return 0;
}

static int guiGamePadEmuInfoUpdater(int modified)
{
    hci_information_t info;
    u8 feat[8];
    int i, j;
    u8 data;
    int supported;

    if (ds34bt_get_status(0) & DS34BT_STATE_USB_CONFIGURED) {
        if (!ver_set) {
            if (ds34bt_get_version(&info)) {
                ver_set = 1;
                diaSetLabel(diaPadEmuInfo, PADCFG_VID, hex_to_str(vid_str, info.vid));
                diaSetLabel(diaPadEmuInfo, PADCFG_PID, hex_to_str(pid_str, info.pid));
                diaSetLabel(diaPadEmuInfo, PADCFG_REV, hex_to_str(rev_str, info.rev));
                diaSetLabel(diaPadEmuInfo, PADCFG_HCIVER, ver_to_str(hci_str, info.hci_ver, info.hci_rev));
                diaSetLabel(diaPadEmuInfo, PADCFG_LMPVER, ver_to_str(lmp_str, info.lmp_ver, info.lmp_subver));
                diaSetLabel(diaPadEmuInfo, PADCFG_MANID, hex_to_str(man_str, info.mf_name));
            } else {
                ver_set = 0;
            }
        }

        if (!feat_set) {
            if (ds34bt_get_features(feat)) {
                feat_set = 1;
                supported = 0;
                for (i = 0, j = 0; i < 64; i++) {
                    data = (feat[j] >> (i - j * 8)) & 1;
                    diaSetLabel(diaPadEmuInfo, PADCFG_FEAT_START + i, _l(_STR_NO - data));
                    j = (i + 1) / 8;
                    if (i == 25 || i == 26 || i == 39) {
                        if (data)
                            supported++;
                    }
                }
                if (supported == 3)
                    diaSetLabel(diaPadEmuInfo, PADCFG_BT_SUPPORTED, _l(_STR_BT_SUPPORTED));
                else
                    diaSetLabel(diaPadEmuInfo, PADCFG_BT_SUPPORTED, _l(_STR_BT_NOTSUPPORTED));
            } else {
                feat_set = 0;
            }
        }
    } else {
        ver_set = 0;
        feat_set = 0;
    }

    return 0;
}

void guiGameShowPadEmuConfig(int forceGlobal)
{
    const char *settingsSource[] = {_l(_STR_GLOBAL_SETTINGS), _l(_STR_PERGAME_SETTINGS), NULL};
#ifdef RETROACHIEVEMENTS
    const char *PadEmuModes[] = {_l(_STR_DS34USB_MODE), _l(_STR_DS34BT_MODE), _l(_STR_NETPAD_MODE), NULL};
#else
    const char *PadEmuModes[] = {_l(_STR_DS34USB_MODE), _l(_STR_DS34BT_MODE), NULL};
#endif

    int PadEmuMtap, PadEmuMtapPort, i;

    forceGlobalPadEmu = forceGlobal;
    oldPadEmuMode = -1;
    diaSetEnabled(diaPadEmuConfig, PADCFG_PADEMU_SOURCE, !forceGlobalPadEmu);

    if (forceGlobalPadEmu)
        guiGameLoadPadEmuConfig(NULL, configGetByType(CONFIG_GAME));

    diaSetEnum(diaPadEmuConfig, PADCFG_PADEMU_SOURCE, settingsSource);
    diaSetEnum(diaPadEmuConfig, PADCFG_PADEMU_MODE, PadEmuModes);

    PadEmuMtap = (PadEmuSettings >> 24) & 1;
    PadEmuMtapPort = ((PadEmuSettings >> 25) & 1) + 1;
    int isNetPad = 0;
#ifdef RETROACHIEVEMENTS
    isNetPad = ((PadEmuSettings & 0xFF) == PADEMU_SOURCE_NET);
#endif

    diaSetEnabled(diaPadEmuConfig, PADCFG_PADEMU_PORT, EnablePadEmu);

    diaSetVisible(diaPadEmuConfig, PADCFG_USBDG_MAC, PadEmuSettings & EnablePadEmu);
    diaSetVisible(diaPadEmuConfig, PADCFG_PAD_MAC, PadEmuSettings & EnablePadEmu);
    diaSetVisible(diaPadEmuConfig, PADCFG_PAIR, PadEmuSettings & EnablePadEmu);

    diaSetVisible(diaPadEmuConfig, PADCFG_USBDG_MAC_STR, PadEmuSettings & EnablePadEmu);
    diaSetVisible(diaPadEmuConfig, PADCFG_PAD_MAC_STR, PadEmuSettings & EnablePadEmu);
    diaSetVisible(diaPadEmuConfig, PADCFG_PAIR_STR, PadEmuSettings & EnablePadEmu);

    diaSetVisible(diaPadEmuConfig, PADCFG_BTINFO, PadEmuSettings & EnablePadEmu);
    diaSetVisible(diaPadEmuConfig, PADCFG_PADEMU_WORKAROUND, PadEmuSettings & EnablePadEmu);
    diaSetVisible(diaPadEmuConfig, PADCFG_PADEMU_WORKAROUND_STR, PadEmuSettings & EnablePadEmu);
    diaSetVisible(diaPadEmuConfig, PADCFG_PADEMU_DS4CLONE, (PadEmuSettings & 0xFF) == 0);
    diaSetVisible(diaPadEmuConfig, PADCFG_PADEMU_DS4CLONE_STR, (PadEmuSettings & 0xFF) == 0);
    diaSetEnabled(diaPadEmuConfig, PADCFG_PADEMU_DS4CLONE, EnablePadEmu);

    if (PadEmuMtap && !isNetPad) {
        diaSetEnum(diaPadEmuConfig, PADCFG_PADPORT, PadEmuPorts_enums[PadEmuMtapPort]);
        PadEmuSettings |= 0x00000E00;
    } else {
        diaSetEnum(diaPadEmuConfig, PADCFG_PADPORT, PadEmuPorts_enums[0]);
        PadEmuSettings &= 0xFFFF03FF;
    }

    int result = -1;

    while (result != 0) {
        result = diaExecuteDialog(diaPadEmuConfig, result, 1, &guiGamePadEmuUpdater);

        if (result == PADCFG_PAIR) {
            if (ds3macset && dgmacset) {
                if (ds34usb_get_status(0) & DS34USB_STATE_RUNNING) {
                    if (ds34usb_set_bdaddr(0, dg_mac))
                        ds3macset = 0;
                }
            }
        }

        if (result == PADCFG_BTINFO) {
            for (i = PADCFG_FEAT_START; i < PADCFG_FEAT_END; i++)
                diaSetLabel(diaPadEmuInfo, i, _l(_STR_NO));

            diaSetLabel(diaPadEmuInfo, PADCFG_VID, _l(_STR_NOT_CONNECTED));
            diaSetLabel(diaPadEmuInfo, PADCFG_PID, _l(_STR_NOT_CONNECTED));
            diaSetLabel(diaPadEmuInfo, PADCFG_REV, _l(_STR_NOT_CONNECTED));
            diaSetLabel(diaPadEmuInfo, PADCFG_HCIVER, _l(_STR_NOT_CONNECTED));
            diaSetLabel(diaPadEmuInfo, PADCFG_LMPVER, _l(_STR_NOT_CONNECTED));
            diaSetLabel(diaPadEmuInfo, PADCFG_MANID, _l(_STR_NOT_CONNECTED));
            diaSetLabel(diaPadEmuInfo, PADCFG_BT_SUPPORTED, _l(_STR_NOT_CONNECTED));
            ver_set = 0;
            feat_set = 0;
            diaExecuteDialog(diaPadEmuInfo, -1, 1, &guiGamePadEmuInfoUpdater);
        }

        if (result == UIID_BTN_OK)
            break;
    }
}

static int guiGamePadMacroUpdater(int modified)
{
    int previousSource = gPadMacroSource;
    diaGetInt(diaPadMacroConfig, PADMACRO_CFG_SOURCE, &gPadMacroSource);

    // update GUI to display per-game or global settings if changed
    if (previousSource != gPadMacroSource && gPadMacroSource == SETTINGS_GLOBAL) {
        config_set_t *configSet = gameMenuLoadConfig(diaPadMacroConfig);
        configRemoveKey(configSet, CONFIG_ITEM_PADMACROSOURCE);
        guiGameLoadPadMacroConfig(configSet, configGetByType(CONFIG_GAME));
    } else if (previousSource != gPadMacroSource && gPadMacroSource == SETTINGS_PERGAME) {
        config_set_t *configSet = gameMenuLoadConfig(diaPadMacroConfig);
        configSetInt(configSet, CONFIG_ITEM_PADMACROSOURCE, gPadMacroSource);
        guiGameLoadPadMacroConfig(configSet, configGetByType(CONFIG_GAME));
    }

    int slowdown_l, slowdown_r;
    diaGetInt(diaPadMacroConfig, PADMACRO_SLOWDOWN_L, &slowdown_l);
    PadMacroSettings.l_slowdown_enable = slowdown_l != 0 ? 1 : 0;
    PadMacroSettings.left_stick_slowdown = button_enum_to_bit_number[slowdown_l];

    diaGetInt(diaPadMacroConfig, PADMACRO_SLOWDOWN_R, &slowdown_r);
    PadMacroSettings.r_slowdown_enable = slowdown_r != 0 ? 1 : 0;
    PadMacroSettings.right_stick_slowdown = button_enum_to_bit_number[slowdown_r];

    int toggle_l, toggle_r;
    diaGetInt(diaPadMacroConfig, PADMACRO_SLOWDOWN_TOGGLE_L, &toggle_l);
    PadMacroSettings.l_slowdown_toggle = toggle_l;
    diaGetInt(diaPadMacroConfig, PADMACRO_SLOWDOWN_TOGGLE_R, &toggle_r);
    PadMacroSettings.r_slowdown_toggle = toggle_r;

    int lx_invert, ly_invert, rx_invert, ry_invert;
    diaGetInt(diaPadMacroConfig, PADMACRO_INVERT_LX, &lx_invert);
    PadMacroSettings.lx_invert = lx_invert;
    diaGetInt(diaPadMacroConfig, PADMACRO_INVERT_LY, &ly_invert);
    PadMacroSettings.ly_invert = ly_invert;
    diaGetInt(diaPadMacroConfig, PADMACRO_INVERT_RX, &rx_invert);
    PadMacroSettings.rx_invert = rx_invert;
    diaGetInt(diaPadMacroConfig, PADMACRO_INVERT_RY, &ry_invert);
    PadMacroSettings.ry_invert = ry_invert;

    int turbo_speed;
    diaGetInt(diaPadMacroConfig, PADMACRO_TURBO_SPEED, &turbo_speed);
    PadMacroSettings.turbo_speed = 4 - turbo_speed;

    return 0;
}

void guiGameShowPadMacroConfig(int forceGlobal)
{
    const char *settingsSource[] = {_l(_STR_GLOBAL_SETTINGS), _l(_STR_PERGAME_SETTINGS), NULL};
    forceGlobalPadMacro = forceGlobal;
    diaSetEnabled(diaPadMacroConfig, PADMACRO_CFG_SOURCE, !forceGlobalPadMacro);

    if (forceGlobalPadMacro) {
        guiGameLoadPadMacroConfig(NULL, configGetByType(CONFIG_GAME));
    }

    diaSetEnum(diaPadMacroConfig, PADMACRO_CFG_SOURCE, settingsSource);
    diaSetEnum(diaPadMacroConfig, PADMACRO_SLOWDOWN_L, button_names_enum);
    diaSetEnum(diaPadMacroConfig, PADMACRO_SLOWDOWN_R, button_names_enum);
    const char *toggle_enum[] = {_l(_STR_ACT_WHILE_PRESSED), _l(_STR_ACT_TOGGLED), NULL};
    diaSetEnum(diaPadMacroConfig, PADMACRO_SLOWDOWN_TOGGLE_L, toggle_enum);
    diaSetEnum(diaPadMacroConfig, PADMACRO_SLOWDOWN_TOGGLE_R, toggle_enum);

    int result = -1;
    while (result != 0) {
        result = diaExecuteDialog(diaPadMacroConfig, result, 1, &guiGamePadMacroUpdater);

        if (result == UIID_BTN_OK)
            break;
    }
}

static int guiGameSavePadEmuGameConfig(config_set_t *configSet, int result)
{
    if (gPadEmuSource == SETTINGS_PERGAME) {
        diaGetInt(diaPadEmuConfig, PADCFG_PADEMU_ENABLE, &EnablePadEmu);

        result = configSetInt(configSet, CONFIG_ITEM_PADEMUSOURCE, gPadEmuSource);
        if (EnablePadEmu != 0)
            result = configSetInt(configSet, CONFIG_ITEM_ENABLEPADEMU, EnablePadEmu);
        else
            configRemoveKey(configSet, CONFIG_ITEM_ENABLEPADEMU);

        if (PadEmuSettings != 0)
            result = configSetInt(configSet, CONFIG_ITEM_PADEMUSETTINGS, PadEmuSettings);
        else
            configRemoveKey(configSet, CONFIG_ITEM_PADEMUSETTINGS);
    }

    return result;
}

static int guiGameSavePadMacroGameConfig(config_set_t *configSet, int result)
{
    if (gPadMacroSource == SETTINGS_PERGAME) {
        result = configSetInt(configSet, CONFIG_ITEM_PADMACROSOURCE, gPadMacroSource);
        if (PadMacroSettings.raw != 0)
            result = configSetInt(configSet, CONFIG_ITEM_PADMACROSETTINGS, PadMacroSettings.raw);
        else
            configRemoveKey(configSet, CONFIG_ITEM_PADMACROSETTINGS);
    }

    return result;
}

void guiGameSavePadEmuGlobalConfig(config_set_t *configGame)
{
    if (gPadEmuSource == SETTINGS_GLOBAL) {
        configSetInt(configGame, CONFIG_ITEM_ENABLEPADEMU, EnablePadEmu);
        configSetInt(configGame, CONFIG_ITEM_PADEMUSETTINGS, PadEmuSettings);
        padApplyDs4CloneFromConfig(); // the menu's own pad driver follows the saved settings
    }
}

void guiGameSavePadMacroGlobalConfig(config_set_t *configGame)
{
    if (gPadMacroSource == SETTINGS_GLOBAL) {
        configSetInt(configGame, CONFIG_ITEM_PADMACROSETTINGS, PadMacroSettings.raw);
    }
}
#endif

// A FAV item must expose its SOURCE's flags (e.g. HDD DMA support), not the FAV list's (0).
static unsigned char gameEffectiveFlags(item_list_t *support)
{
    if (support == NULL)
        return 0;
    return (support->mode == FAV_MODE) ? favGetFlags(support) : support->flags;
}

// Core-aware per-game settings: grey the rows the selected Loader Core does not honor.
// Neutrino 1.9 marks MODE1, MODE2 and MODE5 NOP; modes 4/6/8/9 are OPL-only.
// Only Mode 3 is shared; Neutrino-only Modes 7 and 10 map to -gc=7 and -gc=0.
// RiptOPL Mode 9 remains its OPL-only per-game seek delay; Neutrino MODE9 is a NOP,
// not an equivalent flag. The launch converter independently filters unsupported bits.
// Under the OPL core, the Neutrino Args field is never read. See docs/NEUTRINO.md.
// Device capability for the -bsdfs row: set once per dialog entry in guiGameShowCompatConfig
// (which has the item_list_t), then AND-ed into the core-aware grey below. Needed because the
// updater re-runs guiGameSetCoreAwareState on EVERY dialog change with no device handle -- a
// one-shot diaSetEnabled here would be clobbered (same pattern as the UDPBD loader lock).
static int bsdfsDeviceCapable = 1;
static int ilinkIdNativeCapable = 1;
// VCD (PS1) view: launches ONLY via POPSTARTER -- never OPL's core nor Neutrino. Set once per dialog
// entry (same one-shot pattern as bsdfsDeviceCapable) so the core-aware grey keeps every Neutrino-only
// row greyed for a VCD game even when the global default core is Neutrino (the locked "Default" row
// would otherwise resolve to the global and un-grey them).
static int coreNeverNeutrino = 0;
static int compatDefaultCore = 0;
static int compatShownNeutrino = 0;
static int compatTitleDefaults[2]; // OPL, Neutrino, both for the selected source device
static int compatDisplayedModes;
static int compatEditedModes;
static bool compatModesExplicit;

// Appended "Default" (follow the global) enum indices for the per-game Neutrino Video / GSM-comp
// pickers: values 0..5 / 0..3 persist 1:1 (system.c gsmVideoTokens); "Default" removes the key so
// the launch legs fall back to gNeutrinoVideoDefault/gNeutrinoGsmCompDefault (Loader Core pattern).
constexpr int NEUTRINO_VIDEO_DEFAULT_IDX = 6;
constexpr int NEUTRINO_GSMCOMP_DEFAULT_IDX = 4;

// Indices of the appended "HDTV 1080p @60Hz (EXPERIMENTAL)" and "HDTV 1080p @60Hz 4:3 (EXPERIMENTAL)"
// entries in gsmvmodeNames[] / predef_vmode[] (both 31 long, last index 30). GSM1080P now defaults
// to 1, so every SHIPPED build has these entries and the list length no longer varies between
// published flavours. Selecting either must clear a triple-confirm before it is saved.
#ifdef GSM_1080P
constexpr int GSM_VMODE_1080P_IDX = 29;
constexpr int GSM_VMODE_1080P_43_IDX = 30;

// 1080p is GSM-synthetic and hardware-confirmed, but it remains a non-standard raster that not every
// display accepts. Force a THREE-STEP confirmation before it can reach disk, because a display that
// cannot sync leaves the user with a black screen and no way to undo it from the console. Only fires
// when the user actually chose 1080p AND left GSM enabled.
// Shared by the per-game and the global save legs -- the global one is the wider blast radius of
// the two, since it is what every game with no GSM keys of its own inherits.
//
// Only asks when the (GSM on, 1080p mode) pair is NEW compared with what the page loaded. A game that
// follows a global already set to 1080p shows that mode in its picker, and saving any unrelated
// setting of that game must not re-ask -- and declining must not write mode 0 into the global, which
// every other game inherits. Declining restores what the page loaded instead.
static int sLoadedEnableGSM;
static int sLoadedGSMVMode;

static void guiGameConfirmGSM1080p(void)
{
    if (EnableGSM != 0 && (GSMVMode == GSM_VMODE_1080P_IDX || GSMVMode == GSM_VMODE_1080P_43_IDX)) {
        if (sLoadedEnableGSM != 0 && sLoadedGSMVMode == GSMVMode)
            return; // unchanged since the page was loaded: already confirmed when it was chosen
        if (!guiMsgBox(_l(_STR_GSM_1080P_WARNING), 1, NULL) ||
            !guiMsgBox(_l(_STR_GSM_1080P_PROCEED), 1, NULL) ||
            !guiMsgBox(_l(_STR_GSM_1080P_SURE), 1, NULL)) {
            // cancelled at some step -> put back the pair the page loaded. A loaded 1080p mode was
            // already confirmed when it was chosen, so it is safe to return to; and restoring the
            // enable flag too means a decline cannot switch GSM on for a mode that was off.
            EnableGSM = sLoadedEnableGSM;
            GSMVMode = sLoadedGSMVMode;
            diaSetInt(diaGSConfig, GSMCFG_ENABLEGSM, EnableGSM);
            diaSetInt(diaGSConfig, GSMCFG_GSMVMODE, GSMVMode);
        }
    }
}
#endif

// Commits the GSM rows straight into the GLOBAL config set. Used only by the Display Settings
// defaults page: the per-game page is read back by guiGameSaveConfig() instead. Deliberately NOT
// driven off the statics at Save Settings time -- statics left over from a game's settings visit
// (or never loaded at all on a fresh boot) would silently overwrite the global block with zeros.
static void guiGameSaveGSMGlobalConfig(config_set_t *configGame)
{
    diaGetInt(diaGSConfig, GSMCFG_ENABLEGSM, &EnableGSM);
    diaGetInt(diaGSConfig, GSMCFG_GSMVMODE, &GSMVMode);
    diaGetInt(diaGSConfig, GSMCFG_GSMXOFFSET, &GSMXOffset);
    diaGetInt(diaGSConfig, GSMCFG_GSMYOFFSET, &GSMYOffset);
    diaGetInt(diaGSConfig, GSMCFG_GSMFIELDFIX, &GSMFIELDFix);

#ifdef GSM_1080P
    guiGameConfirmGSM1080p();
#endif

    configSetInt(configGame, CONFIG_ITEM_ENABLEGSM, EnableGSM);
    configSetInt(configGame, CONFIG_ITEM_GSMVMODE, GSMVMode);
    configSetInt(configGame, CONFIG_ITEM_GSMXOFFSET, GSMXOffset);
    configSetInt(configGame, CONFIG_ITEM_GSMYOFFSET, GSMYOffset);
    configSetInt(configGame, CONFIG_ITEM_GSMFIELDFIX, GSMFIELDFix);
    guiGameSaveGSMPixelPerfect(configGame, false);
}

// Resolve the Compatibility dialog's Loader row against the source's default.
static int guiGameDialogCoreIsNeutrino(int neverNeutrino, int defaultCore)
{
    int coreChoice = 0;

    if (neverNeutrino)
        return 0;
    diaGetInt(diaCompatConfig, COMPAT_LOADER, &coreChoice);
    return (coreChoice == 1) || (coreChoice == 2 && defaultCore == 1);
}

bool guiGameUsesRetroplore(void)
{
    return retroploreAvailable && coreLoader >= RETROPLORE_FIRST_CHOICE;
}

/* Read before changing any configuration; an invalid edit must not be saved. */
static int guiGameReadILinkID(char normalized[17])
{
    static const char hex[] = "0123456789ABCDEF";
    char text[32];
    u8 id[8];
    int i, result;
    normalized[0] = '\0';
    if (!ilinkIdNativeCapable)
        return 0;
    diaGetString(diaCompatConfig, COMPAT_ILINK_ID, text, sizeof(text));
    result = oplParseILinkID(text, id);
    if (result > 0) {
        for (i = 0; i < 8; i++) {
            normalized[i * 2] = hex[id[i] >> 4];
            normalized[i * 2 + 1] = hex[id[i] & 15];
        }
        normalized[16] = '\0';
    }
    return result;
}

static int guiGameReadCompatModes()
{
    int modes = 0;
    for (int i = 0; i < COMPAT_MODE_COUNT; ++i) {
        int enabled = 0;
        diaGetInt(diaCompatConfig, COMPAT_MODE_BASE + i, &enabled);
        if (enabled)
            modes |= 1 << i;
    }
    return modes;
}

static void guiGameSetCompatModes(int modes)
{
    for (int i = 0; i < COMPAT_MODE_COUNT; ++i)
        diaSetInt(diaCompatConfig, COMPAT_MODE_BASE + i, (modes & (1 << i)) != 0);
}

static void guiGameRefreshCompatDefaults(int neutrino)
{
    if (!compatModesExplicit) {
        const int selected = guiGameReadCompatModes();
        const int changed = selected ^ compatDisplayedModes;
        // Keep deliberate edits across core switches, even if a different core has that same default.
        compatEditedModes = (compatEditedModes & ~changed) |
                            (changed & (selected ^ compatTitleDefaults[compatShownNeutrino]));
        compatDisplayedModes = selected;
        if (neutrino != compatShownNeutrino) {
            compatDisplayedModes = (selected & compatEditedModes) |
                                   (compatTitleDefaults[neutrino] & ~compatEditedModes);
            guiGameSetCompatModes(compatDisplayedModes);
        }
    }
    compatShownNeutrino = neutrino;
}

static bool guiGameInheritsCompatModes(int modes)
{
    return !compatModesExplicit && compatEditedModes == 0 && modes == compatTitleDefaults[compatShownNeutrino];
}

// Virtual Hard Drive is a switch for the -ata0= argument: the game's own or, where it has none, the one for every game.
static bool neutrinoDriveSet(const char *args, bool otherwise)
{
    neutrino_args_t na;
    neutrinoArgsParse(args, &na);
    return na.ata0[0] ? strcmp(na.ata0, "no") != 0 : otherwise;
}

static void guiGameShowNeutrinoDrive(void)
{
    diaSetInt(diaCompatConfig, COMPAT_NEUTRINO_HDD, neutrinoDriveSet(neutrinoArgs, neutrinoDriveSet(gNeutrinoArgs, false)));
}

static void guiGameApplyNeutrinoDrive(void)
{
    const bool everyGame = neutrinoDriveSet(gNeutrinoArgs, false);
    int on = 0;
    diaGetInt(diaCompatConfig, COMPAT_NEUTRINO_HDD, &on);
    if ((on != 0) == neutrinoDriveSet(neutrinoArgs, everyGame))
        return;
    neutrino_args_t na;
    char args[sizeof(neutrinoArgs)];
    neutrinoArgsParse(neutrinoArgs, &na);
    snprintf(na.ata0, sizeof(na.ata0), "%s", (on != 0) == everyGame ? "" : on ? "HDD/hdd0.img" : "no");
    if (neutrinoArgsAssemble(&na, args, sizeof(args)))
        snprintf(neutrinoArgs, sizeof(neutrinoArgs), "%s", args);
    guiGameShowNeutrinoDrive(); // still off when the arguments have no room for it
}

static void guiGameSetCoreAwareState(void)
{
    const int neutrino = guiGameDialogCoreIsNeutrino(coreNeverNeutrino, compatDefaultCore);
    int choice = 0;
    diaGetInt(diaCompatConfig, COMPAT_LOADER, &choice);
    const bool retroplore = retroploreAvailable && choice >= RETROPLORE_FIRST_CHOICE;
    diaSetVisible(diaCompatConfig, COMPAT_RETROPLORE_SETTINGS, retroplore);
    guiGameRefreshCompatDefaults(neutrino);
    int neutrinoVideo = 0;
    diaGetInt(diaCompatConfig, COMPAT_NEUTRINO_VIDEO, &neutrinoVideo);
    // Resolve the "Default" row to the global it follows, so the comp-half grey below reflects the
    // EFFECTIVE video mode (a game on "Default" with a non-Off global default has a live comp row).
    if (neutrinoVideo == NEUTRINO_VIDEO_DEFAULT_IDX)
        neutrinoVideo = gNeutrinoVideoDefault;

    diaSetEnabled(diaCompatConfig, COMPAT_ILINK_ID, ilinkIdNativeCapable);
    diaSetEnabled(diaCompatConfig, COMPAT_NEUTRINO_ARGS, neutrino);  // Neutrino-only field
    diaSetEnabled(diaCompatConfig, COMPAT_NEUTRINO_VIDEO, neutrino); // Neutrino-only -gsm video mode
    // The ":c" comp half is only ever emitted alongside a video mode (-gsm=v:c grammar), so it also
    // greys while the effective Neutrino Video is Off -- the updater re-runs this on every change.
    diaSetEnabled(diaCompatConfig, COMPAT_NEUTRINO_GSMCOMP, neutrino && neutrinoVideo != 0);
    // -bsdfs override: Neutrino-only AND block-backed-device-only (mmce/udpfs have no fs layer;
    // APA is always hdl). The launch side guards independently -- this grey is just honest UI.
    diaSetEnabled(diaCompatConfig, COMPAT_NEUTRINO_BSDFS, neutrino && bsdfsDeviceCapable);
    diaSetEnabled(diaCompatConfig, COMPAT_NEUTRINO_HDD, neutrino);
    for (int i = 0; i < 10; ++i)
        diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + i, 1);
    diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + 0, !neutrino); // Mode 1 Accurate Reads: Neutrino MODE1 is NOP
    diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + 1, !neutrino); // Mode 2 Synchronous Reads: Neutrino MODE2 is NOP
    diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + 3, !neutrino); // Mode 4 Skip Videos: OPL core only
    diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + 4, !neutrino); // Mode 5 DVD-DL: Neutrino MODE5 is NOP
#ifndef RETROACHIEVEMENTS
    diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + 5, !neutrino); // Mode 6 Disable IGR: only the RA kit's Neutrino has one
#endif
    diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + 6, neutrino);  // Mode 7 -gc=7 fix buffer overrun: Neutrino only
    diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + 7, !neutrino); // Mode 8 Slow Reads: OPL core only
    diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + 8, !neutrino); // Mode 9 Seek Delay: OPL core only
    diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + 9, neutrino);  // Mode 10 -gc=0 fast reads: Neutrino only
    if (retroplore) {
        for (int i = 0; i < 10; ++i)
            diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + i, 0);
    }
}

static int guiGameCompatUpdater(int modified)
{
    if (modified) {
        guiGameApplyNeutrinoDrive();
        guiGameSetCoreAwareState();
    }
    return 0;
}

void guiGameShowCompatConfig(int id, item_list_t *support, config_set_t *configSet)
{
    int sourceMode = support == NULL           ? -1 :
                     support->mode == FAV_MODE ? favGetItemSourceMode(id) :
                                                 support->mode;

    // static, NOT block-scoped: diaSetEnum stores the raw pointer and diaCompatConfig keeps
    // re-rendering it (reshow_compat loop below). Block-locals dangled at the closing brace and
    // the compiler reused their stack slot for the sibling arrays below -- on hardware the DMA
    // row rendered the Neutrino video-mode list (issue #154, Blade). Upstream has the same
    // block-scoped UB but no later arrays to reuse the slot, which is why it shows correct
    // strings by luck. Literals only (no _l()), so static storage is safe across languages.
    static const char *dmaModesFull[] = {"MDMA 0", "MDMA 1", "MDMA 2", "UDMA 0", "UDMA 1", "UDMA 2", "UDMA 3", "UDMA 4", NULL};
    static const char *dmaModesNone[] = {NULL};
    if (gameEffectiveFlags(support) & MODE_FLAG_COMPAT_DMA)
        diaSetEnum(diaCompatConfig, COMPAT_DMA, dmaModesFull);
    else
        diaSetEnum(diaCompatConfig, COMPAT_DMA, dmaModesNone);

    // Keep 0/1 aligned with the stored $CoreLoader values. "Default" (2) names the source's default.
    static char loaderDefault[48];
    const char *loaders[] = {"<OPL>", "Neutrino", loaderDefault, NULL};
    const char *retroLoaders[] = {"<OPL>", "Neutrino", loaderDefault, "retrOPLore 093", "retrOPLore 093plus", NULL};
    retroploreAvailable = support != NULL && libListRowView(support, id) == LIB_VIEW_ISO && retroploreGameSource(sourceMode);
    diaSetEnum(diaCompatConfig, COMPAT_LOADER, retroploreAvailable ? retroLoaders : loaders);

    // Indices map 1:1 onto system.c's gsmVideoTokens (fp1/fp2/1080ix1/ix2/ix3) -- old configs
    // stored 0-3, which keep their meaning; x2/x3 and now "Default" are APPENDED so persisted
    // values stay stable. "Default" (index NEUTRINO_VIDEO_DEFAULT_IDX) = no per-game key -> follow
    // the global gNeutrinoVideoDefault, mirroring the Loader Core row's index-2 pattern.
    const char *neutrinoVideoModes[] = {"Off", "240p", "480p", "1080i x1", "1080i x2", "1080i x3", _l(_STR_DEFAULT), NULL};
    diaSetEnum(diaCompatConfig, COMPAT_NEUTRINO_VIDEO, neutrinoVideoModes);
    // The ":c" compatibility half of -gsm=v:c -- field-flipping interlace fixes for games that
    // shake/tear under a forced mode. Ignored (not emitted) while the effective video mode is Off.
    const char *neutrinoGsmCompModes[] = {"Off", "Type 1 (GSM/OPL)", "Type 2", "Type 3", _l(_STR_DEFAULT), NULL};
    diaSetEnum(diaCompatConfig, COMPAT_NEUTRINO_GSMCOMP, neutrinoGsmCompModes);

    // -bsdfs override (parity-audit #11). Indices map 1:1 onto system.c's bsdfsTokens; the value
    // strings are Neutrino's literal driver tokens, deliberately untranslated (like the -gsm rows).
    const char *neutrinoBsdfsModes[] = {"Auto", "exfat", "hdl", "bd", NULL};
    diaSetEnum(diaCompatConfig, COMPAT_NEUTRINO_BSDFS, neutrinoBsdfsModes);
    // Capability for the row's grey: block-backed devices only. BDM instances (usb/ata-exFAT/
    // mx4sio/ilink/udpbd/udpfsbd) qualify; mmce/udpfs are fileid backends, APA is forced hdl, and
    // a VCD (PS1) view never launches through Neutrino at all. FAV proxies the real device, so it
    // stays enabled and the launch-side guard arbitrates.
    bsdfsDeviceCapable = (support == NULL) ||
                         ((support->mode >= BDM_MODE && support->mode <= BDM_MODE6 && libViewActive(support->mode) != LIB_VIEW_PS1) ||
                          support->mode == FAV_MODE);
    // VCD games launch through POPSTARTER only, so the Loader Core is inert for them -- keep every
    // Neutrino-only row greyed even under a Neutrino global default (guiGameSetCoreAwareState reads
    // this). HTTP likewise has no Neutrino launch leg. CF too: external Neutrino cannot restore the CF
    // bus. SMB follows the global core with per-game overrides (ethTryNeutrino).
    ilinkIdNativeCapable = support == NULL || (support->mode != APP_MODE && libListRowView(support, id) == LIB_VIEW_ISO);
    coreNeverNeutrino = (support != NULL && ((libListRowView(support, id) == LIB_VIEW_PS1) || sourceMode == HTTP_MODE || bdmModeIsPCCF(sourceMode)));
    compatDefaultCore = bdmDefaultCoreForMode(sourceMode);

    if (support != NULL && libListRowView(support, id) == LIB_VIEW_PS1) // POPSTARTER: neither core
        snprintf(loaderDefault, sizeof(loaderDefault), "%s", _l(_STR_DEFAULT));
    else
        snprintf(loaderDefault, sizeof(loaderDefault), "%s (%s)", _l(_STR_DEFAULT),
                 !coreNeverNeutrino && compatDefaultCore == 1 ? "Neutrino" : "<OPL>");
    if (support != NULL && (libListRowView(support, id) == LIB_VIEW_PS1)) {
        // VCD (PS1) games launch ONLY via POPSTARTER -- neither OPL's core nor Neutrino is used, so the
        // Loader Core choice is meaningless. Pin it to the inert "Default" row (index 2 -> no per-game
        // $CoreLoader key persisted, as before) and lock the row so the screen doesn't imply a VCD game
        // could run under a different core.
        diaSetInt(diaCompatConfig, COMPAT_LOADER, 2);
        diaSetEnabled(diaCompatConfig, COMPAT_LOADER, 0);
    } else if (support != NULL && (sourceMode == HTTP_MODE || bdmModeIsPCCF(sourceMode))) {
        // HTTP and CF have no Neutrino launch leg (external Neutrino cannot restore the CF bus) --
        // the effective core is ALWAYS <OPL>. Pin the row to the inert "Default" (index 2: saving removes any
        // stale $CoreLoader key, self-healing old Neutrino selections) and lock it. Launch-time
        // honesty for keys set elsewhere (e.g. via Favourites) is the toast in the HTTP launch.
        diaSetInt(diaCompatConfig, COMPAT_LOADER, 2);
        diaSetEnabled(diaCompatConfig, COMPAT_LOADER, 0);
    } else {
        diaSetEnabled(diaCompatConfig, COMPAT_LOADER, 1);
    }

    guiGameSetCoreAwareState(); // apply the initial grey-out before the dialog is drawn
    const int previousRetroploreModes = retroploreModes;
    char previousRetroploreArgs[sizeof(retroploreArgs)];
    memcpy(previousRetroploreArgs, retroploreArgs, sizeof(previousRetroploreArgs));
    int result;
reshow_compat:
    result = diaExecuteDialog(diaCompatConfig, -1, 1, &guiGameCompatUpdater);
    if (result == COMPAT_NEUTRINO_ARGS) {
        // the "Neutrino Launch Args" button -> open the structured args sub-screen on the per-game
        // args buffer, then re-enter the Compatibility dialog (mirrors guiSettingsShowLaunch for the global).
        guiShowNeutrinoArgsConfig(neutrinoArgs, sizeof(neutrinoArgs));
        guiGameShowNeutrinoDrive();
        goto reshow_compat;
    }
    if (result == COMPAT_RETROPLORE_SETTINGS) {
        int chosen = 0;
        diaGetInt(diaCompatConfig, COMPAT_LOADER, &chosen);
        guiGameShowRetroploreSettings(chosen == RETROPLORE_FIRST_CHOICE ? RETROPLORE_093 : RETROPLORE_093PLUS,
                                     sourceMode == HDD_MODE);
        goto reshow_compat;
    }
    if (result > 0) {
        if (result == COMPAT_LOADFROMDISC) {
            if (sysGetDiscID(hexDiscID) >= 0)
                diaSetString(diaCompatConfig, COMPAT_GAMEID, hexDiscID);
            else
                guiMsgBox(_l(_STR_ERROR_LOADING_ID), 0, NULL);
        }

        diaGetInt(diaCompatConfig, COMPAT_DMA, &dmaMode);
        diaGetInt(diaCompatConfig, COMPAT_LOADER, &coreLoader);
        diaGetString(diaCompatConfig, COMPAT_GAMEID, hexid, sizeof(hexid));
        diaGetString(diaCompatConfig, COMPAT_ALTSTARTUP, altStartup, sizeof(altStartup));
    } else {
        diaSetInt(diaCompatConfig, COMPAT_LOADER, coreLoader);
        retroploreModes = previousRetroploreModes;
        memcpy(retroploreArgs, previousRetroploreArgs, sizeof(retroploreArgs));
        guiGameSetCoreAwareState();
    }
}

static int guiGamePrepareParentalLock(config_set_t *configSet)
{
    int parentalLock = 0, storedLock = 0;
    diaGetInt(diaCompatConfig, COMPAT_PARENTAL_LOCK, &parentalLock);
    if (!parentalLock)
        return 1;
    if (!configSetInt(configSet, CONFIG_ITEM_PARENTAL_LOCK, 1) ||
        !configGetInt(configSet, CONFIG_ITEM_PARENTAL_LOCK, &storedLock) || storedLock != 1)
        return 0;
    return 1;
}

// sets variables without writing to users cfg file.. follow up with menuSaveConfig() to write
static int guiGameApplyConfig(config_set_t *configSet, item_list_t *support)
{
    int result = 0;
    config_set_t *configGame = configGetByType(CONFIG_GAME);
    const int compatMode = guiGameReadCompatModes();

    if (gameEffectiveFlags(support) & MODE_FLAG_COMPAT_DMA) {
        diaGetInt(diaCompatConfig, COMPAT_DMA, &dmaMode);
        if (dmaMode != 7)
            result = configSetInt(configSet, CONFIG_ITEM_DMA, dmaMode);
        else
            configRemoveKey(configSet, CONFIG_ITEM_DMA);
    }

    // Persist edits made under either core, including a zero that disables an OPL default.
    if (guiGameInheritsCompatModes(compatMode))
        configRemoveKey(configSet, CONFIG_ITEM_COMPAT);
    else
        result = configSetInt(configSet, CONFIG_ITEM_COMPAT, compatMode);

    diaGetInt(diaCompatConfig, COMPAT_LOADER, &coreLoader);
    if (guiGameUsesRetroplore()) {
        result = configSetInt(configSet, CONFIG_ITEM_RETROPLORE_CORE, coreLoader == RETROPLORE_FIRST_CHOICE ? RETROPLORE_093 : RETROPLORE_093PLUS);
    } else {
        configRemoveKey(configSet, CONFIG_ITEM_RETROPLORE_CORE);
        if (coreLoader == 2)
            configRemoveKey(configSet, CONFIG_ITEM_CORE_LOADER);
        else
            result = configSetInt(configSet, CONFIG_ITEM_CORE_LOADER, coreLoader);
    }
    if (retroploreAvailable) {
        if (retroploreModes)
            result = configSetInt(configSet, CONFIG_ITEM_RETROPLORE_MODES, retroploreModes);
        else
            configRemoveKey(configSet, CONFIG_ITEM_RETROPLORE_MODES);
        if (*retroploreArgs)
            result = configSetStr(configSet, CONFIG_ITEM_RETROPLORE_ARGS, retroploreArgs);
        else
            configRemoveKey(configSet, CONFIG_ITEM_RETROPLORE_ARGS);
    }

    /// GSM ///
    diaGetInt(diaGSConfig, GSMCFG_ENABLEGSM, &EnableGSM);
    diaGetInt(diaGSConfig, GSMCFG_GSMVMODE, &GSMVMode);
    diaGetInt(diaGSConfig, GSMCFG_GSMXOFFSET, &GSMXOffset);
    diaGetInt(diaGSConfig, GSMCFG_GSMYOFFSET, &GSMYOffset);
    diaGetInt(diaGSConfig, GSMCFG_GSMFIELDFIX, &GSMFIELDFix);

#ifdef GSM_1080P
    guiGameConfirmGSM1080p();
#endif

    if (gGSMSource == SETTINGS_PERGAME_MIXED) {
        // Per-key: write EVERY value explicitly, INCLUDING 0, so an explicit per-game choice
        // always beats the global. The legacy arm below strips zeros, which is exactly why its
        // absent keys are ambiguous and cannot support inheritance. Only the video mode has a
        // Default state today; picking it REMOVES the key, and gsm.c then falls back to global.
        result = configSetInt(configSet, CONFIG_ITEM_GSMSOURCE, gGSMSource);
        result = configSetInt(configSet, CONFIG_ITEM_ENABLEGSM, EnableGSM);
        if (GSMVMode == GSM_VMODE_DEFAULT_IDX)
            configRemoveKey(configSet, CONFIG_ITEM_GSMVMODE);
        else
            result = configSetInt(configSet, CONFIG_ITEM_GSMVMODE, GSMVMode);
        result = configSetInt(configSet, CONFIG_ITEM_GSMXOFFSET, GSMXOffset);
        result = configSetInt(configSet, CONFIG_ITEM_GSMYOFFSET, GSMYOffset);
        result = configSetInt(configSet, CONFIG_ITEM_GSMFIELDFIX, GSMFIELDFix);
        result = guiGameSaveGSMPixelPerfect(configSet, false);
    } else if (gGSMSource == SETTINGS_PERGAME) {
        result = configSetInt(configSet, CONFIG_ITEM_GSMSOURCE, gGSMSource);
        if (EnableGSM != 0)
            result = configSetInt(configSet, CONFIG_ITEM_ENABLEGSM, EnableGSM);
        else
            configRemoveKey(configSet, CONFIG_ITEM_ENABLEGSM);

        // The legacy arm has no inherit state (an absent key means mode 0), so "Default" here is
        // resolved to the global mode at save time instead of storing its out-of-range row index.
        if (GSMVMode == GSM_VMODE_DEFAULT_IDX && !configGetInt(configGame, CONFIG_ITEM_GSMVMODE, &GSMVMode))
            GSMVMode = 0;
        if (GSMVMode != 0)
            result = configSetInt(configSet, CONFIG_ITEM_GSMVMODE, GSMVMode);
        else
            configRemoveKey(configSet, CONFIG_ITEM_GSMVMODE);

        if (GSMXOffset != 0)
            result = configSetInt(configSet, CONFIG_ITEM_GSMXOFFSET, GSMXOffset);
        else
            configRemoveKey(configSet, CONFIG_ITEM_GSMXOFFSET);

        if (GSMYOffset != 0)
            result = configSetInt(configSet, CONFIG_ITEM_GSMYOFFSET, GSMYOffset);
        else
            configRemoveKey(configSet, CONFIG_ITEM_GSMYOFFSET);

        if (GSMFIELDFix != 0)
            result = configSetInt(configSet, CONFIG_ITEM_GSMFIELDFIX, GSMFIELDFix);
        else
            configRemoveKey(configSet, CONFIG_ITEM_GSMFIELDFIX);

        guiGameSaveGSMPixelPerfect(configSet, true);
    } else if (gGSMSource == SETTINGS_GLOBAL) {
        configSetInt(configGame, CONFIG_ITEM_ENABLEGSM, EnableGSM);
        // "Default" (follow the global) on the global itself changes nothing: keep the stored mode
        // rather than writing the Default row's out-of-range index.
        if (GSMVMode != GSM_VMODE_DEFAULT_IDX)
            configSetInt(configGame, CONFIG_ITEM_GSMVMODE, GSMVMode);
        configSetInt(configGame, CONFIG_ITEM_GSMXOFFSET, GSMXOffset);
        configSetInt(configGame, CONFIG_ITEM_GSMYOFFSET, GSMYOffset);
        configSetInt(configGame, CONFIG_ITEM_GSMFIELDFIX, GSMFIELDFix);
        guiGameSaveGSMPixelPerfect(configGame, false);
    }

    /// Cheats ///
    diaGetInt(diaCheatConfig, CHTCFG_CHEATSOURCE, &gCheatSource);
    diaGetInt(diaCheatConfig, CHTCFG_ENABLECHEAT, &EnableCheat);
    diaGetInt(diaCheatConfig, CHTCFG_CHEATMODE, &CheatMode);
    diaGetInt(diaCheatConfig, CHTCFG_ENABLEIMAGE, &EnableImage);
    diaGetInt(diaCheatConfig, CHTCFG_ENABLEPNACH, &EnablePnach);

    if (gCheatSource == SETTINGS_PERGAME) {
        result = configSetInt(configSet, CONFIG_ITEM_CHEATSSOURCE, gCheatSource);
        if (EnableCheat != 0)
            result = configSetInt(configSet, CONFIG_ITEM_ENABLECHEAT, EnableCheat);
        else
            configRemoveKey(configSet, CONFIG_ITEM_ENABLECHEAT);

        if (CheatMode != 0)
            result = configSetInt(configSet, CONFIG_ITEM_CHEATMODE, CheatMode);
        else
            configRemoveKey(configSet, CONFIG_ITEM_CHEATMODE);

        if (EnableImage != 0)
            result = configSetInt(configSet, CONFIG_ITEM_ENABLEIMAGE, EnableImage);
        else
            configRemoveKey(configSet, CONFIG_ITEM_ENABLEIMAGE);

        if (EnablePnach != 0)
            result = configSetInt(configSet, CONFIG_ITEM_ENABLEPNACH, EnablePnach);
        else
            configRemoveKey(configSet, CONFIG_ITEM_ENABLEPNACH);
    } else if (gCheatSource == SETTINGS_GLOBAL) {
        configSetInt(configGame, CONFIG_ITEM_ENABLECHEAT, EnableCheat);
        configSetInt(configGame, CONFIG_ITEM_CHEATMODE, CheatMode);
        configSetInt(configGame, CONFIG_ITEM_ENABLEIMAGE, EnableImage);
        configSetInt(configGame, CONFIG_ITEM_ENABLEPNACH, EnablePnach);
    }

#ifdef PADEMU
    /// PADEMU ///
    result = guiGameSavePadEmuGameConfig(configSet, result);
    guiGameSavePadEmuGlobalConfig(configGame);
    result = guiGameSavePadMacroGameConfig(configSet, result);
    guiGameSavePadMacroGlobalConfig(configGame);
#endif

    if (ilinkIdNativeCapable) {
        char consoleID[17];
        if (guiGameReadILinkID(consoleID) > 0)
            result = configSetStr(configSet, CONFIG_ITEM_ILINK_ID, consoleID);
        else
            configRemoveKey(configSet, CONFIG_ITEM_ILINK_ID);
    }

    diaGetString(diaCompatConfig, COMPAT_GAMEID, hexid, sizeof(hexid));
    if (hexid[0] != '\0')
        result = configSetStr(configSet, CONFIG_ITEM_DNAS, hexid);
    else
        configRemoveKey(configSet, CONFIG_ITEM_DNAS); // clear stale GameID when user empties the field

#ifdef RETROACHIEVEMENTS
    {
        int raDisable = 0;
        diaGetInt(diaCompatConfig, COMPAT_RA_DISABLE, &raDisable);
        if (raDisable)
            result = configSetInt(configSet, CONFIG_ITEM_RA_DISABLE, 1);
        else
            configRemoveKey(configSet, CONFIG_ITEM_RA_DISABLE); // absent = follow the global switch
    }
#endif

    diaGetString(diaCompatConfig, COMPAT_ALTSTARTUP, altStartup, sizeof(altStartup));
    if (altStartup[0] != '\0')
        result = configSetStr(configSet, CONFIG_ITEM_ALTSTARTUP, altStartup);
    else
        configRemoveKey(configSet, CONFIG_ITEM_ALTSTARTUP);

    // neutrinoArgs holds the FULL per-game args string (loaded from the cfg, edited via the structured
    // sub-screen behind the COMPAT_NEUTRINO_ARGS button) -- there is no UI truncation anymore, so just
    // compare the whole buffer against the persisted value and rewrite/clear the key when it changed.
    {
        char origArgs[sizeof(neutrinoArgs)];
        configGetStrCopy(configSet, CONFIG_ITEM_NEUTRINO_ARGS, origArgs, sizeof(origArgs));
        if (strcmp(neutrinoArgs, origArgs) != 0) {
            if (neutrinoArgs[0] != '\0')
                result = configSetStr(configSet, CONFIG_ITEM_NEUTRINO_ARGS, neutrinoArgs);
            else
                configRemoveKey(configSet, CONFIG_ITEM_NEUTRINO_ARGS);
        }
    }

    {
        // "Default" (appended index) removes the key -> the launch legs fall back to the global
        // gNeutrinoVideoDefault. Explicit values persist -- INCLUDING 0 (Off), which used to
        // remove the key too: an explicit per-game Off must now survive a non-Off global.
        int neutrinoVideo = NEUTRINO_VIDEO_DEFAULT_IDX;
        diaGetInt(diaCompatConfig, COMPAT_NEUTRINO_VIDEO, &neutrinoVideo);
        if (neutrinoVideo != NEUTRINO_VIDEO_DEFAULT_IDX)
            result = configSetInt(configSet, CONFIG_ITEM_NEUTRINO_VIDEO, neutrinoVideo);
        else
            configRemoveKey(configSet, CONFIG_ITEM_NEUTRINO_VIDEO);
    }

    {
        int neutrinoGsmComp = NEUTRINO_GSMCOMP_DEFAULT_IDX;
        diaGetInt(diaCompatConfig, COMPAT_NEUTRINO_GSMCOMP, &neutrinoGsmComp);
        if (neutrinoGsmComp != NEUTRINO_GSMCOMP_DEFAULT_IDX)
            result = configSetInt(configSet, CONFIG_ITEM_NEUTRINO_GSMCOMP, neutrinoGsmComp);
        else
            configRemoveKey(configSet, CONFIG_ITEM_NEUTRINO_GSMCOMP);
    }

    {
        int neutrinoBsdfs = 0;
        diaGetInt(diaCompatConfig, COMPAT_NEUTRINO_BSDFS, &neutrinoBsdfs);
        if (neutrinoBsdfs != 0)
            result = configSetInt(configSet, CONFIG_ITEM_NEUTRINO_BSDFS, neutrinoBsdfs);
        else
            configRemoveKey(configSet, CONFIG_ITEM_NEUTRINO_BSDFS);
    }

    /// VMC ///
    configSetVMC(configSet, vmc1, 0);
    configSetVMC(configSet, vmc2, 1);
    configSetVMCDisable(configSet, 0, vmc1Disabled); // setter removes the key when 0
    configSetVMCDisable(configSet, 1, vmc2Disabled);

    result = guiGameSaveOSDLanguageGameConfig(configSet, result);
    guiGameSaveOSDLanguageGlobalConfig(configGame);

    return result;
}

int guiGameSaveConfig(config_set_t *configSet, item_list_t *support)
{
    if (configSet == NULL)
        return -1;

    char consoleID[17];
    if (guiGameReadILinkID(consoleID) < 0) {
        guiMsgBox(_l(_STR_INVALID_CONSOLE_ILINK_ID), 0, NULL);
        return -1;
    }

    int parentalLock = 0;
    diaGetInt(diaCompatConfig, COMPAT_PARENTAL_LOCK, &parentalLock);
    // Authorize removal before any live/global configuration is changed.
    if (!parentalLock && menuCheckGameParentalLock(configSet) != 0)
        return -1;
    if (!guiGamePrepareParentalLock(configSet))
        return -1;
    if (!parentalLock)
        configRemoveKey(configSet, CONFIG_ITEM_PARENTAL_LOCK);
    else if (!menuIsParentalLockPasswordSet())
        guiMsgBox(_l(_STR_PARENLOCK_GAME_NO_PASSWORD), 0, NULL);
    int changed = guiGameApplyConfig(configSet, support);
    return parentalLock ? 1 : changed;
}

void guiGameRemoveGlobalSettings(config_set_t *configGame)
{
    if (menuCheckParentalLock() == 0) {
        // Cheats
        configRemoveKey(configGame, CONFIG_ITEM_ENABLECHEAT);
        configRemoveKey(configGame, CONFIG_ITEM_CHEATMODE);
        configRemoveKey(configGame, CONFIG_ITEM_ENABLEIMAGE);
        configRemoveKey(configGame, CONFIG_ITEM_ENABLEPNACH);

        // GSM
        configRemoveKey(configGame, CONFIG_ITEM_ENABLEGSM);
        configRemoveKey(configGame, CONFIG_ITEM_GSMVMODE);
        configRemoveKey(configGame, CONFIG_ITEM_GSMXOFFSET);
        configRemoveKey(configGame, CONFIG_ITEM_GSMYOFFSET);
        configRemoveKey(configGame, CONFIG_ITEM_GSMFIELDFIX);
        guiGameRemoveGSMPixelPerfect(configGame);
        // OSD Language
        configRemoveKey(configGame, CONFIG_ITEM_OSD_SETTINGS_LANGID);
        configRemoveKey(configGame, CONFIG_ITEM_OSD_SETTINGS_TV_ASP);
        configRemoveKey(configGame, CONFIG_ITEM_OSD_SETTINGS_VMODE);
        configRemoveKey(configGame, CONFIG_ITEM_OSD_SETTINGS_ENABLE);

#ifdef PADEMU
        // PADEMU
        configRemoveKey(configGame, CONFIG_ITEM_ENABLEPADEMU);
        configRemoveKey(configGame, CONFIG_ITEM_PADEMUSETTINGS);
        configRemoveKey(configGame, CONFIG_ITEM_PADMACROSETTINGS);
        padApplyDs4CloneFromConfig();
#endif
        saveConfig(CONFIG_GAME, 0);
    }
}

void guiGameRemoveSettings(config_set_t *configSet)
{
    if (configSet == NULL)
        return;
    if ((menuGameRequiresParentalLock(configSet) ? menuCheckGameParentalLock(configSet) : menuCheckParentalLock()) == 0) {
        configRemoveKey(configSet, CONFIG_ITEM_CONFIGSOURCE);
        configRemoveKey(configSet, CONFIG_ITEM_DMA);
        configRemoveKey(configSet, CONFIG_ITEM_CORE_LOADER);
        configRemoveKey(configSet, CONFIG_ITEM_COMPAT);
        configRemoveKey(configSet, CONFIG_ITEM_ILINK_ID);
        configRemoveKey(configSet, CONFIG_ITEM_DNAS);
        configRemoveKey(configSet, CONFIG_ITEM_ALTSTARTUP);
        configRemoveKey(configSet, CONFIG_ITEM_PARENTAL_LOCK);
        configRemoveKey(configSet, CONFIG_ITEM_RA_DISABLE);

        // Neutrino
        configRemoveKey(configSet, CONFIG_ITEM_NEUTRINO_ARGS);
        configRemoveKey(configSet, CONFIG_ITEM_RETROPLORE_CORE);
        configRemoveKey(configSet, CONFIG_ITEM_RETROPLORE_MODES);
        configRemoveKey(configSet, CONFIG_ITEM_RETROPLORE_ARGS);
        configRemoveKey(configSet, CONFIG_ITEM_NEUTRINO_VIDEO);
        configRemoveKey(configSet, CONFIG_ITEM_NEUTRINO_GSMCOMP);
        configRemoveKey(configSet, CONFIG_ITEM_NEUTRINO_BSDFS);

        // GSM
        configRemoveKey(configSet, CONFIG_ITEM_GSMSOURCE);
        configRemoveKey(configSet, CONFIG_ITEM_ENABLEGSM);
        configRemoveKey(configSet, CONFIG_ITEM_GSMVMODE);
        configRemoveKey(configSet, CONFIG_ITEM_GSMXOFFSET);
        configRemoveKey(configSet, CONFIG_ITEM_GSMYOFFSET);
        configRemoveKey(configSet, CONFIG_ITEM_GSMFIELDFIX);
        guiGameRemoveGSMPixelPerfect(configSet);

        // Cheats
        configRemoveKey(configSet, CONFIG_ITEM_CHEATSSOURCE);
        configRemoveKey(configSet, CONFIG_ITEM_ENABLECHEAT);
        configRemoveKey(configSet, CONFIG_ITEM_CHEATMODE);
        configRemoveKey(configSet, CONFIG_ITEM_ENABLEIMAGE);
        configRemoveKey(configSet, CONFIG_ITEM_ENABLEPNACH);

        // OSD Language
        configRemoveKey(configSet, CONFIG_ITEM_OSD_SETTINGS_LANGID);
        configRemoveKey(configSet, CONFIG_ITEM_OSD_SETTINGS_TV_ASP);
        configRemoveKey(configSet, CONFIG_ITEM_OSD_SETTINGS_VMODE);
        configRemoveKey(configSet, CONFIG_ITEM_OSD_SETTINGS_SOURCE);
        configRemoveKey(configSet, CONFIG_ITEM_OSD_SETTINGS_ENABLE);

#ifdef PADEMU
        // PADEMU
        configRemoveKey(configSet, CONFIG_ITEM_PADEMUSOURCE);
        configRemoveKey(configSet, CONFIG_ITEM_ENABLEPADEMU);
        configRemoveKey(configSet, CONFIG_ITEM_PADEMUSETTINGS);
        configRemoveKey(configSet, CONFIG_ITEM_PADMACROSETTINGS);
        configRemoveKey(configSet, CONFIG_ITEM_PADMACROSOURCE);
#endif
        // VMC
        configRemoveVMC(configSet, 0);
        configRemoveVMC(configSet, 1);
        configRemoveVMCDisable(configSet, 0);
        configRemoveVMCDisable(configSet, 1);

        // An existing zero-byte stub is already clean after loading. On explicit
        // removal, mark it dirty so configWrite can unlink it too. Never do this
        // for an unreadable or nonempty file just because the in-memory list is empty.
        if (configSet->emptyFileRemovalAllowed() && !configSet->modified() && !configSet->hasPersistentEntries()) {
            iox_stat_t stat;
            if (fileXioGetStat(configSet->filename(), &stat) == 0 && stat.size == 0)
                configSet->markModified();
        }
        menuSaveConfig();
    }
}

void guiGameTestSettings(int id, item_list_t *support, config_set_t *configSet)
{
    char consoleID[17];
    if (guiGameReadILinkID(consoleID) < 0) {
        guiMsgBox(_l(_STR_INVALID_CONSOLE_ILINK_ID), 0, NULL);
        return;
    }
#ifdef RETROACHIEVEMENTS
    if (achievementsBusy()) { // a browser page still owns the network and the share
        guiShowRANotice(_l(_STR_RA_CHECK_RUNNING), NULL);
        return;
    }
#endif
    // Test launch: apply the in-dialog edits to a throwaway CLONE and boot from that, so the live
    // per-game config is never modified -- "Test" must not persist. (The old code wrote the edits
    // straight into the live configSet, which could later be flushed to disk by an unrelated Save.)
    // itemLaunch only returns on a launch FAILURE; on success it tears OPL down / reboots, so the
    // clone is freed only on the return (failure) path. Per-game keys go to the clone; the few
    // GLOBAL-source settings still touch the in-RAM global config, matching pre-existing behavior.
    // Authorize the stored lock before applying an unsaved change that could turn it off.
    int wasLocked = menuGameRequiresParentalLock(configSet);
    if (menuCheckGameParentalLock(configSet) != 0)
        return;
    config_set_t *testConfig = configClone(configSet);
    if (testConfig == NULL)
        return; // Testing must never modify the live configuration, including on allocation failure.
    // Prepare and authorize a new lock before applying any global-source edits.
    if (!guiGamePrepareParentalLock(testConfig) || (!wasLocked && menuCheckGameParentalLock(testConfig) != 0)) {
        configFree(testConfig);
        return;
    }
    int parentalLock = 0;
    diaGetInt(diaCompatConfig, COMPAT_PARENTAL_LOCK, &parentalLock);
    if (!parentalLock)
        configRemoveKey(testConfig, CONFIG_ITEM_PARENTAL_LOCK);
    guiGameApplyConfig(testConfig, support);
    // The menu launch's first step (itemExecSelect): start no new cover read, and cancel a cover read on
    // the SIO2 bus (MX4SIO, MMCE) before the launch writes the history and sends the Game ID. launch()
    // returns only when the launch failed; the menu then loads covers again.
    char startup[APP_STARTUP_MAX + 1] = {0};
    guiLock(); // the IO worker replaces a device's list under this lock
    const char *name = gsOf(support)->startup(support, id);
    if (name != NULL)
        snprintf(startup, sizeof(startup), "%s", name);
    guiUnlock();
    cacheHoldArtStarts();
    if (cacheRequestIsSIO2(support, startup) && !cacheAbortMmceImageLoadsTimed(500)) {
        guiWarning(_l(_STR_ERR_FILE_INVALID), 8);
    } else {
        int stillSame = 0;
        guiLock();
        if (support->enabled) {
            const char *now = gsOf(support)->startup(support, id);
            stillSame = (now != NULL && strcmp(now, startup) == 0);
        }
        guiUnlock();
        if (stillSame)
            gsOf(support)->launch(support, id, testConfig);
    }
    cacheResumeArtStarts();
    configFree(testConfig);
}

static void guiGameLoadGSMConfig(config_set_t *configSet, config_set_t *configGame)
{
    EnableGSM = 0;
    GSMVMode = 0;
    GSMXOffset = 0;
    GSMYOffset = 0;
    GSMFIELDFix = 0;

    // set global settings.
    gGSMSource = 0;
    configGetInt(configGame, CONFIG_ITEM_ENABLEGSM, &EnableGSM);
    configGetInt(configGame, CONFIG_ITEM_GSMVMODE, &GSMVMode);
    configGetInt(configGame, CONFIG_ITEM_GSMXOFFSET, &GSMXOffset);
    configGetInt(configGame, CONFIG_ITEM_GSMYOFFSET, &GSMYOffset);
    configGetInt(configGame, CONFIG_ITEM_GSMFIELDFIX, &GSMFIELDFix);

    // override global with per-game settings if available and selected.
    if (forceGlobalGSM) {
        // Global defaults page: there is no game, so configSet is NULL. What was loaded above IS
        // the answer -- and the source row is pinned to Global.
        gGSMSource = SETTINGS_GLOBAL;
    } else {
        configGetInt(configSet, CONFIG_ITEM_GSMSOURCE, &gGSMSource);
    }
    if (gGSMSource == SETTINGS_PERGAME_MIXED) {
        // Per-key: the globals were already loaded above, so only OVERRIDE where the game has its
        // own key. An absent $GSMVMode is a deliberate Default (the save leg removed it), so show
        // the Default row rather than the inherited value -- otherwise the user could not tell
        // "following global" from "pinned to the same mode".
        configGetInt(configSet, CONFIG_ITEM_ENABLEGSM, &EnableGSM);
        if (!configGetInt(configSet, CONFIG_ITEM_GSMVMODE, &GSMVMode))
            GSMVMode = GSM_VMODE_DEFAULT_IDX;
        configGetInt(configSet, CONFIG_ITEM_GSMXOFFSET, &GSMXOffset);
        configGetInt(configSet, CONFIG_ITEM_GSMYOFFSET, &GSMYOffset);
        configGetInt(configSet, CONFIG_ITEM_GSMFIELDFIX, &GSMFIELDFix);
    } else if (gGSMSource == SETTINGS_PERGAME) {
        if (!configGetInt(configSet, CONFIG_ITEM_ENABLEGSM, &EnableGSM))
            EnableGSM = 0;
        if (!configGetInt(configSet, CONFIG_ITEM_GSMVMODE, &GSMVMode))
            GSMVMode = 0;
        if (!configGetInt(configSet, CONFIG_ITEM_GSMXOFFSET, &GSMXOffset))
            GSMXOffset = 0;
        if (!configGetInt(configSet, CONFIG_ITEM_GSMYOFFSET, &GSMYOffset))
            GSMYOffset = 0;
        if (!configGetInt(configSet, CONFIG_ITEM_GSMFIELDFIX, &GSMFIELDFix))
            GSMFIELDFix = 0;
    }

#ifdef GSM_1080P
    // What the 1080p confirmation compares against at save time.
    sLoadedEnableGSM = EnableGSM;
    sLoadedGSMVMode = GSMVMode;
#endif

    // set gui settings.
    diaSetInt(diaGSConfig, GSMCFG_GSMSOURCE, gGSMSource);
    diaSetInt(diaGSConfig, GSMCFG_ENABLEGSM, EnableGSM);
    diaSetInt(diaGSConfig, GSMCFG_GSMVMODE, GSMVMode);
    diaSetInt(diaGSConfig, GSMCFG_GSMXOFFSET, GSMXOffset);
    diaSetInt(diaGSConfig, GSMCFG_GSMYOFFSET, GSMYOffset);
    diaSetInt(diaGSConfig, GSMCFG_GSMFIELDFIX, GSMFIELDFix);
    guiGameLoadGSMPixelPerfect(configSet, configGame);
}

static void guiGameLoadCheatsConfig(config_set_t *configSet, config_set_t *configGame)
{
    EnableCheat = 0;
    CheatMode = 0;
    EnableImage = 0;
    EnablePnach = 0;

    // set global settings.
    gCheatSource = 0;
    configGetInt(configGame, CONFIG_ITEM_ENABLECHEAT, &EnableCheat);
    configGetInt(configGame, CONFIG_ITEM_CHEATMODE, &CheatMode);
    configGetInt(configGame, CONFIG_ITEM_ENABLEIMAGE, &EnableImage);
    configGetInt(configGame, CONFIG_ITEM_ENABLEPNACH, &EnablePnach);

    // override global with per-game settings if available and selected.
    configGetInt(configSet, CONFIG_ITEM_CHEATSSOURCE, &gCheatSource);
    if (gCheatSource == SETTINGS_PERGAME) {
        if (!configGetInt(configSet, CONFIG_ITEM_ENABLECHEAT, &EnableCheat))
            EnableCheat = 0;
        if (!configGetInt(configSet, CONFIG_ITEM_CHEATMODE, &CheatMode))
            CheatMode = 0;
        if (!configGetInt(configSet, CONFIG_ITEM_ENABLEIMAGE, &EnableImage))
            EnableImage = 0;
        if (!configGetInt(configSet, CONFIG_ITEM_ENABLEPNACH, &EnablePnach))
            EnablePnach = 0;
    }

    // set gui settings.
    diaSetInt(diaCheatConfig, CHTCFG_CHEATSOURCE, gCheatSource);
    diaSetInt(diaCheatConfig, CHTCFG_ENABLECHEAT, EnableCheat);
    diaSetInt(diaCheatConfig, CHTCFG_CHEATMODE, CheatMode);
    diaSetInt(diaCheatConfig, CHTCFG_ENABLEIMAGE, EnableImage);
    diaSetInt(diaCheatConfig, CHTCFG_ENABLEPNACH, EnablePnach);
}

#ifdef PADEMU
static void guiGameLoadPadEmuConfig(config_set_t *configSet, config_set_t *configGame)
{
    EnablePadEmu = 0;
    PadEmuSettings = 0;

    // set global settings.
    gPadEmuSource = 0;
    configGetInt(configGame, CONFIG_ITEM_ENABLEPADEMU, &EnablePadEmu);
    configGetInt(configGame, CONFIG_ITEM_PADEMUSETTINGS, &PadEmuSettings);

    // override global with per-game settings if available and selected.
    if (!forceGlobalPadEmu) {
        configGetInt(configSet, CONFIG_ITEM_PADEMUSOURCE, &gPadEmuSource);
        if (gPadEmuSource == SETTINGS_PERGAME) {
            if (!configGetInt(configSet, CONFIG_ITEM_ENABLEPADEMU, &EnablePadEmu))
                EnablePadEmu = 0;
            if (!configGetInt(configSet, CONFIG_ITEM_PADEMUSETTINGS, &PadEmuSettings))
                PadEmuSettings = 0;
        }
    }
    // set gui settings.
    int PadEmuMtap = (PadEmuSettings >> 24) & 1;
    int PadEmuMtapPort = ((PadEmuSettings >> 25) & 1) + 1;

    diaSetInt(diaPadEmuConfig, PADCFG_PADEMU_SOURCE, gPadEmuSource);
    diaSetInt(diaPadEmuConfig, PADCFG_PADEMU_ENABLE, EnablePadEmu);

    diaSetInt(diaPadEmuConfig, PADCFG_PADEMU_MODE, PadEmuSettings & 0xFF);
    diaSetInt(diaPadEmuConfig, PADCFG_PADPORT, 0);
    diaSetInt(diaPadEmuConfig, PADCFG_PADEMU_PORT, (PadEmuSettings >> 8) & 1);
    diaSetInt(diaPadEmuConfig, PADCFG_PADEMU_VIB, (PadEmuSettings >> 16) & 1);
    diaSetInt(diaPadEmuConfig, PADCFG_PADEMU_MTAP, PadEmuMtap);
    diaSetInt(diaPadEmuConfig, PADCFG_PADEMU_MTAP_PORT, PadEmuMtapPort);
    diaSetInt(diaPadEmuConfig, PADCFG_PADEMU_WORKAROUND, ((PadEmuSettings >> 26) & 1));
    diaSetInt(diaPadEmuConfig, PADCFG_PADEMU_DS4CLONE, ((PadEmuSettings >> 27) & 1));
}

static void guiGameLoadPadMacroConfig(config_set_t *configSet, config_set_t *configGame)
{
    PadMacroSettings.raw = 0;
    gPadMacroSource = 0;

    configGetInt(configGame, CONFIG_ITEM_PADMACROSETTINGS, &PadMacroSettings.raw);
    // override global with per-game settings if available and selected.
    if (!forceGlobalPadMacro) {
        configGetInt(configSet, CONFIG_ITEM_PADMACROSOURCE, &gPadMacroSource);
        if (gPadMacroSource == SETTINGS_PERGAME) {
            if (!configGetInt(configSet, CONFIG_ITEM_PADMACROSETTINGS, &PadMacroSettings.raw))
                PadMacroSettings.raw = 0;
        }
    }

    diaSetInt(diaPadMacroConfig, PADMACRO_CFG_SOURCE, gPadMacroSource);

    int slowdown_l_ui = 0, slowdown_r_ui = 0;
    if (PadMacroSettings.l_slowdown_enable) {
        slowdown_l_ui = bitNumberToButtonEnum(PadMacroSettings.left_stick_slowdown);
    }

    if (PadMacroSettings.r_slowdown_enable) {
        slowdown_r_ui = bitNumberToButtonEnum(PadMacroSettings.right_stick_slowdown);
    }

    diaSetInt(diaPadMacroConfig, PADMACRO_SLOWDOWN_L, slowdown_l_ui);
    diaSetInt(diaPadMacroConfig, PADMACRO_SLOWDOWN_R, slowdown_r_ui);
    diaSetInt(diaPadMacroConfig, PADMACRO_SLOWDOWN_TOGGLE_L, PadMacroSettings.l_slowdown_toggle);
    diaSetInt(diaPadMacroConfig, PADMACRO_SLOWDOWN_TOGGLE_R, PadMacroSettings.r_slowdown_toggle);
    diaSetInt(diaPadMacroConfig, PADMACRO_INVERT_LX, PadMacroSettings.lx_invert);
    diaSetInt(diaPadMacroConfig, PADMACRO_INVERT_LY, PadMacroSettings.ly_invert);
    diaSetInt(diaPadMacroConfig, PADMACRO_INVERT_RX, PadMacroSettings.rx_invert);
    diaSetInt(diaPadMacroConfig, PADMACRO_INVERT_RY, PadMacroSettings.ry_invert);
    diaSetInt(diaPadMacroConfig, PADMACRO_TURBO_SPEED, 4 - PadMacroSettings.turbo_speed);
}
#endif

// OSD

static int guiGameOSDLanguageUpdater(int modified)
{
    int previousSource = gOSDLanguageSource;
    diaGetInt(diaOSDConfig, OSD_LANGUAGE_SOURCE, &gOSDLanguageSource);

    // update GUI to display per-game or global settings if changed
    if (previousSource != gOSDLanguageSource && gOSDLanguageSource == SETTINGS_GLOBAL) {
        config_set_t *configSet = gameMenuLoadConfig(diaOSDConfig);
        configRemoveKey(configSet, CONFIG_ITEM_OSD_SETTINGS_SOURCE);
        guiGameLoadOSDLanguageConfig(configSet, configGetByType(CONFIG_GAME));
    } else if (previousSource != gOSDLanguageSource && gOSDLanguageSource == SETTINGS_PERGAME) {
        config_set_t *configSet = gameMenuLoadConfig(diaOSDConfig);
        configSetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_SOURCE, gOSDLanguageSource);
        guiGameLoadOSDLanguageConfig(configSet, configGetByType(CONFIG_GAME));
    }

    diaGetInt(diaOSDConfig, OSD_LANGUAGE_ENABLE, &gOSDLanguageEnable);
    diaGetInt(diaOSDConfig, OSD_LANGUAGE_VALUE, &gOSDLanguageValue);
    diaGetInt(diaOSDConfig, OSD_TVASPECT_VALUE, &gOSDTVAspectRatio);
    diaGetInt(diaOSDConfig, OSD_VMODE_VALUE, &gOSDVideOutput);
    diaSetEnabled(diaOSDConfig, OSD_LANGUAGE_VALUE, gOSDLanguageEnable);
    diaSetEnabled(diaOSDConfig, OSD_TVASPECT_VALUE, gOSDLanguageEnable);
    diaSetEnabled(diaOSDConfig, OSD_VMODE_VALUE, gOSDLanguageEnable);
    return 0;
}

void guiGameShowOSDLanguageConfig(int forceGlobal)
{
    /// `_STR_SYSTEM_DEFAULT` MUST BE AT THE END OF THE LIST. ELSE, THE ENUMERATOR VALUES WILL NOT MATCH THE ONES ON OSDCONFIG. BREAKING THIS FEATURE
    const char *Lngs[] = {_l(_STR_LANGUAGE_JAPANESE), _l(_STR_LANGUAGE_ENGLISH), _l(_STR_LANGUAGE_FRENCH), _l(_STR_LANGUAGE_SPANISH), _l(_STR_LANGUAGE_GERMAN), _l(_STR_LANGUAGE_ITALIAN), _l(_STR_LANGUAGE_DUTCH), _l(_STR_LANGUAGE_PORTUGUESE), _l(_STR_SYSTEM_DEFAULT), NULL};
    const char *sources[] = {_l(_STR_GLOBAL_SETTINGS), _l(_STR_PERGAME_SETTINGS), NULL};
    const char *TV[] = {"4:3", _l(_STR_FULL_SCREEN), "16:9", _l(_STR_SYSTEM_DEFAULT), NULL};
    const char *VMOD[] = {"RGB", "Y Cb/Pb Cr/Pr", _l(_STR_SYSTEM_DEFAULT), NULL};
    diaSetEnum(diaOSDConfig, OSD_LANGUAGE_VALUE, Lngs);
    diaSetEnum(diaOSDConfig, OSD_LANGUAGE_SOURCE, sources);
    diaSetEnum(diaOSDConfig, OSD_TVASPECT_VALUE, TV);
    diaSetEnum(diaOSDConfig, OSD_VMODE_VALUE, VMOD);
    forceGlobalOSDLanguage = forceGlobal;
    diaSetEnabled(diaOSDConfig, OSD_LANGUAGE_SOURCE, !forceGlobalOSDLanguage);

    if (forceGlobalOSDLanguage) {
        guiGameLoadOSDLanguageConfig(NULL, configGetByType(CONFIG_GAME));
    }


    int result = -1;
    while (result != 0) {
        result = diaExecuteDialog(diaOSDConfig, result, 1, &guiGameOSDLanguageUpdater);

        if (result == UIID_BTN_OK)
            break;
    }

    // Keep global edits in memory for reopening and launching; Save Changes owns the disk write.
    if (forceGlobalOSDLanguage)
        guiGameSaveOSDLanguageGlobalConfig(configGetByType(CONFIG_GAME));
    // This editor's scope must not suppress the next game's per-game overrides (original #1043).
    forceGlobalOSDLanguage = 0;
}
static int guiGameSaveOSDLanguageGameConfig(config_set_t *configSet, int result)
{
    if (gOSDLanguageSource == SETTINGS_PERGAME) {
        if ((result = configSetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_SOURCE, gOSDLanguageSource)))
            if ((result = configSetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_ENABLE, gOSDLanguageEnable)) && gOSDLanguageEnable) {
                result = configSetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_LANGID, gOSDLanguageValue);
                result = configSetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_TV_ASP, gOSDTVAspectRatio);
                result = configSetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_VMODE, gOSDVideOutput);
            }
    } else {
        configRemoveKey(configSet, CONFIG_ITEM_OSD_SETTINGS_LANGID);
        configRemoveKey(configSet, CONFIG_ITEM_OSD_SETTINGS_TV_ASP);
        configRemoveKey(configSet, CONFIG_ITEM_OSD_SETTINGS_VMODE);
        configRemoveKey(configSet, CONFIG_ITEM_OSD_SETTINGS_ENABLE);
    }

    return result;
}

void guiGameSaveOSDLanguageGlobalConfig(config_set_t *configGame)
{
    if (gOSDLanguageSource == SETTINGS_GLOBAL) {
        configSetInt(configGame, CONFIG_ITEM_OSD_SETTINGS_ENABLE, gOSDLanguageEnable);
        configSetInt(configGame, CONFIG_ITEM_OSD_SETTINGS_LANGID, gOSDLanguageValue);
        configSetInt(configGame, CONFIG_ITEM_OSD_SETTINGS_TV_ASP, gOSDTVAspectRatio);
        configSetInt(configGame, CONFIG_ITEM_OSD_SETTINGS_VMODE, gOSDVideOutput);
    }
}

static void guiGameLoadOSDLanguageConfig(config_set_t *configSet, config_set_t *configGame)
{
    gOSDLanguageValue = 0;
    gOSDLanguageEnable = 0;
    gOSDLanguageSource = 0;
    gOSDTVAspectRatio = 0;
    gOSDVideOutput = 0;

    configGetInt(configGame, CONFIG_ITEM_OSD_SETTINGS_ENABLE, &gOSDLanguageEnable);
    configGetInt(configGame, CONFIG_ITEM_OSD_SETTINGS_LANGID, &gOSDLanguageValue);
    configGetInt(configGame, CONFIG_ITEM_OSD_SETTINGS_TV_ASP, &gOSDTVAspectRatio);
    configGetInt(configGame, CONFIG_ITEM_OSD_SETTINGS_VMODE, &gOSDVideOutput);
    // override global with per-game settings if available and selected.
    if (!forceGlobalOSDLanguage) {
        configGetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_SOURCE, &gOSDLanguageSource);
        if (gOSDLanguageSource == SETTINGS_PERGAME) {
            if (!configGetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_ENABLE, &gOSDLanguageEnable))
                gOSDLanguageEnable = 0;
            if (!configGetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_LANGID, &gOSDLanguageValue))
                gOSDLanguageValue = 0;
            if (!configGetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_TV_ASP, &gOSDTVAspectRatio))
                gOSDTVAspectRatio = 0;
            if (!configGetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_VMODE, &gOSDVideOutput))
                gOSDVideOutput = 0;
        }
    }

    diaSetInt(diaOSDConfig, OSD_LANGUAGE_SOURCE, gOSDLanguageSource);
    diaSetInt(diaOSDConfig, OSD_LANGUAGE_ENABLE, gOSDLanguageEnable);
    diaSetInt(diaOSDConfig, OSD_LANGUAGE_VALUE, gOSDLanguageValue);
    diaSetInt(diaOSDConfig, OSD_TVASPECT_VALUE, gOSDTVAspectRatio);
    diaSetInt(diaOSDConfig, OSD_VMODE_VALUE, gOSDVideOutput);
}
// OSD Language

// loads defaults if no config found
void guiGameLoadConfig(int id, item_list_t *support, config_set_t *configSet)
{
    // A Favourite launches through the source it points back to, so its core follows that source.
    int sourceMode = support == NULL           ? -1 :
                     support->mode == FAV_MODE ? favGetItemSourceMode(id) :
                                                 support->mode;
    config_set_t *configGame = configGetByType(CONFIG_GAME);

    if (configSet == NULL)
        return;

    // Save/Test also reach this without opening Compatibility: never inherit the previous row's capability.
    ilinkIdNativeCapable = support == NULL || (support->mode != APP_MODE && libListRowView(support, id) == LIB_VIEW_ISO);

    configSource[0] = '\0';
    configSourceID = CONFIG_SOURCE_DEFAULT;
    configGetInt(configSet, CONFIG_ITEM_CONFIGSOURCE, &configSourceID);
    if (configSourceID == CONFIG_SOURCE_USER)
        snprintf(configSource, sizeof(configSource), _l(_STR_CUSTOMIZED_SETTINGS));
    else if (configSourceID == CONFIG_SOURCE_DLOAD)
        snprintf(configSource, sizeof(configSource), _l(_STR_DOWNLOADED_DEFAULTS));

    dmaMode = 7; // defaulting to UDMA 4
    if (gameEffectiveFlags(support) & MODE_FLAG_COMPAT_DMA) {
        configGetInt(configSet, CONFIG_ITEM_DMA, &dmaMode);
        diaSetInt(diaCompatConfig, COMPAT_DMA, dmaMode);
    } else
        diaSetInt(diaCompatConfig, COMPAT_DMA, 0);

    // COMPAT_LOADER index == the stored $CoreLoader value when present (0=<OPL>, 1=Neutrino); a missing
    // key maps to index 2 "Default" so the game uses the source's default.
    if (!configGetInt(configSet, CONFIG_ITEM_CORE_LOADER, &coreLoader))
        coreLoader = 2;
    retroploreAvailable = support != NULL && libListRowView(support, id) == LIB_VIEW_ISO && retroploreGameSource(sourceMode);
    const int retroCore = retroploreGameCore(configSet);
    if (retroploreAvailable && retroCore != 0)
        coreLoader = RETROPLORE_FIRST_CHOICE + (retroCore == RETROPLORE_093PLUS);
    retroploreModes = 0;
    retroploreArgs[0] = '\0';
    configGetInt(configSet, CONFIG_ITEM_RETROPLORE_MODES, &retroploreModes);
    configGetStrCopy(configSet, CONFIG_ITEM_RETROPLORE_ARGS, retroploreArgs, sizeof(retroploreArgs));
    diaSetInt(diaCompatConfig, COMPAT_LOADER, coreLoader);

    // Includes a title default for the selected core, so the screen matches what launches.
    // coreNeverNeutrino belongs to the last dialog, so work out the sources that only boot the OPL core here.
    int neverNeutrino = support != NULL && (libListRowView(support, id) == LIB_VIEW_PS1 ||
                                            sourceMode == HTTP_MODE || bdmModeIsPCCF(sourceMode));
    compatShownNeutrino = guiGameDialogCoreIsNeutrino(neverNeutrino, bdmDefaultCoreForMode(sourceMode));
    const int device = bdmModeIsSIO2(sourceMode) ? TITLE_DEV_MX4SIO : TITLE_DEV_OTHER;
    compatTitleDefaults[0] = sbTitleCompatDefault(configSet, 0, device);
    compatTitleDefaults[1] = sbTitleCompatDefault(configSet, 1, device);
    compatEditedModes = 0;
    compatModesExplicit = configGetInt(configSet, CONFIG_ITEM_COMPAT, &compatDisplayedModes);
    if (!compatModesExplicit)
        compatDisplayedModes = compatTitleDefaults[compatShownNeutrino];
    guiGameSetCompatModes(compatDisplayedModes);

    guiGameLoadGSMConfig(configSet, configGame);

    guiGameLoadCheatsConfig(configSet, configGame);
#ifdef PADEMU
    guiGameLoadPadEmuConfig(configSet, configGame);
    guiGameLoadPadMacroConfig(configSet, configGame);
#endif

    guiGameLoadOSDLanguageConfig(configSet, configGame);

    /// Find out the current game ID ///
    hexid[0] = '\0';
    configGetStrCopy(configSet, CONFIG_ITEM_DNAS, hexid, sizeof(hexid));
    diaSetString(diaCompatConfig, COMPAT_GAMEID, hexid);
    char consoleID[32] = "";
    configGetStrCopy(configSet, CONFIG_ITEM_ILINK_ID, consoleID, sizeof(consoleID));
    // Keep malformed stored text visible so Save/Test validate it instead of silently clearing the key.
    diaSetString(diaCompatConfig, COMPAT_ILINK_ID, consoleID);


    altStartup[0] = '\0';
    configGetStrCopy(configSet, CONFIG_ITEM_ALTSTARTUP, altStartup, sizeof(altStartup));
    diaSetString(diaCompatConfig, COMPAT_ALTSTARTUP, altStartup);
    int parentalLock = 0;
    configGetInt(configSet, CONFIG_ITEM_PARENTAL_LOCK, &parentalLock);
    diaSetInt(diaCompatConfig, COMPAT_PARENTAL_LOCK, parentalLock ? 1 : 0);
#ifdef RETROACHIEVEMENTS
    int raDisable = 0;
    configGetInt(configSet, CONFIG_ITEM_RA_DISABLE, &raDisable);
    diaSetInt(diaCompatConfig, COMPAT_RA_DISABLE, raDisable ? 1 : 0);
#endif

    // Per-game Neutrino args live in the neutrinoArgs buffer, edited via the structured sub-screen
    // opened by the COMPAT_NEUTRINO_ARGS button. The dialog item is a UI_BUTTON (no stringvalue), so
    // there is nothing to diaSetString here -- loading the buffer is all that's needed.
    neutrinoArgs[0] = '\0';
    configGetStrCopy(configSet, CONFIG_ITEM_NEUTRINO_ARGS, neutrinoArgs, sizeof(neutrinoArgs));
    guiGameShowNeutrinoDrive();

    int neutrinoVideo;
    if (!configGetInt(configSet, CONFIG_ITEM_NEUTRINO_VIDEO, &neutrinoVideo))
        neutrinoVideo = NEUTRINO_VIDEO_DEFAULT_IDX; // no per-game key -> "Default" (follow the global)
    else if (neutrinoVideo < 0 || neutrinoVideo > 5)
        neutrinoVideo = 0; // sanitize a corrupt/out-of-range cfg value (valid: 0=Off .. 5=1080i x3)
    diaSetInt(diaCompatConfig, COMPAT_NEUTRINO_VIDEO, neutrinoVideo);

    int neutrinoGsmComp;
    if (!configGetInt(configSet, CONFIG_ITEM_NEUTRINO_GSMCOMP, &neutrinoGsmComp))
        neutrinoGsmComp = NEUTRINO_GSMCOMP_DEFAULT_IDX; // no per-game key -> "Default" (follow the global)
    else if (neutrinoGsmComp < 0 || neutrinoGsmComp > 3)
        neutrinoGsmComp = 0; // sanitize (valid: 0=Off .. 3=field-flip type 3)
    diaSetInt(diaCompatConfig, COMPAT_NEUTRINO_GSMCOMP, neutrinoGsmComp);

    int neutrinoBsdfs = 0;
    configGetInt(configSet, CONFIG_ITEM_NEUTRINO_BSDFS, &neutrinoBsdfs);
    if (neutrinoBsdfs < 0 || neutrinoBsdfs > 3)
        neutrinoBsdfs = 0; // sanitize (valid: 0=Auto, 1=exfat, 2=hdl, 3=bd)
    diaSetInt(diaCompatConfig, COMPAT_NEUTRINO_BSDFS, neutrinoBsdfs);

    /// VMC ///
    vmc1[0] = '\0';
    configGetVMC(configSet, vmc1, sizeof(vmc1), 0);

    vmc2[0] = '\0';
    configGetVMC(configSet, vmc2, sizeof(vmc2), 1);

    vmc1Disabled = 0;
    configGetVMCDisable(configSet, 0, &vmc1Disabled);
    vmc2Disabled = 0;
    configGetVMCDisable(configSet, 1, &vmc2Disabled);
}
