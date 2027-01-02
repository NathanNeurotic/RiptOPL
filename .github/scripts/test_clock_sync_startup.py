"""Date and Time > Set at Startup (clock_sync): the clock is set from the Internet once per start.

src/sources/clocksync.cpp is compiled and run on the PC against a scripted console: the I/O queue, the network,
the time servers, the clock and the threads. Every case is its own process, as every start of RiptOPL is.
- Off by default: with the default in settings.cpp nothing is queued, loaded or written.
- On: the update runs once per start and sets the clock once.
- A failure does not block startup: whatever goes wrong, neither the menu thread nor the I/O worker waits, the
  update's own thread gives up in bounded time, and the clock is left alone.
The other cases cover a wrong time, the router's address (DHCP) as a second try, a time set by hand, and the end
of the update before a launch. Then the order of the time servers, the write in the clock's Japan time, the
dialog row and the calls that start and stop the update.
"""
from pathlib import Path
import os
import re
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
failures = []


def read(rel):
    path = ROOT / rel
    if not path.exists():
        failures.append(rel + ' is missing')
        return ''
    return path.read_text(encoding='utf-8').replace('\r\n', '\n')


def function(source, signature, where):
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)\s*\{', source, re.M)
    if match is None:
        failures.append('%s: %s...) not found' % (where, signature))
        return ''
    return source[match.start():source.index('\n}', match.start())] + '\n}\n'


def check(condition, message):
    if not condition:
        failures.append(message)


def build(directory, name, code):
    cpp, exe = Path(directory) / (name + '.cpp'), Path(directory) / name
    cpp.write_text(code, encoding='utf-8')
    result = subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++17', '-Wall', '-Wextra', '-Werror',
                             '-Wno-unused-function', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined',
                             '-I', str(ROOT), str(cpp), '-o', str(exe)], capture_output=True, text=True)
    if result.returncode:
        failures.append('%s does not compile: %s' % (name, result.stderr.replace('\n', ' | ')[:3000]))
        return None
    return exe


def run(exe, *args):
    result = subprocess.run([str(exe), *args], capture_output=True, text=True, timeout=60)
    if result.returncode:
        failures.append('%s: %s' % (args[0] if args else exe.name, (result.stderr.strip().splitlines() or ['failed'])[0]))
    return result.stdout


UPDATE = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "include/clocksync.h"
typedef uint8_t u8;
#define LITE_HAS_TCPIP 1
enum { NET_PROTO_OFF, NET_PROTO_SMB };
enum { IO_CUSTOM_SIMPLEACTION = 1 };
enum { NEVER = -1, REFUSED = -2 };

static int gClockSync = @DEFAULT@, ps2_ip_use_dhcp = 1;
static int gNetworkStartup; /* 0: the games list is connected to its share */

/* This start of the console. */
static struct
{
    int queueBlocked = 0, nicBusy = 0, modulesFail = 0, createFails = 0, startFails = 0;
    int linkAfter = 3;  /* polls until there is a link and an address */
    int leaseAfter = 3; /* the same for an address from the router */
    int answers[2] = {1, 1}; /* per request: 1 a time, 0 no time, -1 no server name could be looked up */
    int time[6] = {2026, 12, 15, 3, 37, 42};
    int clockBusy = 0; /* writes the CD/DVD controller refuses */
} world;

/* Who is running. Only the update's own thread may wait for the network or ask for the time. */
enum { MENU, WORKER, OWN };
static int on = MENU, waitedMs[3];
static void (*menuWaits)(void);    /* runs when the menu thread sleeps */
static void (*whileLoading)(void); /* runs while the drivers are being loaded */
static void (*whileAsking)(void);  /* runs while the servers are being asked */

static void DelayThread(int us)
{
    waitedMs[on] += us / 1000;
    if (on == MENU && menuWaits)
        menuWaits();
}

static int jobs, jobsRun;
static void (*queued[8])(void);
static int ioPutRequest(int type, void *data)
{
    assert(type == IO_CUSTOM_SIMPLEACTION && on == MENU);
    if (world.queueBlocked)
        return -1;
    queued[jobs++] = reinterpret_cast<void (*)(void)>(data);
    return 0;
}

