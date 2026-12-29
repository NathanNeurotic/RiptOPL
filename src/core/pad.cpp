/*
  Copyright 2009, Ifcaro, Volca
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.
*/

#include "include/opl.h"
#include "include/diaglog.h" // the hardware log, DIAG.TXT (RIPPS2 build 115)
#include "include/pad.h"
#include "include/config.h"
#include "include/padmanager.h"
#include "include/ioman.h"
#include <libpad.h>
#include <timer.h>
#include <time.h>
#include <delaythread.h> // DelayThread -- the bounded pad waits yield instead of spinning

#ifdef PADEMU
#include <libds34bt.h>
#include <libds34usb.h>
#endif


// NOT the real rate: the EE COP0 Count register behind cpu_ticks() runs at the 294.912 MHz core
// clock, i.e. 294,912 ticks per millisecond. This value (inherited from upstream OPL) is half that,
// so every "ms" timed with it -- pad repeat delays, rumble pulses -- lasts about half a real
// millisecond. Those durations were tuned on hardware in these units, so the constant is kept
// as-is on purpose: correcting it would double every delay. Retune the ms values together with it.
#define CLOCKS_PER_MILISEC 147456

// 200 ms per repeat
#define DEFAULT_PAD_DELAY 200


/// milliseconds between the last two polls (see padPollElapsedMs)

// PAD FAULT DISCRIMINATOR (debug HUD). A press is 60-100 ms, i.e. 4-6 frames, so losing one means
// the pad buffer was empty across that WHOLE span -- a single bad frame cannot do it. Two very
// different faults produce that, and we already compute the evidence every frame and discard it:
//
//   padRead() returned 0        -> freepad reported NOT READY. The sample never happened. That is
//                                  SIO2 arbitration or the IOP's pad task running late, and it is
//                                  worth building an instrumented freepad to chase.
//   padRead() ok, paddata_ == 0  -> freepad reported READY and EMPTY. The sample WAS fresh and the
//                                  button was not in it. No amount of code changes that; suspect the
//                                  pad, cable, port or multitap.
//
// maxNotReadyRun_ is the longest consecutive run of the first; gPadReadyEmptyRun the longest run
// of the second. Whichever climbs when a press goes missing names the half of the machine at fault.

void PadManager::faultCounters(u32 *maxNotReady, u32 *maxReadyEmpty)
{
    if (maxNotReady)
        *maxNotReady = maxNotReadyRun_;
    if (maxReadyEmpty)
        *maxReadyEmpty = maxEmptyRun_;
}


void PadManager::actuatorDiag(int *act0, int *aligned0, int *act1, int *aligned1)
{
    if (act0)
        *act0 = padData_[0].actuators;
    if (aligned0)
        *aligned0 = padData_[0].actAligned;
    if (act1)
        *act1 = padData_[1].actuators;
    if (aligned1)
        *aligned1 = padData_[1].actAligned;
}

// gathered pad data


// Menu rumble pulse state. Declared up here, above readOne(), because the PADEMU poll path drives
// the DS3/DS4/DS5 motors directly from it -- those pads never reach padSetActDirect. The pulse
// lifetime and timing rules live with rumble()/rumbleFlush() further down.

// KEY_ to PAD_ conversion table
static const int keyToPad[17] = {
    -1,
    PAD_LEFT,
    PAD_DOWN,
    PAD_RIGHT,
    PAD_UP,
    PAD_START,
    PAD_R3,
    PAD_L3,
    PAD_SELECT,
    PAD_SQUARE,
    PAD_CROSS,
    PAD_CIRCLE,
    PAD_TRIANGLE,
    PAD_R1,
    PAD_L1,
    PAD_R2,
    PAD_L2};

static int isPadReadyState(int state)
{
    return (state == PAD_STATE_STABLE) || (state == PAD_STATE_FINDCTP1);
}

// Pad commands are asynchronous. Keep every wait BOUNDED so a transient SIO2/pad error cannot hang
// the GUI thread (fork #271/#272 hardening). The upstream form spun forever with no exit for
// PAD_STATE_ERROR and no yield -- padGetState is an EE-local read of the DMA'd buffer, so the loop
// neither blocks nor sleeps. Loading mx4sio_bd contends with freepad on the shared SIO2 bus, the
// pad drops to an error/reconnect state under that traffic, and the renderer thread then spun in
// here for good: a full hard freeze of the menu with the plasma stopped -- reproduced on hardware
// by enabling BDM HDD + USB + MX4SIO in one visit. Bounded, the same event is a logged <=25 ms
// hiccup and the pad recovers on a later poll.
constexpr int PAD_WAIT_POLLS = 25;
constexpr int PAD_WAIT_POLL_US = 1000;

// The launch handoff (unloadOne): each mode request is waited out, bounded. padman refreshes the
// state it reports once a frame, so after a request the first PAD_HANDOFF_SETTLE_US (three frames)
// are always waited before an idle reading is trusted. DelayThread() takes real microseconds.
constexpr int PAD_HANDOFF_SETTLE_US = 50 * 1000;
constexpr int PAD_HANDOFF_MAX_US = 1000 * 1000;
constexpr int PAD_HANDOFF_POLL_US = 2000;

// Milliseconds of continuously VERIFIED idle -- clean, zero-input polls -- before a reconnect-edge
// initialize() may run (#271/#272). The init is a few hundred ms of polled waits on the GUI
// thread, and its trigger -- freepad dropping the pad under IOP/SIO2 load -- fires exactly while
// the user is navigating. CRITICAL: failed reads and state transitions are UNKNOWN, never evidence
// of idleness. read() zeroes paddata_ every poll and only a successful read repopulates it, so
// an idle clock fed by bare `paddata_ == 0` counts the very read starvation that flapped the pad as
// a quiet user -- the init then fires over the user's next press, its own pad-bus traffic causes
// more misses, and the loop self-sustains as a ~1 s cadence of 300-900 ms input blackouts (the USB
// "one move per second" hardware report; master's f0b039a6/fcb00dd8 measured the same shape). The
// gate therefore advances only on polls where every attempted read succeeded (readPad's pollClean),
// and an inter-poll gap above PAD_IDLE_MAX_CLEAN_GAP_MS breaks the run: gap time is unobserved.
constexpr int PAD_SELF_HEAL_IDLE_MS = 1000;
constexpr int PAD_IDLE_MAX_CLEAN_GAP_MS = 100;

// How long a connected pad that delivers no sample keeps what it last reported, in REAL time
// (cpu_ticks() runs at 294,912 per millisecond; see CLOCKS_PER_MILISEC for why that one is half).
//
// A missed read is unknown, not a release. Treating it as a release (read() zeroes paddata_ each
// poll and only a sample refills it) turns a held direction into release + press, so the cursor
// takes an extra step and the hold restarts its initial delay. zackcage6's trace (RIPTOPL-NAVTRACE,
// 2026-10-29) shows the gaps: freepad answers nothing for 80 ms after padSetActAlign, about 240-260 ms
// while it re-reads a pad whose ANALOG button was pressed, and 230 ms after the reconnect re-init.
// 300 ms covers those. A verified release, or the pad going to FINDPAD/ERROR/DISCONN (unplugged),
// clears it at once, so an unplugged pad never keeps navigating. Same idea as RIPPS2's PAD_HOLD_MS
// (akilluminati47).
constexpr u32 PAD_MISS_HOLD_TICKS = 300u * 294912u;

