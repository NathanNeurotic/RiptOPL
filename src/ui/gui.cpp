/*
 Copyright 2010, Volca
 Licenced under Academic Free License version 3.0
 Review OpenUsbLd README & LICENSE files for further details.
 */

#include "include/opl.h"
#include "include/plasma.h"
#include "include/gui.h"
#include "include/guiint.h"
#include "include/guiqueue.h"
#include "include/guiruntime.h"
#include "include/guiboot.h"
#include "include/guiscreens.h"
#include "include/guiframe.h"
#include "include/guioverlay.h"
#include "include/guisplash.h"
#include "include/guinotify.h"
#include "include/diag.h" // gLastDeferredTimedOut -- a bounded wait that expired means the handler never ran
#include "include/renderman.h"
#include "include/menusys.h"
#include "include/fntsys.h"
#include "include/ioman.h"
#include "include/lang.h"
#include "include/themes.h"
#include "include/themeint.h"
#include "include/favsupport.h" // gFAVStartMode -- Favourites Start Mode row
#include "include/pad.h"
#include "include/menuwatch.h" // menuWatchStep: where the frame is, for the diagnostic freeze report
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
#ifdef RETROACHIEVEMENTS
#include "include/pclaunch.h"
#endif
#include "include/guigame.h"
#include "include/texcache.h"
#include "include/appsupport.h" // appGetObject() -- push a live Art Delay change onto the APPS list
#include "include/tar.h"        // tarInvalidate -- re-arm the .tar probe when the toggle flips

#include <limits.h>
#include <math.h>
#include <stdlib.h>

// Last Played Auto Start
#include <time.h>

int gGuiScreenWidth;
int gGuiScreenHeight;

// Global data
int guiInactiveFrames;
int guiFrameId;

Gui gGui;

void Gui::init()
{
    guiFrameId = 0;
    guiInactiveFrames = 0;

    frameHook_ = nullptr;
    terminate_ = false;
    initComplete_ = false;
    mainLoopStarted_ = false;
    guiThreadId_ = GetThreadId();
    pendingToastId_ = -1;
    queueSema_.init_count = 1;
    queueSema_.max_count = 1;
    queueSema_.option = 0;

    ops_.init();
    lockSema_ = CreateSema(&queueSema_);
    lockReady_ = lockSema_ >= 0;

    reloadScreenExtents();

    plasma_.init();
    ambient_.init();
}

void Gui::shutdown()
{
    mainLoopStarted_ = false;
    ambient_.shutdown();
    plasma_.shutdown();

    ops_.shutdown();
    DeleteSema(lockSema_);
    lockReady_ = false; // post-shutdown callers no-op instead of waiting on a deleted id
}

void Gui::lock()
{
    // Not-ready guard: lngInit/thmInit rebuild the GUI name lists BEFORE guiInit creates this
    // semaphore (opl.c init order), and everything is single-threaded until the GUI/IO threads
    // exist -- a no-op lock is correct there, and WaitSema on id 0/garbage is not.
    if (!lockReady_)
        return;
    WaitSema(lockSema_);
}

void Gui::unlock()
{
    if (!lockReady_)
        return;
    SignalSema(lockSema_);
}

void Gui::startFrame()
{
    lock();
    thmGlyphSetRefresh(); // a glyph set picked in Settings, swapped between frames on the GUI thread
    rmStartFrame();
    guiFrameId++;
}

bool Gui::tryStartHandoffFrame()
{
    // A missed progress frame must not prevent the next worker completion check.
    if (!lockReady_ || PollSema(lockSema_) < 0)
        return false;
    rmStartFrame();
    guiFrameId++;
    return true;
}

void Gui::endFrame(bool updaterWait)
{
    rmEndFrame(updaterWait); // also ticks the HUD frame clock (gFrames)

    unlock();

    // Rotate priority 31 ready queue so peer threads (such as BGM I/O decode) get timeslices
    // even during continuous frames or animations.
    RotateThreadReadyQueue(31);
}

void Gui::show()
{
    gScreens.show(plasma_);
}

void Gui::reloadScreenExtents()
{
    rmGetScreenExtents(&gGuiScreenWidth, &gGuiScreenHeight);
}

