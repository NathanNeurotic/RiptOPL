"""A launch stops the I/O worker instead of draining it, a save runs next, and a stopped scan keeps what it read.

#765 on hardware: a USB launch hung after the handoff screen, and device lists took minutes. Both came from the one
serial I/O worker:

1. The launch drain RAN every queued request (a list rebuild per device) before tearing the devices down, then gave
   up on a timer with one of them still running. IoQueue::quiesce drops what has not started, asks the running one
   to stop (ioAbortRequested), and waits for it, sleeping, with the handoff screen naming it after a second. A save
   the user waits on goes right behind the running request (putFront), not behind every queued rescan.
2. A scan the launch stopped threw away what it had read, and games.bin was written only by a scan that finished,
   so a big folder on a slow card read every disc again at each boot. A stopped scan now keeps its reads
   (ps1CacheCloseKeep, saveISOScanProgress), and a long one saves them every few seconds as it goes.

This compiles the real IoQueue methods (src/platform/ioman.cpp against include/ioqueue.h) on the host against stubs,
and checks the call sites that tie them together. test_game_list_cache.py runs scanForISO's saves and
test_ps1_retrogem_metadata.py the PS1 id cache's.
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

io_functions = ''.join(function_text(ioman, 'src/platform/ioman.cpp', sig) for sig in (
    'io_request_handler_t IoQueue::findHandler(',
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
if 'vcdInvalidateGameIdsUnder("mass")' not in hook or 'vcdInvalidateGameIds();' in hook:
    failures.append('menuUpdateHook: a BDM hotplug may only forget the ids of BDM rows')
for rel in ('src/app/settingsio.cpp', 'src/ui/menusys.cpp'):
    if 'guiHandleDeferedSave(' not in read(rel):
        failures.append('%s: a settings save must go to the front of the queue (guiHandleDeferedSave)' % rel)
for rel, scan in (('src/sources/vcdsupport.cpp', 'static void vcdSettleScanIds('),
                  ('src/sources/cuesupport.cpp', 'static int cueFillGameListUnsorted(')):
    body = function_text(read(rel), rel, scan)
    if not re.search(r'ioAbortRequested\(\)\) \{\n(\s*//.*\n)*\s*ps1CacheCloseKeep\(', body):
        failures.append('%s: a scan a launch stops must keep the ids it read and every row it did not reach' % scan)
    if 'ps1CacheSave(' not in body or 'PS1_SCAN_SAVE_INTERVAL' not in body:
        failures.append('%s: a long scan must save the ids it has read as it goes' % scan)
cue_dir = function_text(read('src/sources/cuesupport.cpp'), 'src/sources/cuesupport.cpp', 'int cueScanDir(')
if 'cueRememberImage(de->d_name, isGame)' not in cue_dir or 'ioAbortRequested())\n            goto scan_failed;' not in cue_dir:
    failures.append('cueScanDir: a folder probed must be remembered at once, and a launch must end the probes')
supportbase = read('src/sources/supportbase.cpp')
iso = function_text(supportbase, 'src/sources/supportbase.cpp', 'static int scanForISO(')
stop = iso.find('if (stopped) {')
if 'ioAbortRequested()' not in iso or stop < 0 or 'saveISOScanProgress(' not in iso[stop:iso.find('return -1;', stop)]:
    failures.append('scanForISO: a stopped scan must keep the discs it read in games.bin')
if 'ISO_SCAN_SAVE_INTERVAL' not in iso:
    failures.append('scanForISO: a long scan must save its progress as it goes')
listing = function_text(supportbase, 'src/sources/supportbase.cpp', 'int sbReadList(')
if listing.find('if (ioAbortRequested()) {') < 0 or listing.find('if (ioAbortRequested()) {') > listing.find('free(*list);'):
    failures.append('sbReadList: a stopped scan must keep the page\'s list, not publish part of one')

# The real class declaration, minus its includes; private members are opened up so the harness can seed state.
class_text = '#define private public\n' + ''.join(
    line for line in read('include/ioqueue.h').splitlines(True) if not line.startswith('#include')) + '#undef private\n'

IO_HARNESS = r'''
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
/* The worker takes the head: what workerLoop does before process(). */
static void startHead(void)
{
    q.currentType_ = q.head_->type;
    q.currentData_ = q.head_->data;
    q.currentName_ = q.head_->name;
    q.currentSince_ = clock();
    q.current_ = q.head_;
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
    if (q.putFront(IO_CUSTOM_SIMPLEACTION, (void *)&saveSettings) != IO_ERR_IO_BLOCKED || length() != 3) {
        printf("FAIL putFront must refuse on a blocked queue, like put\n");
        failed = 1;
    }

    /* The launch: the running scan finishes after 700 ms; the three queued requests never run. */
    reset();
    q.put(IO_MENU_UPDATE_DEFFERED, &usbMode);
    startHead();
    q.put(IO_CUSTOM_SIMPLEACTION, (void *)&scanDevice, "MX4SIO Games");
    q.put(IO_CUSTOM_SIMPLEACTION, (void *)&scanDevice, "HDD Games");
    q.putFront(IO_CUSTOM_SIMPLEACTION, (void *)&saveSettings);
    workerMs = 700;
    int idle = q.quiesce(20000, waitFrame);
    if (!idle || q.head_ != NULL || !q.blocked_ || !q.abortRequested() || q.pendingByType_[IO_CUSTOM_SIMPLEACTION] != 0 ||
        q.pendingByType_[IO_MENU_UPDATE_DEFFERED] != 0) {
        printf("FAIL quiesce: idle %d head %p blocked %d abort %d\n", idle, (void *)q.head_, q.blocked_, q.abort_);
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
        printf("io handoff: saves jump the queue, a launch drops the queue and waits for one request\n");
    return failed;
}
'''

def compile_and_run(name, program, sanitize):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / (name + '.cpp')
        exe = Path(tmp) / name
        src.write_text(program, encoding='utf-8')
        cc = ['g++', '-std=gnu++17', '-Wall', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-write-strings']
        if sanitize:
            cc += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        build = subprocess.run(cc + ['-o', str(exe), str(src)], capture_output=True, text=True)
        if build.returncode != 0:
            failures.append('%s harness did not compile:\n%s' % (name, build.stderr))
            return
        run = subprocess.run([str(exe)], capture_output=True, text=True)
        sys.stdout.write(run.stdout)
        if run.returncode != 0:
            failures.append('%s harness reported failures:\n%s' % (name, run.stderr[-2000:]))


if not failures:
    compile_and_run('io_handoff', IO_HARNESS.replace('@IO@', io_functions).replace('@CLASS@', class_text), True)

if failures:
    print('I/O handoff checks FAILED:')
    for failure in failures:
        print(' - ' + failure)
    sys.exit(1)