// The menu keeps a DualShock in analog mode with its ANALOG button LOCKED, as upstream OPL does. An unlocked
// pad is not harmless: every ANALOG press changes the pad's mode, and freepad answers a mode change by
// re-reading the whole pad (enter config, model, actuators, modes, alignment, exit config) -- 240-260 ms
// with no samples at all (EXECCMD in zackcage6's trace). Pressed again and again, it never finishes, and
// scrolling stops for as long as the button is played with (zackcage6 on #133, Beta-4010: OFF then ON
// hangs the scrolling, spamming it pauses it for over 5 s). Locked, the button does nothing.
//
// The lock used to be sent once and trusted. Three ways left the pad unlocked for the rest of the session:
// - freepad forgets it on every reconnect (its re-query sets mode 0 and lock 0), and the reconnect re-init
//   is skipped when the pad is already back in analog mode (rebuild-131), e.g. after an ANALOG press;
// - padSetMainMode is refused while another request runs, and nothing looked at its return;
// - the request can fail inside freepad (PAD_RSTAT_FAILED), and nothing looked at that either.
// So the lock is now confirmed (lockCheck) and re-sent in a verified-quiet second when it is missing or
// when the pad's mode changed without us asking, which proves the button is live (lockRelock). The request
// is fire-and-forget: no wait on this thread. PAD_LOCK_TRIES bounds the retries for a pad that refuses.
constexpr int PAD_LOCK_TRIES = 3;
// A request's reqState reaches the EE with the next DMA'd frame, so the old value can still read COMPLETE
// right after the call. Nothing is judged before this much real time has passed (three frames).
constexpr u32 PAD_LOCK_SETTLE_TICKS = 50u * 294912u;

/*
 * waitReady()
 */
int PadManager::waitReady(struct pad_data_t *pad)
{
    int state = PAD_STATE_DISCONN;
    int polls;

    for (polls = 0; polls < PAD_WAIT_POLLS; polls++) {
        state = padGetState(pad->port, pad->slot);
        if (isPadReadyState(state) || (state == PAD_STATE_DISCONN))
            return state;
        DelayThread(PAD_WAIT_POLL_US);
    }

    LOG("PAD pad %d,%d ready wait timed out in state %d\n", pad->port, pad->slot, state);

    return state;
};

int PadManager::initialize(struct pad_data_t *pad)
{
    int tmp;
    int modes;
    int i;

    LOG("PAD initializing pad %d,%d\n", pad->port, pad->slot);

    // Cleared up front because every path below can return before padInfoAct() is reached. Without
    // this, unplugging a DualShock and plugging a digital pad into the same port would leave the
    // old actuator count behind, and the rumble engine would drive engines that are not there.
    // actAligned goes with it: freepad resets its alignment to 0xFF on padPortOpen, so a stale 1
    // here would suppress the realign retry and every send would drive actuator index 0xFF.
    pad->actuators = 0;
    pad->actAligned = 0;
    pad->locked = 0;
    pad->lockPending = 0;

    // is there any device connected to that port?
    if (waitReady(pad) == PAD_STATE_DISCONN) {
        LOG("PAD pad %d,%d not connected.\n", pad->port, pad->slot);
        return 1; // nope, don't waste your time here!
    }

    // How many different modes can this device operate in?
    // i.e. get # entrys in the modetable
    modes = padInfoMode(pad->port, pad->slot, PAD_MODETABLE, -1);
    LOG("PAD The device has %d modes: ", modes);

    if (modes > 0) {
        LOG("( ");

        for (i = 0; i < modes; i++) {
            tmp = padInfoMode(pad->port, pad->slot, PAD_MODETABLE, i);
            LOG("%d ", tmp);
        }

        LOG(")\n");
    }

    tmp = padInfoMode(pad->port, pad->slot, PAD_MODECURID, 0);
    LOG("PAD It is currently using mode %d\n", tmp);

    // If modes == 0, this is not a Dual shock controller
    // (it has no actuator engines)
    if (modes == 0) {
        LOG("PAD This is a digital controller?\n");
        return 1;
    }

    // Verify that the controller has a DUAL SHOCK mode
    i = 0;
    do {
        if (padInfoMode(pad->port, pad->slot, PAD_MODETABLE, i) == PAD_TYPE_DUALSHOCK)
            break;
        i++;
    } while (i < modes);

    if (i >= modes) {
        LOG("PAD This is no Dual Shock controller\n");
        return 1;
    }

    // If ExId != 0x0 => This controller has actuator engines
    // This check should always pass if the Dual Shock test above passed
    tmp = padInfoMode(pad->port, pad->slot, PAD_MODECUREXID, 0);
    if (tmp == 0) {
        LOG("PAD This is no Dual Shock controller??\n");
        return 1;
    }

    LOG("PAD Enabling dual shock functions\n");

    // When using MMODE_LOCK, user cant change mode with Select button. Refused (another request is
    // running) or failed later, lockRelock() sends it again in a quiet second (see PAD_LOCK_TRIES).
    if (padSetMainMode(pad->port, pad->slot, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK))
        lockRequested(pad);

    waitReady(pad);
    tmp = padInfoPressMode(pad->port, pad->slot);
    LOG("PAD infoPressMode: %d\n", tmp);

    waitReady(pad);
    tmp = padEnterPressMode(pad->port, pad->slot);
    LOG("PAD enterPressMode: %d\n", tmp);

    waitReady(pad);
    pad->actuators = padInfoAct(pad->port, pad->slot, -1, 0);
    LOG("PAD # of actuators: %d\n", pad->actuators);

    if (pad->actuators != 0) {
        pad->actAlign[0] = 0; // Enable small engine
        pad->actAlign[1] = 1; // Enable big engine
        pad->actAlign[2] = 0xff;
        pad->actAlign[3] = 0xff;
        pad->actAlign[4] = 0xff;
        pad->actAlign[5] = 0xff;

        waitReady(pad);
        tmp = padSetActAlign(pad->port, pad->slot, pad->actAlign);
        pad->actAligned = (tmp != 0);
        LOG("PAD padSetActAlign: %d\n", tmp);
    } else {
        LOG("PAD Did not find any actuators.\n");
    }

    waitReady(pad);

    return 1;
}

void PadManager::updateState(struct pad_data_t *pad, int state)
{ // To simplify processing, monitor only Disconnected, FindCTP1 & Stable states.
    if ((state == PAD_STATE_DISCONN) || (state == PAD_STATE_STABLE) || (state == PAD_STATE_FINDCTP1))
        pad->state = state;
}