static int loads, modulesLoaded, resident = NET_PROTO_OFF, teardowns, dev9Releases;
static int netTimeNicBusy() { return world.nicBusy; }
static int netEnsureModules(int protocol)
{
    assert(on == WORKER);              /* loading the drivers takes time the menu thread must not spend */
    assert(protocol == NET_PROTO_OFF); /* the stack belongs to no games list: a games list can claim it later */
    loads++;
    if (world.modulesFail) {
        gNetworkStartup = 300;
        return -1;
    }
    modulesLoaded = 1;
    if (whileLoading)
        whileLoading();
    return 0;
}
static int netGetModulesLoaded() { return modulesLoaded; }
static int netClaimedDev9() { return modulesLoaded; }
static int netGetResidentProtocol() { return resident; }
static void netDeinitModules(void (*protocolTeardown)(void))
{
    assert(protocolTeardown == NULL && modulesLoaded);
    teardowns++;
    modulesLoaded = 0;
}
static void sysShutdownDev9() { dev9Releases++; }

static int polls, leasePolls, asks;
static int netPollConfig(int lease)
{
    assert(on == OWN && modulesLoaded);
    if (lease && world.leaseAfter == REFUSED)
        return -1;
    const int after = lease ? world.leaseAfter : world.linkAfter;
    const int done = lease ? leasePolls++ : polls++;
    return after != NEVER && done >= after;
}
static int netTimeAskServers(int t[6], const volatile int *stop)
{
    static const int wrong[6] = {2026, 2, 31, 25, 61, 61}; /* left over from a Date header that was refused */
    assert(on == OWN && asks < 2);
    const int answer = world.answers[asks++];
    if (whileAsking) {
        assert(!*stop);
        whileAsking();
        assert(*stop); /* no further server is asked */
    }
    memcpy(t, answer > 0 ? world.time : wrong, sizeof(wrong));
    return answer;
}

static int tries, writes, clockTime[6];
static int writeClock(const int utc[6])
{
    assert(on == OWN);
    if (++tries <= world.clockBusy)
        return 0;
    writes++;
    memcpy(clockTime, utc, sizeof(clockTime));
    return 1;
}

struct ee_thread_t { void *func, *stack; int stack_size; void *gp_reg; int initial_priority; };
struct ee_thread_status_t { int status; };
#define THS_RUN 0x01
#define THS_DORMANT 0x10
static void *_gp;
static ee_thread_t thread;
static int created, started, deleted, state = THS_DORMANT;
static int CreateThread(ee_thread_t *t)
{
    if (world.createFails)
        return -1;
    thread = *t;
    return 10 + created++;
}
static int StartThread(int, void *)
{
    if (world.startFails)
        return -1;
    started++;
    state = THS_RUN;
    return 0;
}
static int DeleteThread(int)
{
    assert(state == THS_DORMANT);
    deleted++;
    return 0;
}
static int ReferThreadStatus(int, ee_thread_status_t *st)
{
    st->status = state;
    return 0;
}
static void ExitThread() { state = THS_DORMANT; }
'''

CASES = r'''
/* The menu opens, then the other threads get their turn. */
static void menuOpens() { clockSyncStart(&writeClock); }
static void workerRuns()
{
    on = WORKER;
    while (jobsRun < jobs)
        queued[jobsRun++]();
    on = MENU;
}
static void updateRuns()
{
    if (state != THS_RUN)
        return;
    on = OWN;
    reinterpret_cast<void (*)(void *)>(thread.func)(NULL);
    assert(state == THS_DORMANT);
    on = MENU;
}
static void riptoplStarts()
{
    menuOpens();
    workerRuns();
    updateRuns();
    assert(waitedMs[MENU] == 0 && waitedMs[WORKER] == 0);
    assert(gNetworkStartup == 0); /* the games list's own status */
}

static void offByDefault()
{
    riptoplStarts();
    assert(jobs == 0 && loads == 0 && created == 0 && polls == 0 && asks == 0 && tries == 0);
    clockSyncStop(); /* every launch calls it */
    assert(waitedMs[MENU] == 0 && teardowns == 0 && dev9Releases == 0);
}

static void onOncePerStart()
{
    gClockSync = 1;
    riptoplStarts();
    assert(jobs == 1 && loads == 1 && started == 1 && asks == 1);
    assert(writes == 1 && memcmp(clockTime, world.time, sizeof(clockTime)) == 0);
    assert(thread.initial_priority > 32 && thread.initial_priority < 128); /* below the menu (31) and the I/O worker (32) */
    assert(thread.gp_reg == &_gp && thread.stack_size >= 0x2000 && reinterpret_cast<uintptr_t>(thread.stack) % 16 == 0);
    riptoplStarts();
    assert(jobs == 1 && loads == 1 && started == 1 && asks == 1 && tries == 1);
}

