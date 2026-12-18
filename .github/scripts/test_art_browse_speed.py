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
   and gets the timed rule covers have; an ordinary request that adopts it clears the mark. A
   background read ahead is the exception: it is the longest read there is, so any move stops it at
   once, and so does any real request queued while it runs (cacheAbortSpeculativeBackground). The
   harness below is compiled from the production text.

3. A List asks for the background in the same frame as the cover. The cover is a priority request
   (front of the queue) and the background an ordinary one (back), so the worker reads them back to
   back. Holding the background until the cover had landed only left the worker idle in between, and
   kept the last game's background up for as long as a cover backed off after failed reads. Coverflow
   keeps its hold: its visible neighbours must queue before a full-screen read.

4. The rows next to the selection are read ahead while the device is idle. c6222efd removed the old
   warming (17 to 34 speculative reads queued per selection, ahead of the background) and left every
   row scrolled onto a cold read. thmReadAheadNeighbourArt runs after the page is drawn, only while
   nothing is pending, one read per frame, only on BDM and HDD pages whose ART folder is already
   listed (a neighbour with no art then costs no device access), never on SIO2, from the selection
   outward with the direction of travel first, and at most ART_READ_AHEAD_DEPTH and (count - 1) / 2
   rows per side. Coverflow wraps like its carousel. Last comes one background: the row the user is
   heading for. The harness below is compiled from the production text.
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
// The request in flight (from the kept selection) when a real request is queued.
static void giveWay(const char *what, const char *suffix, int speculative, int want) {
    Cache cache{suffix};
    Req req{1, &cache, 0, (unsigned char)speculative};
    cur = &req;
    cacheAbortSpeculativeBackground();
    if (req.abortRequested != want) {
        printf("FAIL real request queued, %s: abortRequested %d, want %d\n", what, req.abortRequested, want);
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
    // A background only read ahead is the longest read there is: any move stops it at once.
    expect("read-ahead background", "BG", 1, 2, 0, 0, 0, 1);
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
    expect("current read-ahead background", "BG", 1, 1, 1, 1, 999999, 0);
    // A real request queued (cacheGetTextureEx): only a background that is only read ahead gives way.
    giveWay("read-ahead background", "BG", 1, 1);
    giveWay("selected game's background", "BG", 0, 0);
    giveWay("read-ahead cover", "COV", 1, 0);
    giveWay("read-ahead icon", "ICO", 1, 0);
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

# --- 4. Neighbour read-ahead ---------------------------------------------------------------------
menusys = read('src/ui/menusys.cpp')
render = function_text(menusys, 'menusys.cpp', 'static void menuRenderElements(')
if render:
    drawn = render.find('elem->drawElem(selected_item, row, rowConfig, elem);')
    hook = render.find('if (!info)\n        thmReadAheadNeighbourArt(elems, selected_item, row);')
    release = render.rfind('SignalSema(menuSemaId);')
    if not 0 <= drawn < hook < release:
        failures.append('menusys.cpp: the read-ahead must run on main pages after every element has drawn (so all art '
                        'on screen is stamped) and inside menuSemaId')
if 'if (lookahead)\n            gArtW.readAhead++;' not in texcache:
    failures.append('texcache.cpp: the HUD L counter must count read-ahead requests, and only those')
if 'gArtW.readAhead++; // HUD: L\n        else\n            cacheAbortSpeculativeBackground();' not in texcache:
    failures.append('texcache.cpp: every real request queued must stop a background that is only read ahead, so '
                    'nothing the user is looking at waits behind the longest read there is')
coverflow = read('src/gfx/coverflow.cpp')
if 'return elem != NULL && elem->drawElem == &drawCoverFlow;' not in coverflow:
    failures.append('coverflow.cpp: thmIsCoverflowElem must recognise the carousel by its draw function')
ahead_start = elems.find('constexpr int ART_READ_AHEAD_DEPTH')
ahead_end = elems.find('void drawItemsList(')
ahead = elems[ahead_start:ahead_end] if 0 <= ahead_start < ahead_end else ''
if not ahead:
    failures.append('themeelems.cpp: the neighbour read-ahead (ART_READ_AHEAD_DEPTH .. drawItemsList) is missing')
elif 'elem->type == ELEM_TYPE_COVERFLOW' in ahead:
    failures.append('themeelems.cpp: a Coverflow element is typed GAME_IMAGE -- ELEM_TYPE_COVERFLOW never matches, '
                    'use thmIsCoverflowElem')

AHEAD = r"""
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <set>
#include <string>
#include <utility>
#include <vector>
enum { BDM_MODE = 0, BDM_MODE7 = 7, ETH_MODE = 8, HDD_MODE = 9, MMCE_MODE = 11, FAV_MODE = 12 };
enum { ELEM_TYPE_ITEMS_LIST = 1, ELEM_TYPE_GAME_IMAGE = 2, ELEM_TYPE_COVERFLOW = 3, ELEM_TYPE_BACKGROUND = 4 };
constexpr int ART_REQUEST_LOOKAHEAD = 2;
constexpr int COVER_ART_PSBBN = 1;
#define ART_PSBBN_SUFFIX "PSBBN"
struct GSTEXTURE { int unused; };
struct image_cache_t {
    char tag; int n; const char *pre; const char *suf; bool rel; bool hidden;
    int count() const { return n; }
    const char *prefix() const { return pre; }
    const char *suffix() const { return suf; }
    bool isPrefixRelative() const { return rel; }
};
struct mutable_image_t { image_cache_t *cache; };
struct menu_list;
struct submenu_list;
struct config_set_t;
struct theme_element_t {
    int type; void *extended; theme_element_t *next; bool coverflow;
    void (*drawElem)(menu_list *, submenu_list *, config_set_t *, theme_element_t *);
};
struct theme_elems_t { theme_element_t *first; };
struct items_list_t { mutable_image_t *decoratorImage; int hidden; theme_element_t *coverElem; };
struct submenu_item { int id; int isFolder; };
struct submenu_list { submenu_item item; submenu_list *prev, *next; };
struct item_list_t { int mode; void *source; };
struct menu_item { void *userdata; submenu_list *submenu, *last; int icon_id; };
struct menu_list { menu_item *item; };
static void drawGameImage(menu_list *, submenu_list *, config_set_t *, theme_element_t *) {}
static void drawStaticImage(menu_list *, submenu_list *, config_set_t *, theme_element_t *) {}

static int gEnableArt = 1, gCoverArt = 0;
static bool pending, refuse, busyMusic, sio2, redirect;
static theme_element_t *altElem;
static std::set<std::string> listedDirs;
static std::set<std::pair<image_cache_t *, int>> inRam;
static std::vector<std::pair<image_cache_t *, int>> asked;
static GSTEXTURE tex;
static int failed;

static int artIndexListed(const char *path) {
    std::string dir(path);
    const std::string tail = "/x.png";
    if (dir.size() <= tail.size() || dir.compare(dir.size() - tail.size(), tail.size(), tail) != 0) {
        printf("FAIL probe %s is not <folder>/x.png\n", path);
        failed = 1;
        return 0;
    }
    return listedDirs.count(dir.substr(0, dir.size() - tail.size())) != 0;
}
static int cacheHasPendingArt() { return pending; }
static int bgmDiscretionaryIoAllowed() { return !busyMusic; }
static int cacheRequestIsSIO2(item_list_t *, const char *value) { return value == NULL && sio2; }
static int isHiddenArtworkCache(const image_cache_t *cache) { return cache->hidden; }
static int thmElemSkipsDevice(theme_element_t *, int) { return 0; }
static int thmIsCoverflowElem(const theme_element_t *elem) { return elem != NULL && elem->coverflow; }
static theme_element_t *thmGetElemForItem(menu_list *, submenu_list *item, theme_element_t *elem) {
    return redirect && (item->item.id & 1) ? altElem : elem; // a Favourites row of another kind
}
static theme_element_t *thmFindElemBySuffix(theme_elems_t *family, const char *suffix, theme_element_t *) {
    for (theme_element_t *e = family->first; e != NULL; e = e->next)
        if (e->type == ELEM_TYPE_GAME_IMAGE && !strcmp(((mutable_image_t *)e->extended)->cache->suffix(), suffix))
            return e;
    return NULL;
}
static GSTEXTURE *getGameImageTextureEx(image_cache_t *cache, void *, submenu_item *item, int isPriority) {
    if (isPriority != ART_REQUEST_LOOKAHEAD) {
        printf("FAIL a read-ahead must be an ART_REQUEST_LOOKAHEAD request, got %d\n", isPriority);
        failed = 1;
    }
    if (inRam.count({cache, item->id}))
        return &tex; // in RAM: the call stamps it, nothing is read
    asked.push_back({cache, item->id});
    if (!refuse)
        pending = true;
    return NULL;
}
struct Source { bool hasPrefix() { return true; } const char *prefix(item_list_t *) { return "mass0:/"; } };
static Source source;
static Source *gsOf(item_list_t *) { return &source; }

@CODE@

static submenu_list rows[40];
static menu_item page;
static menu_list menu{&page};
static item_list_t list{BDM_MODE, &source};

static void makeRows(int n) {
    for (int i = 0; i < n; i++)
        rows[i] = submenu_list{{i, 0}, i ? &rows[i - 1] : NULL, i + 1 < n ? &rows[i + 1] : NULL};
    page = menu_item{&list, &rows[0], &rows[n - 1], 0};
}
static void reset(int n) {
    makeRows(n);
    list = item_list_t{BDM_MODE, &source};
    gEnableArt = 1, gCoverArt = 0;
    pending = refuse = busyMusic = sio2 = redirect = false;
    listedDirs = {"mass0:/ART"};
    inRam.clear();
    asked.clear();
    sReadAheadLast = NULL, sReadAheadBackward = false, sReadAheadRun = 0; // a fresh page: nothing seen yet
}
// The user moves through `path` (row numbers) without anything being read on the way.
static void visit(theme_elems_t *family, std::initializer_list<int> path) {
    bool held = pending;
    pending = true;
    for (int at : path)
        thmReadAheadNeighbourArt(family, &menu, &rows[at]);
    pending = held;
}
// One move, from `from` to `to`: the direction of travel is known.
static void moveTo(theme_elems_t *family, int from, int to) { visit(family, {from, to}); }
// One frame per read: each read lands before the next frame. The order the reads were asked in.
static std::string browse(theme_elems_t *family, int at) {
    std::string order;
    for (int frame = 0; frame < 80; frame++) {
        size_t before = asked.size();
        thmReadAheadNeighbourArt(family, &menu, &rows[at]);
        if (asked.size() == before)
            break;
        if (asked.size() != before + 1) {
            printf("FAIL frame %d asked for %d reads, want one\n", frame, (int)(asked.size() - before));
            failed = 1;
        }
        inRam.insert(asked.back());
        pending = false;
        char one[16];
        snprintf(one, sizeof(one), "%s%c%d", order.empty() ? "" : " ", asked.back().first->tag, asked.back().second);
        order += one;
    }
    return order;
}
static void expect(const char *what, const std::string &got, const char *want) {
    if (got != want) {
        printf("FAIL %s:\n  got  [%s]\n  want [%s]\n", what, got.c_str(), want);
        failed = 1;
    }
}

int main() {
    image_cache_t cov{'C', 20, "ART", "COV", true, false}, ico{'I', 20, "ART", "ICO", true, false};
    image_cache_t small{'C', 7, "ART", "COV", true, false}, apps{'A', 20, "APPS", "COV", true, false};
    mutable_image_t covImg{&cov}, icoImg{&ico}, smallImg{&small}, appsImg{&apps};
    theme_element_t covElem{ELEM_TYPE_GAME_IMAGE, &covImg, NULL, false};
    theme_element_t smallElem{ELEM_TYPE_GAME_IMAGE, &smallImg, NULL, false};
    theme_element_t appsElem{ELEM_TYPE_GAME_IMAGE, &appsImg, NULL, false};
    items_list_t plain{NULL, 0, &covElem}, decorated{&icoImg, 0, NULL}, hiddenList{&icoImg, 1, NULL};
    items_list_t smallList{NULL, 0, &smallElem};
    theme_element_t plainElem{ELEM_TYPE_ITEMS_LIST, &plain, &covElem, false};
    theme_element_t decoratedElem{ELEM_TYPE_ITEMS_LIST, &decorated, &covElem, false};
    theme_element_t hiddenElem{ELEM_TYPE_ITEMS_LIST, &hiddenList, &covElem, false};
    theme_element_t smallListElem{ELEM_TYPE_ITEMS_LIST, &smallList, &smallElem, false};
    theme_element_t flowElem{ELEM_TYPE_GAME_IMAGE, &covImg, NULL, true}; // a Coverflow is typed GAME_IMAGE
    theme_elems_t listPage{&plainElem}, decoratedPage{&decoratedElem}, hiddenPage{&hiddenElem};
    theme_elems_t smallPage{&smallListElem}, flowPage{&flowElem};
    altElem = &appsElem;
    image_cache_t bg{'B', 2, "ART", "BG", true, false}, themeBg{'B', 2, "ART", "BG", false, false};
    mutable_image_t bgImg{&bg}, themeBgImg{&themeBg};
    theme_element_t listBg{ELEM_TYPE_BACKGROUND, &bgImg, &plainElem, false, drawGameImage};
    theme_element_t flowBg{ELEM_TYPE_BACKGROUND, &bgImg, &flowElem, false, drawGameImage};
    theme_element_t staticBg{ELEM_TYPE_BACKGROUND, &bgImg, &plainElem, false, drawStaticImage};
    theme_element_t pathBg{ELEM_TYPE_BACKGROUND, &themeBgImg, &plainElem, false, drawGameImage};
    theme_elems_t bgListPage{&listBg}, bgFlowPage{&flowBg}, staticBgPage{&staticBg}, pathBgPage{&pathBg};

    // From the selection outward, the direction of travel first, 8 rows a side (a 20-slot cache allows 9).
    reset(30), moveTo(&listPage, 9, 10);
    expect("List, moving down", browse(&listPage, 10), "C11 C9 C12 C8 C13 C7 C14 C6 C15 C5 C16 C4 C17 C3 C18 C2");
    reset(30), moveTo(&listPage, 11, 10);
    expect("List, moving up", browse(&listPage, 10), "C9 C11 C8 C12 C7 C13 C6 C14 C5 C15 C4 C16 C3 C17 C2 C18");
    // A 7-slot cache holds the selection and 3 rows a side.
    reset(30), moveTo(&smallPage, 9, 10);
    expect("List, 7-slot cache", browse(&smallPage, 10), "C11 C9 C12 C8 C13 C7");
    // A List ends where it ends; folders have no art and are passed over.
    reset(30), moveTo(&listPage, 27, 28);
    expect("List, at the end", browse(&listPage, 28), "C29 C27 C26 C25 C24 C23 C22 C21 C20");
    reset(30), moveTo(&listPage, 9, 10);
    rows[11].item.isFolder = rows[8].item.isFolder = 1;
    expect("List, folders", browse(&listPage, 10), "C9 C12 C13 C7 C14 C6 C15 C5 C16 C4 C17 C3 C18 C2");
    // The decorator first (its icons are in every row on screen), then the cover. A hidden List draws no rows.
    reset(30), moveTo(&decoratedPage, 9, 10);
    expect("List with a decorator", browse(&decoratedPage, 10),
           "I11 I9 I12 I8 I13 I7 I14 I6 I15 I5 I16 I4 I17 I3 I18 I2 C11 C9 C12 C8 C13 C7 C14 C6 C15 C5 C16 C4 C17 C3 C18 C2");
    reset(30), moveTo(&hiddenPage, 9, 10);
    expect("hidden List", browse(&hiddenPage, 10), "C11 C9 C12 C8 C13 C7 C14 C6 C15 C5 C16 C4 C17 C3 C18 C2");
    // Coverflow wraps last <-> first like its carousel, and never asks for a row twice or for the selection.
    reset(30), moveTo(&flowPage, 27, 28);
    expect("Coverflow, wrapping", browse(&flowPage, 28), "C29 C27 C0 C26 C1 C25 C2 C24 C3 C23 C4 C22 C5 C21 C6 C20");
    reset(5);
    expect("Coverflow, five games", browse(&flowPage, 0), "C1 C4 C2 C3");
    reset(2);
    expect("Coverflow, two games", browse(&flowPage, 0), "C1");
    reset(1);
    expect("Coverflow, one game", browse(&flowPage, 0), "");
    // A row drawn with another kind's element reads that element's cache, under that folder's listing.
    reset(30), moveTo(&listPage, 9, 10);
    redirect = true;
    expect("Favourites, other kind not listed", browse(&listPage, 10), "C12 C8 C14 C6 C16 C4 C18 C2");

    // Last, the background of the row the user is heading for: one, in the direction of travel, once they have moved
    // the same way twice. A List ends where it ends, a Coverflow wraps; a folder, a static background or a
    // theme-folder picture gets none.
    reset(30), visit(&bgListPage, {8, 9, 10});
    expect("List, then the next background", browse(&bgListPage, 10),
           "C11 C9 C12 C8 C13 C7 C14 C6 C15 C5 C16 C4 C17 C3 C18 C2 B11");
    reset(30), visit(&bgListPage, {12, 11, 10});
    expect("List moving up, then the background above", browse(&bgListPage, 10),
           "C9 C11 C8 C12 C7 C13 C6 C14 C5 C15 C4 C16 C3 C17 C2 C18 B9");
    reset(30), visit(&bgListPage, {27, 28, 29});
    expect("List at the end: no background after it", browse(&bgListPage, 29), "C28 C27 C26 C25 C24 C23 C22 C21");
    reset(30), visit(&bgFlowPage, {27, 28, 29});
    expect("Coverflow at the end: the first game's background", browse(&bgFlowPage, 29),
           "C0 C28 C1 C27 C2 C26 C3 C25 C4 C24 C5 C23 C6 C22 C7 C21 B0");
    reset(30), visit(&bgListPage, {8, 9, 10});
    rows[11].item.isFolder = 1;
    expect("next row a folder: no background", browse(&bgListPage, 10),
           "C9 C12 C8 C13 C7 C14 C6 C15 C5 C16 C4 C17 C3 C18 C2");
    reset(30), visit(&staticBgPage, {8, 9, 10});
    expect("static background", browse(&staticBgPage, 10), "C11 C9 C12 C8 C13 C7 C14 C6 C15 C5 C16 C4 C17 C3 C18 C2");
    reset(30), visit(&pathBgPage, {8, 9, 10});
    expect("background from the theme folder", browse(&pathBgPage, 10),
           "C11 C9 C12 C8 C13 C7 C14 C6 C15 C5 C16 C4 C17 C3 C18 C2");
    // The other slot holds the game the user came from: it is not given up until they have moved the same way twice.
    reset(30), moveTo(&bgListPage, 9, 10);
    expect("one move: no background yet", browse(&bgListPage, 10),
           "C11 C9 C12 C8 C13 C7 C14 C6 C15 C5 C16 C4 C17 C3 C18 C2");
    reset(30), visit(&bgListPage, {8, 9, 10, 9});
    expect("back and forth: no background", browse(&bgListPage, 9),
           "C8 C10 C7 C11 C6 C12 C5 C13 C4 C14 C3 C15 C2 C16 C1 C17");
    reset(30), visit(&bgListPage, {8, 9, 10, 20});
    expect("a jump: no background", browse(&bgListPage, 20),
           "C21 C19 C22 C18 C23 C17 C24 C16 C25 C15 C26 C14 C27 C13 C28 C12");

    // Only where a miss is answered from RAM: the folder must be listed (and ART/PSBBN too for PSBBN covers).
    reset(30);
    listedDirs.clear();
    expect("ART not listed", browse(&listPage, 10), "");
    reset(30), moveTo(&listPage, 9, 10);
    gCoverArt = COVER_ART_PSBBN;
    expect("PSBBN covers, ART/PSBBN not listed", browse(&listPage, 10), "");
    listedDirs.insert("mass0:/ART/PSBBN");
    expect("PSBBN covers, both listed", browse(&listPage, 10).substr(0, 7), "C11 C9 ");
    reset(30), moveTo(&decoratedPage, 9, 10);
    gCoverArt = COVER_ART_PSBBN;
    expect("PSBBN covers, icons need ART only", browse(&decoratedPage, 10).substr(0, 7), "I11 I9 ");

    // Never while anything is pending, the music is short of data, on SIO2, off BDM/HDD, on a folder, with art
    // off, or for a hidden kind of art.
    struct { const char *what; void (*set)(); } gates[] = {
        {"pending art", [] { pending = true; }},
        {"music short of data", [] { busyMusic = true; }},
        {"SIO2", [] { sio2 = true; }},
        {"network", [] { list.mode = ETH_MODE; }},
        {"MMCE", [] { list.mode = MMCE_MODE; }},
        {"Favourites tab", [] { list.mode = FAV_MODE; }},
        {"folder selected", [] { rows[10].item.isFolder = 1; }},
        {"art off", [] { gEnableArt = 0; }},
    };
    for (auto &gate : gates) {
        reset(30);
        gate.set();
        thmReadAheadNeighbourArt(&listPage, &menu, &rows[10]);
        if (!asked.empty()) {
            printf("FAIL %s: a read-ahead was asked for\n", gate.what);
            failed = 1;
        }
    }
    reset(30);
    cov.hidden = true;
    expect("hidden kind of art", browse(&listPage, 10), "");
    cov.hidden = false;
    reset(30);
    list.mode = HDD_MODE;
    expect("HDD", browse(&listPage, 10).substr(0, 7), "C11 C9 ");
    // A refused request (no free slot) does not end the frame, and the walk still ends: each row once.
    reset(30), moveTo(&listPage, 9, 10);
    refuse = true;
    thmReadAheadNeighbourArt(&listPage, &menu, &rows[10]);
    std::set<int> once;
    for (auto &a : asked)
        once.insert(a.second);
    if (asked.size() != 16 || once.size() != 16 || once.count(10)) {
        printf("FAIL refused reads: %d asks over %d rows, want 16 rows once each, never the selection\n",
               (int)asked.size(), (int)once.size());
        failed = 1;
    }
    if (!failed)
        printf("read-ahead: idle only, one read a frame, listed folders only, direction first, bounded by the cache\n");
    return failed;
}
"""

stale_fn = function_text(artload, 'artload.cpp', 'static void artAbortStaleInFlight(')
give_fn = function_text(artload, 'artload.cpp', 'void cacheAbortSpeculativeBackground(')
if stale_fn and give_fn and not failures:
    compile_and_run('stale_abort', STALE.replace('@FUNCTION@', stale_fn + '\n' + give_fn))
if ahead and not failures:
    compile_and_run('read_ahead', AHEAD.replace('@CODE@', ahead))

if failures:
    for failure in failures:
        print('FAIL', failure)
    sys.exit(1)
print('art browse speed: the ART listing runs to the end unless a launch, a cleared list or a removed device stops it')