// Left-stick navigation: the stick is MERGED into the d-pad bits, so analog nav is always available
// and the X/Y Sensitivity rows are its control. Those rows offer FOUR options (Off/Low/Medium/High)
// -- this switch must have four cases to match. It previously had three (upstream's), so index 3
// ("High") fell into `default` and came out LESS sensitive than "Medium", and index 0 ("Off") mapped
// to a 100 deadzone that still navigated. A 128 deadzone cannot be exceeded by a 0..255 axis centred
// at 127, and the explicit `< 128` guards below make that intent unmistakable: Off really is off.
u32 PadManager::readLeftJoy(struct pad_data_t *pad, u32 pdata)
{
    u32 padData = pdata;
    int xDeadzone, yDeadzone;

    if ((pad->buttons.mode >> 4) == 0x07) {
        switch (gXSensitivity) {
            case 0:
                xDeadzone = 128;
                break;
            case 1:
                xDeadzone = 100;
                break;
            case 2:
                xDeadzone = 80;
                break;
            case 3:
                xDeadzone = 60;
                break;
            default:
                xDeadzone = 100;
        }

        switch (gYSensitivity) {
            case 0:
                yDeadzone = 128;
                break;
            case 1:
                yDeadzone = 100;
                break;
            case 2:
                yDeadzone = 80;
                break;
            case 3:
                yDeadzone = 60;
                break;
            default:
                yDeadzone = 100;
        }

        if (xDeadzone < 128) {
            if (pad->buttons.ljoy_h < 127 - xDeadzone)
                padData |= PAD_LEFT;
            else if (pad->buttons.ljoy_h > 127 + xDeadzone)
                padData |= PAD_RIGHT;
        }

        if (yDeadzone < 128) {
            if (pad->buttons.ljoy_v < 127 - yDeadzone)
                padData |= PAD_UP;
            else if (pad->buttons.ljoy_v > 127 + yDeadzone)
                padData |= PAD_DOWN;
        }
    }

    return padData;
}

// pollClean is the self-heal gate's evidence stream (see PAD_SELF_HEAL_IDLE_MS): cleared when this
// pad's tracked state changed this poll, or when its ATTEMPTED native read failed to deliver a
// sample. A port sitting stably disconnected attempts no read and stays clean, so an unused
// controller slot can never hold the gate shut.
int PadManager::readOne(struct pad_data_t *pad, int *pollClean)
{
    int rcode = 0, oldState, newState, ret, padsRead;
    u32 newpdata = 0;

    padsRead = 0;
    oldState = pad->state;
    newState = padGetState(pad->port, pad->slot);
    updateState(pad, newState);
    if ((oldState == PAD_STATE_DISCONN) && isPadReadyState(pad->state)) {
        // Pad just connected. DEFER the re-init behind the verified-idle gate in read() rather
        // than running it inline: reconnect edges are DRIVEN by the read errors that cluster under
        // IOP/SIO2 load (loading mx4sio_bd, MMCE traffic, USB bulk reads), so ungated this fired
        // precisely while the user was navigating, spending the init's polled waits ON THE GUI
        // THREAD mid-input (#271/#272). A not-yet-initialised pad still reads every d-pad press in
        // digital mode, so deferring costs little the user can feel; a genuinely fresh plug-in
        // initialises after the next verified-quiet second (analog/rumble return then, not on the
        // edge poll itself -- the edge is a state transition, which restarts the quiet clock).
        LOG("PAD pad %d,%d connected\n", pad->port, pad->slot);
        pad->needsInit = 1;
        // freepad's re-query after a disconnect sets mode 0 and lock 0: whatever we locked is gone.
        pad->locked = 0;
        pad->lockPending = 0;
        pad->lockTries = 0;
        pad->modeClass = 0;
    }
    // The pad may transit from any state to disconnected. So check only for the disconnected state.
    else if ((oldState != PAD_STATE_DISCONN) && (pad->state == PAD_STATE_DISCONN)) {
        LOG("PAD pad %d,%d disconnected\n", pad->port, pad->slot);
        pad->locked = 0;
        pad->lockPending = 0;
        pad->modeClass = 0;
    }

    // A tracked-state transition proves nothing about the user: the gate must restart its count.
    if (oldState != pad->state)
        *pollClean = 0;

    if ((pad->state == PAD_STATE_STABLE) || (pad->state == PAD_STATE_FINDCTP1)) {
        // pad is connected. Read pad button information.
        ret = padRead(pad->port, pad->slot, &pad->buttons); // port, slot, buttons
        // The tracked state only follows DISCONN/FINDCTP1/STABLE, so it still says STABLE while freepad
        // is mid-command (EXECCMD after an ANALOG press, a reconnect or a padSet* request). A reply
        // taken then is not a sample: zackcage6's trace caught one with every button released while
        // a direction was held, which read as a release and then a second press.
        if (ret != 0 && !isPadReadyState(newState))
            ret = 0;
        pad->readOk = ret != 0;

        if (ret != 0) {
            newpdata = 0xffff ^ pad->buttons.btns;
            padsRead++;

            // Digital (0x4_) <-> analog (0x7_) with no request of ours in flight: the ANALOG button
            // changed it, so the pad is not locked (see PAD_LOCK_TRIES). 0x73 <-> 0x79 (pressure mode)
            // is the same class and proves nothing.
            int modeClass = pad->buttons.mode >> 4;
            if (pad->modeClass != 0 && modeClass != pad->modeClass && !pad->lockPending) {
                if (pad->locked || pad->lockTries)
                    diagLog("pad: port %d mode changed by its ANALOG button; re-locking when idle", pad->port);
                pad->locked = 0;
                pad->lockTries = 0;
            }
            pad->modeClass = modeClass;
        } else {
            // An attempted read that FAILED is unknown, never idle -- these misses are exactly what
            // clusters with the reconnect flaps under IOP load. Native-only on purpose: the init
            // this gates is native-pad setup, and a native miss must mark the poll unclean even
            // when a ds34 source below delivers a valid sample.
            *pollClean = 0;
        }
    }

#ifdef PADEMU
    // A DS3/DS4/DS5 NEVER passes through padSetActDirect: its motors live on this PADEMU channel,
    // so the rumble state has to be driven here or the pad simply cannot vibrate, no matter what the
    // native path does. These calls were hardcoded to zero, which is why menu rumble was dead on
    // every PADEMU controller while working on a native pad.
    //
    // This costs NOTHING extra. ds34*_set_rumble is already issued on every poll -- it was just
    // being handed 0 each time -- so none of the bounded-retry machinery the native path needs
    // applies here: the level is re-asserted every frame as a side effect of polling, and drops back
    // to 0 on the first poll after the pulse expires. Both motors are driven together, matching the
    // known-good RETROLauncher behaviour.
    // SELF-EXPIRING, deliberately: derived from elapsed ticks rather than trusting rumbleActive_ to
    // have been cleared. The ds34 driver LATCHES whatever level it was last handed, so if the decay
    // in read() does not run -- reordered, skipped, or the GUI thread blocked -- a stale flag
    // would leave the motor on with nothing to stop it. Any poll that happens at all now yields 0
    // once the pulse is over.
    u8 pademuRumble = 0;
    if (gEnableRumble && rumbleActive_ && (u32)(cpu_ticks() - rumbleStartTicks_) < rumbleDurTicks_)
        pademuRumble = (u8)rumbleLarge_;

    if (ds34bt_get_status(pad->port) & DS34BT_STATE_RUNNING) {
        ret = ds34bt_get_data(pad->port, (u8 *)&pad->buttons.btns);
        ds34bt_set_rumble(pad->port, pademuRumble, pademuRumble);
        if (ret != 0) {
            newpdata |= 0xffff ^ pad->buttons.btns;
            padsRead++;
        }
    }

    if (ds34usb_get_status(pad->port) & DS34USB_STATE_RUNNING) {
        ret = ds34usb_get_data(pad->port, (u8 *)&pad->buttons.btns);
        ds34usb_set_rumble(pad->port, pademuRumble, pademuRumble);
        if (ret != 0) {
            newpdata |= 0xffff ^ pad->buttons.btns;
            padsRead++;
        }
    }
#endif
    // DISCRIMINATOR (see the counters at the top of this file): a poll where nothing could be READ is
    // a freepad-not-ready frame; a poll that read fine but carries no buttons is a fresh, EMPTY
    // sample. Runs are what matter -- a press spans 4-6 frames, so only a RUN can swallow one.
    if (padsRead == 0) {
        notReadyRun_++;
        if (notReadyRun_ > maxNotReadyRun_)
            maxNotReadyRun_ = notReadyRun_;
    } else {
        if (notReadyRun_ >= 4) // a press spans 4-6 frames, so a run this long can swallow one
            diagLog("pad: %u polls in a row could not be read", (unsigned)notReadyRun_);
        notReadyRun_ = 0;
        if (newpdata == 0x0) {
            emptyRun_++;
            if (emptyRun_ > maxEmptyRun_)
                maxEmptyRun_ = emptyRun_;
        } else
            emptyRun_ = 0;
    }
    if (padsRead > 0) {
        newpdata |= readLeftJoy(pad, newpdata); // before the answer: scrolling with the stick is not idle
        rcode = newpdata != 0;

        pad->oldpaddata = pad->paddata;
        pad->paddata = newpdata;
        pad->sampleTicks = cpu_ticks();

        // merge into the global vars
        paddata_ |= pad->paddata;
    } else if (pad->paddata && newState != PAD_STATE_DISCONN && newState != PAD_STATE_FINDPAD && newState != PAD_STATE_ERROR &&
               (u32)(cpu_ticks() - pad->sampleTicks) <= PAD_MISS_HOLD_TICKS) {
        // No sample from a pad that is still there: what it last reported stays held (see
        // PAD_MISS_HOLD_TICKS). It cannot make an edge, and its repeat countdown waits (heldUnknown_).
        paddata_ |= pad->paddata;
        heldUnknown_ |= pad->paddata;
        rcode = 1;
    } else {
        // Unplugged (FINDPAD/ERROR/DISCONN), or the hold ran out: a release.
        pad->paddata = 0;
    }

    return rcode;
}

