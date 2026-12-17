/*
  Copyright 2009, Volca
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.
*/

#include "include/settings.h"
#include "include/oplint.h"
#include "include/oplog.h"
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
#include "include/system.h"
#include "include/netsupport.h" // netAllowResumeOnce
#include "include/debug.h"
#ifdef __OPLDIAG
#include "include/fntsys.h"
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
#endif

#include "include/cheatman.h"
#include "include/sound.h"
#include "include/xparam.h"
#include "include/selfupdate.h" // oplSwapNicForUpdate
#include <delaythread.h>        // oplSwapNicForUpdate pad retry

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


// NBD server (lwNBD) launch/teardown. Split out of opl.cpp.

// ----------------------------------------------------------
// -------------------- NBD SRV Support ---------------------
// ----------------------------------------------------------


static void restoreAudioAfterReset(void)
{
    if (gEnableSFX || gEnableBGM) {
        audioInit();
        if (gEnableSFX)
            sfxInit(0);
        else
            audioSetVolume();
        if (gEnableBGM)
            bgmStart();
    }
}

constexpr int LWNBD_ART_DRAIN_TICKS = 500;
constexpr int LWNBD_IO_DRAIN_TICKS = 1000;

static void shutdownLwnbdNetwork(void)
{
    // The loaded-check mirrors ethShutdown: DEV9's refcount is shared with BDM/HDD, so only
    // release it when the eth path actually holds it.
    int ethWasLoaded = ethGetModulesLoaded();

    ethDeinitModules();
    if (ethWasLoaded)
        sysShutdownDev9();
}

static int loadLwnbdSvr(int *teardownStarted)
{
    int ret, padStatus, padTries;
    struct lwnbd_config
    {
        char defaultexport[32];
        uint8_t readonly;
    };
    struct lwnbd_config config = {};

    *teardownStarted = 0;

    /* compat stuff for user not providing name export (useless when there was only one export) */
    snprintf(config.defaultexport, sizeof(config.defaultexport), "%s",
             gExportName[0] != '\0' ? gExportName : "hdd0");

    config.readonly = !gEnableWrite;

    /*
     * Support cleanup invalidates device-owned lists used by art requests.
     * If the bounded drain cannot make that ownership safe, keep the live menu
     * intact and let the user retry.
     */
    if (!cacheAbortMmceImageLoadsTimed(LWNBD_ART_DRAIN_TICKS) ||
        !cacheCancelPendingImageLoadsTimed(LWNBD_ART_DRAIN_TICKS))
        return -1;

    /*
     * Block new foreground work and bound the drain while the rest of the menu
     * is still live. A stuck request therefore fails the start instead of
     * freezing after audio and pads have already been dismantled.
     */
    ioBlockOpsTimed(1, LWNBD_IO_DRAIN_TICKS);
    if (ioHasPendingRequests()) {
        ioBlockOps(0);
        return -1;
    }

    // The IO worker is drained and blocked, so CF cannot claim the slot between this check and
    // teardown. NBD needs the PC CARD NIC, which CF excludes.
    if (sysIsPccfOwned()) {
        ioBlockOps(0);
        return -1;
    }

    // Check link before dismantling the menu (#307), after all cancellable drains.
    // Keep this DEV9 reference until server shutdown or menu exit: releasing the last
    // reference powers DEV9 off without an IOP reset, leaving the resident drivers dead
    // for any retry and breaking the SMAP interlock.
    // A stack that stopped part-way on an earlier try (a module or RPC bind that failed) resumes here
    // rather than failing every later start: nothing powers DEV9 off and resets the stack any more.
    netAllowResumeOnce();
    ret = ethLoadInitModules();
    if (ret != 0) {
        ioBlockOps(0);
        return ret;
    }

    *teardownStarted = 1;

    // deinit audio lib while nbd server is running
    audioEnd();

    guiExecDeferredOps();

    deinitAllSupport(KEEP_NET_EXCEPTION, IO_MODE_SELECTED_ALL);
    clearErrorMessage(); /* At this point, an error might have been displayed (since background tasks were completed).
                            Clear it, otherwise it will get displayed after the server is closed. */

    unloadPads();

    ret = sysLoadModuleBuffer(&bdm_irx, size_bdm_irx, 0, NULL);
    if (ret >= 0)
        ret = sysLoadModuleBuffer(&ps2atad_irx, size_ps2atad_irx, 0, NULL);
    if (ret >= 0)
        ret = sysLoadModuleBuffer(&lwnbdsvr_irx, size_lwnbdsvr_irx, sizeof(config), (char *)&config);
    if (ret >= 0)
        ret = 0;

    if (ret != 0)
        shutdownLwnbdNetwork();

    padInit(0);

    // init all pads, but never wedge the status screen on a failed reconnect
    padStatus = 0;
    padTries = 0;
    while (!padStatus && padTries++ < 100) {
        padStatus = startPads();
        if (!padStatus)
            DelayThread(50 * 1000); // 50 ms. delay(50) spun about 12.5 s a try.
    }
    if (!padStatus)
        LOG("loadLwnbdSvr: pads did not start after teardown (%d tries)\n", padTries);

    // now ready to display some status

    return ret;
}


