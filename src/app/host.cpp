// The one place that binds the host interfaces (include/host.h) to the application. Everything here forwards to
// functions that already existed in opl.cpp, gui.cpp and libview.cpp; it is the application layer, so it is
// allowed to depend on all of them.
#include "include/host.h"
#include "include/opl.h"
#include "include/cfgtitle.h"
#include "include/gui.h"
#include "include/menusys.h"
#include "include/libview.h"
#include "include/lang.h"
#include "include/cheatman.h"
#include "include/pnachload.h"
#include "include/pad.h"
#include "include/pggsm.h"
#include "../ee_core/include/coreconfig.h"
#ifdef RETROACHIEVEMENTS
#include "include/rawatch.h"
#include "include/rapatch.h"
#include "include/discsupport.h"
#include "include/ranet.h"
#include "include/rahash.h"
#include "modules/network/common/ra_snap.h"
#include "include/ra_features.h"
#endif
#include "include/supportbase.h" // sbGetRaHunt (the in-game menu's LEFT TO HUNT), sbEnsureIgrUsbDrivers

namespace
{

class OplUi final: public UiServices
{
public:
    int msgBox(const char *text, int addAccept, struct UIItem *ui) override { return guiMsgBox(text, addAccept, ui); }
    void missingFile(const char *message, const char *path) override
    {
        char text[768];
        if (path == NULL || path[0] == '\0') {
            guiMsgBox(message, 0, NULL);
            return;
        }
        snprintf(text, sizeof(text), "%s\n%s", message, path);
        guiMsgBox(text, 0, NULL);
    }
    void warning(const char *text, int count) override { guiWarning(text, count); }
    void missingFileId(int strId, const char *path) override { missingFile(_l(strId), path); }
    void warningId(int strId, int count) override { guiWarning(_l(strId), count); }
    void raNotice(const char *line1, const char *line2) override
    {
#ifdef RETROACHIEVEMENTS
        guiShowRANotice(line1, line2); // only the RetroAchievements flavour has these notices
#else
        (void)line1;
        (void)line2;
#endif
    }
    void bootStatusSticky(const char *label) override { guiSetBootStatusSticky(label); }
    void bootStatusStickyCopy(const char *label) override { guiSetBootStatusStickyCopy(label); }
    void renderTextScreen(const char *message) override { guiRenderTextScreen(message); }
    bool progressId(int strId, unsigned int percent) override
    {
        static unsigned int shown;
        const bool circleAccepts = gSelectButton == KEY_CIRCLE;
        if (percent == 0 || percent != shown) {
            char text[256];
            snprintf(text, sizeof(text), "%s %u%%\n\n%s: %s", _l(strId), percent, _l(circleAccepts ? _STR_CROSS : _STR_CIRCLE), _l(_STR_CANCEL));
            guiRenderTextScreen(text);
            shown = percent;
        }
        readPads();
        return !getKeyOn(circleAccepts ? KEY_CROSS : KEY_CIRCLE);
    }
    void manageCheats(config_set_t *configSet) override { guiManageCheats(configSet); }
    void ps1IdResolved(const char *name, int kind, const char *id) override { menuPs1IdResolved(name, kind, id); }
    int showVcdUsbMode() override { return guiShowVcdUsbMode(); }
    int pickEmberDisc(const char *folder, const struct cue_disc_list *list) override { return guiShowEmberDiscList(folder, list); }
    int promptRebootIop() override { return guiPromptRebootIop(); }
    int active() override { return guiIsActive(); }
    int confirmId(int strId, const char *detail) override
    {
        char text[640];
        if (detail == NULL)
            return guiMsgBox(_l(strId), 1, NULL);
        snprintf(text, sizeof(text), "%s\n\n%s", _l(strId), detail);
        return guiMsgBox(text, 1, NULL);
    }
    void drawBackgroundPlasma() override { guiDrawBGPlasma(); }
    void drawAmbientEffects() override { guiDrawAmbientEffects(); }
    void toastId(int strId) override { guiShowToastId(strId); }
    void lock() override { guiLock(); }
    void unlock() override { guiUnlock(); }
};

class OplApp final: public AppServices
{
public:
    void deinit(int exception, int modeSelected) override { ::deinit(exception, modeSelected); }
    void deinitTerminal(int exception, int modeSelected) override { ::deinitTerminal(exception, modeSelected); }
    void deinitEx(int exception, int modeSelected, int modeSelected2) override { ::deinitEx(exception, modeSelected, modeSelected2); }
    void miniDeinit(config_set_t *configSet) override { ::miniDeinit(configSet); }
    int saveConfig(int types, int showUI) override { return ::saveConfig(types, showUI); }
    void applyConfig(int themeID, int langID, int skipDeviceRefresh) override { ::applyConfig(themeID, langID, skipDeviceRefresh); }
    void initSupport(item_list_t *itemList, int mode, int forceReinit) override { ::initSupport(itemList, mode, forceReinit); }
    void moduleUpdateMenu(int mode, int themeChanged, int langChanged) override { ::moduleUpdateMenu(mode, themeChanged, langChanged); }
    void bootPageArrived(int mode) override { oplBootPageArrived(mode); }
    int pathToMode(const char *path) override { return oplPath2Mode(path); }
    item_list_t *page(int mode) override
    {
        opl_io_module_t *mod = oplGetModule(mode);
        return mod != NULL ? mod->support : NULL;
    }

