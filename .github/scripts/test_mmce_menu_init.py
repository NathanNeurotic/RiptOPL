#!/usr/bin/env python3
"""Keep Manual MMCE activation off the GUI thread.

Starting mmceman is a whole-module operation. Its IOP ``__start`` takes the shared sio2man lock
before probing both card ports, and the EE-side loader holds its own semaphore through that start.
The menu must only enqueue this work when a disabled MMCE page is started. The source checks keep
the queue handoff, the worker body, and the duplicate-request latch together; the host program below
them runs the real functions. test_auto_vmc.py runs the menu's side of the same press.
"""
from pathlib import Path
import os
import re
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
MMCE = (ROOT / "src/sources/mmcesupport.cpp").read_text(encoding="utf-8")
MENU = (ROOT / "src/ui/menuitems.cpp").read_text(encoding="utf-8")
HEADER = (ROOT / "include/mmceint.h").read_text(encoding="utf-8")
MODES = (ROOT / "include/iosupport.h").read_text(encoding="utf-8")


def function(source: str, signature: str) -> str:
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


queue = function(MMCE, "int mmceQueueManualInit(")
deferred = function(MMCE, "static void mmceInitDeferredSlot(")
select = function(MENU, "static void itemExecSelect(")

# The blocking operations stay in the worker-only body.
init = function(MMCE, "void MmceSource::init(")
assert "gMmceSupport.loadModules();" in init
assert "slot->probePresence();" in init
assert "MMCESUPPORT Init (slot %d): mmceman load begin" in init
assert "MMCESUPPORT Init (slot %d): mmceman load end" in init

# The deferred action is the only menu-triggered caller, and it invokes the source callback on the
# IO worker. The callback remains the normal source init so automatic and manual initialization
# share exactly one state-reset/probe implementation.
assert "gsOf(itemList)->init(itemList);" in deferred
assert "gMmceSupport.loadModules();" not in deferred

# Manual activation queues a plain IO action, latches duplicates, and releases the latch on a queue error.
assert "manualInitPending[slot]" in queue
assert "ioPutRequest(IO_CUSTOM_SIMPLEACTION" in queue
assert "if (result != IO_OK)" in queue
assert "manualInitPending[slot] = 0;" in queue

# The GUI branch routes MMCE through the queue before it updates the visible menu. It must not contain
# the direct virtual init used by the other sources.
branch_start = select.index("} else if (isMmceMode(support->mode))")
branch_end = select.index("} else {", branch_start)
manual_branch = select[branch_start:branch_end]
assert "mmceQueueManualInit(support)" in manual_branch
assert "gsOf(support)->init(support);" not in manual_branch
assert manual_branch.index("mmceQueueManualInit(support)") < manual_branch.index("moduleUpdateMenuInternal")
assert "ioPutRequestUnlessWaiting(IO_MENU_UPDATE_DEFFERED, &support->mode);" in manual_branch

# The latch is part of the shared MMCE state and is reset after an IOP reset.
assert "manualInitPending[MMCE_MODE_COUNT] = {};" in HEADER
assert "gMmceSupport.manualInitPending[0] = 0;" in MMCE
assert "gMmceSupport.manualInitPending[1] = 0;" in MMCE

# Run it: the press queues, the worker loads and probes, and no press order starts a slot twice.
mode_helpers = "".join(
    re.search(r"static inline int %s\(int mode\)\n\{.*?\n\}\n" % name, MODES, re.S).group()
    for name in ("isMmceMode", "mmceModeSlot"))