/* Startup goes on as if the setting were off, the update ends by itself and a launch is not held up. */
static void failsQuietly()
{
    gClockSync = 1;
    riptoplStarts();
    assert(writes == 0 && state == THS_DORMANT);
    assert(waitedMs[OWN] <= 2 * 60 * 1000 + 1000);
    clockSyncStop();
    assert(waitedMs[MENU] == 0);
}
static void failQueue() { world.queueBlocked = 1; failsQuietly(); assert(loads == 0); }
static void failModules() { world.modulesFail = 1; failsQuietly(); assert(loads == 1 && created == 0 && polls == 0); }
static void failCreate() { world.createFails = 1; failsQuietly(); assert(polls == 0); }
static void failStart() { world.startFails = 1; failsQuietly(); assert(polls == 0 && deleted == 1); }
static void failLink() { world.linkAfter = NEVER; failsQuietly(); assert(polls > 1 && asks == 0); }
static void failNames() { world.answers[0] = -1; failsQuietly(); assert(asks == 1 && leasePolls == 0); }
static void failServers() { world.answers[0] = 0; ps2_ip_use_dhcp = 0; failsQuietly(); assert(asks == 1 && leasePolls == 0); }
static void failClock() { world.clockBusy = 1000; failsQuietly(); assert(tries > 1 && tries <= 10); }

/* A router or a PC whose own clock was never set answers with its idea of the time. */
static void wrongYear2000() { world.time[0] = 2000; failsQuietly(); assert(asks == 1 && tries == 0); }
static void wrongYear2025() { world.time[0] = 2025; failsQuietly(); assert(asks == 1 && tries == 0); }

static void udpAdapter() { world.nicBusy = 1; failsQuietly(); assert(loads == 0 && created == 0); }

static void clockBusyTwice()
{
    gClockSync = 1;
    world.clockBusy = 2;
    riptoplStarts();
    assert(tries == 3 && writes == 1);
}

/* A fresh install has a fixed address that reaches no DNS server on most networks (nettime.cpp). */
static void fixedAddress()
{
    gClockSync = 1;
    ps2_ip_use_dhcp = 0;
    world.answers[0] = -1;
    riptoplStarts();
    assert(asks == 2 && leasePolls > 0 && writes == 1);
    assert(ps2_ip_use_dhcp == 0); /* the saved setting */
}
static void fixedAddressInUse()
{
    ps2_ip_use_dhcp = 0;
    world.answers[0] = -1;
    world.leaseAfter = REFUSED;
    failsQuietly();
    assert(asks == 1 && waitedMs[OWN] < 2000);
}
static void fixedAddressNoRouter()
{
    ps2_ip_use_dhcp = 0;
    world.answers[0] = -1;
    world.leaseAfter = NEVER;
    failsQuietly();
    assert(asks == 1);
}

static void setByHand()
{
    whileAsking = [] { clockSyncCancel(); };
    failsQuietly();
    assert(asks == 1 && tries == 0);
}

static void launchAfter()
{
    gClockSync = 1;
    riptoplStarts();
    clockSyncStop();
    assert(waitedMs[MENU] == 0 && deleted == 1 && teardowns == 1 && dev9Releases == 1);
    clockSyncStop();
    assert(deleted == 1 && teardowns == 1 && dev9Releases == 1);
}
static void launchWithGamesList()
{
    gClockSync = 1;
    riptoplStarts();
    resident = NET_PROTO_SMB;
    clockSyncStop();
    assert(deleted == 1 && teardowns == 0 && dev9Releases == 0); /* its own teardown does it */
}
static void launchWhileWaiting()
{
    gClockSync = 1;
    menuOpens();
    workerRuns();
    menuWaits = updateRuns;
    clockSyncStop();
    assert(waitedMs[MENU] <= 100 && polls <= 1 && asks == 0 && tries == 0);
    assert(deleted == 1 && teardowns == 1 && dev9Releases == 1);
}
/* The IOP writes the answer of a lookup into this program's memory, which the next program has by then. */
static void launchDuringLookup()
{
    gClockSync = 1;
    menuOpens();
    workerRuns();
    menuWaits = [] {
        if (waitedMs[MENU] >= 14000) /* two DNS servers that do not answer, about 7 s each */
            updateRuns();
    };
    clockSyncStop();
    assert(waitedMs[MENU] >= 14000 && waitedMs[MENU] <= 14100 && state == THS_DORMANT && tries == 0);
    assert(deleted == 1 && teardowns == 1 && dev9Releases == 1);
}
static void launchLookupStuck()
{
    gClockSync = 1;
    menuOpens();
    workerRuns();
    whileAsking = [] {
        on = MENU;
        clockSyncStop();
        assert(waitedMs[MENU] <= 20000);
        assert(deleted == 0 && teardowns == 0 && dev9Releases == 0); /* never pulled from under the thread */
        on = OWN;
    };
    updateRuns();
    assert(asks == 1 && tries == 0);
}
static void launchBeforeLoad()
{
    gClockSync = 1;
    menuOpens();
    clockSyncStop();
    workerRuns();
    assert(loads == 0 && created == 0);
}