    void setError(int strId, int error) override { setErrorMessageWithCode(strId, error); }
    void appendError(int strId, int error) override { appendErrorMessageWithCode(strId, error); }
    void setErrorDetail(int strId, int error, const char *detail) override { setErrorMessageWithCodeAndDetail(strId, error, detail); }
    void setErrorPath(int strId, const char *path, int error) override { setErrorMessagePathCode(strId, path, error); }
    void clearErrorIf(int strId) override { clearErrorMessageIf(strId); }

    config_set_t *legacyAppsConfig() override { return oplGetLegacyAppsConfig(); }
    config_set_t *legacyAppsInfo(char *name) override { return oplGetLegacyAppsInfo(name); }
    int scanApps(int (*callback)(const char *path, config_set_t *appConfig, void *arg), void *arg) override { return oplScanApps(callback, arg); }
    int shouldAppsUpdate() override { return oplShouldAppsUpdate(); }
};

class OplLibrary final: public LibraryServices
{
public:
    int listViewActive(const item_list_t *itemList) override { return libListViewActive(itemList); }
    int viewActive(int mode) override { return libViewActive(mode); }
    int consumeDirty(int mode) override { return libViewConsumeDirty(mode); }
    void markDirty(int mode) override { libViewMarkDirty(mode); }
    int viewPending(int mode) override { return libViewPending(mode); }
    int viewCanReusePending(int mode) override { return libViewCanReusePending(mode); }
    int listRowView(item_list_t *itemList, int id) override { return libListRowView(itemList, id); }
    int listSourceId(item_list_t *itemList, int id) override { return libListSourceId(itemList, id); }
    const char *listDisplayName(item_list_t *itemList, int id, const char *text) override { return cfgTitleDisplayName(itemList, id, text); }
    void bdmAttach(int mode, int bdmType) override { libViewBdmAttach(mode, bdmType); }
};

#ifdef IGR_MENU
static void *igrCheats; // OplLaunch::igrCheatsPlace's block, for fillCoreConfig
#endif
static const void *pnachBlob; // OplLaunch::pnachBlobPlace's block, for fillCoreConfig

#ifdef RETROACHIEVEMENTS
/* xeRAbora 2.5.0 hardcore: what besides the loader changes this game, as RA_MOD_* bits. Reported as it
   is: any bit keeps hardcore off. Empty static buffers have no effect. Match SetupCheats and
   LinkImage's terminators and count any cheats available to the in-game menu. */
static int raLaunchMods(const struct EECoreConfig_t *config)
{
    int mods = 0;
    const bool cheats = config->gCheatList != NULL && (config->gCheatList[0] != 0 || config->gCheatList[1] != 0);
    const bool image = config->gImage != NULL && config->gImage[0] != 0;
    if (config->raPatchCount != 0 || cheats || config->IgrCheats != NULL || image || config->pnachBlob != NULL)
        mods |= RA_MOD_PATCHES;
    if (config->EnableGSMOp)
        mods |= RA_MOD_GSM;
    return mods;
}

/* Behind the image hash in raudp's host argument: ",<mods><proof>", for "RAI1 <serial> <hash> <mods> <proof>".
   Only in a build with a key (raHashProof), and only when there is a hash for raudp to announce. The serial is
   the one raudp sends: the GameID up to RA_ARG_ID_MAX characters or the first space. */
static void raAppendProof(struct EECoreConfig_t *config)
{
    const char *hash = strchr(config->raHost, ',');
    char serial[RA_ARG_ID_MAX + 1], proof[RA_HASH_LEN + 1];
    size_t n = 0;

    if (hash == NULL || strlen(hash + 1) != RA_HASH_LEN)
        return;
    while (n < RA_ARG_ID_MAX && config->GameID[n] != '\0' && config->GameID[n] != ' ') {
        serial[n] = config->GameID[n];
        n++;
    }
    serial[n] = '\0';
    const int mods = raLaunchMods(config);
    if (raHashProof(serial, hash + 1, mods, proof) != 0)
        return;
    const size_t used = strlen(config->raHost);
    snprintf(config->raHost + used, sizeof(config->raHost) - used, ",%02x%s", mods & 0xff, proof);
}
#endif

class OplLaunch final: public LaunchServices
{
public:
#ifdef RETROACHIEVEMENTS
    // Snapshot, watch words and chain scratch; 0 when there is nothing valid to watch.
    static unsigned int raListBytes()
    {
        const int count = GetWatchCount(), nodes = GetNodeCount();
        if (!gRATelemetry || !raWatchEntriesValid(GetWatchList(), count, GetWatchBytes()) || nodes < 0 || nodes > RA_NODE_MAX)
            return 0;
        return RA_EE_WORK_BYTES(count, nodes);
    }

