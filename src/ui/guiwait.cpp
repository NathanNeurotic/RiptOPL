/*
 Copyright 2010, Volca
 Licenced under Academic Free License version 3.0
 Review OpenUsbLd README & LICENSE files for further details.
 */

// Blocking waits on the I/O thread and the plain text status screen. Split out of gui.cpp.

#include "include/opl.h"
#include "include/setui.h"
#include "include/plasma.h"
#include "include/gui.h"
#include "include/guiint.h"
#include "include/diag.h" // gLastDeferredTimedOut -- a bounded wait that expired means the handler never ran
#include "include/renderman.h"
#include "include/menusys.h"
#include "include/fntsys.h"
#include "include/ioman.h"
#include "include/lang.h"
#include "include/themes.h"
#include "include/favsupport.h" // gFAVStartMode -- Favourites Start Mode row
#include "include/pad.h"
#include "include/sound.h" // sfxGetPlayDiag/sfxGetDropDiag -- SFX RPC cost + silent-drop counters for the debug HUD
#include "include/util.h"
#include "include/config.h"
#include "include/system.h"
#include "include/mmcesupport.h"
#include "include/ethsupport.h"
#include "include/netsupport.h"
#include "include/udpfssupport.h"
#include "include/httpsupport.h" // httpTestServer() -- the Network page Test button
#include "include/artindex.h"
#include "include/bdmsupport.h" // bdmIsUDPBDLoaded() + bdmForceDeviceRefresh()
#include "include/hddsupport.h" // staged normal APA OPL-home selector
#include "include/vcdsupport.h" // POPStarter pages: BDMA equip, list options, POPS net config
#include "include/libview.h"    // libViewActive / libListViewActive -- which list this page shows
#include "include/pggsm.h"
#include "include/cheatman.h"
#include "include/sound.h"
#include "include/guigame.h"
#include "include/texcache.h"
#include "include/appsupport.h" // appGetObject() -- push a live Art Delay change onto the APPS list
#include "include/tar.h"        // tarInvalidate -- re-arm the .tar probe when the toggle flips
#include <limits.h>
#include <stdlib.h>
#include <time.h>
#include <delaythread.h>
#include "include/diaglog.h"
#include "include/menuwatch.h"

#include "include/guiwait.h"
#include "include/selfupdate.h"