bodies = "\n".join((
    init, deferred,
    function(MMCE, "static void mmceInitDeferredSlot0("),
    function(MMCE, "static void mmceInitDeferredSlot1("),
    queue,
    function(MMCE, "void mmceIopWasReset("),
))
HARNESS = r"""
#include <cassert>
#include <cstddef>
#include <deque>
#define LOG(...) ((void)0)
enum {MMCE_MODE=11,MMCE_MODE1,ETH_MODE};
enum {START_MODE_MANUAL=1,START_MODE_AUTO};
enum {IO_CUSTOM_SIMPLEACTION=1,IO_MENU_UPDATE_DEFFERED};
enum {IO_ERR_IO_BLOCKED=-5,IO_ERR_UNKNOWN_REQUEST_TYPE=-1,IO_OK=0};
typedef void (*io_simpleaction_t)(void);
static constexpr int MMCE_MODE_UPDATE_DELAY=120;
static int gArtDelay,gMMCEStartMode;
@MODES@
struct item_list_t {int mode=0,enabled=0,delay=0,updateDelay=0;void *owner=nullptr;};
struct MmceSource : item_list_t {void init(item_list_t *);};
static MmceSource sources[2];
static MmceSource *mmceInstance(int slot) {return &sources[slot];}
static MmceSource *gsOf(item_list_t *list) {return static_cast<MmceSource *>(list);}

static bool onWorker;
struct MmceSlotState {
    int resets=0,probes=0;
    void resetState(int) {assert(onWorker);resets++;}
    void probePresence(bool=false) {assert(onWorker);probes++;}
};
static struct {
    MmceSlotState slots[2];
    unsigned char manualInitPending[2];
    int modLoaded;
    void loadModules() {assert(onWorker);modLoaded=1;}
} gMmceSupport;
static MmceSlotState *mmceSlotStateOf(item_list_t *list) {return &gMmceSupport.slots[list==&sources[1]];}
static void mmceUpdateVisibility(item_list_t *,const MmceSlotState *,int) {}
namespace host {
static struct App {void moduleUpdateMenu(int,int,int) {}} instance;
static App &app() {return instance;}
}

struct Request {int type;void *data;};
static std::deque<Request> waiting;
static bool blocked;
static int ioPutRequest(int type,void *data) {
    if(blocked)return IO_ERR_IO_BLOCKED;
    waiting.push_back({type,data});return IO_OK;
}
static int starts() {int n=0;for(auto &r : waiting)n+=r.type==IO_CUSTOM_SIMPLEACTION;return n;}
static void runWorker() {
    onWorker=true;
    for(;!waiting.empty();waiting.pop_front())
        if(waiting.front().type==IO_CUSTOM_SIMPLEACTION)reinterpret_cast<io_simpleaction_t>(waiting.front().data)();
    onWorker=false;
}
@BODIES@
static void reset() {
    static int owner;
    waiting.clear();blocked=false;gMmceSupport={};gMMCEStartMode=START_MODE_MANUAL;
    for(int s=0;s<2;s++) {sources[s]={};sources[s].mode=s ? MMCE_MODE1 : MMCE_MODE;sources[s].owner=&owner;}
}
static void bothStartedOnce() {
    for(int s=0;s<2;s++)
        assert(sources[s].enabled && gMmceSupport.slots[s].resets==1 && gMmceSupport.slots[s].probes==1 &&
               !gMmceSupport.manualInitPending[s]);
    assert(gMmceSupport.modLoaded);
}
int main() {
    // Pressed three times before the worker gets to it: one start, and nothing done on this thread.
    reset();
    for(int press=0;press<3;press++)assert(mmceQueueManualInit(&sources[0])==IO_OK);
    assert(starts()==1 && !gMmceSupport.modLoaded && !sources[0].enabled);
    runWorker();bothStartedOnce();
    // It is started now, so a late press queues nothing.
    assert(mmceQueueManualInit(&sources[0])==IO_OK && waiting.empty());

    // Both pages pressed, in either order. Slot 0's start brings slot 1 up too, and must not do it twice.
    for(int first=0;first<2;first++) {
        reset();
        assert(mmceQueueManualInit(&sources[first])==IO_OK && mmceQueueManualInit(&sources[!first])==IO_OK);
        assert(starts()==2);
        runWorker();bothStartedOnce();
    }

    // A refused request must not leave the page waiting for a start that was never queued.
    reset();blocked=true;
    assert(mmceQueueManualInit(&sources[0])==IO_ERR_IO_BLOCKED && !gMmceSupport.manualInitPending[0]);
    blocked=false;assert(mmceQueueManualInit(&sources[0])==IO_OK);runWorker();bothStartedOnce();

    // An IOP reset forgets the driver and any waiting start.
    reset();gMmceSupport.modLoaded=1;gMmceSupport.manualInitPending[0]=gMmceSupport.manualInitPending[1]=1;
    mmceIopWasReset();
    assert(!gMmceSupport.modLoaded && !gMmceSupport.manualInitPending[0] && !gMmceSupport.manualInitPending[1]);

    // Only an MMCE page can ask.
    reset();sources[0].mode=ETH_MODE;
    assert(mmceQueueManualInit(nullptr)==IO_ERR_UNKNOWN_REQUEST_TYPE);
    assert(mmceQueueManualInit(&sources[0])==IO_ERR_UNKNOWN_REQUEST_TYPE && waiting.empty());
}
"""
directory = ROOT / "build/test-tmp"
directory.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=directory) as temp:
    cpp, exe = Path(temp) / "mmce_menu_init.cpp", Path(temp) / "mmce_menu_init"
    cpp.write_text(HARNESS.replace("@MODES@", mode_helpers).replace("@BODIES@", bodies), encoding="utf-8")
    flags = ["-std=c++17", "-Wall", "-Wextra", "-Werror"]
    if os.name != "nt":
        flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"]
    subprocess.run(["c++", *flags, str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=20)

print("PASS: Manual MMCE startup queues loader/probe work and de-duplicates pending actions")