/** Returns delay (in miliseconds) specified for the given key.
 * @param id The button id
 * @param repeat Boolean value specifying if we want initial key delay (0) or the repeat key delay (1)
 * @return the delay to the next key event
 */
int PadManager::keyDelay(int id, int repeat)
{
    int delay = paddelay_[id - 1];

    // if not in repeat, the delay is enlarged
    if (!repeat)
        delay *= 3;

    return delay;
}

/*--    Menu rumble    ------------------------------------------------------------------------------
Opt-in (gEnableRumble). The pulse is timed against RAW cpu_ticks() elapsed since it started. An
elapsed comparison in raw ticks is correct across one wrap of the 32-bit tick counter (~29.1 s) by
ordinary unsigned arithmetic, and a pulse is capped below at a fraction of a second, so one wrap is
the most that can occur inside it. A decrementing "milliseconds left" counter would be the wrong
shape here: one bad sample would latch a motor on.
----------------------------------------------------------------------------------------------------*/

// Longest pulse we will ever hold a motor on for. Menu feedback, not a sustained buzz.
constexpr int RUMBLE_MAX_MS = 500;

// Bounded delivery redundancy for actuator commands. See point 1 of the freepad note below for why
// neither send-once nor re-send-forever is correct. Do not reduce either of these to zero.
constexpr int RUMBLE_CMD_REPEATS = 3;    // extra deliveries after the immediate one, drained by read()
constexpr int RUMBLE_OFF_SYNC_SENDS = 2; // stop commands issued synchronously, for paths readPads never drains


/* THE TWO THINGS THAT MAKE THIS SILENT ON REAL HARDWARE, both properties of freepad.irx -- which is
   what we ship as padman (Makefile: asm/padman.c is built from $(PS2SDK)/iop/irx/freepad.irx):

   1. freepad DROPS padSetActDirect unless its current task is TASK_UPDATE_PAD, and it still returns
      1 when it does. Sending once per pulse means one unlucky frame eats the whole pulse -- and the
      two directions are NOT symmetric: a dropped "on" is a missing pulse, but a dropped "off"
      latches the motor ON, because the IOP holds actuator state until something tells it otherwise.

      Neither extreme works. Re-sending every frame for the pulse's life cures both drops but puts a
      continuous RPC stream on SIO2 -- the pad's own bus, shared with MX4SIO. Sending exactly once
      removes that traffic and reinstates both drops. So each state change is repeated over the next
      few polls and then stops: see RUMBLE_CMD_REPEATS / RUMBLE_OFF_SYNC_SENDS above, which is what
      read() drains. Do NOT "optimise" either of those to zero.

   2. freepad fills its actuator alignment with 0xFF on padPortOpen, and padSetActAlign is the only
      thing that overwrites it. padSetActDirect latches the bytes and returns 1 WITHOUT consulting
      the alignment -- so if padSetActAlign never ran, every send reports success and drives actuator
      index 0xFF, i.e. nothing at all. initialize() has five bail-outs above padSetActAlign, so
      this is reachable; rumbleRealign() below retries it.

   Neither shows up in a log or a return value. Both were found the expensive way. */

// Alignment confirmed for this pad. Tracked so it can be RETRIED -- never used to veto a send: an
// earlier fork revision gated sends on this and on a padInfoAct count, and any single init hiccup
// then killed rumble silently for the whole session.
void PadManager::rumbleRealign(struct pad_data_t *pad)
{
    if (pad->actAligned)
        return;

    // RECOVER THE ACTUATOR COUNT RATHER THAN TRUSTING IT. initialize() clears actuators to 0 up
    // front -- deliberately, so a digital pad swapped into the port cannot inherit a stale count --
    // and then has FOUR `return 1` bail-outs above the padInfoAct() that would refill it. Any one of
    // them (a mode table that reads short, a pad that is not DUALSHOCK-capable on that pass, an
    // ex-id query that fails) leaves actuators==0 for the rest of the session, and both this
    // function and actSet() used to veto on exactly that -- so one init hiccup killed rumble
    // permanently, with nothing logged and no way for the user to tell.
    //
    // padInfoAct() is an EE-local read of the pad buffer freepad has already DMA'd; it neither
    // blocks nor touches SIO2, so asking again in a quiet second costs nothing. A genuinely
    // actuator-less pad answers <= 0 every time and is simply skipped.
    if (pad->actuators == 0) {
        pad->actuators = padInfoAct(pad->port, pad->slot, -1, 0);
        if (pad->actuators <= 0) {
            pad->actuators = 0;
            return;
        }
    }

    pad->actAlign[0] = 0; // small engine -> byte 0 of padSetActDirect
    pad->actAlign[1] = 1; // big engine   -> byte 1
    pad->actAlign[2] = 0xff;
    pad->actAlign[3] = 0xff;
    pad->actAlign[4] = 0xff;
    pad->actAlign[5] = 0xff;

    // ONLY while the user is verifiably idle: read() calls this from the same quiet gate as the
    // reconnect re-init, never from a pulse. padSetActAlign is a configuration command, and freepad
    // answers no reads while it runs (EXECCMD for ~80 ms in zackcage6's trace). Sent from the first
    // pulse -- which is the first press's cursor sound -- it landed in the middle of that press: the
    // held direction read as released, then pressed again, and the cursor moved twice. That was the
    // first press after boot, and the first press after every re-init (the init can leave the
    // alignment unconfirmed while the pad is busy switching modes). The pad must also be STABLE with
    // no request in flight (RIPPS2, akilluminati47: a call into a busy pad stalled the GUI thread in
    // the RPC). No waitPadRequestComplete(): that blocks this thread for up to ~150 ms. A refused
    // request retries at the next quiet second.
    if (padGetState(pad->port, pad->slot) != PAD_STATE_STABLE || padGetReqState(pad->port, pad->slot) == PAD_RSTAT_BUSY)
        return;
    if (padSetActAlign(pad->port, pad->slot, pad->actAlign))
        pad->actAligned = 1;
}