static void launchDuringLoad()
{
    gClockSync = 1;
    menuOpens();
    whileLoading = [] {
        on = MENU;
        clockSyncStop();
        on = WORKER;
    };
    workerRuns();
    assert(created == 0 && teardowns == 1 && dev9Releases == 1);
}

static const struct { const char *name; void (*run)(); } cases[] = {
    {"off by default", offByDefault},
    {"on: once per start", onOncePerStart},
    {"failure does not block startup: the I/O queue is blocked", failQueue},
    {"failure does not block startup: no network adapter", failModules},
    {"failure does not block startup: no thread", failCreate},
    {"failure does not block startup: the thread does not start", failStart},
    {"failure does not block startup: no cable", failLink},
    {"failure does not block startup: no DNS", failNames},
    {"failure does not block startup: no server gives a time", failServers},
    {"failure does not block startup: the clock refuses", failClock},
    {"wrong time: year 2000", wrongYear2000},
    {"wrong time: year 2025", wrongYear2025},
    {"UDPBD or UDPFS has the adapter", udpAdapter},
    {"the clock is busy twice", clockBusyTwice},
    {"fixed address without DNS asks the router", fixedAddress},
    {"fixed address a games list uses is kept", fixedAddressInUse},
    {"fixed address, no router answers", fixedAddressNoRouter},
    {"a time set by hand stays", setByHand},
    {"launch after the update", launchAfter},
    {"launch, a games list uses the network", launchWithGamesList},
    {"launch while it waits for the network", launchWhileWaiting},
    {"launch during a lookup waits for its end", launchDuringLookup},
    {"launch during a lookup that never ends", launchLookupStuck},
    {"launch before the drivers are loaded", launchBeforeLoad},
    {"launch while the drivers are loading", launchDuringLoad},
};

int main(int argc, char **argv)
{
    for (const auto &c : cases) {
        if (argc < 2) {
            puts(c.name);
        } else if (strcmp(argv[1], c.name) == 0) {
            c.run();
            return 0;
        }
    }
    return argc < 2 ? 0 : 2;
}
'''

# The time servers in order. Each failed lookup takes seconds, so the first one ends the try.
SERVERS = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
static const char *asked[4];
static int count, replies[2], stopAfter;
static volatile int stop;
static int netTimeAsk(const char *host, int t[6])
{
    assert(count < 2);
    asked[count] = host;
    t[0] = 2026 + count;
    stop = count + 1 == stopAfter;
    return replies[count++];
}
@FUNCTION@
static int ask(int first, int second, int t[6])
{
    count = 0;
    replies[0] = first;
    replies[1] = second;
    return netTimeAskServers(t, &stop);
}
int main()
{
    int t[6];
    assert(ask(1, 1, t) == 1 && count == 1 && t[0] == 2026);
    assert(ask(0, 1, t) == 1 && count == 2 && t[0] == 2027 && strcmp(asked[0], asked[1]) != 0);
    assert(ask(0, 0, t) == 0 && count == 2);
    assert(ask(-1, 1, t) == -1 && count == 1);
    assert(ask(0, -1, t) == 0 && count == 2); /* a name was looked up: the address is not the problem */
    stopAfter = 1;
    assert(ask(0, 1, t) == 0 && count == 1);
    assert(ask(1, 1, t) == 0 && count == 0); /* still stopped */
    return 0;
}
'''

