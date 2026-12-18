"""Pin the #835 fixes: art that keeps up while browsing.

#835 (USB): covers arrive late while scrolling, and the last game's background stays on screen for a
moment after every switch. This file pins the parts of the fix that are source rules rather than
timings.

1. An ART folder listing finishes once started. The listing (artindex) is what answers a missing
   picture from RAM instead of a walk over the whole folder, and on a big USB folder it costs a few
   seconds once. It used to share the request's abortRequested flag, which every focus change sets,
   so each game change threw away a half-done listing and the next background began it again from the
   first entry. Only a launch and a cleared list, theme switch or remount may stop it (a removed
   device bumps the index generation). MX4SIO keeps the request's flag: its listing shares the pad's
   bus, so scrolling must still stop it.

2. A read-ahead survives the focus change that makes it useful. cachePruneStaleFocusArt runs inside
   updateFocus, before the row the user moved onto can adopt the read in flight, and it used to stop
   every stale read that was not a cover at once -- so a read-ahead icon died exactly when its row was
   selected. A request only the read-ahead (ART_REQUEST_LOOKAHEAD) has asked for is marked speculative
   and gets the timed rule covers have; an ordinary request that adopts it clears the mark. The
   artAbortStaleInFlight harness below is compiled from the production text.

3. A List asks for the background in the same frame as the cover. The cover is a priority request
   (front of the queue) and the background an ordinary one (back), so the worker reads them back to
   back. Holding the background until the cover had landed only left the worker idle in between, and
   kept the last game's background up for as long as a cover backed off after failed reads. Coverflow
   keeps its hold: its visible neighbours must queue before a full-screen read.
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
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)\s*\{', source, re.M)
    if match is None:
        failures.append('%s: %s...) not found' % (where, signature))
        return ''
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


artload = read('src/gfx/artload.cpp')

# --- 1. The ART listing's own stop flag ---------------------------------------------------------
if 'artIndexSetAbortFlag(req->sio2 ? &req->abortRequested : &sArtSweepStop);' not in artload:
    failures.append('artload.cpp: the ART listing must stop on sArtSweepStop (on SIO2, on the request flag), '
                    'not on every focus change')
if re.search(r'artIndexSetAbortFlag\(&req->abortRequested\)', artload):
    failures.append('artload.cpp: the ART listing is tied to the request flag again -- a focus change throws '
                    'a half-done listing away (#835)')

for signature in ('void cacheShutdownArtLoads(', 'int cacheCancelPendingImageLoadsTimed('):
    body = function_text(artload, 'artload.cpp', signature)
    if body and 'sArtSweepStop = 1;' not in body:
        failures.append('artload.cpp: %s...) must stop an ART listing in progress (sArtSweepStop = 1)' % signature)

# A focus change must not stop a listing: neither stale-focus path may touch the flag.
for signature in ('static void artAbortStaleInFlight(', 'void cachePruneStaleFocusArt('):
    body = function_text(artload, 'artload.cpp', signature)
    if body and 'sArtSweepStop' in body:
        failures.append('artload.cpp: %s...) must not stop an ART listing -- a focus change is not a reason' % signature)
texcache = read('src/gfx/texcache.cpp')
if 'sArtSweepStop' in texcache:
    failures.append('texcache.cpp: "latest background wins" must not stop an ART listing')

# The reset comes before every early-out, so a cancel after it is never lost.
load = function_text(artload, 'artload.cpp', 'static void cacheLoadImage(')
if load:
    reset = load.find('sArtSweepStop = 0;')
    latch = load.find('if (gArtW.loadsCancelled)')
    abort = load.find('if (req->abortRequested)')
    if reset < 0 or latch < 0 or abort < 0 or not reset < latch < abort:
        failures.append('artload.cpp: cacheLoadImage must reset sArtSweepStop before its early-outs '
                        '(the launch latch and the abortRequested check)')

# --- 2. Read-ahead requests and the stale-focus abort ---------------------------------------------
artqueue = read('include/artqueue.h')
if not re.search(r'unsigned char speculative;', artqueue):
    failures.append('artqueue.h: load_image_request_t lost its speculative mark')
if 'req->speculative = lookahead ? 1 : 0;' not in texcache:
    failures.append('texcache.cpp: a request must be born speculative exactly when the read-ahead makes it')
if texcache.count('if (!lookahead)\n                            req->speculative = 0;') != 2:
    failures.append('texcache.cpp: both adoption paths (row ids and reunion by value) must clear the speculative '
                    'mark when an ordinary request adopts the read')


def compile_and_run(name, program):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / (name + '.cpp')
        exe = Path(tmp) / (name + ('.exe' if sys.platform == 'win32' else ''))
        src.write_text(program, encoding='utf-8')
        build = subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wno-unused-function', '-o', str(exe), str(src)],
                               capture_output=True, text=True, check=False)
        if build.returncode != 0:
            failures.append('%s harness did not compile:\n%s' % (name, build.stderr))
            return
        run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        sys.stdout.write(run.stdout)
        if run.returncode != 0:
            failures.append('%s harness reported failures' % name)


STALE = r"""
#include <cstdio>
#include <cstring>
#include <ctime>
struct Cache { const char *s; const char *suffix() const { return s; } };
struct Req { unsigned int focusEpoch; Cache *cache; volatile int abortRequested; unsigned char speculative; };
typedef Req load_image_request_t;
static struct { int running = 1; } gArtW;
static Req *cur;
static struct { Req *current() { return cur; } } gArtQ;
static clock_t fakeNow;
#define clock() fakeNow
static void DIntr() {}
static void EIntr() {}
constexpr unsigned int ART_STALE_COV_ABORT_US = 400 * 1000;
static volatile clock_t sArtLoadStart = 0;
static volatile int sArtLoadStartValid = 1;
@FUNCTION@
static int failed;
// keep: the epoch the caller keeps (the request is from epoch 1). force/timed: the call's flags.
static void expect(const char *what, const char *suffix, int speculative, unsigned int keep, int force, int timed,
                   long elapsedUs, int want) {
    Cache cache{suffix};
    Req req{1, &cache, 0, (unsigned char)speculative};
    cur = &req;
    sArtLoadStart = 0;
    fakeNow = (clock_t)elapsedUs;
    artAbortStaleInFlight(keep, force, timed);
    if (req.abortRequested != want) {
        printf("FAIL %s: abortRequested %d, want %d\n", what, req.abortRequested, want);
        failed = 1;
    }
}
int main() {
    // The focus change itself (cachePruneStaleFocusArt): the old selection's own pictures stop at once,
    // a cover or a read-ahead waits for its row's request to adopt it.
    expect("stale background", "BG", 0, 2, 0, 0, 0, 1);
    expect("stale screenshot", "SCR2", 0, 2, 0, 0, 0, 1);
    expect("stale icon", "ICO", 0, 2, 0, 0, 0, 1);
    expect("stale cover", "COV", 0, 2, 0, 0, 0, 0);
    expect("read-ahead icon", "ICO", 1, 2, 0, 0, 0, 0);
    expect("read-ahead cover", "COV", 1, 2, 0, 0, 0, 0);
    // Every frame after (cacheTickArt): an unadopted cover or read-ahead stops once it has run 400 ms.
    expect("read-ahead icon at 100 ms", "ICO", 1, 2, 0, 1, 100000, 0);
    expect("read-ahead icon at 400 ms", "ICO", 1, 2, 0, 1, 400000, 1);
    expect("stale cover at 399 ms", "COV", 0, 2, 0, 1, 399000, 0);
    expect("stale cover at 400 ms", "COV", 0, 2, 0, 1, 400000, 1);
    // The Info switch (cacheAbortStaleFocusArt) stops everything stale at once.
    expect("Info switch, read-ahead", "LGO", 1, 2, 1, 1, 0, 1);
    expect("Info switch, cover", "COV", 0, 2, 1, 1, 0, 1);
    // A read that belongs to the kept selection is never stopped.
    expect("current background", "BG", 0, 1, 1, 1, 999999, 0);
    if (!failed)
        printf("stale abort: old selection's pictures stop at once; covers and read-aheads get the timed rule\n");
    return failed;
}
"""

# --- 3. The List background is not held behind the cover ----------------------------------------
elems = read('src/gfx/themeelems.cpp')
draw = function_text(elems, 'themeelems.cpp', 'void drawGameImage(')
if draw:
    start = draw.find('if (gTheme->itemsList != NULL && gTheme->itemsList->extended != NULL) {')
    flow = draw.find('} else if (gTheme->coverflow != NULL) {', start)
    gate = draw.find('if (coverflowCoverSettled)', flow)
    request = draw.find('texture = getGameImageTexture(gameImage->cache, menu->item->userdata, &item->item);', gate)
    if min(start, flow, gate, request) < 0:
        failures.append('themeelems.cpp: drawGameImage no longer has the List/Coverflow background branches this test reads')
    else:
        list_part, flow_part = draw[start:flow], draw[flow:gate]
        if 'coverflowCoverSettled = 0' in list_part or 'thmCoverPending(' in list_part:
            failures.append('themeelems.cpp: a List holds its background behind the cover again -- the worker idles '
                            'between them, and a cover in failure backoff keeps the last background up (#835)')
        if list_part.count(', &item->item, 1);') != 2:
            failures.append('themeelems.cpp: a List must still ask for the cover (ItemCover or decorator) at priority '
                            'before its background')
        if 'coverflowCoverSettled = 0' not in flow_part:
            failures.append('themeelems.cpp: Coverflow must still hold its background until the selected cover settles')

stale_fn = function_text(artload, 'artload.cpp', 'static void artAbortStaleInFlight(')
if stale_fn and not failures:
    compile_and_run('stale_abort', STALE.replace('@FUNCTION@', stale_fn))

if failures:
    for failure in failures:
        print('FAIL', failure)
    sys.exit(1)
print('art browse speed: the ART listing runs to the end unless a launch, a cleared list or a removed device stops it')