    static unsigned int raWorkAlign(unsigned int bytes) { return (bytes + 63) & ~63u; }

    static unsigned int raPatchBytes(unsigned int start, unsigned int listBytes)
    {
        const unsigned int count = raPatchLaunchCount();
        if (count == 0 || count > RA_PATCH_MAX || start >= 0x00100000)
            return 0;
        const unsigned int bytes = count * sizeof(struct ra_patch);
        // Patches can write at and above 1 MB. Keep the plan below that boundary.
        return raWorkAlign(raWorkAlign(listBytes) + bytes) <= 0x00100000 - start ? bytes : 0;
    }
#endif

    unsigned int raWorkBytes(const void *at, unsigned int cardLimit = 0) override
    {
#ifdef RETROACHIEVEMENTS
        const unsigned int start = (unsigned int)(uintptr_t)at;
        const unsigned int list = raListBytes();
        // The kernel keeps module storage from the game. Below 1 MB it must stay below 1 MB, where
        // games load; without room the cards fall back to the pulse.
        const unsigned int limit = start < 0x00100000 ? 0x00100000 : 0x02000000;
        if (start > limit || raWorkAlign(list) > limit - start)
            return 0;
        const unsigned int patches = raPatchBytes(start, list);
        if (!patches && raPatchLaunchCount())
            raLaunchNote("patches-no-room", raPatchLaunchCount() * sizeof(struct ra_patch), start);
        const unsigned int work = patches ? raWorkAlign(list) + patches : list;
        if (!list || !RA_EXPERIMENTAL_CARD_DMA || gRAExperimentalCards != 1)
            return work;
        const unsigned int cardTop = (cardLimit && cardLimit < limit) ? cardLimit : limit;
        const unsigned int total = raWorkAlign(work) + RA_CARD_PACKET_BYTES;
        if (start > cardTop || total > cardTop - start) {
            raLaunchNote("overlay-no-room", RA_CARD_PACKET_BYTES, (int)start);
            return work;
        }
        return total;
#else
        (void)at;
        (void)cardLimit;
        return 0;
#endif
    }

