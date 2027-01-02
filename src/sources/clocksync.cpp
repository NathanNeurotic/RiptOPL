/*
  Date and Time -> Set at Startup (clock_sync), for a console whose clock battery is dead.

  Set from Internet once per start, without its wait message. The menu thread only queues a job. The I/O worker loads
  the network drivers behind the boot's own work, and a thread below both of them waits for the link and asks for the
  time, so a console without a cable opens its menu as before.

  The network is brought up for no protocol (NET_PROTO_OFF): a games list that starts later takes it over, and
  clockSyncStop() takes down only what nobody took over. With UDPBD or UDPFS there is no update, because taking the
  adapter from them resets the IOP (selfUpdateTakeNic).
*/

#include "include/opl.h" /* gClockSync, gNetworkStartup, ps2_ip_use_dhcp */
#include "include/riptlite.h"
#include "include/clocksync.h"
#include "include/ioman.h"
#include "include/netsupport.h"
#include "include/nettime.h"
#include "include/system.h" /* sysShutdownDev9 */
#include <kernel.h>
#include <delaythread.h>
#include <string.h>

extern void *_gp;

constexpr int CLOCKSYNC_POLL_MS = 250;
constexpr int CLOCKSYNC_POLLS = 60 * 1000 / CLOCKSYNC_POLL_MS; /* as Set from Internet: 30 s for the link, 30 s for an address */
constexpr int CLOCKSYNC_MIN_YEAR = 2026;                       /* the setting's first year: an earlier time is a server with a wrong clock */
constexpr int CLOCKSYNC_WRITE_TRIES = 5;
constexpr int CLOCKSYNC_STOP_MS = 16 * 1000; /* longer than a lookup that asks two dead DNS servers, about 7 s each */

static u8 gSyncStack[16 * 1024] __attribute__((aligned(16)));
static int gSyncThread = -1;
static volatile int gSyncRunning, gSyncStop;
static clock_sync_write_t gSyncWrite;

/* Waits for a link and an address. lease asks the router for one in place of the saved fixed address. */
static bool clockSyncNetworkUp(int lease)
{
    for (int i = 0; i < CLOCKSYNC_POLLS && !gSyncStop; i++) {
        const int up = netPollConfig(lease);
        if (up != 0)
            return up > 0;
        DelayThread(CLOCKSYNC_POLL_MS * 1000);
    }
    return false;
}

static void clockSyncThread(void *arg)
{
    int t[6], got = 0;

    (void)arg;
    if (clockSyncNetworkUp(0)) {
        got = netTimeAskServers(t, &gSyncStop);
        /* The fixed address of a fresh install reaches no DNS server on most networks (nettime.cpp). */
        if (got < 0 && !ps2_ip_use_dhcp && clockSyncNetworkUp(1))
            got = netTimeAskServers(t, &gSyncStop);
    }
    if (got > 0 && t[0] >= CLOCKSYNC_MIN_YEAR) {
        /* The CD/DVD controller takes one command at a time, and the menu reads its clock and sensor. */
        for (int i = 0; i < CLOCKSYNC_WRITE_TRIES && !gSyncStop && !gSyncWrite(t); i++)
            DelayThread(100 * 1000);
    }
    gSyncRunning = 0;
    ExitThread();
}

/* 1 once no thread is left. */
static int clockSyncReap(void)
{
    ee_thread_status_t st;

    if (gSyncThread < 0)
        return !gSyncRunning;
    if (gSyncRunning || (ReferThreadStatus(gSyncThread, &st) >= 0 && st.status != THS_DORMANT))
        return 0;
    DeleteThread(gSyncThread);
    gSyncThread = -1;
    return 1;
}

/* On the I/O worker. */
static void clockSyncLoad(void)
{
    ee_thread_t th;

    if (gSyncStop || netTimeNicBusy())
        return;
    const int startup = gNetworkStartup;
    const int rc = netEnsureModules(NET_PROTO_OFF);
    gNetworkStartup = startup; /* the games list's own status: no adapter is no error of its start */
    if (rc != 0 || gSyncStop)
        return;

    memset(&th, 0, sizeof(th));
    th.func = reinterpret_cast<void *>(&clockSyncThread);
    th.stack = gSyncStack;
    th.stack_size = sizeof(gSyncStack);
    th.gp_reg = &_gp;
    th.initial_priority = 40; // below the GUI (31) and the I/O worker (32)
    gSyncRunning = 1;
    gSyncThread = CreateThread(&th);
    if (gSyncThread < 0 || StartThread(gSyncThread, NULL) < 0)
        gSyncRunning = 0;
}

void clockSyncStart(clock_sync_write_t write)
{
    static bool started;

    if (!LITE_HAS_TCPIP || !gClockSync || started)
        return;
    started = true;
    gSyncWrite = write;
    ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&clockSyncLoad));
}

void clockSyncCancel(void)
{
    gSyncStop = 1;
}

/* A server name being looked up cannot be interrupted, and the IOP writes the answer into this program's memory. Most
   programs are loaded over RiptOPL before they reset the IOP, so the answer has to be in by then. After an IOP reset
   from the menu it would never come, and its thread would keep the network client locked. */
void clockSyncStop(void)
{
    gSyncStop = 1;
    for (int ms = 0; ms < CLOCKSYNC_STOP_MS && !clockSyncReap(); ms += 10)
        DelayThread(10 * 1000);
    if (clockSyncReap() && netGetModulesLoaded() && netGetResidentProtocol() == NET_PROTO_OFF) {
        int claimedDev9 = netClaimedDev9();
        netDeinitModules(NULL);
        if (claimedDev9)
            sysShutdownDev9();
    }
}