void PadManager::actSet(struct pad_data_t *pad, int small, int large)
{
    char act[6];

    // Gate on READINESS, not on the actuator count. The count is a cached answer that a single init
    // bail-out can leave at 0 forever (see padRumbleRealign below, which now recovers it); gating
    // sends on it turned that transient into a permanent, silent loss of rumble. A pad that is ready
    // accepts the command; a digital-only controller ignores it harmlessly.
    if (!isPadReadyState(pad->state))
        return;

    // Not aligned yet: nothing to drive until read()'s quiet gate runs rumbleRealign(). An actuator-
    // less pad stays at 0 here too.
    if (pad->actuators == 0)
        return;

    memset(act, 0, sizeof(act));
    act[0] = small ? 1 : 0;        // small engine: on/off only
    act[1] = (char)(large & 0xff); // large engine: 0..255
    // Fire-and-forget: padSetActDirect latches six bytes on the IOP and returns. Deliberately NOT
    // preceded by waitReady() -- that is a busy wait, and this runs on the GUI thread.
    padSetActDirect(pad->port, pad->slot, act);
}

/** Stops any pulse in flight, on every pad.
 * The decay only runs from read(), so anything that can block the GUI thread for longer than a
 * pulse has to stop the motor on the way in or it buzzes for the whole operation.
 */
#ifdef PADEMU
// PADEMU motors normally decay through readOne()'s per-poll drive, but unload() dismantles the
// pad stack and read() never runs again -- so the last non-zero level would stay latched in the
// ds34 driver on the way out. Stop them explicitly on the same path the native actuators use.
void PadManager::pademuStopAll(void)
{
    int i;

    for (i = 0; i < padCount_; ++i) {
        if (ds34bt_get_status(padData_[i].port) & DS34BT_STATE_RUNNING)
            ds34bt_set_rumble(padData_[i].port, 0, 0);
        if (ds34usb_get_status(padData_[i].port) & DS34USB_STATE_RUNNING)
            ds34usb_set_rumble(padData_[i].port, 0, 0);
    }
}
#endif

void PadManager::rumbleFlush(void)
{
    int i, r;

    if (!rumbleActive_)
        return;

    rumbleActive_ = 0;
    rumbleDurTicks_ = 0;
    rumbleLarge_ = 0;
    rumbleOnRepeats_ = 0;

    // A dropped stop is the expensive direction (latched motor), and unload() calls this on the
    // way out where read() will never run again to drain the tail. Issue the first few now, and
    // arm the rest for the polls that follow when there are any.
    for (r = 0; r < RUMBLE_OFF_SYNC_SENDS; ++r)
        for (i = 0; i < padCount_; ++i)
            actSet(&padData_[i], 0, 0);

#ifdef PADEMU
    pademuStopAll();
#endif

    rumbleOffRepeats_ = RUMBLE_CMD_REPEATS;
}

/** Arms a rumble pulse. STATE ONLY -- issues no pad command, on purpose.
 *
 * ⚠ THIS IS CALLED FROM THREADS THAT MUST NEVER TOUCH SIO2. sfxPlay() calls sfxRumble() inline, and
 * sfxPlay(SFX_BD_CONNECT/DISCONNECT) is reached from bdmNeedsUpdate() on the IO WORKER. Issuing
 * padSetActDirect/padSetActAlign from there puts SIO2 traffic on the pad's own bus underneath the
 * GUI thread's read(), which is the documented hard-freeze mechanism (see the freepad note
 * above and pad.c's bounded waits) -- observed on hardware as the console locking up the moment a
 * second USB device was hotplugged, with the motor stuck on because the poll loop that would have
 * expired the pulse never ran again.
 *
 * So the actuators are driven EXCLUSIVELY from read(), which owns the pad bus. Arming only sets
 * counters; the next poll issues the command. That costs one frame of onset latency and removes the
 * cross-thread hazard entirely.
 *
 * @param durationMs pulse length, clamped to RUMBLE_MAX_MS
 * @param large      large (variable-speed) engine strength, 0..255; the small engine runs for the
 *                   whole pulse regardless, since it is the one that gives a crisp click
 */
void PadManager::rumble(int durationMs, int large)
{
    if (durationMs <= 0)
        return;
    if (durationMs > RUMBLE_MAX_MS)
        durationMs = RUMBLE_MAX_MS;
    if (large < 0)
        large = 0;
    if (large > 255)
        large = 255;

    if (rumbleActive_) {
        int strengthChanged = (rumbleLarge_ != large);
        rumbleStartTicks_ = cpu_ticks();
        rumbleDurTicks_ = (u32)durationMs * CLOCKS_PER_MILISEC;
        rumbleLarge_ = large;
        rumbleFresh_ = 1;
        if (strengthChanged)
            rumbleOnRepeats_ = RUMBLE_CMD_REPEATS;
        return;
    }

    rumbleStartTicks_ = cpu_ticks();
    rumbleDurTicks_ = (u32)durationMs * CLOCKS_PER_MILISEC;
    rumbleActive_ = 1;
    rumbleFresh_ = 1;
    rumbleLarge_ = large;
    // A new pulse cancels any stop still being repeated, or the tail would switch it back off.
    rumbleOffRepeats_ = 0;
    rumbleOnRepeats_ = RUMBLE_CMD_REPEATS;
}

/* Screen-transition edge freeze. During the fade the main loop polls pads but dispatches no input,
 * so every key-on edge that fires inside the fade is consumed unseen: a button pressed during the
 * ~26-frame transition simply vanished, and one HELD across it never registered on the destination
 * (its edge was already burned). Freezing the key-on BASELINE for the fade's duration fixes the
 * held case -- the destination's first dispatched frame still sees old=0 for that button -- while
 * seeding the baseline from the transition-TRIGGERING sample on entry keeps that button from
 * replaying on the destination. A tap pressed and released entirely inside the fade remains
 * intentionally ignored. Polling itself continues (rumble timing, pad state, reconnects).
 * NOT a poll pause: pausing read() outright was tried and latches the pre-transition sample,
 * which re-triggers handlers in a loop on arrival. */

void PadManager::freezeEdgeBaseline(int freeze)
{
    int next = freeze ? 1 : 0;

    if (next && !edgeBaselineFrozen_)
        oldpaddata_ = paddata_; // seed with the triggering sample so it cannot replay

    edgeBaselineFrozen_ = next;
}