DeferredIoStart DeferredIoWait::runWithMessage()
{
    gLastDeferredTimedOut = 0;

    // Neither of these loops calls readPads(), so the rumble decay is frozen for the whole wait.
    // The IOP LATCHES the actuator state, so a pulse armed by the SFX_CONFIRM that started this
    // save keeps the motor spinning for the entire blocking operation -- seconds, at full level.
    // GUI thread only: every libpad call in pad.c is, and applyConfig() is NOT a safe home for
    // this because _loadConfig() reaches it from the IO worker.
    padRumbleFlush();

    // Free the shared IOP/fileXio channel before running the deferred IO. The
    // cover-art worker's queued and in-flight reads otherwise tie up that single
    // channel, so a config write (e.g. the last-played save on game launch) queues
    // behind them and the screen freezes on "Saving config..." after browsing the
    // list (issue #45 -- confirmed on hardware: disabling cover art avoids it).
    // Cancel queued cover loads, abort a slow in-flight MMCE read, and drain. The
    // drain returns as soon as the art queue is empty (cacheWaitForAllRequestsTimed
    // early-exits when nothing is queued/active), so this adds no delay in the
    // common case; the timeout only bounds a genuinely stuck read.
    int abortOk = cacheAbortMmceImageLoadsTimed(500);
    int cancelOk = cacheCancelPendingImageLoadsTimed(500);
    if (!abortOk || !cancelOk) {
        // A cover-art read did not drain within the timeout -- most likely a slow
        // (not dead) storage device. We still issue the deferred IO below: bailing
        // here would silently drop a valid config save on a merely-slow card, and
        // could not unwedge a genuinely stuck IOP RPC channel anyway. Logged so a
        // true hardware hang is diagnosable rather than a silent freeze on the
        // unbounded wait below (Codex audit, Medium 1).
        LOG("DeferredIoWait: art drain timed out; deferred IO may stall on stuck storage\n");
        // An updater may safely be retried before it has touched the ELF.
        // Do not start its RPCs while an art read still owns the channel.
        if (updaterWait_ && !cancelOk) {
            diagLog("Update: art I/O did not drain; updater request not submitted");
            *flag_ = 0;
            gLastDeferredTimedOut = 1;
            return DeferredIoStart::ArtworkBusy;
        }
    }

    // A rejected request never runs, so nothing will ever clear *flag_ -- without this the loop below
    // would spin forever on a queue-full/failed put. Clear it here so the caller falls into its
    // normal failure path instead of hanging.
    const int submitResult = ioPutRequest(type_, data_);
    if (submitResult != IO_OK) {
        if (updaterWait_)
            diagLog("Update: worker request rejected (queue status %d)", submitResult);
        *flag_ = 0;
        return DeferredIoStart::Rejected;
    }

    // Bound the wait when the caller asks (timeoutMs_ > 0). A deferred IO that never completes -- a
    // failing HDD/card that wedges the single IOP fileXio channel mid-write -- would otherwise spin
    // here forever and freeze the GUI on "Saving..." with no escape. After a timeout far beyond any
    // real config save/load we stop waiting and clear the status, so the caller falls into its normal
    // failure path (saveConfig -> "Error saving settings"), exactly like the put-failure branch above.
    // This does NOT recover the stuck IOP -- the IO worker runs requests one at a time and stays
    // blocked on the wedged one until reboot -- but a readable error beats an apparent hard lock.
    // Memory-safe: every caller's *flag_ is a file-static int and `data` a file-static handler, so a
    // late write by the still-blocked IO thread is harmless. timeoutMs_ <= 0 keeps the original
    // unbounded wait (the compat-list update, which is a network fetch with no meaningful bound).
    // clock() is the same idiom used elsewhere in this file; the (clock() - startTick) ELAPSED form
    // is single-wrap-safe, unlike an absolute clock()+limit deadline.
    clock_t startTick = clock();
    clock_t limitTicks = (clock_t)timeoutMs_ * (CLOCKS_PER_SEC / 1000);
    const clock_t updaterDrawInterval = CLOCKS_PER_SEC / 10;
    clock_t lastUpdaterDraw = startTick - updaterDrawInterval;
    bool drewUpdaterFrame = false;
    while (*flag_) {
#ifdef __OPLDIAG
        if (updaterWait_)
            menuWatchStep(MENUWATCH_UPDATE_WAIT);
#endif
        if (timeoutMs_ > 0 && (clock() - startTick) >= limitTicks) {
            LOG("DeferredIoWait: deferred IO unfinished after %d ms; storage stuck, abandoning wait\n", timeoutMs_);
            *flag_ = 0;
            // The handler never ran. Callers must not report a device error against their target
            // path on the strength of this -- nothing touched it.
            gLastDeferredTimedOut = 1;
            break;
        }
        char status[128];
        const char *text = message_;
        if (updateStatus_) {
            if (!updateStatus_(status, sizeof(status)))
                break;
            text = status;
        }
        if (updaterWait_) {
            const clock_t now = clock();
            if (now - lastUpdaterDraw < updaterDrawInterval) {
                DelayThread(10000);
                continue;
            }
            // The worker can finish while the status callback is formatting. Do not
            // enter another rendering wait for a job that has already completed.
            if (!*flag_)
                break;
            lastUpdaterDraw = now;
            if (!drewUpdaterFrame)
                diagLog("Update: first progress draw attempt begin");
        }
        guiRenderTextScreen(text, !updateStatus_ && !updaterWait_, updaterWait_);
        if (updaterWait_) {
            if (!drewUpdaterFrame) {
                diagLog("Update: first progress draw attempt returned");
                drewUpdaterFrame = true;
            }
            // Yield after a draw attempt too, including HIRES, where the DMA
            // scheduler raises the GUI thread above the I/O worker. A completed
            // job should proceed to its result rather than sleeping again.
            if (!*flag_)
                break;
#ifdef __OPLDIAG
            menuWatchStep(MENUWATCH_UPDATE_WAIT);
#endif
            DelayThread(10000);
        }
    }
    if (updaterWait_) {
#ifdef __OPLDIAG
        menuWatchStep(MENUWATCH_UPDATE_RESULT);
#endif
        diagLog("Update: GUI wait returned (busy %d)", (int)*flag_);
    }
    return DeferredIoStart::Submitted;
}