void Gui::drawBackground(bool animate)
{
    if (animate)
        plasma_.draw(gTheme->bgColor, gTheme->plasBlendColor, gGuiScreenWidth, gGuiScreenHeight);
    else
        plasma_.drawStill(gGuiScreenWidth, gGuiScreenHeight);
}

void Gui::drawAmbientEffects()
{
    if (gTheme == NULL)
        return;
    ambient_.draw(gEnableAmbientEffects != 0, clock(), rmFramesDrawn, gTheme->bgColor, gTheme->textColor, gGuiScreenWidth, gGuiScreenHeight);
}

void Gui::showAbout()
{
    // Both strings are made of compile-time constants, so they are passed as literals: a 40-byte buffer cut
    // "Open PS2 Loader v1.2.0-Beta-N-<channel>-<hash>" short, and the build options past "... - PADE".
    // (YAOPL 9847f4ca, Roman Kelesidis.)
    diaSetLabel(diaAbout, ABOUT_TITLE, "Open PS2 Loader " OPL_VERSION);

    diaSetLabel(diaAbout, ABOUT_BUILD_DETAILS, "GSM " GSM_VERSION " - UDMA+"
#ifdef __RTL
                                               " - RTL"
#endif
#ifdef IGS
                                               " - IGS " IGS_VERSION
#endif
#ifdef PADEMU
                                               " - PADEMU"
#endif
    );

    diaShowPage(diaAbout);
}

int Gui::showKeyboard(char *value, int maxLength)
{
    char tmp[maxLength];
    strncpy(tmp, value, maxLength);

    int result = diaShowKeyb(tmp, maxLength, 0, -1);
    if (result) {
        strncpy(value, tmp, maxLength);
        value[maxLength - 1] = '\0';
    }

    return result;
}

int Gui::defer(struct gui_update_t *op)
{
    return ops_.enqueue(op);
}

void Gui::cancelDeferred(gui_op_type_t type)
{
    ops_.cancel(type);
}