    void fillCoreConfig(struct EECoreConfig_t *config, bool discMode, void *raWorkArea, unsigned int raWorkBytes) override
    {
        if (!discMode && GetCheatsEnabled()) {
            set_cheats_list();
            config->gCheatList = GetCheatsList();
        } else
            config->gCheatList = NULL;

        // PS2RD .img cheats (item 26). Without this the EE loads the .img into RAM and then never hands
        // the pointer to the core, so LinkImage() had nothing to link and the whole feature was dead.
        config->gImage = !discMode && GetImageEnabled() ? (u32 *)GetImage() : NULL;
        config->pnachBlob = !discMode ? pnachBlob : NULL;

#ifdef RETROACHIEVEMENTS
        // RetroAchievements: the watch list for this game, already loaded by the launch
        // leg. It may legitimately be absent -- the game simply is not tracked -- in
        // which case ee_core sees NULL and never starts the telemetry path.
        config->raWatchList = GetWatchList();
        config->raWatchCount = GetWatchCount();
        config->raSnapBytes = GetWatchBytes();
        config->raNodeList = GetNodeList();
        config->raNodeCount = GetNodeCount();
        config->raWorkArea = raWorkArea;
        config->raWorkBytes = raWorkBytes;
        const unsigned int list = raListBytes();
        const unsigned int patchOffset = raWorkAlign(list);
        const unsigned int patches = raPatchBytes((unsigned int)(uintptr_t)raWorkArea, list);
        const bool patchesReserved = raWorkArea && patches && patchOffset + patches <= raWorkBytes;
        if (patchesReserved) {
            auto *plan = reinterpret_cast<struct ra_patch *>((u8 *)raWorkArea + patchOffset);
            memcpy(plan, raPatchLaunchEntries(), patches);
            config->raPatches = plan;
            config->raPatchCount = raPatchLaunchCount();
            config->raPatchOffset = patchOffset;
        }
        // Only an active card opt-in with a matching reservation exposes the packet.
        const unsigned int cardOffset = raWorkAlign(patchesReserved ? patchOffset + patches : list);
        const bool cardsReserved = RA_EXPERIMENTAL_CARD_DMA && gRATelemetry && gRAExperimentalCards == 1 &&
                                   list != 0 && raWorkBytes >= cardOffset + RA_CARD_PACKET_BYTES;
        config->raOverlayBuf = cardsReserved ? (u8 *)raWorkArea + cardOffset : NULL;

        // raudp's companion: the PC that started this game (RAL1), else the peer the menu
        // verified, else the configured PC, else the share the game streams from. Caduceus
        // has its own host, which a PC that starts games is not.
        config->raClientMode = gRAMode;
        config->raHostPinned = (gRAHostIp[0] | gRAHostIp[1] | gRAHostIp[2] | gRAHostIp[3]) != 0;
#ifdef PADEMU
        config->raNetPad = gEnablePadEmu && (gPadEmuSettings & 0xFF) == PADEMU_SOURCE_NET;
#else
        config->raNetPad = 0;
#endif
        unsigned int peer = gRAMode == RA_MODE_CADUCEUS ? 0 : raPcLaunchHostIP();
        if (!peer)
            peer = raNetPeerIP();
        if (peer) {
            const u8 *ip = (const u8 *)&peer;
            snprintf(config->raHost, sizeof(config->raHost), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
        } else {
            const int *ip = config->raHostPinned ? gRAHostIp : !strcmp(config->GameModeDesc, "HTTP_MODE") ? gHttpServerIp :
                                                                                                            pc_ip;
            snprintf(config->raHost, sizeof(config->raHost), "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
        }
        // xeRAbora 2.1.0: the list's image hash rides behind the host, for raudp's "RAI1 <serial> <hash>".
        if (GetWatchHash()[0] != '\0') {
            const size_t used = strlen(config->raHost);
            snprintf(config->raHost + used, sizeof(config->raHost) - used, ",%s", GetWatchHash());
        }

        // The last point where the list is still ours: from here it goes into ee_core
        // with no feedback. A zero shows up in the launch log directly, rather than as
        // empty packets on the PC.
        raLaunchNote("to-ee-core", config->raWatchCount, config->raSnapBytes);
#else
        (void)raWorkArea;
        (void)raWorkBytes;
#endif

        struct GsmConfig_t gsm_config;
        // GSM now.
        config->EnableGSMOp = !discMode && GetGSMEnabled();
        if (config->EnableGSMOp) {
            PrepareGSM(NULL, &gsm_config);
            config->GsmConfig.interlace = gsm_config.interlace;
            config->GsmConfig.mode = gsm_config.mode;
            config->GsmConfig.ffmd = gsm_config.ffmd;
            config->GsmConfig.display = gsm_config.display;
            config->GsmConfig.syncv = gsm_config.syncv;
            config->GsmConfig.smode2 = gsm_config.smode2;
            config->GsmConfig.dx_offset = gsm_config.dx_offset;
            config->GsmConfig.dy_offset = gsm_config.dy_offset;
            config->GsmConfig.k576P_fix = gsm_config.k576P_fix;
            config->GsmConfig.kGsDxDyOffsetSupported = gsm_config.kGsDxDyOffsetSupported;
            config->GsmConfig.FIELD_fix = gsm_config.FIELD_fix;
            config->GsmConfig.scale = gsm_config.scale;
        }

        config->IgrAltCombo = guiIgrComboMask(gIgrAltCombo); // the user's own IGR combo, 0: the usual ones
        config->IgrPowerCombo = gIgrPowerCombo & 0xFFFF;     // the user's own power-off combo, 0: none
#ifdef IGR_MENU
        // The in-game menu (RIPPS2's, by akilluminati47; ee_core igrmenu.c). The IGS and freeze-report configurations
        // build ee_core without it (no room), and leave these zero.
        config->IgrMenu = gIgrMenu;
        config->IgrConfirmCircle = gSelectButton == KEY_CIRCLE;
        if (igrCheats != NULL && config->gCheatList != NULL) {
            set_cheats_list_live(igrCheats); // every hook, and the ticked cheats as the menu builds them
            config->gCheatList = GetCheatsList();
            config->IgrCheats = igrCheats;
        }
#endif
    }

    void raHardcoreProof(struct EECoreConfig_t *config) override
    {
#ifdef RETROACHIEVEMENTS
        raAppendProof(config);
#else
        (void)config;
#endif
    }

    unsigned int igrCheatsPlace(void *at, unsigned int room) override
    {
#ifdef IGR_MENU
        igrCheats = NULL;
        int bytes = gIgrMenu && GetCheatsEnabled() ? igrCheatsPack(at, room) : 0;
        if (bytes > 0)
            igrCheats = at;
        return bytes > 0 ? (unsigned int)bytes : 0;
#else
        (void)at;
        (void)room;
        return 0;
#endif
    }

    unsigned int pnachBlobPlace(void *at, unsigned int room) override
    {
        pnachBlob = NULL;
        size_t bytes = 0;
        const void *src = pnachGetBlob(&bytes);
        if (at == NULL || src == NULL || bytes == 0 || bytes > room)
            return 0;
        memcpy(at, src, bytes);
        pnachBlob = at;
        return (unsigned int)bytes;
    }

    const unsigned char *igrRaHunt(const char *file, int *count, int *bytes, int *total, int *unlocked) override
    {
#ifdef RETROACHIEVEMENTS
        return sbGetRaHunt(file, count, bytes, total, unlocked);
#else
        (void)file;
        *count = *bytes = *total = *unlocked = 0;
        return NULL;
#endif
    }

    int raWatchCount() override
    {
#ifdef RETROACHIEVEMENTS
        return GetWatchCount();
#else
        return 0;
#endif
    }

    bool discCheckBusy() override
    {
#ifdef RETROACHIEVEMENTS
        return ::discCheckBusy() != 0;
#else
        return false;
#endif
    }

    bool discPadEmuDefaults(unsigned int &pad, unsigned int &macros) override
    {
        int enabled = 0, savedPad = 0, savedMacros = 0;
#ifdef PADEMU
        config_set_t *configGame = configGetByType(CONFIG_GAME);
        configGetInt(configGame, CONFIG_ITEM_ENABLEPADEMU, &enabled);
        configGetInt(configGame, CONFIG_ITEM_PADEMUSETTINGS, &savedPad);
        configGetInt(configGame, CONFIG_ITEM_PADMACROSETTINGS, &savedMacros);
#endif
        pad = (unsigned int)savedPad;
        macros = (unsigned int)savedMacros;
        return enabled != 0;
    }

    void discCorePrepare() override
    {
        sbEnsureIgrUsbDrivers(0);
#ifdef RETROACHIEVEMENTS
        ClearWatchList();
#endif
    }
};

// Stateless, trivially constructed: constant-initialised, so safe before any other static init.
OplUi gUi;
OplApp gApp;
OplLibrary gLibrary;
OplLaunch gLaunch;

} // namespace

namespace host
{
UiServices &ui() { return gUi; }
AppServices &app() { return gApp; }
LibraryServices &library() { return gLibrary; }
LaunchServices &launch() { return gLaunch; }
} // namespace host