DeferredIoStart DeferredIoWait::runWithDialog()
{
    // Neither of these loops calls readPads(), so the rumble decay is frozen for the whole wait.
    // The IOP LATCHES the actuator state, so a pulse armed by the SFX_CONFIRM that started this
    // save keeps the motor spinning for the entire blocking operation -- seconds, at full level.
    // GUI thread only: every libpad call in pad.c is, and applyConfig() is NOT a safe home for
    // this because _loadConfig() reaches it from the IO worker.
    padRumbleFlush();

    // A rejected request never runs, so nothing will ever clear *flag_ and the loop below spins
    // forever. The sibling guiHandleDeferedIO already checks this; this one did not.
    if (ioPutRequest(type_, data_) != IO_OK) {
        *flag_ = 0;
        return DeferredIoStart::Rejected;
    }

    while (*flag_) {
        guiStartFrame();
        if (ui_)
            diaRenderUI(ui_, guiScreenInMenu(), NULL, 0);
        else
            guiShow();
        guiEndFrame();
    }
    return DeferredIoStart::Submitted;
}

DeferredIoStart DeferredIoWait::run()
{
#ifdef RIPTOPL_UPDATER
    if (selfUpdateDownloadCancelling()) {
        *flag_ = 0;
        gLastDeferredTimedOut = 1;
        return DeferredIoStart::Cancelled;
    }
#endif
    if (message_ != nullptr)
        return runWithMessage();
    return runWithDialog();
}

/* A network wait can sit on one message for a minute; a count of seconds shows the console is alive. */
static clock_t guiWaitSecondsStart;
static const char *guiWaitSecondsMessage;

void guiWaitSecondsBegin(const char *message)
{
    guiWaitSecondsMessage = message;
    guiWaitSecondsStart = clock();
}

bool guiWaitSecondsStatus(char *text, int size)
{
    snprintf(text, size, "%s (%d s)", guiWaitSecondsMessage, (int)((clock_t)(clock() - guiWaitSecondsStart) / CLOCKS_PER_SEC));
    return true;
}

DeferredIoStart guiHandleDeferedIO(volatile int *ptr, const char *message, int type, void *data, int timeoutMs,
                                   bool (*updateStatus)(char *, int), bool updaterWait)
{
    DeferredIoWait wait(ptr, message, type, data, timeoutMs, updateStatus, updaterWait);
    return wait.run();
}

void guiGameHandleDeferedIO(int *ptr, struct UIItem *ui, int type, void *data)
{
    DeferredIoWait wait(ptr, ui, type, data);
    wait.run();
}


/* User-initiated TV-mode switch. Draw each outgoing frame against the old
 * GS mode, then let applyConfig reinitialize its framebuffers. This entry
 * point is intentionally NOT called from the renderer or the IO worker. */
void guiFadeCurrentScreenToBlack(void)
{
    int frame;
    for (frame = 1; frame <= 8; ++frame) {
        guiStartFrame();
        guiShow();
        rmDrawRect(0, 0, gGuiScreenWidth, gGuiScreenHeight,
                   GS_SETREG_RGBA(0, 0, 0, (frame * 0x80) / 8));
        guiEndFrame();
    }
}

volatile int guiWaitBarTotal;
volatile int guiWaitBarDone;

/* The status screens' progress bar, two thirds down the screen. total > 0. */
static void guiDrawWaitBar(int done, int total)
{
    done = done < 0 ? 0 : (done > total ? total : done);
    int w = gGuiScreenWidth / 2, h = gGuiScreenHeight / 40 + 4;
    int x = (gGuiScreenWidth - w) / 2, y = gGuiScreenHeight * 2 / 3;
    rmDrawRect(x - 2, y - 2, w + 4, h + 4, gColWhite);
    rmDrawRect(x, y, w, h, gColBlack);
    rmDrawRect(x, y, (int)((long long)w * done / total), h, gColFocus);
}