void Gui::handleOp(struct gui_update_t *item)
{
    submenu_list_t *result = NULL;

    switch (item->type) {
        case GUI_INIT_DONE:
            initComplete_ = true;
            break;

        case GUI_OP_ADD_MENU:
            menuAppendItem(item->menu.menu);
            break;

        case GUI_OP_APPEND_MENU:
            // Append at the tail this menu already tracks. submenuAppendItem walks from the pointer it is
            // given to the end of the list (and only writes through it when the list is empty), so handing
            // it the head made every row re-walk all the rows before it. `last` is the tail whenever the
            // list is not empty: it is set below on every append, recomputed after a sort and cleared
            // with the list.
            result = submenuAppendItem((*item->menu.subMenu != NULL && item->menu.menu->last != NULL) ? &item->menu.menu->last : item->menu.subMenu,
                                       item->submenu.icon_id, item->submenu.text, item->submenu.id, item->submenu.text_id);
            // OOM: retain the previous tail, cursor and wrap navigation state.
            if (result == NULL) {
#ifdef RETROACHIEVEMENTS
                free(item->submenu.raText);
#endif
                break;
            }
            result->item.isFolder = item->submenu.isFolder; // folder-browse row marker
            result->item.lastPlayed = item->submenu.lastPlayed;
            result->item.favourited = item->submenu.favourited;
            result->item.hideState = item->submenu.hideState; // Hide Game entry, resolved on the I/O thread
#ifdef RETROACHIEVEMENTS
            result->item.raBadged = item->submenu.raBadged; // RA cover mark, resolved on the I/O thread
            result->item.raText = item->submenu.raText;     // the row owns the snapshot now
#endif
            // coverflow wrap tail: submenuAppendItem always returns the new tail
            item->menu.menu->last = result;
            if (!item->menu.menu->submenu) { // first subitem in list
                item->menu.menu->submenu = result;
                if (!item->submenu.selected) {
                    item->menu.menu->current = result;
                    item->menu.menu->pagestart = result;
                }
            }
            if (item->submenu.selected) { // restore cursor or select the remembered last-played game
                item->menu.menu->current = result;
                item->menu.menu->pagestart = result;
                item->menu.menu->page_gen = 0;
                item->menu.menu->remindLast = 1;

                // Last Played Auto Start
                if (item->submenu.autoStart && gRememberLastPlayed && gAutoStartLastPlayed && !(KeyPressedOnce))
                    DisableCron = 0; // Release Auto Start Last Played counter
            }

            break;

        case GUI_OP_SELECT_MENU:
            if (item->menu.requireShown && (item->menu.menu == NULL || !menuItemShown(item->menu.menu)))
                break;
            menuSetSelectedItem(item->menu.menu);
            gScreens.setCurrent(GUI_SCREEN_MAIN);
            break;

        case GUI_OP_CLEAR_SUBMENU:
            submenuDestroy(item->menu.subMenu);
            item->menu.menu->submenu = NULL;
            item->menu.menu->current = NULL;
            item->menu.menu->pagestart = NULL;
            item->menu.menu->page_gen = 0;
            item->menu.menu->last = NULL; // coverflow wrap tail
            break;

        case GUI_OP_SORT: {
            int mode = -1;
            item_list_t *list = (item_list_t *)item->menu.menu->userdata;
            if (list != NULL)
                mode = list->mode;
            // A list opens at its top, whichever row came first. A user who has already moved stays where they are.
            if (!item->menu.preserveSelection && !item->menu.menu->remindLast && item->menu.menu->current == item->menu.menu->submenu)
                item->menu.menu->current = NULL;
            submenuSort(item->menu.subMenu, mode);
        }
            item->menu.menu->submenu = *item->menu.subMenu;

            { // recompute the coverflow wrap tail after the sort reorders the list
                submenu_list_t *tail = item->menu.menu->submenu;
                while (tail && tail->next)
                    tail = tail->next;
                item->menu.menu->last = tail;
            }

            if (item->menu.menu->current == NULL)
                item->menu.menu->current = item->menu.menu->submenu;

            item->menu.menu->pagestart = item->menu.menu->current;
            item->menu.menu->page_gen = 0;
            break;

        case GUI_OP_ADD_HINT:
            // append the hint list in the menu item
            menuHintsLock();
            menuAddHint(item->menu.menu, item->hint.text_id, item->hint.icon_id);
            menuHintsUnlock();
            break;

        default:
            LOG("GUI: ??? (%d)\n", item->type);
    }
}

void Gui::execDeferred()
{
    // Clears deferred operations list by executing them.
    ops_.drain(&Gui::handleOpThunk);
}

void Gui::handleOpThunk(struct gui_update_t *item)
{
    gGui.handleOp(item);
}

void Gui::pollPads()
{
    // A transition polls without dispatching input. Freeze against the triggering sample so that
    // button cannot replay on the destination, while a different button held through the fade can
    // still register there (see padFreezeEdgeBaseline in pad.c -- deliberately NOT a poll pause).
    padFreezeEdgeBaseline(gScreens.transitioning());

    if (readPads())
        guiInactiveFrames = 0;
    else
        guiInactiveFrames++;

    // Per-game background music: switches track once the highlight has settled on a game.
    bgmFocusTick(&cacheHasPendingArt, &artIndexMayExistCached, &artIndexNoteAbsent);
}