# One writer for Set from Internet and the start-up update: UTC in, the clock's Japan time out.
WRITER = r'''
#include <cassert>
#include <cstring>
static int written[6], writes, accept = 1;
static int guiClockWrite(const int t[5], int second)
{
    writes++;
    memcpy(written, t, 5 * sizeof(int));
    written[5] = second;
    return accept;
}
@FUNCTIONS@
static bool sets(const int (&utc)[6], const int (&clock)[6])
{
    int before[6];
    memcpy(before, utc, sizeof(before));
    writes = 0;
    return guiClockWriteUtc(utc) == 1 && writes == 1 && memcmp(written, clock, sizeof(clock)) == 0 && memcmp(before, utc, sizeof(before)) == 0;
}
int main()
{
    assert(sets({2026, 12, 15, 3, 37, 42}, {2026, 12, 15, 12, 37, 42}));
    assert(sets({2026, 12, 31, 20, 30, 60}, {2027, 1, 1, 5, 30, 59})); /* a leap second: the clock has no second 60 */
    assert(sets({2028, 2, 28, 23, 0, 5}, {2028, 2, 29, 8, 0, 5}));
    writes = 0;
    assert(guiClockWriteUtc((const int[6]){2099, 12, 31, 15, 0, 0}) == 0 && writes == 0); /* 2100 does not fit the clock */
    accept = 0;
    assert(guiClockWriteUtc((const int[6]){2026, 12, 15, 3, 37, 42}) == 0);
    return 0;
}
'''

# OK keeps the row with the Time Zone rows, and writes the settings only when something changed.
KEEP = r'''
#include <cassert>
#define CLOCK_ZONE_CONSOLE 0x7FFF
enum { DATETIME_ZONE, DATETIME_SUMMER, DATETIME_AUTO, CONFIG_OPL };
static int diaDateTimeConfig, rows[3], saves, noSyncRow;
static void diaGetInt(int, int id, int *value)
{
    if (id != DATETIME_AUTO || !noSyncRow)
        *value = rows[id];
}
static int gClockZone = CLOCK_ZONE_CONSOLE, gClockSummer, gClockSync;
namespace host
{
struct App
{
    void saveConfig(int types, int) { assert(types == CONFIG_OPL); saves++; }
};
static App app() { return App(); }
} // namespace host
@FUNCTIONS@
int main()
{
    guiClockZoneKeep();
    assert(saves == 0);
    rows[DATETIME_AUTO] = 1;
    guiClockZoneKeep();
    assert(saves == 1 && gClockSync == 1 && gClockZone == CLOCK_ZONE_CONSOLE && gClockSummer == 0);
    guiClockZoneKeep();
    assert(saves == 1);
    rows[DATETIME_AUTO] = 0;
    guiClockZoneKeep();
    assert(saves == 2 && gClockSync == 0);
    /* A RiptOPLite without the network has no such row. The settings file may be shared with a full RiptOPL. */
    noSyncRow = gClockSync = 1;
    rows[DATETIME_SUMMER] = 1;
    guiClockZoneKeep();
    assert(saves == 3 && gClockSummer == 1 && gClockSync == 1);
    return 0;
}
'''

module = read('src/sources/clocksync.cpp')
settings = read('src/core/settings.cpp')
gui = read('src/ui/guisettings.cpp')
nettime = read('src/sources/nettime.cpp')
opl = read('src/app/opl.cpp')
dialogs = read('src/ui/dialogs.cpp')

row = re.search(r'intSetting\(CONFIG_OPL_CLOCK_SYNC, &gClockSync, (-?\d+)\)', settings)
check(row is not None, 'settings.cpp: no clock_sync row')
check('"clock_sync"' in read('include/config.h'), 'config.h: no clock_sync key')

passed = 0
with tempfile.TemporaryDirectory() as directory:
    if module:
        # The includes go: the harness supplies what they declare.
        body = re.sub(r'^#include .*\n', '', module, flags=re.M)
        exe = build(directory, 'clocksync', UPDATE.replace('@DEFAULT@', row.group(1) if row else '0') + body + CASES)
        if exe:
            for case in run(exe).splitlines():
                before = len(failures)
                run(exe, case)
                passed += len(failures) == before

    hosts = re.search(r'^static const char \*const netTimeHosts\[\] = \{.*?\};\n', nettime, re.M | re.S)
    check(hosts is not None, 'nettime.cpp: netTimeHosts not found')
    ask = function(nettime, 'int netTimeAskServers(', 'nettime.cpp')
    if hosts and ask:
        exe = build(directory, 'servers', SERVERS.replace('@FUNCTION@', hosts.group(0) + ask))
        if exe:
            run(exe)

    write = function(gui, 'int guiClockWriteUtc(', 'guisettings.cpp')
    if write:
        exe = build(directory, 'writer', WRITER.replace('@FUNCTIONS@', function(gui, 'static int guiClockDaysIn(', 'guisettings.cpp') +
                                                        function(gui, 'static int guiClockShift(', 'guisettings.cpp') + write))
        if exe:
            run(exe)

    zones = re.search(r'^static const short guiClockZones\[\] = \{.*?\};\n#define GUI_CLOCK_ZONES [^\n]*\n', gui, re.M | re.S)
    exe = build(directory, 'keep', KEEP.replace('@FUNCTIONS@', zones.group(0) + function(gui, 'static void guiClockZoneKeep(', 'guisettings.cpp')))
    if exe:
        run(exe)

