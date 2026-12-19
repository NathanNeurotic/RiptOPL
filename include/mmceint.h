#ifndef __MMCEINT_H
#define __MMCEINT_H

#include <time.h>
#include "include/iosupport.h"   // item_list_t, MMCE_MODE_COUNT
#include "include/supportbase.h" // base_game_info_t

// Per-slot MMCE page state (0 = mmce0:/ / MMCE_MODE, 1 = mmce1:/ / MMCE_MODE1).
// Constant-initialized (EE rule: no dynamic initialization before main).
struct MmceSlotState
{
    int slotIndex = 0; // 0 = mmce0:, 1 = mmce1:
    char prefix[40] = {0};
    char artPrimary[40] = {0};
    int ulSizePrev = -2; // -2 = first ISO scan not yet successful (contended-bus retry sentinel)
    // Rescans of a -2 card, bounded like the PS1 retry below (#565): a card whose CD and DVD folders
    // never open kept -2 forever and was rescanned on every idle poll, and each pass also rebuilt
    // Apps, Favourites and All Games. Re-armed by success, a card change, Refresh and L3.
    unsigned char isoScanRetries = 0;
    // VCD-scan self-heal (HW batch S6): bounded retry (~15 passes at the ~2s cadence), re-armed by
    // a fresh L3 toggle, self-quiescing on success/expiry.
    unsigned char ps1Scanned = 0;
    unsigned char ps2Scanned = 0; // CD/DVD list still current, so an L3 switch back can reuse it
    unsigned char ps1ScanFailed = 0;
    unsigned char ps1ScanRetries = 0;
    time_t modifiedCDPrev = 0;
    time_t modifiedDVDPrev = 0;
    int gameCount = 0;
    base_game_info_t *games = NULL;
    // #120: separate ISO and PS1 backing arrays so a failed rescan of one view preserves only that view.
    int ps1GameCount = 0;
    base_game_info_t *ps1Games = NULL;
    // sbCreateFolders() issues ~10 mkdir devctls; remember the prefix we last created folders for so
    // a refresh on an unchanged card skips the redundant burst. Reset by init and on card removal.
    char foldersCreatedFor[40] = {0};
    unsigned char folderRetries = 0;
    // 1 once this slot has ever seen a card: only then does an empty slot get the retry budget, and only at init and
    // before a launch. An empty slot must not pay ~1.0s of timeouts per refresh.
    unsigned char everResolved = 0;
    unsigned char present = 0;
    // Per-slot THM/LNG registration latches (reset on card removal so a swapped card's assets register).
    unsigned char themesLoaded = 0;
    unsigned char languagesLoaded = 0;
    base_game_info_t emptyGame = {}; // sentinel returned for stale/invalid ids (never launched)

    void getDeviceRoot(char *root, size_t size) const;
    void refreshArtRoots();
    // poll: the idle poll. It asks an empty slot once; init and the launch check ask a slot that has held a card up
    // to MMCE_PRESENCE_PROBE_MAX times. A card that answers counts as gone only after that many failed asks, either way.
    void probePresence(bool poll = false);
    void resetState(int slot);
    base_game_info_t *activeGame(item_list_t *itemList, int id);
};

// MMCE internals (src/sources/mmcesupport.cpp): owns both per-slot states and the shared mmceman /
// GameID transport. One instance; members are constant-initialized (no dynamic init before main).
class MmceSupport
{
public:
    // Module/transport lifecycle. The public mmceLoadModules/mmceArmGameIDTransport/mmceSendGameID/
    // mmceReset entry point (include/mmcesupport.h) is a thin forwarder to these.
    void loadModules();
    void armGameIDTransport();
    // Push the selected game's disc id to eligible present card(s) for per-game folder switching.
    // 0 = not sent, -1 = sent asynchronously.
    int sendGameID(const char *startup, const char *neutrinoPath, int vmcSlotMask, const char *extraArgs);
    // Shared-SIO2 settle for MX4SIO only.
    int gameIdSettle(int timeoutMs);
    // Recover a failed device probe, not a routine launch gate.
    int waitSwapDoneOn(const char *device, const char *why, int *start);
    // Reset present MMCE cards to the default channel and clear GameID.
    int resetCards();

    // Fs-settle after a GameID card switch (the 0x8 devctl re-mounts the card; on Gen2 the busy bit
    // can clear before the filesystem surface is back).
    void settleDeviceFs(const char *mmceRoot);

    // *start: see waitSwapDoneOn; NULL for a single look.
    int waitCardReady(const char *device, int *start);

    MmceSlotState slots[MMCE_MODE_COUNT] = {};
    // A Manual MMCE page can be entered more than once before the IO worker has run its
    // initialization action. Keep the request one-shot so repeated button presses cannot queue
    // multiple mmceman starts or reset a slot while its first probe is still running.
    unsigned char manualInitPending[MMCE_MODE_COUNT] = {};
    int modLoaded = 0;        // latched by loadModules; read by sendGameID's arm check
    int gameIdTargetMask = 0; // slots notified by this launch
};

extern MmceSupport gMmceSupport;

#endif