void Gui::mainLoop()
{
    mainLoopStarted_ = true;
    gNotifications.reset();
    gNotifications.check(true, true);

    if (gOPLPart[0] != '\0')
        gNotifications.showPartition();

    if (gEnableBGM)
        bgmStart();

    while (!terminate_) {
        menuWatchStep(MENUWATCH_FRAME_START);
        startFrame();

        // Read the pad states to prepare for input processing in the screen handler
        menuWatchStep(MENUWATCH_PADS);
        pollPads();

        // handle inputs and render screen
        menuWatchStep(MENUWATCH_SHOW);
        show();
        cacheTickArt(); // before this thread sleeps: the covers this frame did not ask for need not be read any more

        // Render overlaying gui thingies :)
        menuWatchStep(MENUWATCH_OVERLAYS);
        guiDrawOverlays();

        // The DHCP notice is a misconfiguration warning, not a courtesy popup -- show it even
        // when the user has notifications off (it explains an otherwise-silent empty games page).
        menuWatchStep(MENUWATCH_NOTIFICATIONS);
        if (gEnableNotifications || showNetDhcpPopup)
            gNotifications.show();

#ifdef RETROACHIEVEMENTS
        // RA action feedback: always drawn while a notice is set (it is the answer to
        // something the user just asked for), independent of gEnableNotifications.
        gNotifications.drawRA();
#endif
        showPendingToast();
        gNotifications.drawToast();

        // handle deferred operations
        menuWatchStep(MENUWATCH_DEFERRED);
        execDeferred();

        menuWatchStep(MENUWATCH_FRAME_END);
        endFrame();

        // if not transiting, handle input
        // done here so we can use renderman if needed
        menuWatchStep(MENUWATCH_INPUT);
        gScreens.dispatchInput();

#ifdef RETROACHIEVEMENTS
        /* RA: a game requested by the xeRAbora PC client. Runs outside the
           frame bracket so launch deinit and transitions work cleanly. */
        raPcLaunchPoll();
#endif

        menuWatchStep(MENUWATCH_FRAME_HOOK);
        if (frameHook_)
            frameHook_();
        if (gScreens.inMain())
            menuQueueIdleTitle();
    }
}

/* Render ONE frame of the current screen plus the busy animation, for a synchronous main-thread
   wait on hardware that cannot be moved off that thread.

   guiMainLoop dispatches handleInput AFTER guiEndFrame precisely so an input handler may drive
   renderman, so this is safe from there -- but it takes guiLock, so it must never be called from
   inside an existing guiStartFrame/guiEndFrame bracket or from any other thread.

   The vsync wait inside guiEndFrame also paces the caller's poll loop, which is why callers can
   drop their own DelayThread and measure the budget with clock().

   Returns 1 when the user pressed cancel, which the caller is expected to treat as "abandon the
   wait". This is the ONLY poll running during such a wait -- guiMainLoop is not turning -- so the
   pad read has to happen here, outside the guiLock bracket above, exactly as the other synchronous
   wait loops in this file do (issue #465: a drive that answers slowly must still be escapable). */
int Gui::renderProbeFrame()
{
    int hints[1] = {_STR_CANCEL};
    int icons[1] = {gSelectButton == KEY_CIRCLE ? CROSS_ICON : CIRCLE_ICON};
    int x;

    startFrame();
    // The screen renderer's own hint row shares this bottom-right strip (same y, same right
    // edge), so drawing the Cancel hint over it overdraws glyphs on glyphs -- the garbled
    // "combined" string reported in #465. The menu hints are dead input while the wait runs
    // anyway, so suppress them for this frame and let Cancel own the strip.
    gOverlays.setProbeFrame(true);
    show();
    gOverlays.setProbeFrame(false);
    guiDrawBusy(0x80);
    // Without this the escape hatch is invisible: the probe frame is the unchanged menu plus a
    // spinner, so nothing tells the user the wait can be abandoned at all.
    x = guiAlignSubMenuHints(1, hints, icons, gTheme->fonts[0], 12, 2);
    guiDrawIconAndText(icons[0], hints[0], gTheme->fonts[0], x, gTheme->usedHeight - 32, gTheme->textColor);
    endFrame();

    readPads();
    if (getKeyOn(gSelectButton == KEY_CIRCLE ? KEY_CROSS : KEY_CIRCLE)) {
        sfxPlay(SFX_CANCEL);
        return 1;
    }

    return 0;
}

struct gui_update_t *Gui::createOp(gui_op_type_t type)
{
    struct gui_update_t *op = (struct gui_update_t *)malloc(sizeof(struct gui_update_t));

    // The memset used to run unconditionally, so an allocation failure faulted HERE rather than
    // returning NULL -- which made every "if (!op)" guard at the call sites unreachable code. The
    // callers were written expecting to handle OOM; let them.
    if (op == NULL)
        return NULL;

    memset(op, 0, sizeof(struct gui_update_t));
    op->type = type;
    return op;
}