/* Milliseconds since the previous call, for the key-repeat counters and the idle gate.

   The difference is taken in RAW ticks, which unsigned arithmetic keeps correct across a wrap of the
   32-bit counter (about every 29.1 s), and only then converted. This used to divide each reading
   first and subtract the quotients: at the wrap the reading fell from ~29127 ms to ~0, the u32
   difference came out near 2^32, and `delaycnt_[i] -= elapsedMs_` in read() pushed every
   held key's repeat counter UP by ~29 s, and each later wrap pushed it up again just before it ran
   out. A held direction or L1/R1 therefore stopped at a random row and stayed stopped until it was
   released (#729). The sub-millisecond remainder is carried into the next call, so
   the repeat rate keeps the old long-run accuracy instead of losing a fraction of a ms per frame. */
u32 PadManager::pollElapsedMs(void)
{
    static u32 lastTicks = 0;
    static u32 carryTicks = 0;
    u32 now = cpu_ticks();
    u32 ticks = (u32)(now - lastTicks) + carryTicks;

    lastTicks = now;
    carryTicks = ticks % CLOCKS_PER_MILISEC;
    return ticks / CLOCKS_PER_MILISEC;
}

/* Most hold time one poll may credit to a held key's repeat countdown.

   Time between two polls is UNOBSERVED: nothing read the pad in it, so it is not evidence that the
   key stayed down -- the same rule the self-heal idle gate applies (PAD_IDLE_MAX_CLEAN_GAP_MS). The
   countdown used to take the whole gap. The gap right after a press is where the GUI thread can
   block (the press's own cursor sound is a synchronous audsrv RPC, and just after boot the IOP can
   be busy with the game list, the art sweep and BGM priming). If the next poll still reads the
   press from freepad's buffer, the whole stall counted as hold time, the countdown passed zero and
   key() fired a repeat: one tap moved two rows. That matches the report of the first d-pad, L1
   or R1 press after boot moving twice on every theme (likely path, not yet confirmed on hardware).
   With the cap a repeat needs the key seen down on later polls too. A real hold still repeats on
   schedule and a long stall still cannot freeze the counter (#729). 100 is about three frames in
   these units. */
constexpr u32 PAD_REPEAT_MAX_CREDIT_MS = 100;

// A held key counts down to its next repeat (getKey); a released one rearms at the initial delay.
void PadManager::advanceRepeatTimers(u32 elapsedMs)
{
    int i;

    if (elapsedMs > PAD_REPEAT_MAX_CREDIT_MS)
        elapsedMs = PAD_REPEAT_MAX_CREDIT_MS;

    for (i = 0; i < 16; ++i) {
        // Held only because its pad missed this poll: no credit either way (see PAD_MISS_HOLD_TICKS).
        if (heldUnknown_ & keyToPad[i + 1])
            continue;
        if (keyPressed(i + 1))
            delaycnt_[i] -= elapsedMs;
        else
            delaycnt_[i] = keyDelay(i + 1, 0);
    }
}

// A padSetMainMode(DUALSHOCK, LOCK) was accepted: lockCheck() confirms it once freepad has run it.
void PadManager::lockRequested(struct pad_data_t *pad)
{
    pad->lockPending = 1;
    pad->lockSentTicks = cpu_ticks();
    pad->lockTries++;
}

// Every poll, EE-local reads only. Confirms or drops a pending lock request (see PAD_LOCK_TRIES).
void PadManager::lockCheck(struct pad_data_t *pad)
{
    int req;

    if (!pad->lockPending)
        return;
    if (pad->state == PAD_STATE_DISCONN) {
        pad->lockPending = 0;
        return;
    }
    if ((u32)(cpu_ticks() - pad->lockSentTicks) < PAD_LOCK_SETTLE_TICKS)
        return;
    if (!isPadReadyState(padGetState(pad->port, pad->slot)))
        return;
    req = padGetReqState(pad->port, pad->slot);
    if (req == PAD_RSTAT_BUSY)
        return;

    pad->lockPending = 0;
    if (req == PAD_RSTAT_COMPLETE && padInfoMode(pad->port, pad->slot, PAD_MODECURID, 0) == PAD_TYPE_DUALSHOCK) {
        pad->locked = 1;
        pad->lockTries = 0;
    } else
        diagLog("pad: port %d lock request did not take (req %d)", pad->port, req);
}

// From read()'s verified-quiet gate only. Sends the lock to a DualShock-capable pad that is not locked.
// Returns 1 when it used the quiet second (a request went out, or was refused and counted).
int PadManager::lockRelock(struct pad_data_t *pad)
{
    if (pad->needsInit || pad->locked || pad->lockPending || pad->lockTries >= PAD_LOCK_TRIES)
        return 0;
    if (pad->state != PAD_STATE_STABLE || padGetState(pad->port, pad->slot) != PAD_STATE_STABLE ||
        padGetReqState(pad->port, pad->slot) == PAD_RSTAT_BUSY)
        return 0;
    // No DualShock modes (a digital pad, a guitar): nothing to lock.
    if (padInfoMode(pad->port, pad->slot, PAD_MODECUREXID, 0) == 0)
        return 0;

    if (padSetMainMode(pad->port, pad->slot, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK))
        lockRequested(pad);
    else
        pad->lockTries++;
    return 1;
}