# The page shows the saved choice. Cancel never reaches guiClockZoneKeep.
show = function(gui, 'int guiShowDateTime(', 'guisettings.cpp')
check('diaSetInt(diaDateTimeConfig, DATETIME_AUTO, gClockSync != 0);' in show, 'guiShowDateTime: the row does not show the saved setting')
# A date typed by hand is the user's: the pending update is dropped before it is written. A new zone alone does not drop it.
by_hand = re.search(r'guiClockShown, sizeof\(t\)\) == 0\).*?return 1;.*?clockSyncCancel\(\);.*?guiClockWrite\(t, 0\)', show, re.S)
check(by_hand is not None and show.count('clockSyncCancel();') == 1, 'guiShowDateTime: a date typed by hand must drop the pending update')
# The row sits between Summer Time and Set from Internet, and is absent without the TCP/IP stack.
check(re.search(r'\{UI_BOOL, DATETIME_SUMMER, [^\n]*\n\s*\{UI_BREAK\},\n\s*\n?#if LITE_HAS_TCPIP\n\s*'
                r'\{UI_LABEL, DATETIME_AUTO_LBL, [^\n]*_STR_DATE_TIME_AUTO\}\}\},\n\s*\{UI_SPACER\},\n\s*'
                r'\{UI_BOOL, DATETIME_AUTO, 1, 1, _STR_HINT_DATE_TIME_AUTO, 0, 0, \{\.intvalue = \{0, 0\}\}\},\n\s*\{UI_BREAK\},\n\s*\n?\s*'
                r'\{UI_BUTTON, DATETIME_SYNC,', dialogs) is not None, 'dialogs.cpp: no Set at Startup row between Summer Time and Set from Internet')

# One start, after the boot's own work is queued and not for a game or disc started directly; the launch paths
# end the update before any device is taken down.
main = function(opl, 'int main(', 'opl.cpp')
calls = [main.find(text) for text in ('sysLaunchDisc(', '&deferredInit)', 'clockSyncStart(&guiClockWriteUtc);', 'guiIntroLoop();')]
check(min(calls) >= 0 and calls == sorted(calls), 'main(): the update must be queued behind deferredInit, before the intro loop')
starts = sum(path.read_text(encoding='utf-8').count('clockSyncStart(&') for path in (ROOT / 'src').rglob('*.cpp'))
check(starts == 1, 'clockSyncStart must be called in one place, not %d' % starts)
for name in ('void deinitAllSupport(', 'void deinitEx('):
    body = function(opl, name, 'opl.cpp')
    check(0 <= body.find('clockSyncStop();') < body.find('moduleCleanup('), name + '...): end the update before the devices are cleaned up')

# The strings, after every label of the builds already out there, and the documentation.
labels = re.findall(r'^(?:- |\s+)label:\s*(\S+)\s*$', read('lng/tmpl/_base.yml'), re.M)
for label in ('DATE_TIME_AUTO', 'HINT_DATE_TIME_AUTO'):
    check(label in labels and labels.index(label) > labels.index('HIDDEN_LIST_NO_MEMORY'), '_base.yml: %s must be at the end' % label)
check('`clock_sync`' in read('docs/SETTINGS.md'), 'docs/SETTINGS.md: clock_sync is not documented')
check('never at boot' not in nettime, 'nettime.cpp: the header comment still says it never runs at boot')

if failures:
    for failure in failures:
        print('FAIL:', failure)
    sys.exit(1)
print('PASS: Set at Startup: off by default, once per start, quiet on failure (%d starts), servers, clock write, row and wiring' % passed)