static u64 handoffLastFrame;

// During a bounded drain, draw only the already-resident loading icon, without
// menu rendering, new asset reads, input polling or waiting on the GUI lock.
// Cap redraws to 30 Hz; the caller yields independently even in HIRES.
void guiPumpHandoffFrame()
{
    const u64 now = GetTimerSystemTime();
    if (now - handoffLastFrame < kBUSCLK / 30 || !guiTryStartHandoffFrame())
        return;
    rmDrawRect(0, 0, gGuiScreenWidth, gGuiScreenHeight, gColBlack);
    guiDrawLoadingIcon(rmFramesDrawn >> 1, 0x80, true);
    guiEndFrame();
    handoffLastFrame = GetTimerSystemTime();
}

/* One step of the launch/exit handoff: black, with the theme's loading icon where the theme places it (the
 * bottom-right corner in the built-in theme). Ronaldo Marinho's idea: the cover's expand-and-fade goes straight to
 * the game, without a "Please wait" page and its progress bar. Each step shows the icon's next frames, so a launch
 * that stalls is still told apart from one that is moving. No guiShow(): the menu and art are being torn down;
 * the theme and its pictures are freed only after the last step (deinitEx: thmEnd).
 *
 * The last frame can persist until the next program changes the GS. Issue #742 reports a black interval
 * before the native logo, so do not promise that this frame survives BIOS graphics initialization.
 * frames > 1 puts it in both buffers. */
void guiRenderHandoffStep(int step, int frames)
{
    while (frames-- > 0) {
        guiStartFrame();
        rmDrawRect(0, 0, gGuiScreenWidth, gGuiScreenHeight, gColBlack);
        guiDrawLoadingIcon(step * 2, 0x80, true);
        guiEndFrame();
        handoffLastFrame = GetTimerSystemTime();
    }
}

void guiRenderTextScreen(const char *message, bool drawMenu, bool updaterWait)
{
    if (updaterWait) {
#ifdef __OPLDIAG
        menuWatchStep(MENUWATCH_UPDATE_DRAW);
#endif
        // An updater frame is optional; the result is not. Use the existing
        // nonblocking frame entry so a contended GUI lock cannot prevent the
        // wait loop from observing worker completion. Theme/glyph refresh can
        // resume with the normal UI once the updater leaves its status screen.
        if (!guiTryStartHandoffFrame())
            return;
    } else {
        guiStartFrame();
    }

    if (drawMenu)
        guiShow();

    // Opaque backdrop, not gColDarker. This is a non-interactive STATUS screen ("Please wait",
    // "NBD Server unloading..."), and gColDarker is only alpha 0x60 of a 0x80 maximum -- i.e. ~75%
    // -- so the menu underneath stayed clearly legible through the message. On a CRT that reads as
    // a transparent error with the settings menu showing through it, which is exactly what the
    // tester reported (and photographed) three times. Whatever is behind a status screen carries no
    // information, so it is hidden. Interactive dialogs keep the translucent overlay only when the
    // caller chose what sits behind them (guiMsgBox with a ui, the prompts over the settings
    // background); the video-mode, remove-settings and cheat-selection screens went opaque too.
    // Keep the theme's existing plasma texture while the updater is moving data.
    setuiMessageFrame(updaterWait ? SETUI_MSG_STILL_PLASMA : SETUI_MSG_PLASMA);

    guiDrawMsgText(message);

    /* One read of each per frame (the I/O worker rewrites them): the check, clamp and division use the same values. */
    const int barTotal = guiWaitBarTotal, barDone = guiWaitBarDone;
    if (barTotal > 0) /* a real bar: a download with a known size */
        guiDrawWaitBar(barDone, barTotal);

    if (!updaterWait)
        guiDrawOverlays();

    guiEndFrame(updaterWait);
}