/** polling method. Call every frame. */
int PadManager::read()
{
    int i;
    int pollClean = 1;

    if (!edgeBaselineFrozen_)
        oldpaddata_ = paddata_;
    paddata_ = 0;
    heldUnknown_ = 0;

    elapsedMs_ = pollElapsedMs();

    // A pulse's time runs from the first poll after it was armed, not from the arming. Only a poll drives the
    // motors, and the press that arms a pulse is often followed by work that polls nothing for longer than the
    // pulse lasts (a page opening, a closing animation): the pulse had then run out before it was ever sent,
    // and that press gave no vibration. One armed too long ago to belong to its press is left to run out.
    if (rumbleFresh_) {
        rumbleFresh_ = 0;
        if ((u32)(cpu_ticks() - rumbleStartTicks_) < (u32)RUMBLE_MAX_MS * CLOCKS_PER_MILISEC)
            rumbleStartTicks_ = cpu_ticks();
    }

    int rslt = 0;

    for (i = 0; i < padCount_; ++i) {
        rslt |= readOne(&padData_[i], &pollClean);
        lockCheck(&padData_[i]);
    }

    // A remote source presses the same buttons (padSetRemoteSource).
    if (remoteSource_ != nullptr) {
        unsigned int remote = remoteSource_();
        paddata_ |= remote;
        heldUnknown_ &= ~remote;
        if (remote)
            rslt = 1; // remote navigation is activity too: it keeps the idle-gated background work deferred
    }

    // Idle clock for the reconnect-edge self-heal gate (see PAD_SELF_HEAL_IDLE_MS). Only a clean,
    // zero-input, gap-free poll counts: misses and transitions are unknown, and an inter-poll gap
    // above the bound is unobserved time that must not be credited as a quiet user.
    if (!pollClean || paddata_ || elapsedMs_ > PAD_IDLE_MAX_CLEAN_GAP_MS)
        padIdleMs_ = 0;
    else if (padIdleMs_ < PAD_SELF_HEAL_IDLE_MS)
        padIdleMs_ += elapsedMs_;

    // Deferred reconnect re-init, decided AFTER this poll's samples -- the old shape decided before
    // them, so the press arriving with this very poll could not veto the init that then ate it.
    // One init per verified-quiet run: the reset makes the next pending pad re-earn a full quiet
    // second, so multiple reconnects cannot stack their bounded waits into one long blackout.
    if (pollClean && !paddata_ && padIdleMs_ >= PAD_SELF_HEAL_IDLE_MS) {
        int quietUsed = 0;
        for (i = 0; i < padCount_; ++i) {
            if (padData_[i].needsInit && isPadReadyState(padData_[i].state)) {
                padData_[i].needsInit = 0;

                // ONLY re-initialise a pad that actually came back in the wrong MODE. A reconnect
                // edge says the link flapped; it does not say the pad forgot it is a DualShock. If
                // it is already in analog mode there is nothing to restore -- and running the init
                // anyway spends a few hundred ms of polled waits ON THIS THREAD, the one that reads
                // the pad, so it swallows the very input the user is giving.
                //
                // Hardware, and this is what sent me here: "clean, clean, clean, hold, one slot
                // skipped, returns, repeats -- and it does not happen in 66". A periodic hold that
                // eats exactly one input is this init; rebuild-66 has no deferred re-init at all,
                // which is exactly why it does not do it. The mode read is EE-local and cheap; the
                // init behind it is the expensive part, and now it runs only when it has something
                // to fix.
                if (padData_[i].actuators > 0 && padInfoMode(padData_[i].port, padData_[i].slot, PAD_MODECURID, 0) == PAD_TYPE_DUALSHOCK) {
                    LOG("PAD port %d reconnect: already DualShock, skipping re-init\n", padData_[i].port);
                    quietUsed = 1;
                    break;
                }
                padIdleMs_ = 0;
                initialize(&padData_[i]);
                quietUsed = 1;
                break;
            }
        }

        // The ANALOG lock, when it is missing (see PAD_LOCK_TRIES). One request per quiet run, after any
        // pending re-init has had its turn; a pad skipped above as "already DualShock" is still unlocked.
        if (!quietUsed) {
            for (i = 0; i < padCount_; ++i) {
                if (lockRelock(&padData_[i])) {
                    padIdleMs_ = 0;
                    quietUsed = 1;
                    break;
                }
            }
        }

        // Rumble alignment, in the same quiet second and never in the middle of input (see
        // rumbleRealign). One request per quiet run, after any pending re-init has had its turn.
        if (!quietUsed && gEnableRumble) {
            for (i = 0; i < padCount_; ++i) {
                if (!padData_[i].needsInit && !padData_[i].lockPending && !padData_[i].actAligned && isPadReadyState(padData_[i].state)) {
                    padIdleMs_ = 0;
                    rumbleRealign(&padData_[i]);
                    break;
                }
            }
        }
    }

    // Rumble decay, plus the bounded re-send tail (see RUMBLE_CMD_REPEATS). Edge-driven: the RPC
    // stream stops after a few polls instead of running for the pulse's whole life, but a single
    // dropped padSetActDirect no longer decides whether the pulse happens -- or whether it ends.
    if (rumbleActive_) {
        if ((u32)(cpu_ticks() - rumbleStartTicks_) >= rumbleDurTicks_) {
            rumbleFlush();
        } else if (rumbleOnRepeats_ > 0) {
            for (i = 0; i < padCount_; ++i)
                actSet(&padData_[i], 1, rumbleLarge_);
            rumbleOnRepeats_--;
        }
    } else if (rumbleOffRepeats_ > 0) {
        for (i = 0; i < padCount_; ++i)
            actSet(&padData_[i], 0, 0);
        rumbleOffRepeats_--;
    }

    advanceRepeatTimers(elapsedMs_);

    return rslt;
}

/** Key getter with key repeats.
 * @param id The button ID
 * @return nonzero if button is being pressed just now
 */
int PadManager::key(int id)
{
    if ((id <= 0) || (id >= 17))
        return 0;

    int kid = id - 1;

    // either the button was not pressed this frame, then reset counter and return
    // or it was, then handle the repetition
    if (keyOn(id)) {
        delaycnt_[kid] = keyDelay(id, 0);
        KeyPressedOnce = 1;
        DisableCron = 1;
        return 1;
    }

    // A key held only because its pad missed this poll does not repeat (see PAD_MISS_HOLD_TICKS).
    if (!keyHeld(id))
        return 0;

    if (delaycnt_[kid] <= 0) {
        delaycnt_[kid] = keyDelay(id, 1);
        KeyPressedOnce = 1;
        DisableCron = 1;
        return 1;
    }

    return 0;
}

/** Detects key-on event. Returns true if the button was not pressed the last frame but is pressed this frame.
 * @param id The button ID
 * @return nonzero if button is being pressed just now
 */
int PadManager::keyOn(int id)
{
    if ((id <= 0) || (id >= 17))
        return 0;

    // old v.s. new pad data
    int keyid = keyToPad[id];

    return (paddata_ & keyid) && (!(oldpaddata_ & keyid));
}

/** Returns true (nonzero) if the button is currently pressed
 * @param id The button ID
 * @return nonzero if button is being held
 */
int PadManager::keyPressed(int id)
{
    // old v.s. new pad data
    int keyid = keyToPad[id];

    return (paddata_ & keyid);
}

/** As keyPressed, but zero for a button that only counts as held because its pad missed this poll (see
 * PAD_MISS_HOLD_TICKS). It may be up already, so nothing may repeat on it.
 * @param id The button ID
 * @return nonzero if button is being held for certain
 */
int PadManager::keyHeld(int id)
{
    return keyPressed(id) && !(heldUnknown_ & keyToPad[id]);
}

/** Sets the delay to wait for button repetition event to occur.
 * @param button The button ID
 * @param btndelay The button delay (in query count)
 */
void PadManager::setButtonDelay(int button, int btndelay)
{
    if ((button <= 0) || (button >= 17))
        return;

    paddelay_[button - 1] = btndelay;
}

/** Waits, bounded by PAD_HANDOFF_MAX_US, until the pad is stable with no request running, or
 * disconnected. Nothing counts as idle before settleUs have passed.
 * @return the last pad state read */
static int waitPadIdle(struct pad_data_t *pad, int settleUs)
{
    int waited = 0;
    int state;

    for (;;) {
        state = padGetState(pad->port, pad->slot);
        if (waited >= settleUs &&
            (state == PAD_STATE_DISCONN || (state == PAD_STATE_STABLE && padGetReqState(pad->port, pad->slot) != PAD_RSTAT_BUSY)))
            return state;
        if (waited >= PAD_HANDOFF_MAX_US) {
            LOG("PAD pad %d,%d handoff wait timed out in state %d\n", pad->port, pad->slot, state);
            return state;
        }
        DelayThread(PAD_HANDOFF_POLL_US);
        waited += PAD_HANDOFF_POLL_US;
    }
}

/** Unloads a single pad.
 * The pad is not powered off across the IOP reset into the game or ELF, so it keeps the mode the menu
 * set (DualShock, locked, pressure on). A DualShock is put back as it powers up (digital, unlocked, no
 * pressure), as a disc started from the OSD finds it: Gran Turismo 4 now and then failed to take over
 * a DualShock 2 left locked in DualShock mode, until it was replugged (belomaxorka / YAOPL c56a91b6).
 * A pad that is not stable, or has no DualShock modes, is closed as it is.
 * @see unloadPads */
