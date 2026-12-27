"""Pin the order the art worker reads pictures in, and what a failed read may claim.

The picture the screen needs soonest is read first: the selected cover before its neighbours (#772), then the
background, the small pictures, and last the covers ahead of the screen (#835). The drawing code gives each picture its
place in cache_entry_t::rank, anew every frame, so a cover scrolled into the middle needs no moving within the queue.
What a frame does not ask for any more is dropped; tests/host/test_ps1art.cpp covers that with the real cache.

The harness compiles the production text of include/artqueue.h and src/gfx/artqueue.cpp, not a copy.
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


theme_cfg = read('misc/conf_theme_OPL.cfg')
if re.search(r'^info1[12]:\s*\n(?:[^\n]*\n){0,8}\s*default=(?:APP|ELF)\b', theme_cfg, re.M):
    failures.append('conf_theme_OPL.cfg: #Media/#Format must default to missing instead of APP/ELF')
bgm_src = read('src/core/bgm.cpp')
if 'artMayExist' not in bgm_src[bgm_src.index('void bgmFocusTick('):bgm_src.index('ioPutRequest(IO_CUSTOM_SIMPLEACTION')]:
    failures.append('bgm.cpp: bgmFocusTick must gate on artMayExist before queuing I/O when theme BGM is already playing')

# The order of the ranks themselves.
texcache_h = read('include/texcache.h')
ranks = [int(re.search(r'constexpr int ART_RANK_%s = (\d+);' % name, texcache_h).group(1))
         for name in ('SELECTED', 'VISIBLE', 'BACKGROUND', 'ICON', 'AHEAD', 'LAST')]
if ranks != sorted(set(ranks)):
    failures.append('texcache.h: selected, visible, background, icon, ahead, last: each rank must come after the one before')

artqueue = read('src/gfx/artqueue.cpp')
functions = artqueue[artqueue.index('void ArtQueue::push('):]
_hdr = read('include/artqueue.h')
class_text = _hdr[_hdr.index('class ArtQueue'):_hdr.index('#endif')]

# Exercise the worker's actual failure path without a console decoder.
worker = read('src/gfx/artload.cpp')
errors = read('include/textures.h')
functions += errors[errors.index('constexpr int ERR_BAD_FILE'):errors.index('int texLookupInternalTexId')]
functions += '''
struct FailedSlot { int lastUsed, failEpoch, sourceMode, bothAbsent; char key[128], altKey[128]; };
struct FailedRequest { FailedSlot *entry; int abortRequested, failEpoch, cache; const char *value; int primaryIsName; const char *altValue; };
static struct { int transientFail, paused; void noteRead(int, int, const char *, bool failed) { paused += failed; } } gArtW;
static void cacheClearItem(FailedSlot *slot, int) { slot->lastUsed = -1; }
static void artReleaseRequest(FailedRequest *, int) {}
static void publishFailure(FailedRequest *req, int result) {
    bool usedAlt = false;
''' + worker.split('texFree(&staged); // our own pixels', 1)[1].split('\n', 1)[1].split('\n    }\n    gArtW.noteRead(', 1)[0] + '''
}
'''

HARNESS = r'''
#include <initializer_list>
#include <stdio.h>
#include <string.h>

static void DIntr(void) {}
static void EIntr(void) {}

struct cache_entry_t { int rank; };
@BUSES@
typedef struct load_image_request {
    struct load_image_request *next;
    cache_entry_t *entry;
    unsigned char sio2;
    const char *value;
} load_image_request_t;

@CLASS@
static ArtQueue gArtQ;

@FUNCTIONS@

static int failed = 0;

static void expect(const char *what, std::initializer_list<const char *> want)
{
    for (const char *name : want) {
        load_image_request_t *req = gArtQ.pop();
        if (req == NULL || strcmp(req->value, name) != 0) {
            printf("FAIL %s: %s came, expected %s\n", what, req ? req->value : "nothing", name);
            failed = 1;
        }
        if (req != NULL && (gArtQ.current() != req || !gArtQ.active())) {
            printf("FAIL %s: the queue must know the request being read\n", what);
            failed = 1;
        }
        gArtQ.release();
    }
}

static void check(const char *what, bool ok)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failed = 1;
    }
}

static bool isB(const load_image_request_t *req) { return req->value[0] == 'B'; }

int main(void)
{
    for (int result : {ERR_BAD_FILE, ERR_BAD_DEPTH, ERR_BAD_DIMENSION, ERR_FILE_IO, ERR_BAD_DATA}) {
        FailedSlot slot = {1, 0};
        FailedRequest req = {&slot, 0, 42};
        publishFailure(&req, result);
        bool retry = result == ERR_FILE_IO || result == ERR_BAD_DATA;
        if (slot.lastUsed != (retry ? -1 : 0) || slot.failEpoch != (retry ? 0 : 42) || gArtW.paused != retry)
            return 1;
        gArtW.paused = 0;
        req.abortRequested = 1;
        publishFailure(&req, result);
        if (slot.lastUsed != -1 || gArtW.paused) // a cancelled read says nothing about the picture
            return 1;
    }

    cache_entry_t slot[5] = {{4}, {3}, {2}, {1}, {0}};
    load_image_request_t a = {NULL, &slot[0], 0, "A"}, b = {NULL, &slot[1], 0, "B"}, c = {NULL, &slot[2], 0, "C"};
    load_image_request_t d = {NULL, &slot[3], 0, "D"}, e = {NULL, &slot[4], 0, "E"};

    // Scrolling from A to E: the cover the cursor is on is read first, then the ones nearest to it (#772).
    for (load_image_request_t *req : {&a, &b, &c, &d, &e})
        gArtQ.push(req);
    check("five are waiting", gArtQ.queued() == 5 && !gArtQ.active());
    expect("scrolled to E", {"E", "D"});
    // The cursor turns back to B while the others still wait.
    slot[0].rank = 1, slot[1].rank = 0, slot[2].rank = 1;
    expect("turned back to B", {"B", "A", "C"}); // as near as each other: the one asked for first goes first
    check("all read", gArtQ.pop() == NULL && gArtQ.queued() == 0);

    // A cover on an MMCE card is not started while a direction is held (#340); one on MX4SIO or any other drive is.
    a.sio2 = ART_BUS_MMCE;
    b.sio2 = ART_BUS_MX4SIO;
    slot[0].rank = 0;
    gArtQ.push(&a);
    gArtQ.push(&b);
    gArtQ.setNavActive(true);
    expect("direction held", {"B"});
    check("the MMCE card waits", gArtQ.pop() == NULL && gArtQ.queued() == 1);
    gArtQ.setNavActive(false);
    expect("released", {"A"});

    // A launch starts nothing more until it is called off.
    gArtQ.push(&c);
    gArtQ.holdStarts();
    check("launch holds", gArtQ.holding() && gArtQ.pop() == NULL);
    gArtQ.resumeStarts();
    expect("launch called off", {"C"});

    // Taking requests out leaves the others in their order.
    slot[1].rank = 7;
    for (load_image_request_t *req : {&a, &b, &c, &d})
        gArtQ.push(req);
    check("only B is taken out", gArtQ.detach(isB) == &b && b.next == NULL && gArtQ.queued() == 3);
    slot[0].rank = 2, slot[2].rank = 1, slot[3].rank = 1;
    expect("the rest", {"C", "D", "A"});
    gArtQ.push(&a);
    gArtQ.push(&b);
    int n = 0;
    for (load_image_request_t *req = gArtQ.detach(NULL); req != NULL; req = req->next)
        n++;
    check("everything is taken out", n == 2 && gArtQ.queued() == 0 && gArtQ.pop() == NULL);

    if (!failed)
        printf("art queue order: soonest needed first, pad bus waits, launch holds, dropped requests leave cleanly\n");
    return failed;
}
'''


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


# A popped request goes straight to the drive: nothing between the two waits for the music buffer or anything else.
if not re.search(r'break; // nothing it may start now\n\n\s*cacheLoadImage\(req\);', worker):
    failures.append('artload.cpp: the art worker must read a popped request at once')

if not failures:
    compile_and_run('art_queue_order', HARNESS.replace('@BUSES@', re.search(r'enum \{ ART_BUS_OTHER[^}]*\};', texcache_h).group(0)).replace('@CLASS@', class_text).replace('@FUNCTIONS@', functions))

if failures:
    print('Art queue order checks FAILED:')
    for failure in failures:
        print(' - ' + failure)
    sys.exit(1)