void Gui::updateScrollSpeed()
{
    // sanitize the settings
    if ((gScrollSpeed < 0) || (gScrollSpeed > 2))
        gScrollSpeed = 1;

    // update the pad delays for KEY_UP and KEY_DOWN
    // default delay is 7
    // fast - 100 ms
    // medium - 300 ms
    // slow - 500 ms
    setButtonDelay(KEY_UP, 500 - gScrollSpeed * 200); // 0,1,2 -> 500, 300, 100
    setButtonDelay(KEY_DOWN, 500 - gScrollSpeed * 200);
}

void Gui::updateScreenScale()
{
    fntUpdateAspectRatio();
    lock();
    // A shorter page must still show the selection when returning from Settings.
    if (thmRefreshFontSize())
        menuResetPageStarts();
    unlock();
}

void Gui::showToast(const char *text, int iconId)
{
    if (GetThreadId() != guiThreadId_ || !initComplete_ || !mainLoopStarted_)
        return;

    gNotifications.setToast(text, iconId);
    startFrame();
    show();
    guiDrawOverlays();
    gNotifications.drawToast();
    endFrame();
}

void Gui::showToastId(int strId)
{
    if (GetThreadId() == guiThreadId_ && initComplete_ && mainLoopStarted_) {
        // Settings draws its own frames, including the toast, after the action returns.
        gNotifications.setToast(_l(strId), -1);
    } else {
        // A boot/theme worker must leave both localization and drawing to the GUI.
        pendingToastId_ = strId;
    }
}

void Gui::showPendingToast()
{
    if (!initComplete_ || pendingToastId_ < 0)
        return;

    DIntr();
    const int strId = pendingToastId_;
    pendingToastId_ = -1;
    EIntr();
    if (gEnableNotifications)
        gNotifications.setToast(_l(strId), -1);
}

// The C-style entry points other files use.
void guiInit(void)
{
    // DateTimeText (gfx) draws the Date and Time page's local time; the zone logic lives up here in the UI.
    thmSetClockSource(&guiClockLocalNow);
    thmSetTemperatureSource(&guiConsoleTemperature);
    gGui.init();
}
void guiEnd() { gGui.shutdown(); }
void guiLock(void) { gGui.lock(); }
void guiUnlock(void) { gGui.unlock(); }
void guiStartFrame(void) { gGui.startFrame(); }
bool guiTryStartHandoffFrame() { return gGui.tryStartHandoffFrame(); }
void guiEndFrame(bool updaterWait) { gGui.endFrame(updaterWait); }
void guiShow() { gGui.show(); }
void guiShowToast(const char *text, int iconId) { gGui.showToast(text, iconId); }
void guiShowToastId(int strId) { gGui.showToastId(strId); }
void guiDrawToast(void) { gNotifications.drawToast(); }
void guiDrawBGPlasma(bool animate) { gGui.drawBackground(animate); }
void guiDrawAmbientEffects() { gGui.drawAmbientEffects(); }
void guiPlayLaunchTransition() { gGui.playLaunchTransition(); }
int guiDrawLaunchPage(int lines) { return gGui.drawLaunchPage(lines); }
void guiFadeViewContent(int fadeOut) { gGui.fadeViewContent(fadeOut != 0); }
void guiReloadScreenExtents() { gGui.reloadScreenExtents(); }
void guiMainLoop(void) { gGui.mainLoop(); }
void guiSetFrameHook(gui_callback_t cback) { gGui.setFrameHook(cback); }
int guiDeferUpdate(struct gui_update_t *op) { return gGui.defer(op); }
void guiExecDeferredOps(void) { gGui.execDeferred(); }
void guiCancelDeferredSelectMenu(void) { gGui.cancelDeferred(GUI_OP_SELECT_MENU); }
int guiInitComplete(void) { return gGui.initComplete(); }
int guiShowKeyboard(char *value, int maxLength) { return gGui.showKeyboard(value, maxLength); }
void guiShowAbout() { gGui.showAbout(); }
int guiRenderProbeFrame(void) { return gGui.renderProbeFrame(); }
struct gui_update_t *guiOpCreate(gui_op_type_t type) { return Gui::createOp(type); }
void guiUpdateScrollSpeed(void) { gGui.updateScrollSpeed(); }
void guiUpdateScreenScale(void) { gGui.updateScreenScale(); }