static void unloadLwnbdSvr(void)
{
    // Release the live server stack before resetting the IOP (#307): reset() -> sysReset() parks
    // the EE in unbounded SifIopReset/SifIopSync waits, which wedge against a live, DEV9-powered
    // stack. This function is now only reached when loadLwnbdSvr actually dismantled the menu
    // (teardownStarted), so a failed bring-up never gets here at all.
    shutdownLwnbdNetwork();
    unloadPads();

    reset();
    artIndexInvalidate();
    cacheInvalidateFailMemo();

    LOG_INIT();
    LOG_ENABLE();

    // reinit the input pads
    padInit(0);

    /* Bounded retry (#307): an unbounded startPads loop turns a half-completed IOP reset into a
     * hard freeze at exactly the reported "NBD Server unloading..." screen. ~5 s of retries covers
     * a slow IOP; if pads still won't start, degrade (log + continue, the menu's own pad handling
     * recovers on later polls) instead of wedging forever. */
    int ret = 0, tries = 0;
    while (!ret && tries++ < 100) {
        ret = startPads();
        if (!ret)
            DelayThread(50 * 1000); // 50 ms, ~5 s in all. delay(50) spun about 12.5 s a try.
    }
    if (!ret)
        LOG("unloadLwnbdSvr: pads did not start after IOP reset (%d tries)\n", tries);

    // now start io again
    ioBlockOps(0);

    // init all supports again
    initAllSupport(1);

    restoreAudioAfterReset();
}

void handleLwnbdSrv()
{
    char temp[256];
    int teardownStarted;

    // prepare for lwnbd, display screen with info
    guiRenderTextScreen(_l(_STR_STARTINGNBD));
    if (loadLwnbdSvr(&teardownStarted) == 0) {
        u8 ip[4], mask[4], gateway[4];
        if (ethGetNetConfig(ip, mask, gateway) >= 0 && (ip[0] | ip[1] | ip[2] | ip[3]))
            snprintf(temp, sizeof(temp), "%u.%u.%u.%u:10809\n%s", ip[0], ip[1], ip[2], ip[3], _l(_STR_RUNNINGNBD));
        else
            snprintf(temp, sizeof(temp), "%s", _l(_STR_RUNNINGNBD));
        guiMsgBox(temp, 0, NULL);
    } else
        guiMsgBox(_l(_STR_STARTFAILNBD), 0, NULL);

    // Only a path that actually dismantled the menu needs the reset-and-restore cycle. A failed
    // preflight (no cable/link) leaves the menu live, so it must NOT reach the IOP reset -- that
    // reset is the reported freeze at the "NBD Server unloading..." screen (#307).
    if (teardownStarted) {
        guiRenderTextScreen(_l(_STR_UNLOADNBD));
        unloadLwnbdSvr();
    }
}

#ifdef RIPTOPL_UPDATER
// Check for Updates while UDPBD or UDPFS is the network protocol (src/ui/selfupdate.cpp). Those transports
// keep the network adapter for the whole boot and have no unload, so the IOP is reset to take it back, as
// Launchstation does when it switches network stacks (init.c switchNetworkStack ->
// resetRuntimeDeviceState). take: the menu comes back without the UDP transport, so the updater can load
// the menu's own network stack. !take: that stack is released and the menu comes back as saved. The
// teardown and the way back are the NBD server's above. 0, or -1 when the menu's work could not be
// drained in time; then the IOP was not reset (and !take has still put the saved protocol back).
static int nicSwapProtocol, nicSwapUdpbd;

int oplSwapNicForUpdate(int take, bool restoreSettingsOnly)
{
    if (take) {
        if (sysIsPccfOwned())
            return -1;
    } else {
        gNetworkProtocol = nicSwapProtocol; // first, so no failure below can leave it Off for a save
        gEnableUDPBD = nicSwapUdpbd;
        if (restoreSettingsOnly)
            return -1; // a download RPC still owns the live stack; the saved protocol comes back on reboot
    }
    if (!cacheAbortMmceImageLoadsTimed(LWNBD_ART_DRAIN_TICKS) || !cacheCancelPendingImageLoadsTimed(LWNBD_ART_DRAIN_TICKS))
        return -1;
    ioBlockOpsTimed(1, LWNBD_IO_DRAIN_TICKS);
    if (ioHasPendingRequests()) {
        ioBlockOps(0);
        return -1;
    }

    guiRenderTextScreen(_l(_STR_PLEASE_WAIT));
    audioEnd();
    guiExecDeferredOps();
    deinitAllSupport(NO_EXCEPTION, IO_MODE_SELECTED_ALL);
    clearErrorMessage();
    if (!take)
        shutdownLwnbdNetwork(); // the updater's stack, released before the reset (#307)
    unloadPads();
    reset();
    artIndexInvalidate();
    cacheInvalidateFailMemo();
    if (take) {
        nicSwapProtocol = gNetworkProtocol;
        nicSwapUdpbd = gEnableUDPBD;
        gNetworkProtocol = NET_PROTO_OFF;
        gEnableUDPBD = 0;
    }

    restoreUpdateBootDevice();

    padInit(0);
    for (int tries = 0; !startPads() && tries < 100; tries++) // bounded, as unloadLwnbdSvr (#307)
        DelayThread(50 * 1000);                               // 50 ms; delay() is a long busy loop
    ioBlockOps(0);
    initAllSupport(1);
    restoreAudioAfterReset();
    return 0;
}
#endif

// ----------------------------------------------------------
// --------------------- Init/Deinit ------------------------
// ----------------------------------------------------------