void PadManager::unloadOne(struct pad_data_t *pad)
{
    if (waitPadIdle(pad, 0) == PAD_STATE_STABLE && padInfoMode(pad->port, pad->slot, PAD_MODECUREXID, 0) != 0) {
        padExitPressMode(pad->port, pad->slot);
        waitPadIdle(pad, PAD_HANDOFF_SETTLE_US);
        padSetMainMode(pad->port, pad->slot, PAD_MMODE_DIGITAL, PAD_MMODE_UNLOCK);
        waitPadIdle(pad, PAD_HANDOFF_SETTLE_US);
    }

    padPortClose(pad->port, pad->slot);
}

void PadManager::unloadEx(int keepIopRpc)
{
    int i;

    // Last chance to stop a motor. Closing the port does not clear the actuators, and OPL is on its
    // way out here -- a pulse still in flight would keep buzzing into whatever we hand off to.
    rumbleFlush();

    for (i = 0; i < padCount_; ++i)
        unloadOne(&padData_[i]);

    // Matching wLaunchELF_R3Z parity: on a keep-IOP handoff, keep the IOP pad server (freepad/padman)
    // live and active so the child ELF can immediately open pad ports or call padInit().
    if (!keepIopRpc)
        padEnd();
}

/** Unloads all pads. Use to terminate the usage of the pads. */
void PadManager::unload()
{
    unloadEx(0);
}

/** Tries to start a single pad.
 * @param pad The pad data holding structure
 * @return 0 Error, != 0 Ok */
int PadManager::startOne(struct pad_data_t *pad)
{
    int newState;

    if (padPortOpen(pad->port, pad->slot, pad->padBuf) == 0) {
        return 0;
    }

    if (!initialize(pad)) {
        return 0;
    }

    newState = waitReady(pad);
    updateState(pad, newState);
    return 1;
}

/** Starts all pads.
 * @return Count of dual shock compatible pads. 0 if none present. */
int PadManager::start()
{
    // scan for pads that exist... at least one has to be present
    padCount_ = 0;

    // Fresh pad session -- boot, and again after the NBD server's IOP reset re-enters here
    // in-process. Stale idle credit or a stale deferred-init flag from the previous session must
    // not queue work against the new one (startOne() below runs initialize() itself).
    padIdleMs_ = 0;

    int maxports = padGetPortMax();

    int port; // 0 -> Connector 1, 1 -> Connector 2
    int slot; // Always zero if not using multitap

    for (port = 0; port < maxports; ++port) {
        int maxslots = padGetSlotMax(port);

        // A multitap in port 2 behind a plain pad in port 1 reports 1 + 4 slots: stop at MAX_PADS.
        for (slot = 0; slot < maxslots && padCount_ < MAX_PADS; ++slot) {

            struct pad_data_t *cpad = &padData_[padCount_];

            cpad->port = port;
            cpad->slot = slot;
            cpad->state = PAD_STATE_DISCONN;
            cpad->needsInit = 0;
            cpad->lockTries = 0;
            cpad->modeClass = 0;

            if (startOne(cpad))
                ++padCount_;
        }

        if (padCount_ >= MAX_PADS)
            break; // enough already!
    }

    int n;
    for (n = 0; n < 16; ++n) {
        delaycnt_[n] = DEFAULT_PAD_DELAY;
        paddelay_[n] = DEFAULT_PAD_DELAY;
    }

    return padCount_;
}

void PadManager::storeSettings(int *buffer)
{
    int i;

    for (i = 0; i < 16; i++)
        buffer[i] = paddelay_[i];
}


void PadManager::restoreSettings(int *buffer)
{
    int i;

    for (i = 0; i < 16; i++)
        paddelay_[i] = buffer[i];
}

// The right stick of the first pad that reads in analog mode, -128..127 each way (0, 0 inside the dead zone, or when
// no pad has a fresh analog sample). Dialogs slide a long page with it. From RIPPS2 builds 89 and 115 (akilluminati47):
// a pad still being re-checked (FINDCTP1) sends analog data too, and a missed read's old sample would keep tilting.
void PadManager::rightStick(int *x, int *y)
{
    int i;
    *x = 0;
    *y = 0;
    for (i = 0; i < padCount_ && i < MAX_PADS; i++) {
        struct pad_data_t *pad = &padData_[i];
        if ((pad->state != PAD_STATE_STABLE && pad->state != PAD_STATE_FINDCTP1) || (pad->buttons.mode >> 4) != 0x07 || !pad->readOk)
            continue;
        int sh = (int)pad->buttons.rjoy_h - 128, sv = (int)pad->buttons.rjoy_v - 128;
        if (sh * sh + sv * sv > 24 * 24) {
            *x = sh;
            *y = sv;
        }
        return;
    }
}

// ---- pad.h API ------------------------------------------------------------------------------

static PadManager gPads;

void padGetFaultCounters(u32 *maxNotReady, u32 *maxReadyEmpty)
{
    gPads.faultCounters(maxNotReady, maxReadyEmpty);
}

void padGetRightStick(int *x, int *y)
{
    gPads.rightStick(x, y);
}

void padGetActuatorDiag(int *act0, int *aligned0, int *act1, int *aligned1)
{
    gPads.actuatorDiag(act0, aligned0, act1, aligned1);
}

int readPads()
{
    return gPads.read();
}

int getKey(int id)
{
    return gPads.key(id);
}

int getKeyOn(int id)
{
    return gPads.keyOn(id);
}

int getKeyPressed(int id)
{
    return gPads.keyPressed(id);
}

int getKeyHeld(int id)
{
    return gPads.keyHeld(id);
}

void setButtonDelay(int button, int btndelay)
{
    gPads.setButtonDelay(button, btndelay);
}

void unloadPadsEx(int keepIopRpc)
{
    gPads.unloadEx(keepIopRpc);
}

void unloadPads()
{
    gPads.unload();
}

int startPads()
{
    return gPads.start();
}

void padStoreSettings(int *buffer)
{
    gPads.storeSettings(buffer);
}

void padRestoreSettings(int *buffer)
{
    gPads.restoreSettings(buffer);
}

void padFreezeEdgeBaseline(int freeze)
{
    gPads.freezeEdgeBaseline(freeze);
}

void padRumble(int durationMs, int large)
{
    gPads.rumble(durationMs, large);
}

void padSetRemoteSource(unsigned int (*source)(void))
{
    gPads.setRemoteSource(source);
}

void padRumbleFlush(void)
{
    gPads.rumbleFlush();
}

// DS4 clone start-up (bit 27 of the PADEMU settings; in games it reaches the pademu module, see
// modules/pademu). Here it is the OPL menu's own pad driver: the bit of the GLOBAL settings.
void padApplyDs4CloneFromConfig(void)
{
#ifdef PADEMU
    int settings = 0;
    int enabled = 0;
    config_set_t *configGame = configGetByType(CONFIG_GAME);

    if (configGame != NULL) {
        configGetInt(configGame, CONFIG_ITEM_PADEMUSETTINGS, &settings);
        configGetInt(configGame, CONFIG_ITEM_ENABLEPADEMU, &enabled);
    }
    // Same rule as the dialog: the option only counts in USB mode and while Controller Emulation is on.
    ds34usb_set_options(enabled && (settings & 0xFF) == 0 && (settings >> 27 & 1));
#endif
}
