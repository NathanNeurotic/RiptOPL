"""A launch stops the I/O worker instead of draining it, and PS1 disc ids a scan could not afford wait for idle time.

#765 on hardware: device lists took minutes, and a USB launch hung after the handoff screen. Both came from the one
serial I/O worker:

1. A list scan read the disc of every PS1 row its ps1ids.bin did not know yet, before the list could show: a
   library seen for the first time cost one disc read per game, with every other device's list queued behind it.
   Now a scan lists rows without opening unknown discs (ps1SettleDefer); the idle
   slices (ps1settle.cpp) read them later, a few hundred ms at a time, only while the menu is idle, and stop at a
   key press or a launch.
2. The launch drain RAN every queued request (a list rebuild per device) before tearing the devices down, then gave
   up on a timer with one of them still running. IoQueue::quiesce drops what has not started, asks the running one
   to stop (ioAbortRequested), and waits for it, sleeping, with the handoff screen naming it after a second. A save
   the user waits on goes to the front of the queue (putFront), and background work (the idle slices) leaves the
   busy overlay alone (hasForeground).

This compiles the real IoQueue methods (src/platform/ioman.cpp against include/ioqueue.h) and the whole of
src/sources/ps1settle.cpp on the host against stubs, and checks the call sites that tie them together.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
failures = []


def read(rel):
    return (root / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def function_text(source, where, signature):
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)\s*(?:const\s*)?\{', source, re.M)
    if match is None:
        failures.append('%s: %s...) not found' % (where, signature))
        return ''
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


ioman = read('src/platform/ioman.cpp')
opl = read('src/app/opl.cpp')
settle = read('src/sources/ps1settle.cpp')

io_functions = ''.join(function_text(ioman, 'src/platform/ioman.cpp', sig) for sig in (
    'io_request_handler_t IoQueue::findHandler(',
    'IoQueue::Request *IoQueue::claimLocked(',
    'int IoQueue::appendLocked(',
    'void IoQueue::unlinkedLocked(',
    'int IoQueue::put(',
    'int IoQueue::putFront(',
    'void IoQueue::describe(',
    'int IoQueue::describeCurrent(',
    'int IoQueue::quiesce(',
))

# --- source guards -------------------------------------------------------------------------------
for name in ('void deinitEx(', 'static void deinitWithTransition('):
    body = function_text(opl, 'src/app/opl.cpp', name)
    if 'ioQuiesce(gDeinitTerminal ? EXIT_IO_QUIESCE_MS : LAUNCH_IO_QUIESCE_MS, deinitIoWaitFrame)' not in body:
        failures.append('%s...): the handoff must stop the I/O worker with ioQuiesce, not drain its queue' % name)
    if 'ioBlockOpsTimed(' in body:
        failures.append('%s...): the old drain (ioBlockOpsTimed) is back on the handoff' % name)
    if '!cacheEnd(gDeinitTerminal) || !ioIdle' not in body:
        failures.append('%s...): a worker still inside a device read must keep hddCleanUp off the mounts' % name)
mini = function_text(opl, 'src/app/opl.cpp', 'void miniDeinit(')
if 'ioQuiesce(LAUNCH_IO_QUIESCE_MS, NULL)' not in mini:
    failures.append('miniDeinit: the autolaunch teardown must stop the worker the same way')
hook = function_text(opl, 'src/app/opl.cpp', 'void menuUpdateHook(')
if 'if (longIdle && !ioHasPendingRequests())\n        ps1SettleSchedule();' not in hook:
    failures.append('menuUpdateHook: the idle PS1 id slices must wait for real idleness and an empty queue')
if 'vcdInvalidateGameIdsUnder("mass")' not in hook or 'vcdInvalidateGameIds();' in hook:
    failures.append('menuUpdateHook: a BDM hotplug may only forget the ids of BDM rows')
for rel in ('src/app/settingsio.cpp', 'src/ui/menusys.cpp'):
    if 'guiHandleDeferedSave(' not in read(rel):
        failures.append('%s: a settings save must go to the front of the queue (guiHandleDeferedSave)' % rel)
if 'ioHasForegroundRequests()' not in function_text(read('src/ui/guioverlay.cpp'), 'src/ui/guioverlay.cpp',
                                                     'void Overlays::draw('):
    failures.append('Overlays::draw: background work must not raise the busy overlay or hold back Auto Start')
if 'ioPutRequestBackground(IO_CUSTOM_SIMPLEACTION' not in settle:
    failures.append('ps1settle.cpp: the idle slices must be queued as background work')
for rel, scan in (('src/sources/vcdsupport.cpp', 'static void vcdSettleScanIds('),
                  ('src/sources/cuesupport.cpp', 'static int cueFillGameListUnsorted(')):
    body = function_text(read(rel), rel, scan)
    if 'ps1SettleScanBegin(' not in body or 'ps1SettleDefer(' not in body:
        failures.append('%s: the scan must read discs only while idle' % scan)
    if not re.search(r'ioAbortRequested\(\)\) \{\n(\s*//.*\n)*\s*ps1CacheCloseKeep\(', body):
        failures.append('%s: a scan a launch stops must keep the ids it read and every row it did not reach' % scan)
cue_dir = function_text(read('src/sources/cuesupport.cpp'), 'src/sources/cuesupport.cpp', 'int cueScanDir(')
if 'cueRememberImage(de->d_name, isGame)' not in cue_dir or 'ioAbortRequested())\n            goto scan_failed;' not in cue_dir:
    failures.append('cueScanDir: a folder probed must be remembered at once, and a launch must end the probes')
supportbase = read('src/sources/supportbase.cpp')
iso = function_text(supportbase, 'src/sources/supportbase.cpp', 'static int scanForISO(')
stop = iso.find('if (stopped) {')
if 'ioAbortRequested()' not in iso or stop < 0 or 'saveISOScanProgress(' not in iso[stop:iso.find('return -1;', stop)]:
    failures.append('scanForISO: a stopped scan must checkpoint the discs it read')
if 'ISO_SCAN_SAVE_INTERVAL' not in iso:
    failures.append('scanForISO: a long scan must save its progress as it goes')
listing = function_text(supportbase, 'src/sources/supportbase.cpp', 'int sbReadList(')
if listing.find('if (ioAbortRequested()) {') < 0 or listing.find('if (ioAbortRequested()) {') > listing.find('free(*list);'):
    failures.append('sbReadList: a stopped scan must keep the page\'s list, not publish part of one')

# The real class declaration, minus its includes; private members are opened up so the harness can seed state.
class_text = '#define private public\n' + ''.join(
    line for line in read('include/ioqueue.h').splitlines(True) if not line.startswith('#include')) + '#undef private\n'

IO_HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>

#define IO_OK 0
#define IO_ERR_INVALID_HANDLER -4
#define IO_ERR_IO_BLOCKED -5
#define IO_ERR_TOO_MANY_REQUESTS -6
#define IO_CUSTOM_SIMPLEACTION 1
#define IO_MENU_UPDATE_DEFFERED 2
#define IO_REQ_TYPE_COUNT 5

typedef void (*io_request_handler_t)(void *request);
typedef int s32;

static clock_t now;
static clock_t fakeClock(void) { return now; }
#define clock fakeClock

static int semaHeld;
static void WaitSema(int s) { (void)s; semaHeld++; }
static void SignalSema(int s) { (void)s; semaHeld--; }
static char lastDiag[256];
static void diagLog(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(lastDiag, sizeof(lastDiag), fmt, ap);
    va_end(ap);
}
@CLASS@
static IoQueue q;
static void WakeupThread(int t) { (void)t; }
static void handler(void *d) { (void)d; }

/* The worker, simulated: the running head finishes after workerMs of sleeping (never when < 0). */
static int workerMs = -1, slept;
static void finishHead(void)
{
    WaitSema(0);
    IoQueue::Request *req = q.head_;
    q.current_ = NULL;
    q.unlinkedLocked(req);
    q.head_ = req->next;
    free(req);
    if (!q.head_)
        q.tail_ = NULL;
    SignalSema(0);
}
static void DelayThread(int us)
{
    now += (clock_t)us * (CLOCKS_PER_SEC / 1000) / 1000;
    slept += us / 1000;
    if (workerMs >= 0 && slept >= workerMs && q.head_ != NULL)
        finishHead();
}

@IO@

static void scanDevice(void) {}
static void saveSettings(void) {}
static void readIds(void) {}
static short usbMode = 3;
static int describer(int type, void *data, char *out, int size)
{
    if (type == IO_MENU_UPDATE_DEFFERED && data == &usbMode) {
        snprintf(out, size, "USB Games");
        return 1;
    }
    return 0;
}
static int frames;
static char lastStatus[96];
static void waitFrame(const char *status)
{
    frames++;
    snprintf(lastStatus, sizeof(lastStatus), "%s", status);
}
static void startHead(void)
{
    WaitSema(q.endSema_);
    IoQueue::Request *req = q.claimLocked();
    SignalSema(q.endSema_);
    assert(req && req == q.head_ && q.current_ == req);
}
static int length(void)
{
    int n = 0;
    for (IoQueue::Request *r = q.head_; r; r = r->next)
        n++;
    return n;
}
static void reset(void)
{
    while (q.head_ != NULL) {
        IoQueue::Request *next = q.head_->next;
        free(q.head_);
        q.head_ = next;
    }
    q.tail_ = NULL;
    q.current_ = NULL;
    q.blocked_ = q.abort_ = 0;
    q.foreground_ = 0;
    memset(q.pendingByType_, 0, sizeof(q.pendingByType_));
    workerMs = -1;
    slept = frames = 0;
    lastDiag[0] = lastStatus[0] = '\0';
}

int main(void)
{
    int failed = 0;
    q.handlers_[0].type = IO_CUSTOM_SIMPLEACTION; q.handlers_[0].handler = handler;
    q.handlers_[1].type = IO_MENU_UPDATE_DEFFERED; q.handlers_[1].handler = handler;
    q.handlerCount_ = 2;
    q.setDescriber(describer);

    // Quiesce sets abort before taking the lock to drop unclaimed requests.
    q.put(IO_MENU_UPDATE_DEFFERED, &usbMode);
    q.abort_ = 1;
    WaitSema(q.endSema_);
    assert(!q.claimLocked() && q.head_ && !q.current_);
    SignalSema(q.endSema_);
    assert(q.quiesce(1, NULL) && !q.hasPending() && !q.hasForeground());
    reset();

    /* A save goes right behind the running request, ahead of the queued list rebuilds. */
    q.put(IO_MENU_UPDATE_DEFFERED, &usbMode);
    startHead();
    q.put(IO_CUSTOM_SIMPLEACTION, (void *)&scanDevice, "MX4SIO Games");
    q.put(IO_CUSTOM_SIMPLEACTION, (void *)&scanDevice, "HDD Games");
    q.putFront(IO_CUSTOM_SIMPLEACTION, (void *)&saveSettings);
    if (q.head_->data != &usbMode || q.head_->next->data != (void *)&saveSettings || length() != 4 || q.tail_->next != NULL ||
        strcmp(q.tail_->name, "HDD Games") != 0) {
        printf("FAIL putFront: the save must run next, behind the running request and ahead of the rest\n");
        failed = 1;
    }
    reset();
    q.putFront(IO_CUSTOM_SIMPLEACTION, (void *)&saveSettings);
    q.put(IO_MENU_UPDATE_DEFFERED, &usbMode);
    if (q.head_->data != (void *)&saveSettings || q.tail_->data != &usbMode || length() != 2) {
        printf("FAIL putFront on an empty queue must make the request the head and the tail\n");
        failed = 1;
    }
    q.putFront(IO_CUSTOM_SIMPLEACTION, (void *)&scanDevice);
    q.blocked_ = 1;
    if (q.putFront(IO_CUSTOM_SIMPLEACTION, (void *)&saveSettings) != IO_ERR_IO_BLOCKED || q.foreground_ != 3 || length() != 3) {
        printf("FAIL putFront must refuse on a blocked queue, like put\n");
        failed = 1;
    }

    /* Background work does not count as something the user waits on. */
    reset();
    q.put(IO_CUSTOM_SIMPLEACTION, (void *)&readIds, "PS1 IDs", true);
    if (q.hasForeground() || !q.hasPending()) {
        printf("FAIL an idle PS1 id slice alone must not raise the busy overlay\n");
        failed = 1;
    }
    q.put(IO_MENU_UPDATE_DEFFERED, &usbMode);
    if (!q.hasForeground()) {
        printf("FAIL a list rebuild behind the slice must raise the busy overlay\n");
        failed = 1;
    }
    startHead();
    finishHead();
    if (!q.hasForeground() || q.foreground_ != 1 || length() != 1) {
        printf("FAIL counters after the slice finished: queued %d foreground %d\n", length(), q.foreground_);
        failed = 1;
    }
    startHead();
    finishHead();
    if (q.hasForeground() || q.hasPending() || length() != 0 || q.pendingByType_[IO_MENU_UPDATE_DEFFERED] != 0) {
        printf("FAIL an empty queue must report nothing pending\n");
        failed = 1;
    }

    /* The launch: the running scan finishes after 700 ms; the three queued requests never run. */
    reset();
    q.put(IO_MENU_UPDATE_DEFFERED, &usbMode);
    startHead();
    q.put(IO_CUSTOM_SIMPLEACTION, (void *)&scanDevice, "MX4SIO Games");
    q.put(IO_CUSTOM_SIMPLEACTION, (void *)&readIds, "PS1 IDs", true);
    q.putFront(IO_CUSTOM_SIMPLEACTION, (void *)&saveSettings);
    workerMs = 700;
    int idle = q.quiesce(20000, waitFrame);
    if (!idle || q.head_ != NULL || q.foreground_ != 0 || length() != 0 || !q.blocked_ || !q.abortRequested() ||
        q.pendingByType_[IO_CUSTOM_SIMPLEACTION] != 0 || q.pendingByType_[IO_MENU_UPDATE_DEFFERED] != 0) {
        printf("FAIL quiesce: idle %d head %p queued %d foreground %d blocked %d abort %d\n", idle, (void *)q.head_,
               length(), q.foreground_, q.blocked_, q.abort_);
        failed = 1;
    }
    if (slept < 700 || slept > 720 || frames != 0) {
        printf("FAIL quiesce waited %d ms with %d status frames (want ~700, none before the first second)\n", slept, frames);
        failed = 1;
    }
    if (!strstr(lastDiag, "done") || !strstr(lastDiag, "3 queued dropped") || !strstr(lastDiag, "running USB Games")) {
        printf("FAIL quiesce DIAG line: \"%s\"\n", lastDiag);
        failed = 1;
    }
    if (q.put(IO_MENU_UPDATE_DEFFERED, &usbMode) != IO_ERR_IO_BLOCKED) {
        printf("FAIL nothing may be queued after the handoff stopped the worker\n");
        failed = 1;
    }

    /* A request that does not come back: bounded, the screen says which, and the teardown is told. */
    reset();
    q.put(IO_CUSTOM_SIMPLEACTION, (void *)&scanDevice, "SMB drivers");
    startHead();
    idle = q.quiesce(3000, waitFrame);
    if (idle || q.head_ == NULL || slept < 3000 || slept > 3020) {
        printf("FAIL a stuck request: idle %d after %d ms (want 0 after 3000)\n", idle, slept);
        failed = 1;
    }
    if (frames < 7 || frames > 9 || strncmp(lastStatus, "SMB drivers (2 s)", 17) != 0) {
        printf("FAIL the wait must be named on screen a few times a second after 1 s: %d frames, \"%s\"\n", frames, lastStatus);
        failed = 1;
    }
    if (!strstr(lastDiag, "TIMED OUT") || !strstr(lastDiag, "SMB drivers")) {
        printf("FAIL quiesce DIAG line on timeout: \"%s\"\n", lastDiag);
        failed = 1;
    }

    reset();
    q.put(IO_MENU_UPDATE_DEFFERED, &usbMode);
    if (!q.quiesce(3000, waitFrame) || slept || q.head_ || q.tail_ || q.hasForeground())
        failed = 1;

    /* Nothing running and nothing queued: no wait at all. */
    reset();
    idle = q.quiesce(20000, waitFrame);
    if (!idle || slept != 0 || frames != 0) {
        printf("FAIL an idle worker must not be waited for (%d ms)\n", slept);
        failed = 1;
    }

    /* Names: a request's own name, else the app's describer, else generic -- and never the describer while a
       handoff is stopping the worker (the pages it reads may be gone). */
    char name[64];
    q.describe(IO_CUSTOM_SIMPLEACTION, (void *)&scanDevice, "HDD drivers", name, sizeof(name));
    if (strcmp(name, "HDD drivers") != 0) { printf("FAIL describe: own name, got \"%s\"\n", name); failed = 1; }
    q.describe(IO_MENU_UPDATE_DEFFERED, &usbMode, NULL, name, sizeof(name));
    if (strcmp(name, "USB Games") != 0) { printf("FAIL describe: page name, got \"%s\"\n", name); failed = 1; }
    q.describe(IO_MENU_UPDATE_DEFFERED, &usbMode, NULL, name, sizeof(name), false);
    if (strcmp(name, "list") != 0) { printf("FAIL describe without the describer, got \"%s\"\n", name); failed = 1; }
    reset();
    if (q.describeCurrent(name, sizeof(name)) != -1 || name[0] != '\0') {
        printf("FAIL describeCurrent: an idle worker runs nothing\n");
        failed = 1;
    }
    q.put(IO_MENU_UPDATE_DEFFERED, &usbMode);
    startHead();
    now += 1500 * (CLOCKS_PER_SEC / 1000);
    if (q.describeCurrent(name, sizeof(name)) != 1500 || strcmp(name, "USB Games") != 0) {
        printf("FAIL describeCurrent: \"%s\"\n", name);
        failed = 1;
    }
    reset();

    if (semaHeld != 0) {
        printf("FAIL endSema_ left held (%d)\n", semaHeld);
        failed = 1;
    }
    if (!failed)
        printf("io handoff: saves jump the queue, background work stays quiet, a launch drops the queue and waits for one request\n");
    return failed;
}
'''

# ps1settle.cpp, whole, minus its includes; the stubs below stand in for them.
settle_body = ''.join(line for line in settle.splitlines(True) if not line.startswith('#include'))
settle_header = ''.join(line for line in read('include/ps1settle.h').splitlines(True) if not line.startswith('#include'))

SETTLE_HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>

#define LOG(...) ((void)0)
#define IO_OK 0
#define IO_CUSTOM_SIMPLEACTION 1
enum { PS1_ROW_VCD = 0, PS1_ROW_CUE = 1 };

static clock_t now = 60 * CLOCKS_PER_SEC; /* a minute after boot */
static clock_t fakeClock(void) { return now; }
#define clock fakeClock
static void advanceMs(int ms) { now += (clock_t)ms * (CLOCKS_PER_SEC / 1000); }

@HEADER@

/* The cache files: which one is open, how often each was opened and written, and that the path a write names is
   still the path it was opened with (a root freed under an open cache would show here, and to ASan). */
struct ps1_id_cache { char path[64]; const char *pathAt; };
typedef struct ps1_id_cache ps1_id_cache_t;
static int opens, closes, openNow;
static ps1_id_cache_t *ps1CacheOpen(const char *path)
{
    ps1_id_cache_t *c = (ps1_id_cache_t *)calloc(1, sizeof(*c));
    snprintf(c->path, sizeof(c->path), "%s", path);
    c->pathAt = path;
    opens++;
    openNow++;
    return c;
}
static int ps1CacheCloseKeep(ps1_id_cache_t *c)
{
    assert(!strcmp(c->path, c->pathAt));
    closes++;
    openNow--;
    free(c);
    return 0;
}

static int abortNow, guiInactiveFrames = 100, artKicks, idsFound, readCost = 150, pressAfter = -1;
static int ioAbortRequested(void) { return abortNow; }
static void cacheInvalidateFailMemo(void) { artKicks++; }
static char lastDiag[256];
static void diagLog(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(lastDiag, sizeof(lastDiag), fmt, ap);
    va_end(ap);
}
static void (*queuedSlice)(void);
static const char *queuedName;
static int queuedCount;
static int ioPutRequestBackground(int type, void *data, const char *name)
{
    assert(type == IO_CUSTOM_SIMPLEACTION);
    queuedSlice = (void (*)(void))data;
    queuedName = name;
    queuedCount++;
    return IO_OK;
}

/* Every disc read: which row, in which order, against which cache. */
static char order[512];
static int reads, noted;
struct VcdSupport {
    enum { PS1_SETTLE_DEFERRED = 0, PS1_SETTLE_KNOWN = 1, PS1_SETTLE_READ_NONE = 2, PS1_SETTLE_READ_ID = 3 };
    void noteScanDir(const char *name, const char *dirPath, int kind) { (void)name, (void)dirPath, (void)kind; noted++; }
    int settleRowId(ps1_id_cache_t *cache, const char *key, const char *name, int kind, const char *sourceRoot, int image, int mayRead)
    {
        assert(cache != NULL && mayRead == 1 && openNow == 1);
        assert(strstr(key, name) != NULL && sourceRoot[0] != '\0' && (kind == PS1_ROW_VCD || kind == PS1_ROW_CUE));
        (void)image;
        if (name[0] == 'Z')
            assert(!strcmp(sourceRoot, name[1] == '2' ? "mass0:/POPS0" : "mass0:/POPS"));
        strcat(order, name);
        strcat(order, " ");
        reads++;
        advanceMs(readCost);
        if (pressAfter >= 0 && reads >= pressAfter)
            guiInactiveFrames = 0;
        if (strchr(name, '*') != NULL)
            return PS1_SETTLE_READ_NONE;
        idsFound++;
        return PS1_SETTLE_READ_ID;
    }
};
static VcdSupport gVcdSupport;

static unsigned generation;
static unsigned bdmGetGeneration() { return generation; }
static int ioHasForegroundRequests() { return 0; }
static int cacheHasPendingArt() { return 0; }
static int bgmDiscretionaryIoAllowed() { return 1; }
static void ps1CacheDiscard(ps1_id_cache_t *c) { openNow--; free(c); }
@SETTLE@

static void slice(void)
{
    assert(queuedSlice != NULL);
    void (*run)(void) = queuedSlice;
    queuedSlice = NULL;
    run();
}

int main(void)
{
    /* Two folders' first scans, both past their read budget: their rows are listed and left for idle time. */
    ps1SettleScanBegin("mass0:/ps1ids.bin");
    ps1SettleDefer("mass0:/ps1ids.bin", "0:A1", "A1", PS1_ROW_VCD, "mass0:/POPS", 0);
    ps1SettleDefer("mass0:/ps1ids.bin", "0:A2", "A2", PS1_ROW_VCD, "mass0:/POPS", 0);
    ps1SettleDefer("mass0:/ps1ids.bin", "0:A3*", "A3*", PS1_ROW_VCD, "mass0:/POPS", 0);
    ps1SettleScanBegin("udpfs:/EMBER/ps1ids.bin");
    ps1SettleDefer("udpfs:/EMBER/ps1ids.bin", "B1", "B1", PS1_ROW_CUE, "udpfs:/", 2);
    ps1SettleDefer("udpfs:/EMBER/ps1ids.bin", "B2", "B2", PS1_ROW_CUE, "udpfs:/", 2);
    assert(ps1SettlePending() == 5);

    /* One slice is queued at a time, as background work. */
    ps1SettleSchedule();
    ps1SettleSchedule();
    assert(queuedCount == 1 && queuedName != NULL && !strcmp(queuedName, "PS1 IDs"));

    /* 150 ms a disc, 400 ms a slice: three rows, one cache file opened and written once. */
    slice();
    assert(!strcmp(order, "A1 A2 A3* ") && reads == 3 && noted == 3);
    assert(opens == 1 && closes == 1 && openNow == 0);
    assert(ps1SettlePending() == 2);
    assert(artKicks == 1); /* ids were found: art named by id may exist now */

    /* The next slice finishes the other folder and logs the run. */
    ps1SettleSchedule();
    assert(queuedCount == 2);
    slice();
    assert(!strcmp(order, "A1 A2 A3* B1 B2 ") && opens == 2 && closes == 2 && openNow == 0);
    assert(ps1SettlePending() == 0);
    assert(strstr(lastDiag, "5 discs read while idle (4 with an id), 2 slices") != NULL);
    ps1SettleSchedule();
    assert(queuedCount == 2); /* nothing left: nothing queued */

    /* A rescan of a folder takes its rows back: it lists them again and defers what it still cannot read. */
    ps1SettleScanBegin("mass1:/ps1ids.bin");
    ps1SettleDefer("mass1:/ps1ids.bin", "0:C1", "C1", PS1_ROW_VCD, "mass1:/POPS", 0);
    ps1SettleDefer("mass1:/ps1ids.bin", "0:C2", "C2", PS1_ROW_VCD, "mass1:/POPS", 0);
    ps1SettleScanBegin("mass2:/ps1ids.bin");
    ps1SettleDefer("mass2:/ps1ids.bin", "0:D1", "D1", PS1_ROW_VCD, "mass2:/POPS", 0);
    ps1SettleScanBegin("mass1:/ps1ids.bin");
    assert(ps1SettlePending() == 1);
    ps1SettleDefer("mass1:/ps1ids.bin", "0:C2", "C2", PS1_ROW_VCD, "mass1:/POPS", 0);
    assert(ps1SettlePending() == 2);

    /* A launch stopping the worker: the slice reads nothing. */
    abortNow = 1;
    reads = 0;
    order[0] = '\0';
    ps1SettleSchedule();
    slice();
    assert(reads == 0 && ps1SettlePending() == 2 && openNow == 0);
    abortNow = 0;

    /* Input between enqueue and worker dispatch must not start a disc read. */
    ps1SettleSchedule();
    guiInactiveFrames = 0;
    slice();
    assert(reads == 0 && ps1SettlePending() == 2 && !openNow);
    guiInactiveFrames = 100;

    /* A key press: the slice stops at the next row, and the next idle stretch carries on. */
    pressAfter = 1;
    ps1SettleSchedule();
    slice();
    assert(reads == 1 && !strcmp(order, "D1 ") && ps1SettlePending() == 1 && openNow == 0);
    pressAfter = -1;
    guiInactiveFrames = 100;
    ps1SettleSchedule();
    slice();
    assert(reads == 2 && !strcmp(order, "D1 C2 ") && ps1SettlePending() == 0 && openNow == 0);

    /* A run that found no id leaves the art alone. */
    int kicks = artKicks;
    ps1SettleScanBegin("mass3:/ps1ids.bin");
    ps1SettleDefer("mass3:/ps1ids.bin", "0:E*", "E*", PS1_ROW_VCD, "mass3:/POPS", 0);
    ps1SettleSchedule();
    slice();
    assert(artKicks == kicks && ps1SettlePending() == 0);

    ps1SettleScanBegin("mass3:/ps1ids.bin");
    ps1SettleDefer("mass3:/ps1ids.bin", "0:stale", "stale", PS1_ROW_VCD, "mass3:/POPS", 0);
    ++generation;
    int before = reads;
    ps1SettleSchedule();
    slice();
    assert(reads == before && ps1SettlePending() == 0 && !openNow);

    int prior = opens;
    readCost = 10;
    ps1SettleScanBegin("mass0:/ps1ids.bin");
    ps1SettleDefer("mass0:/ps1ids.bin", "0:Z1", "Z1", PS1_ROW_VCD, "mass0:/POPS", 0);
    ps1SettleDefer("mass0:/ps1ids.bin", "1:Z2", "Z2", PS1_ROW_VCD, "mass0:/POPS0", 0);
    ps1SettleDefer("mass0:/ps1ids.bin", "0:Z3", "Z3", PS1_ROW_VCD, "mass0:/POPS", 0);
    ps1SettleSchedule();
    slice();
    assert(opens == prior + 1 && !openNow && !ps1SettlePending() && !gRoots);

    printf("ps1 settle: scans defer unknown IDs; idle slices read in order, one cache write per folder, "
           "and stop for a key press or a launch\n");
    return 0;
}
'''


bdm = read('src/sources/bdmsupport.cpp')
BDM_HARNESS = r'''
#include <cassert>
#include <cstdlib>
#include <cstdio>
#define LOG(...) ((void)0)
const int BDM_DEVICE_ROOT_MAX = 32, USBMASS_DEVCTL_STOP_ALL = 1;
int gArtAbandoned, gDeinitTerminal, stops;
void fileXioDevctl(const char *, int, void *, int, void *, int) { ++stops; }
struct bdm_device_data_t { char bdmDeviceRoot[32]; int *bdmGames, *bdmPs1Games; };
struct item_list_t { int enabled, mode; void *priv; };
struct BdmSource {
    void cleanUp(item_list_t *, int);
    void shutdown(item_list_t *);
};
''' + ''.join(function_text(bdm, 'bdmsupport.cpp', sig) for sig in (
    'void BdmSource::cleanUp(', 'void BdmSource::shutdown(')) + r'''
int main() {
    BdmSource bdm;
    for (int shutdown = 0; shutdown <= 1; ++shutdown) {
        auto *data = (bdm_device_data_t *)calloc(1, sizeof(bdm_device_data_t));
        data->bdmGames = (int *)malloc(sizeof(int));
        data->bdmPs1Games = (int *)malloc(sizeof(int));
        item_list_t page = {1, 0, data};
        gDeinitTerminal = gArtAbandoned = 1;
        if (shutdown) bdm.shutdown(&page); else bdm.cleanUp(&page, 0);
        assert(page.priv == data && !stops);
        *data->bdmGames = 1;
        *data->bdmPs1Games = 2;
        gArtAbandoned = 0;
        if (shutdown) bdm.shutdown(&page); else bdm.cleanUp(&page, 0);
        assert(!page.priv && stops == shutdown);
    }
}
'''


def compile_and_run(name, program, sanitize):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / (name + '.cpp')
        exe = Path(tmp) / name
        src.write_text(program, encoding='utf-8')
        cc = ['g++', '-std=gnu++17', '-Wall', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-write-strings']
        if sanitize:
            cc += ['-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', '-fno-omit-frame-pointer']
        build = subprocess.run(cc + ['-o', str(exe), str(src)], capture_output=True, text=True)
        if build.returncode != 0:
            failures.append('%s harness did not compile:\n%s' % (name, build.stderr))
            return
        run = subprocess.run([str(exe)], capture_output=True, text=True)
        sys.stdout.write(run.stdout)
        if run.returncode != 0:
            failures.append('%s harness reported failures:\n%s' % (name, run.stderr[-2000:]))


if not failures:
    compile_and_run('bdm_teardown', BDM_HARNESS, True)
    compile_and_run('io_handoff', IO_HARNESS.replace('@IO@', io_functions).replace('@CLASS@', class_text), True)
    compile_and_run('ps1_settle', SETTLE_HARNESS.replace('@HEADER@', settle_header).replace('@SETTLE@', settle_body), True)

if failures:
    print('I/O handoff checks FAILED:')
    for failure in failures:
        print(' - ' + failure)
    sys.exit(1)
